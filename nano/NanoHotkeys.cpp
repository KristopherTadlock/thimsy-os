#include "NanoHotkeys.h"
#include "NanoAbxy.h"
#include "NanoArcadeRemap.h"
#include "NanoButtonMapArcade.h"
#include "NanoButtonMapReaders.h"
#include "NanoAppFiles.h"
#include "NanoDeviceKeys.h"
#include "NanoDolphinWii.h"
#include "NanoHotkeyCombo.h"
#include "NanoOwnedFiles.h"
#include "NanoProvisionFile.h"
#include "NanoRaConfig.h"
#include "NanoTriggerPins.h"
#include "platform/seams/Folders.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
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

const char* const kDirs[] = {NANO_ASSET("gammaos/hotkeys"), NANO_STATE("gammaos/hotkeys")};

// Nano's own files (profiles, /proc, the shaders it ships). An app's file: readSettingsFile.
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

// The settings-file layer is shared with Linux's per-launch settings (NanoProvisionFile.h). Its size limit is
// Nano's for every app's settings file (bmapsize56).
static_assert(nanoprovision::kMaxSettingsFile == (off_t)appdef::kMaxSettingsFile,
              "provisioning reads an app's settings file up to appdef::kMaxSettingsFile");
using nanoprovision::Target;
using nanoprovision::openTarget;
using nanoprovision::readTarget;
using nanoprovision::writeLines;
using nanoprovision::toLines;
using nanoprovision::trim;

}  // namespace

// An app's settings file read as provisioning reads one (bmapsize56; NanoHotkeys.h).
bool readSettingsFile(const std::string& path, std::string* out) {
    Target t;
    out->clear();
    if (!openTarget(path, &t) || !readTarget(t, out)) { out->clear(); return false; }
    return true;
}

