#include "NanoHotkeys.h"
#include "NanoArcadeRemap.h"
#include "NanoButtonMapArcade.h"
#include "NanoAppFiles.h"
#include "NanoDeviceKeys.h"
#include "NanoHotkeyCombo.h"
#include "NanoOwnedFiles.h"
#include "NanoProvisionFile.h"
#include "NanoRaConfig.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <map>
#include <set>

#include <cutils/properties.h>
#include <utils/Log.h>

namespace android {
namespace nanohotkeys {
namespace {

const char* const kDirs[] = {"/system/etc/gammaos/hotkeys", "/data/system/gammaos/hotkeys"};

// Nano's own files (the profiles).
bool readFile(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return false;
    out->clear();
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out->append(buf, n);
    fclose(f);
    return true;
}

// The settings-file layer is shared with Linux's per-launch settings (NanoProvisionFile.h).
using nanoprovision::Target;
using nanoprovision::openTarget;
using nanoprovision::readTarget;
using nanoprovision::writeLines;
using nanoprovision::toLines;
using nanoprovision::trim;

std::string expandPath(std::string p) {
    const std::string var = "${sdcard}";
    size_t at = p.find(var);
    if (at != std::string::npos) p.replace(at, var.size(), "/storage/emulated/0");
    return p;
}

// The emulators that run (Host::running; the platform's runningEmulators, which on the firmware is
// the /proc scan that was here as runningPackages, W37-arcade): none when unset.
std::set<std::string> runningOf(const Host& host) {
    return host.running ? host.running() : std::set<std::string>();
}

// RetroArch's files (Host::files), with raw set: not ready when unset.
RaFiles filesOf(const Host& host) {
    RaFiles f;
    if (host.files) f = host.files();
    else f.ready = false;
    if (!f.raw) f.raw = [](const std::string& p) { return p; };
    return f;
}

// RetroArch's packages: its profile's, else the builds Thimsy knows.
std::vector<std::string> retroarchPackages(const std::vector<Profile>& profiles) {
    for (const auto& p : profiles)
        if (p.id == "retroarch" && !p.packages.empty()) return p.packages;
    return {"com.retroarch.aarch64", "com.retroarch", "com.retroarch.ra32"};
}

// raComboSync with provision's lock held. running: the emulators with a process.
void raComboSyncLocked(const std::set<std::string>& running, const RaFiles& ra, const std::vector<Profile>& profiles) {
    for (const auto& pkg : retroarchPackages(profiles)) {
        if (running.count(pkg)) return;
    }
    char combo[PROPERTY_VALUE_MAX] = {}, legacy[PROPERTY_VALUE_MAX] = {}, mark[PROPERTY_VALUE_MAX] = {};
    property_get(hkcombo::kProp, combo, "");
    property_get(hkcombo::kLegacyProp, legacy, "");
    property_get(hkcombo::kRaComboMovedProp, mark, "0");
    // The combo in effect, as devkeys::hotkeyCombo() and PhoneWindowManager resolve it: L3 + R3 on a
    // device without stick clicks is Start + Select.
    const bool active = hkcombo::raComboActive(hkcombo::resolve(combo, legacy, devkeys::current().stickClicks),
                                               property_get_bool("persist.gammaos.hotkeys.enable", true));
    const bool marked = atoi(mark) != 0;
    // Every file is read before any is written: the marker is one for all of them.
    const std::vector<std::string> files = ruleFiles(ra.defaultCfg, ra.launchCfg, ra.defaultCfg);
    std::vector<Target> targets(files.size());
    std::vector<std::vector<std::string>> lines(files.size());
    std::vector<size_t> at(files.size());
    std::vector<std::string> cur(files.size());   // "" when the file has none or could not be read
    for (size_t f = 0; f < files.size(); f++) {
        std::string text;
        if (!openTarget(files[f], &targets[f]) || !readTarget(targets[f], &text)) continue;
        lines[f] = toLines(text);
        at[f] = lines[f].size();
        for (size_t i = 0; i < lines[f].size(); i++) {
            const size_t eq = lines[f][i].find('=');
            if (eq == std::string::npos || trim(lines[f][i].substr(0, eq)) != hkcombo::kRaComboKey) continue;
            std::string v = trim(lines[f][i].substr(eq + 1));
            if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
            cur[f] = v;
            at[f] = i;
            break;
        }
    }
    const hkcombo::RaComboPass pass = hkcombo::raComboPass(active, marked, cur);
    bool failed = false;
    for (size_t f = 0; f < files.size(); f++) {
        if (pass.write[f].empty()) {
            if (active && !cur[f].empty() && cur[f] != hkcombo::kRaComboMoved)
                ALOGI("hotkeys: %s: RetroArch's menu combo %s is the user's; left", files[f].c_str(), cur[f].c_str());
            continue;
        }
        lines[f][at[f]] = std::string(hkcombo::kRaComboKey) + " = \"" + pass.write[f] + "\"";
        if (!writeLines(targets[f], lines[f])) {   // tried again next time
            failed = true;
            continue;
        }
        ALOGI("hotkeys: %s: RetroArch's menu combo %s -> %s (hotkey combo %s)", files[f].c_str(), cur[f].c_str(),
              pass.write[f].c_str(), combo[0] ? combo : "unset");
    }
    // A value that could not be put back keeps the marker, for the next run.
    const bool next = pass.marked || (marked && failed);
    if (next != marked) property_set(hkcombo::kRaComboMovedProp, next ? "1" : "0");
}

// D1 (arcade_controls_plan.md §6.3): libretro MAME's per-game button profiles turned on once, in
// MAME/MAME.opt of the default config's and the launch config's folders. Not while RetroArch runs
// (it writes its options back when it closes); recorded in the ownership sidecar, so it never runs
// again and a player who turns profiles off afterwards keeps that. The lock is held.
void mameProfilesOnce(const std::set<std::string>& skip, const RaFiles& ra, const std::string& sidecar) {
    nanora::MameMigration m;
    m.defaultCfg = ra.raw(ra.defaultCfg);   // Android: nanora::kRaDefCfgRaw
    m.launchCfg = ra.raw(ra.launchCfg);
    m.defaultDir = ra.defaultCfgDir;
    m.raw = ra.raw;
    m.sidecar = sidecar;
    m.retroarchRunning = skip.count("com.retroarch.aarch64") > 0;
    std::vector<std::string> changed;
    const nanora::MameMigrated r = nanora::migrateMameProfiles(m, &changed);
    for (const auto& f : changed) ALOGI("hotkeys: %s: MAME's button profiles turned on (once, D1)", f.c_str());
    if (r == nanora::MameMigrated::kFailed) ALOGW("hotkeys: MAME's button profiles: a MAME.opt could not be written; tried again");
}

// W40-D2d (CU-CORES-4): the platform's core options for this device, written into the options file
// RetroArch reads for each core (nanora::coreOptFiles: the default config's folder and the launch
// config's) under the ifUnset rule, so a value the player picked, or RetroArch's record of one, stays.
// The core's folder and file are made when missing, which is the point: RetroArch writes every option
// into the file when the core first closes, so a value set only after that run would never be unset.
// Not while RetroArch runs (it writes the file back when it closes); with hotkeys off too, as these
// are not hotkeys. The lock is held.
void coreOptionsIfUnset(const std::set<std::string>& skip, const RaFiles& ra,
                        const std::vector<nanora::CoreOptions>& sets) {
    if (sets.empty() || skip.count("com.retroarch.aarch64")) return;
    for (const nanora::CoreOptions& set : sets) {
        if (set.options.empty()) continue;
        njson::Value rule;
        rule.set("format").type = njson::Type::String;
        rule.set("format").str = "retroarch_cfg";
        rule.set("mode").type = njson::Type::String;
        rule.set("mode").str = "ifUnset";
        std::string start;   // a new file: the options themselves, so the rule has nothing left to add
        njson::Value& values = rule.set("values");
        values.type = njson::Type::Object;
        for (const auto& kv : set.options) {
            njson::Value& v = values.set(kv.first);
            v.type = njson::Type::String;
            v.str = kv.second;
            start += kv.first + " = \"" + kv.second + "\"\n";
        }
        rule.set("template").type = njson::Type::String;
        rule.set("template").str = start;
        const std::vector<std::string> files =
            nanora::coreOptFiles({ra.raw(ra.defaultCfg), ra.raw(ra.launchCfg)}, ra.defaultCfgDir, set.library, ra.raw);
        for (const std::string& opt : files) {
            // The config folder, then the core's own folder in it, each as RetroArch would make it.
            const std::string dir = opt.substr(0, opt.rfind('/'));
            const std::string parent = dir.substr(0, dir.rfind('/'));
            const bool global = opt.size() > 27 && opt.compare(opt.size() - 27, 27, "/retroarch-core-options.cfg") == 0;
            if ((!global && nanora::raMakeDirLike(parent) != 0) || nanora::raMakeDirLike(dir) != 0) {
                ALOGW("hotkeys: %s: the core options' folder cannot be made", opt.c_str());
                continue;
            }
            provisionFile(opt, rule);
        }
    }
}

}  // namespace

std::vector<Profile> loadProfilesFrom(const std::vector<std::string>& dirs) {
    std::map<std::string, Profile> byId;
    for (const std::string& folder : dirs) {
        const char* dir = folder.c_str();
        DIR* d = opendir(dir);
        if (!d) continue;
        std::vector<std::string> names;
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0) names.push_back(n);
        }
        closedir(d);
        std::sort(names.begin(), names.end());
        for (const auto& n : names) {
            std::string text;
            Profile p;
            if (!readFile(std::string(dir) + "/" + n, &text) || !njson::parse(text, &p.json) || !p.json.isObject()) {
                ALOGW("hotkeys: bad profile %s/%s", dir, n.c_str());
                continue;
            }
            p.id = p.json.getString("id", n);
            p.name = p.json.getString("name", p.id);
            if (const njson::Value* pk = p.json.find("packages"))
                for (const auto& v : pk->arr) p.packages.push_back(v.asString());
            byId[p.id] = std::move(p);
        }
    }
    std::vector<Profile> out;
    for (auto& kv : byId) out.push_back(std::move(kv.second));
    std::sort(out.begin(), out.end(), [](const Profile& a, const Profile& b) {
        return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return out;
}

Host nanoHost() {
    Host h;
    h.lock = nanora::kRaConfigLock;
    h.arcadeDirs = {"/data/system/nano_xmb/buttonmap/arcade", "/system/etc/nano_xmb/buttonmap/arcade"};
    h.choicesFile = nanoarcade::kChoicesFile;
    h.sidecar = nanoowned::kOwnedFile;
    h.profileDirs = {kDirs[0], kDirs[1]};
    return h;
}

void provisionWith(const Host& host, const std::string& skipPkg) {
    // One run at a time, across the home and overlay processes; a later one waits (runs are cheap
    // and change nothing the second time), as an emulator may have closed since the first began.
    // At most one waits in each process: a run that hangs does not pile up threads.
    static std::atomic<bool> sWaiting{false};
    if (sWaiting.exchange(true)) return;
    const int lock = open(host.lock.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    const bool locked = lock >= 0 && flock(lock, LOCK_EX) == 0;
    sWaiting = false;
    if (!locked) { if (lock >= 0) close(lock); return; }
    // Not an emulator that is open (or still closing): it writes its settings when it closes.
    std::set<std::string> skip = runningOf(host);
    if (!skipPkg.empty()) skip.insert(skipPkg);
    const RaFiles ra = filesOf(host);
    const std::string& raConfig = ra.launchCfg;
    const std::vector<Profile> profiles = loadProfilesFrom(host.profileDirs);
    if (ra.ready) {
        raComboSyncLocked(skip, ra, profiles);     // also with hotkeys off: that puts RetroArch's back
        mameProfilesOnce(skip, ra, host.sidecar);  // not a hotkey: with hotkeys off too
        if (host.coreOptions) coreOptionsIfUnset(skip, ra, host.coreOptions());   // nor these
    }
    if (!property_get_bool("persist.gammaos.hotkeys.enable", true)) {
        close(lock);
        return;
    }
    const MovedFolders moved = movedFolders();
    for (const auto& p : profiles) {
        if (std::any_of(p.packages.begin(), p.packages.end(), [&](const std::string& pk) { return skip.count(pk) > 0; }))
            continue;
        const njson::Value* rules = p.json.find("provision");
        if (!rules || !rules->isArray()) continue;
        for (const auto& rule : rules->arr)
            for (const auto& path :
                 ruleFiles(relocatedFile(expandPath(rule.getString("file")), moved), raConfig, ra.defaultCfg)) {
                // Dolphin's moved folders are links to the card: written there, by the card's own path.
                const std::string real = throughMoveLinks(path, isCardEmulatorFolder);
                if (!real.empty()) provisionFile(real, rule);
            }
    }
    close(lock);   // releases the lock
}

void arcadeRemapWith(const Host& host, const std::string& corePath, const std::string& romPath) {
    std::string core = corePath.substr(corePath.find_last_of('/') + 1);
    const size_t suffix = core.find("_libretro");
    if (suffix != std::string::npos) core = core.substr(0, suffix);
    if (nanoarcade::libraryFor(core).empty() || romPath.empty()) return;
    const int lock = open(host.lock.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return;
    // The launch must not wait on a provisioning run: the next launch writes what this one skipped.
    if (flock(lock, LOCK_EX | LOCK_NB) != 0) {
        ALOGW("arcade remap: the RetroArch config lock is busy; %s left for the next launch", romPath.c_str());
        close(lock);
        return;
    }
    const RaFiles ra = filesOf(host);
    if (!ra.ready) {
        ALOGI("arcade remap: RetroArch's settings folder is not there (%s); %s left alone", ra.defaultCfg.c_str(),
              romPath.c_str());
        close(lock);
        return;
    }
    nanoarcade::Launch l;
    l.core = core;
    l.romPath = romPath;
    const std::string table = bmap::arcade::tableFor(core);
    if (!host.arcadeDirs.empty()) l.arcadeDir = host.arcadeDirs.back();
    for (const std::string& dir : host.arcadeDirs) {
        if (access((dir + "/" + table).c_str(), R_OK) == 0) {
            l.arcadeDir = dir;
            break;
        }
    }
    l.raConfig = ra.launchCfg;
    l.defaultCfg = ra.defaultCfg;
    l.defaultCfgDir = ra.defaultCfgDir;
    char neo[PROPERTY_VALUE_MAX] = {};
    property_get(nanoarcade::kNeoLayoutProp, neo, "mini");
    l.neo = nanoarcade::neoLayoutFrom(neo);
    l.choice = nanoarcade::choiceFor(host.choicesFile, bmap::arcade::arcadeKey(romPath));
    l.retroarchRunning = runningOf(host).count("com.retroarch.aarch64") > 0;
    l.sidecar = host.sidecar;
    l.raw = ra.raw;
    std::string why;
    const nanoarcade::Ran r = nanoarcade::beforeLaunch(l, &why);
    if (r == nanoarcade::Ran::kFailed) ALOGW("arcade remap: %s", why.c_str());
    else if (!why.empty()) ALOGI("arcade remap: %s", why.c_str());
    close(lock);
}

void raComboSyncWith(const Host& host) {
    // provision's lock: a run of either at a time, across the home and overlay processes.
    const int lock = open(host.lock.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return;
    if (flock(lock, LOCK_EX) != 0) { close(lock); return; }
    const RaFiles ra = filesOf(host);
    if (ra.ready) raComboSyncLocked(runningOf(host), ra, loadProfilesFrom(host.profileDirs));
    close(lock);
}

MovedFolders movedFolders() {
    MovedFolders m;
    m.ppssppMemstick = ppssppMemstickAt(std::string());
    std::string prefs;
    m.flycastHome = flycastHomeAt(std::string(), &prefs);
    return m;
}

std::string relocatedFile(const std::string& path, const MovedFolders& moved) {
    auto under = [&](const std::string& dir) {
        return path.compare(0, dir.size(), dir) == 0 && (path.size() == dir.size() || path[dir.size()] == '/');
    };
    static const std::string kPsp = "/storage/emulated/0/PSP";
    std::string ms = moved.ppssppMemstick;
    while (ms.size() > 1 && ms.back() == '/') ms.pop_back();
    if (under(kPsp) && ms.size() > 1 && ms[0] == '/' && ms != "/storage/emulated/0") {
        // The memory stick holds PSP/, or is itself a folder named PSP.
        const size_t sl = ms.find_last_of('/');
        const bool isPsp = strcasecmp(ms.c_str() + sl + 1, "PSP") == 0;
        return (isPsp ? ms : ms + "/PSP") + path.substr(kPsp.size());
    }
    const std::string flyDef = appdef::kFlycastDefHome;
    std::string home = moved.flycastHome;
    while (home.size() > 1 && home.back() == '/') home.pop_back();
    if (under(flyDef) && home.size() > 1 && home[0] == '/' && home != flyDef) return home + path.substr(flyDef.size());
    return path;
}

bool isCardEmulatorFolder(const std::string& path) {
    std::vector<std::string> parts;
    for (size_t from = 1; from <= path.size();) {
        size_t to = path.find('/', from);
        if (to == std::string::npos) to = path.size();
        parts.push_back(path.substr(from, to - from));
        from = to + 1;
    }
    if (path.empty() || path[0] != '/' || parts.size() < 4) return false;
    for (const auto& part : parts) if (part.empty() || part == "." || part == "..") return false;
    // GAMMAOS (Thimsy): the card's own mount, which Nano's links name when the emulators can write
    // there (sdcard_speed_findings.md).
    if (parts[0] == "mnt" && parts[1] == "media_rw") return isCardEmulatorFolder("/storage" + path.substr(13));
    return parts[0] == "storage" && parts[1] != "emulated" && parts[1] != "self" && parts[2] == "emulator_config";
}

std::string throughMoveLinks(const std::string& path, const std::function<bool(const std::string&)>& allowed) {
    std::string p = path;
    for (int hops = 0; hops < 4; hops++) {
        bool linked = false;
        // Each folder on the way, from the top (the file itself is never a link: provisionFile refuses one).
        for (size_t at = p.find('/', 1); at != std::string::npos; at = p.find('/', at + 1)) {
            const std::string dir = p.substr(0, at);
            struct stat st;
            if (lstat(dir.c_str(), &st) != 0) return p;   // not there: provisionFile finds nothing to do
            if (!S_ISLNK(st.st_mode)) continue;
            char buf[PATH_MAX];
            const ssize_t n = readlink(dir.c_str(), buf, sizeof(buf) - 1);
            if (n <= 0) return std::string();
            std::string target(buf, (size_t)n);
            while (target.size() > 1 && target.back() == '/') target.pop_back();
            if (target.empty() || target[0] != '/' || !allowed(target)) {
                ALOGW("hotkeys: %s goes through a link to %s; left alone", path.c_str(), target.c_str());
                return std::string();
            }
            p = target + p.substr(at);
            linked = true;
            break;
        }
        if (!linked) return p;
    }
    return std::string();
}

std::vector<std::string> ruleFiles(const std::string& path, const std::string& raConfig) {
    return ruleFiles(path, raConfig, std::string(nanora::kRaDefCfgDir) + "/retroarch.cfg");
}

std::vector<std::string> ruleFiles(const std::string& path, const std::string& raConfig, const std::string& def) {
    std::vector<std::string> out{path};
    if (path == def && !raConfig.empty() && raConfig != def) out.push_back(raConfig);
    return out;
}

void provisionFile(const std::string& path, const njson::Value& rule) { nanoprovision::provisionFile(path, rule); }

}  // namespace nanohotkeys
}  // namespace android