namespace {

// ${sdcard} is /storage/emulated/0. ${azahar} is Azahar's user folder (CITRA_DIRECTORY, a folder
// picked through Android, where 2127.0 on keeps config/config.ini with its button and hotkey binds);
// with none set (Azahar not set up yet) the path is "", and the rule waits.
std::string expandPath(std::string p) {
    const std::string var = "${sdcard}";
    size_t at = p.find(var);
    if (at != std::string::npos) p.replace(at, var.size(), "/storage/emulated/0");
    const std::string az = "${azahar}";
    at = p.find(az);
    if (at != std::string::npos) {
        std::string prefs, uri;
        const std::string dir = readSettingsFile(appdef::kAzaharPrefs, &prefs) ? azaharDir(prefs, &uri) : std::string();
        if (dir.empty()) return std::string();
        p.replace(at, az.size(), dir);
    }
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

// The packages with a running process (an emulator still open, or still closing): the
// firmware's scan, for the launch-time run and the Android steps (Host::running is the
// platform's list for the background run).
std::set<std::string> runningPackages() {
    std::set<std::string> out;
    DIR* d = opendir("/proc");
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        std::string cmd;
        if (!readFile(std::string("/proc/") + e->d_name + "/cmdline", &cmd) || cmd.empty()) continue;
        cmd = cmd.c_str();                        // the first argument: the process name
        out.insert(cmd.substr(0, cmd.find(':')));  // "com.app:service" belongs to com.app
    }
    closedir(d);
    return out;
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

// owner54-6: Thimsy's shaders (sharp-bilinear-simple, mods/54-shaders.sh) from the image into the shader folder
// the apps that take RetroArch shaders read, GammaShader on internal storage (YabaSanshiro 2's custom shader
// list and RetroArch's global presets point there; Nano's Global Shaders lists it too). Only files that
// are not there: a copy the user changed or replaced stays. Owned like the folder above (shared storage).
// The caller holds kRaConfigLock. Not a hotkey: with hotkeys off too. The two folders are the platform's
// (Host::shaderImage, Host::shaderFolder; the HotkeyPaths seam's hotkeyShaderCopy): Linux has none, its rules
// name the files its RetroArch package installs (CU-SYNC56-4).

void shadersInPlace(const std::string& from, const std::string& to, int depth) {
    DIR* d = opendir(from.c_str());
    if (!d) return;
    std::vector<std::string> names;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") names.push_back(n);
    }
    closedir(d);
    if (const int err = nanora::raMakeDirLike(to)) {
        ALOGW("hotkeys: shaders: %s not made (%s)", to.c_str(), strerror(err));
        return;
    }
    // Folders first: a preset is never there before the shader it names (the rules wait for the preset).
    std::stable_partition(names.begin(), names.end(), [&](const std::string& n) {
        struct stat st;
        return lstat((from + "/" + n).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    });
    for (const auto& n : names) {
        const std::string src = from + "/" + n, dst = to + "/" + n;
        struct stat st;
        if (lstat(src.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 4) shadersInPlace(src, dst, depth + 1);
            continue;
        }
        if (!S_ISREG(st.st_mode) || st.st_size > (1 << 20)) continue;
        struct stat have;
        if (lstat(dst.c_str(), &have) == 0 || errno != ENOENT) continue;
        std::string text;
        if (!readFile(src, &text)) continue;
        const int err = nanora::raReplaceFile(dst, text, [](bool exists, const std::string&) { return !exists; });
        if (err) ALOGW("hotkeys: shaders: %s not written (%s)", dst.c_str(), strerror(err));
        else ALOGI("hotkeys: shaders: wrote %s", dst.c_str());
    }
}

void shadersInPlace(const Host& host) {
    if (host.shaderImage.empty() || host.shaderFolder.empty()) return;   // none on this platform (Linux)
    struct stat st;
    if (stat(host.shaderImage.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return;
    shadersInPlace(host.shaderImage, host.shaderFolder, 0);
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


// Xbox-style triggers (NanoTriggerPins.h, xbox_triggers_plan.md): the built-in pad sends its triggers
// only as axes, so the emulators' saved pins on the old L2/R2 keys (104/105) move to the axes, once
// per emulator (RetroArch: once per config, so the card's launch config is done when it is mounted,
// also after a first run that found only the internal default; Azahar's at every run: its Auto-map
// puts them back), never while the emulator runs.
// Not a hotkey: with Universal Hotkeys off too. The lock is held.
// Only while gammapad's live virtual pad has no BTN_TL2/BTN_TR2 (virtualPadAnalogOnly).
bool virtualPadAnalogOnly() {
    for (int i = 0; i < 64; i++) {
        const std::string path = "/dev/input/event" + std::to_string(i);
        const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (!nanoabxy::isGammapadPad(fd)) { close(fd); continue; }
        constexpr size_t kBits = 8 * sizeof(unsigned long);
        unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
        const bool read = ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0;
        close(fd);
        auto has = [&](int b) { return ((keys[b / kBits] >> (b % kBits)) & 1UL) != 0; };
        return trigpins::padAnalogOnly(read, has(BTN_TL2), has(BTN_TR2));
    }
    return trigpins::padAnalogOnly(false, false, false);
}

void triggerPinsLocked(const std::set<std::string>& skip, const std::string& raConfig, const MovedFolders& moved) {
    trigpins::Places p;
    p.raConfigs.push_back(nanora::kRaDefCfgRaw);
    if (!raConfig.empty()) p.raConfigs.push_back(nanora::raRawPath(raConfig));
    p.raDefaultConfigDir = nanora::raRawPath(std::string(nanora::kRaDefSd) + "/config");
    // Dolphin's folders may be links to the card (Move Emulator Files): edited where they point.
    for (const char* dir : {"/storage/emulated/0/Android/data/org.dolphinemu.dolphinemu/files/Config",
                            "/storage/emulated/0/dolphin-emu/Config"}) {
        const std::string real = throughMoveLinks(dir, isCardEmulatorFolder);
        if (!real.empty()) p.dolphinConfigDirs.push_back(nanora::raRawPath(real));
    }
    const std::string controls = relocatedFile("/storage/emulated/0/PSP/SYSTEM/controls.ini", moved);
    p.ppssppSystemDir = nanora::raRawPath(controls.substr(0, controls.rfind('/')));
    p.seedlessKeymaps.push_back("/data/data/com.seedlessds.app/shared_prefs/keymap.xml");
    p.seedlessConfig = "/data/data/com.seedlessds.app/shared_prefs/seedless_config.xml";   // _AnalogTriggers
    for (const char* f : {"keymap_v2.json", "keymap_player2_v2.json"}) {
        const std::string real = throughMoveLinks(
            std::string("/storage/emulated/0/Android/data/org.devmiyax.yabasanshioro2/files/yabause/") + f, isCardEmulatorFolder);
        if (!real.empty()) p.yabaKeymaps.push_back(nanora::raRawPath(real));
    }
    p.azaharPrefs = "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml";
    {   // 2127.0 on: config/config.ini (and config/custom/*.ini) in its user folder, when one is set
        std::string prefs, uri;
        const std::string dir = readSettingsFile(p.azaharPrefs, &prefs) ? azaharDir(prefs, &uri) : std::string();
        if (!dir.empty()) p.azaharConfigDir = nanora::raRawPath(dir + "/config");
    }
    char pad[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.gamepad.device_name", pad, "Xbox Wireless Controller");   // gammapad's pad
    p.padName = pad;
    p.sidecar = nanoowned::kOwnedFile;
    p.running = skip;
    p.padAnalogOnly = virtualPadAnalogOnly();
    const trigpins::Result r = trigpins::run(p);
    for (const auto& f : r.changed) ALOGI("hotkeys: %s: the L2/R2 key pins moved to the trigger axes", f.c_str());
    for (const auto& n : r.notes) ALOGW("hotkeys: %s", n.c_str());
}

// Thimsy's Wii Remote layouts for Dolphin (NanoDolphinWii.h): in both Config folders, edited where
// Move Emulator Files' links point (a card that is out is skipped), whether Universal Hotkeys is on
// or off. The caller holds kRaConfigLock. launchId3: the game a launch is about to start ("" none).
void dolphinWiiLocked(const std::set<std::string>& skip, const std::string& launchId3 = std::string()) {
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    dolwii::Places p;
    std::string why;
    if (!dolwii::loadData(dolwii::kDataDir, &p.data, &why)) {
        ALOGW("dolphin wii: %s", why.c_str());
        return;
    }
    for (const char* base : {"/storage/emulated/0/Android/data/org.dolphinemu.dolphinemu/files",
                             "/storage/emulated/0/dolphin-emu"}) {
        const std::string config = throughMoveLinks(std::string(base) + "/Config", isCardEmulatorFolder);
        const std::string games = throughMoveLinks(std::string(base) + "/GameSettings", isCardEmulatorFolder);
        if (config.empty()) continue;
        p.roots.push_back({nanora::raRawPath(config), games.empty() ? std::string() : nanora::raRawPath(games)});
    }
    char pad[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.gamepad.device_name", pad, "Xbox Wireless Controller");   // gammapad's pad
    p.padName = pad;
    p.sidecar = nanoowned::kOwnedFile;
    p.running = skip;
    p.gameLayouts = property_get_bool(dolwii::kSwitchProp, true);
    p.launchId3 = launchId3;
    const dolwii::Result r = dolwii::run(p);
    for (const auto& f : r.written) ALOGI("dolphin wii: wrote %s", f.c_str());
    for (const auto& f : r.removed) ALOGI("dolphin wii: removed %s", f.c_str());
    for (const auto& n : r.notes) ALOGW("dolphin wii: %s", n.c_str());
    // Its time, as it runs on the launch path too (a few small files, the sidecar read once).
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const long ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
    if (ms >= 50 || !r.written.empty() || !r.removed.empty())
        ALOGI("dolphin wii: %ld ms%s%s", ms, launchId3.empty() ? "" : ", launching ", launchId3.c_str());
}

// `file` is below one of `roots` (each ends in "/"). An empty list holds nothing back.
bool underAny(const std::string& file, const std::vector<std::string>& roots) {
    return roots.empty() || std::any_of(roots.begin(), roots.end(), [&](const std::string& root) {
        return file.compare(0, root.size(), root) == 0;
    });
}

// One profile's provision rules, in their order (a rule may need the file an earlier one made).
// With Universal Hotkeys off only the rules marked "always" (a setting that is not a hotkey, such
// as PPSSPP's External Display for Dual Screen). With onlyUnder, only the rules on a file below one of them
// (the launch-time run: the app's private files). state: the L3/R3 screen keys' (ProvisionState),
// for the "stickClicks" rules of both runs. The caller holds the lock.
void provisionProfileRules(const Profile& p, bool hotkeysOn, const MovedFolders& moved, const std::string& raConfig,
                           const ProvisionState& state, const std::vector<std::string>& onlyUnder = {},
                           const std::string& raDefault = std::string()) {
    const njson::Value* rules = p.json.find("provision");
    if (!rules || !rules->isArray()) return;
    for (const auto& rule : rules->arr) {
        if (!hotkeysOn && !rule.getBool("always")) continue;
        if (!underAny(rule.getString("file"), onlyUnder)) continue;
        const std::string file = expandPath(rule.getString("file"));
        if (file.empty()) continue;   // ${azahar} with no user folder yet
        for (const auto& path : ruleFiles(relocatedFile(file, moved), raConfig,
                                          raDefault.empty() ? std::string(nanora::kRaDefCfgDir) + "/retroarch.cfg" : raDefault)) {
            // Dolphin's moved folders are links to the card: written there, by the card's own path.
            const std::string real = throughMoveLinks(path, isCardEmulatorFolder);
            if (!real.empty()) provisionFile(real, rule, state);
        }
    }
}

bool hasRules(const Profile& p) {
    const njson::Value* rules = p.json.find("provision");
    return rules && rules->isArray() && !rules->arr.empty();
}

// A rule on a file below one of `roots` (the launch-time run's rules).
bool hasRulesUnder(const Profile& p, const std::vector<std::string>& roots) {
    const njson::Value* rules = p.json.find("provision");
    if (!rules || !rules->isArray()) return false;
    return std::any_of(rules->arr.begin(), rules->arr.end(),
                       [&](const njson::Value& r) { return underAny(r.getString("file"), roots); });
}

bool namesPackage(const Profile& p, const std::string& pkg) {
    return std::find(p.packages.begin(), p.packages.end(), pkg) != p.packages.end();
}

long long bootMs() {
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// The provisioning lock, waited for up to waitMs (polled: a run holding it is short, and the launch
// must not hang on one that is not). false when it stayed busy.
bool lockWithin(int fd, int waitMs) {
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        if (flock(fd, LOCK_EX | LOCK_NB) == 0) return true;
        if (errno != EWOULDBLOCK && errno != EINTR) return false;
        struct timespec t1;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        const long ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
        if (ms >= waitMs) return false;
        usleep(20000);
    }
}

long msSince(const struct timespec& t0) {
    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    return (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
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
    h.arcadeDirs = {NANO_STATE("nano_xmb/buttonmap/arcade"), NANO_ASSET("nano_xmb/buttonmap/arcade")};
    h.choicesFile = nanoarcade::kChoicesFile;
    h.sidecar = nanoowned::kOwnedFile;
    h.profileDirs = {kDirs[0], kDirs[1]};
    h.androidSteps = true;   // Nano's own files: the firmware's layout
    h.launchRoots = {kAppDataRoot};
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
    shadersInPlace(host);                          // owner54-6, before the rules that select them
    // With Universal Hotkeys off only the rules marked "always" (a setting that is not a hotkey, such
    // as PPSSPP's External Display for Dual Screen) are provisioned.
    const bool hotkeysOn = property_get_bool("persist.gammaos.hotkeys.enable", true);
    ProvisionState state = host.state ? host.state() : provisionState();
    if (!host.androidSteps) state.rawRequires = false;
    if (!host.sidecar.empty()) state.sidecar = host.sidecar;
    const MovedFolders moved = movedFolders();
    // Looked at again before the steps that write into emulators' own files: one started since this
    // run began (a launch skips its own Dolphin step while this run holds the lock) is left (review53).
    auto runningNow = [&host, &skip]() {
        const std::set<std::string> now = host.androidSteps ? runningPackages() : runningOf(host);
        skip.insert(now.begin(), now.end());
        return skip;
    };
    if (host.androidSteps) {
        triggerPinsLocked(runningNow(), raConfig, moved);   // not a hotkey: with hotkeys off too
        dolphinWiiLocked(runningNow());                     // Thimsy's Wii Remote layouts: with hotkeys off too
    }
    for (const auto& p : profiles) {
        if (std::any_of(p.packages.begin(), p.packages.end(), [&](const std::string& pk) { return skip.count(pk) > 0; }))
            continue;
        if (!hasRules(p)) continue;
        // An app launched since this run began (its process may not be there yet): the launch runs
        // its rules before it starts; edits now could meet the app starting up.
        char mark[PROPERTY_VALUE_MAX] = {};
        property_get(kLaunchMarkProp, mark, "");
        if (mark[0] && launchMarkCovers(mark, p, bootMs())) {
            ALOGI("hotkeys: %s is being launched; left to its launch", p.id.c_str());
            continue;
        }
        provisionProfileRules(p, hotkeysOn, moved, raConfig, state, {}, ra.defaultCfg);
    }
    close(lock);   // releases the lock
}

bool launchMarkCovers(const std::string& mark, const Profile& p, long long nowMs) {
    const size_t sp = mark.rfind(' ');
    if (sp == std::string::npos || sp == 0 || sp + 1 >= mark.size()) return false;
    char* end = nullptr;
    const long long at = strtoll(mark.c_str() + sp + 1, &end, 10);
    if (!end || *end != '\0' || at <= 0 || nowMs < at || nowMs - at >= kLaunchMarkMs) return false;
    return namesPackage(p, mark.substr(0, sp));
}

std::vector<const Profile*> launchProfiles(const std::vector<Profile>& profiles, const std::string& pkg,
                                           const std::set<std::string>& running,
                                           const std::vector<std::string>& appRoots) {
    std::vector<const Profile*> out;
    if (pkg.empty() || pkg == "*") return out;
    for (const auto& p : profiles) {
        if (!namesPackage(p, pkg) || !hasRulesUnder(p, appRoots)) continue;
        if (std::any_of(p.packages.begin(), p.packages.end(), [&](const std::string& pk) { return running.count(pk) > 0; }))
            continue;
        out.push_back(&p);
    }
    return out;
}

LaunchRun provisionForLaunch(const std::vector<Profile>& profiles, const std::string& pkg, const LaunchInputs& in) {
    if (pkg.empty() || pkg == "*") return LaunchRun::kNoRules;
    // The mark: for every app with rules (its shared-storage ones too, which only the background
    // run does), so that run leaves the app alone while it starts.
    if (std::none_of(profiles.begin(), profiles.end(), [&](const Profile& p) { return namesPackage(p, pkg) && hasRules(p); }))
        return LaunchRun::kNoRules;
    property_set(kLaunchMarkProp, (pkg + " " + std::to_string(in.nowMs)).c_str());
    // An app without rules on its private files stops here, before the lock and the process list.
    if (launchProfiles(profiles, pkg, {}, in.appRoots).empty()) return LaunchRun::kNoRules;
    if (in.kept) return LaunchRun::kKept;
    const int lock = open(in.lockPath.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return LaunchRun::kBusy;
    if (!lockWithin(lock, in.waitMs)) {
        close(lock);
        return LaunchRun::kBusy;
    }
    const std::vector<const Profile*> todo =
        launchProfiles(profiles, pkg, in.running ? in.running() : std::set<std::string>(), in.appRoots);
    // Private files only: no moved folders (PPSSPP's, Flycast's) and no RetroArch config there. The
    // L3/R3 screen keys follow the hotkey combo as in the background run (WatermelonDS's are private).
    const ProvisionState state = !todo.empty() && in.state ? in.state() : ProvisionState();
    for (const Profile* p : todo)
        provisionProfileRules(*p, in.hotkeysOn, MovedFolders(), std::string(), state, in.appRoots);
    close(lock);   // releases the lock
    return todo.empty() ? LaunchRun::kRunning : LaunchRun::kDone;
}

void provisionBeforeLaunchWith(const Host& host, const std::string& pkg, bool kept) {
    if (pkg.empty()) return;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    LaunchInputs in;
    in.lockPath = host.lock;
    in.hotkeysOn = property_get_bool("persist.gammaos.hotkeys.enable", true);
    in.kept = kept;
    in.appRoots = host.launchRoots;   // SYNC54 slice 3: Linux's config homes, not /data/data/
    // The /proc scan names Android packages; on Linux it can never match a profile's, so it
    // is not run there. The platform's running list names a Linux game by the same id, so it
    // is unioned in (on Android it says what the scan says). A kept app is also the caller's
    // sign, and the background run skips the platform's running emulators through Host::running.
    in.running = [&host] {
        std::set<std::string> out = host.androidSteps ? runningPackages() : std::set<std::string>();
        if (host.launchRunning) {
            const std::set<std::string> running = host.launchRunning();
            out.insert(running.begin(), running.end());
        }
        return out;
    };
    in.state = provisionState;
    if (!host.androidSteps)
        in.state = [] {
            ProvisionState s = provisionState();
            s.rawRequires = false;
            return s;
        };
    in.nowMs = bootMs();
    const LaunchRun r = provisionForLaunch(loadProfilesFrom(host.profileDirs), pkg, in);
    if (r == LaunchRun::kNoRules) return;
    const long ms = msSince(t0);
    const char* what = r == LaunchRun::kKept      ? " (a kept app: left to the background run)"
                       : r == LaunchRun::kBusy    ? " (provisioning stayed busy: left to it)"
                       : r == LaunchRun::kRunning ? " (it is running)"
                                                  : "";
    if (ms >= 50) ALOGW("hotkeys: %s's rules before its launch: %ld ms, slow%s", pkg.c_str(), ms, what);
    else ALOGI("hotkeys: %s's rules before its launch: %ld ms%s", pkg.c_str(), ms, what);
}

void dolphinWiiBeforeLaunchWith(const Host& host, const std::string& romPath, const std::string& systemId) {
    if (!host.androidSteps) return;   // Linux Dolphin: slice 10
    // The game's id from its disc header (0x80 bytes; a GCZ's first block): its table profile is
    // what Wii Remote 1 could take in a leak during this game.
    std::string id3;
    if (!romPath.empty()) {
        const bmap::DolphinDisc d = bmap::dolphinDisc(bmap::ReaderEnv(), romPath, systemId);
        if (d.isWii && d.id6.size() == 6) id3 = d.id6.substr(0, 3);
    }
    const int lock = open(host.lock.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return;
    // The launch must not wait on a provisioning run (which does the same).
    if (flock(lock, LOCK_EX | LOCK_NB) != 0) {
        close(lock);
        return;
    }
    dolphinWiiLocked(runningPackages(), id3);
    close(lock);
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

ProvisionState provisionState() {
    char combo[PROPERTY_VALUE_MAX] = {}, legacy[PROPERTY_VALUE_MAX] = {};
    property_get(hkcombo::kProp, combo, "");
    property_get(hkcombo::kLegacyProp, legacy, "");
    ProvisionState s;
    // As raComboSync: the combo PhoneWindowManager resolves (L3 + R3 on a device without stick clicks
    // is Start + Select), with Universal Hotkeys on.
    s.comboOnSticks = hkcombo::raComboActive(hkcombo::resolve(combo, legacy, devkeys::current().stickClicks),
                                             property_get_bool("persist.gammaos.hotkeys.enable", true));
    s.sidecar = nanoowned::kOwnedFile;
    return s;
}

void provisionFile(const std::string& path, const njson::Value& rule, const ProvisionState& state) {
    nanoprovision::RuleState st;
    st.comboOnSticks = state.comboOnSticks;
    st.sidecar = state.sidecar;
    const bool raw = state.rawRequires;
    st.expandPath = [raw](const std::string& p) {
        const std::string e = expandPath(p);
        return raw ? nanora::raRawPath(e) : e;
    };
    nanoprovision::provisionFile(path, rule, st);
}

}  // namespace nanohotkeys
}  // namespace android
