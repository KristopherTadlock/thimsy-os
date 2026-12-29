#define LOG_TAG "GammaOSNano"   // before the first include: log.h else sets none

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

const char* const kDirs[] = {"/system/etc/gammaos/hotkeys", "/data/system/gammaos/hotkeys"};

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
using nanoprovision::knownPathVars;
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

// Path variables in a rule's "file" (and "requires" file): ${sdcard} is
// /storage/emulated/0; ${azahar} is Azahar's user folder (CITRA_DIRECTORY, a
// folder picked through Android, where 2127.0 on keeps config/config.ini);
// ${flycast} is Flycast's default home, which relocatedFile() then moves to
// its card home when Move Emulator Files put it there; ${ra_autoconfig} is
// RetroArch's autoconfig folder in its app data, written under /data/data
// (never /data/user/0: that is a symlink to /data/data on Android, and every
// step of openTarget's walk is O_NOFOLLOW, so a rule through it could never
// open; padmerge56 review 3, PE-1). It is the same folder NanoRaConfig points
// joypad_autoconfig_dir at (as /data/user/0/..., which RetroArch resolves
// itself), moved config or not (the card copy the docs once claimed is not a
// folder RetroArch reads, so it is not written). An unknown ${...} variable, or ${azahar} with no user folder
// yet, expands to "" and the rule waits: it never writes a literal ${...}
// path (fail closed).
std::string expandProvisionPath(const std::string& path) {
    std::string p = path;
    if (!knownPathVars(p)) {
        ALOGW("hotkeys: unknown path variable in %s; rule left alone", p.c_str());
        return std::string();
    }
    auto sub = [&p](const char* var, const std::string& to) {
        for (size_t at = p.find(var); at != std::string::npos; at = p.find(var, at + to.size()))
            p.replace(at, strlen(var), to);
    };
    sub("${sdcard}", "/storage/emulated/0");
    sub("${flycast}", appdef::kFlycastDefHome);
    sub("${ra_autoconfig}", "/data/data/com.retroarch.aarch64/autoconfig");
    if (p.find("${azahar}") != std::string::npos) {
        std::string prefs, uri;
        const std::string dir = readSettingsFile(appdef::kAzaharPrefs, &prefs) ? azaharDir(prefs, &uri) : std::string();
        if (dir.empty()) return std::string();
        sub("${azahar}", dir);
    }
    return p;
}

namespace {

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

// Linux's provisioning state: no FUSE layer (ProvisionState::rawRequires), and thimsy-padd always runs, so
// the players' devices are there whatever Android's Controller Enable key says.
void onLinux(ProvisionState* s) {
    s->rawRequires = false;
    s->controllerEnable = true;
}

// RetroArch's packages: its profile's, else the builds Thimsy knows.
std::vector<std::string> retroarchPackages(const std::vector<Profile>& profiles) {
    for (const auto& p : profiles)
        if (p.id == "retroarch" && !p.packages.empty()) return p.packages;
    return {"com.retroarch.aarch64", "com.retroarch", "com.retroarch.ra32"};
}

// RetroArch runs, whichever build: they share the config folder on internal storage, and each writes the
// core options in it back when it closes.
bool retroarchRuns(const std::set<std::string>& running, const std::vector<Profile>& profiles) {
    for (const auto& pkg : retroarchPackages(profiles)) {
        if (running.count(pkg)) return true;
    }
    return false;
}

// RetroArch's menu on L1 + R1 + Start + Select, once for each config (Android; nanora::raMenuComboOnce has the
// rule): the default one and the one its launches pass, so a card that was out gets its turn when it is back.
// provision's lock is held.
void raMenuComboLocked(const std::set<std::string>& running, const RaFiles& ra, const std::vector<Profile>& profiles) {
    if (retroarchRuns(running, profiles)) return;   // it writes its config when it closes
    char mark[PROPERTY_VALUE_MAX] = {};
    property_get(hkcombo::kRaComboMovedProp, mark, "0");
    for (const std::string& f : ruleFiles(ra.defaultCfg, ra.launchCfg, ra.defaultCfg)) {
        const nanora::RaMenu r = nanora::raMenuComboOnce(ra.raw(f), ra.defaultCfgDir, ra.raw, atoi(mark) != 0);
        if (r == nanora::RaMenu::kSet)
            ALOGI("hotkeys: %s: RetroArch's menu is on L1 + R1 + Start + Select; its own Select hotkeys are off", f.c_str());
        else if (r == nanora::RaMenu::kKept)
            ALOGI("hotkeys: %s: RetroArch's hotkeys are the user's own; left", f.c_str());
        else if (r == nanora::RaMenu::kWaits)
            ALOGI("hotkeys: %s: RetroArch's menu combo waits for its config or its overrides", f.c_str());
    }
}

// raComboSync with provision's lock held. running: the emulators with a process.
void raComboSyncLocked(const std::set<std::string>& running, const RaFiles& ra, const std::vector<Profile>& profiles) {
    if (retroarchRuns(running, profiles)) return;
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
    // RetroArch's folder is on a card, but its config cannot be seen there now, so launches pass the default
    // one: the card's may hold Nano's "7", and the marker must still be there when it is back.
    char raDir[PROPERTY_VALUE_MAX] = {};
    property_get(nanora::kRaDirProp, raDir, "");
    if (raDir[0] && files.size() == 1) cur.push_back(std::string());
    const hkcombo::RaComboPass pass = hkcombo::raComboPass(active, marked, cur);
    bool failed = false;
    for (size_t f = 0; f < files.size(); f++) {
        if (pass.write[f].empty()) {
            if (active && !cur[f].empty() && cur[f] != hkcombo::kRaComboMoved)
                ALOGI("hotkeys: %s: RetroArch's menu combo %s needs no move; left", files[f].c_str(), cur[f].c_str());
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
void mameProfilesOnce(bool raRunning, const RaFiles& ra, const std::string& sidecar) {
    nanora::MameMigration m;
    m.defaultCfg = ra.raw(ra.defaultCfg);   // Android: nanora::kRaDefCfgRaw
    m.launchCfg = ra.raw(ra.launchCfg);
    m.defaultDir = ra.defaultCfgDir;
    m.raw = ra.raw;
    m.sidecar = sidecar;
    m.retroarchRunning = raRunning;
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
void coreOptionsIfUnset(bool raRunning, const RaFiles& ra, const std::vector<nanora::CoreOptions>& sets) {
    if (sets.empty() || raRunning) return;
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
            rule.set("file").type = njson::Type::String;   // validRule: a rule names its file
            rule.set("file").str = opt;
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
        const std::string real = folderThroughMoveLinks(dir, isCardEmulatorFolder);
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
    // Player 1's slot device (padmerge56 section 15.3). A Dolphin file still naming the old pad
    // (persist.gammaos.gamepad.device_name) is renamed by dolphinWiiLocked's slots56 step, which
    // therefore runs BEFORE this one (see provisionWith()): the Dolphin pin step records itself done
    // once it has looked at the files, so it must see them already renamed. A folder where the rename
    // did not get through (a full card) waits for it.
    p.padName = "Thimsy Player 1";
    char oldPad[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.gamepad.device_name", oldPad, "Xbox Wireless Controller");
    if (p.padName != oldPad) p.dolphinRenameId = dolwii::kSlots56Id;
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
        const std::string config = folderThroughMoveLinks(std::string(base) + "/Config", isCardEmulatorFolder);
        const std::string games = folderThroughMoveLinks(std::string(base) + "/GameSettings", isCardEmulatorFolder);
        if (config.empty()) continue;
        // With the folders before Move Emulator Files' links: the records of the files written there (review58-5).
        p.roots.push_back({nanora::raRawPath(config), games.empty() ? std::string() : nanora::raRawPath(games),
                           nanora::raRawPath(std::string(base) + "/Config"),
                           nanora::raRawPath(std::string(base) + "/GameSettings")});
    }
    char pad[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.gamepad.device_name", pad, "Xbox Wireless Controller");   // gammapad's pad
    p.padName = "Thimsy Player 1";   // player 1's slot device (padmerge56 section 15.3)
    p.oldPadName = pad;              // the pre-slots name, for the slots56 Device-line migration
    p.controllerEnable = provisionState().controllerEnable;   // off: no slot device, nothing renamed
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
        const std::string file = expandProvisionPath(rule.getString("file"));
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

// The app of a launch mark (kLaunchMarkProp) while it counts, "" after that or for no mark.
std::string markedPackage(const std::string& mark, long long nowMs) {
    const size_t sp = mark.rfind(' ');
    if (sp == std::string::npos || sp == 0 || sp + 1 >= mark.size()) return std::string();
    char* end = nullptr;
    const long long at = strtoll(mark.c_str() + sp + 1, &end, 10);
    if (!end || *end != '\0' || at <= 0 || nowMs < at || nowMs - at >= kLaunchMarkMs) return std::string();
    return mark.substr(0, sp);
}

// The app being launched now, whose process may not be there yet, added to the ones that run.
void addLaunched(std::set<std::string>* running) {
    char mark[PROPERTY_VALUE_MAX] = {};
    property_get(kLaunchMarkProp, mark, "");
    const std::string pkg = markedPackage(mark, bootMs());
    if (!pkg.empty()) running->insert(pkg);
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
    h.arcadeDirs = {"/data/system/nano_xmb/buttonmap/arcade", "/system/etc/nano_xmb/buttonmap/arcade"};
    h.choicesFile = nanoarcade::kChoicesFile;
    h.sidecar = nanoowned::kOwnedFile;
    h.profileDirs = {kDirs[0], kDirs[1]};
    h.androidSteps = true;   // Nano's own files: the firmware's layout
    h.launchRoots = {kAppDataRoot};
    return h;
}

// Per-game RetroArch multitap files (padmerge56 section 15.1.3, Q12): written once from the
// shipped table, only where the game's file does not exist yet. Not a hotkey: with hotkeys off too.
// One pass of at most kMultitapPass files, fewer on a slow card; *total adds up what the passes wrote.
// The lock is held.
static constexpr int kMultitapPass = 32;
static constexpr int kMultitapPassMs = 200;
static nanora::MultitapRan raMultitapLocked(const Host& host, const std::set<std::string>& skip, int* total) {
    nanora::Multitap m;
    m.maxFiles = kMultitapPass;
    m.maxMs = kMultitapPassMs;
    const RaFiles ra = filesOf(host);
    m.raConfig = ra.launchCfg;
    m.raw = ra.raw;
    m.sidecar = host.sidecar;
    if (!host.androidSteps) {   // Linux: RetroArch's folders are its settings folder's own
        m.defaultCfgDir = ra.defaultCfgDir;
        nanora::raMakeDirLike(ra.defaultCfgDir);   // before RetroArch's first start: remaps/ goes in it
    }
    m.retroarchRunning = skip.count("com.retroarch.aarch64") || skip.count("com.retroarch") ||
                         skip.count("com.retroarch.ra32");
    int written = 0;
    std::string why;
    const nanora::MultitapRan ran = nanora::writeMultitapOnce(m, &written, &why);
    *total += written;
    if (ran == nanora::MultitapRan::kPart) return ran;
    if (*total > 0)
        ALOGI("retroarch multitap: wrote %d game file(s)", *total);
    if (ran == nanora::MultitapRan::kDone && !why.empty())
        ALOGW("retroarch multitap: %s", why.c_str());   // rows this folder cannot hold, left out (NR-3)
    else if (ran == nanora::MultitapRan::kFailed || ran == nanora::MultitapRan::kNoTable)
        ALOGW("retroarch multitap: %s", why.c_str());
    return ran;
}

// The whole table: its first run writes some 1400 files, which can take minutes on a card, and a launch
// (a multi-disc game's disc, Dolphin's or a DS layout, an arcade remap) needs the same lock. So it is let go
// between the passes, for longer than a waiter's poll (raLockWithin) or it would never get it, and a waiter
// must poll for longer than a pass takes (kMultitapPassMs and the flush: kLaunchLockWaitMs); and each
// pass looks afresh at what may have changed meanwhile (the running apps, RetroArch's folder, the
// record of files written). `lock` is held on entry, but not after a pass that could not get it back.
//
// One run writes the table at a time, of either process: kMultitapLock, held to the last pass. Another
// run that starts meanwhile gets the config lock in a gap, does its own steps and leaves the table to the
// first, so it ends there: two runs in their passes would hand the lock to each other, and a waiter that
// polls would see it free in no gap. For the same reason the lock is polled for after a gap, more slowly
// than raLockWithin does: a blocking flock would be next in line whenever such a run lets it go.
static constexpr int kMultitapGapMs = 60;
static constexpr int kMultitapGiveUpMs = 30000;   // something hangs with the lock: the next run writes the rest
static void raMultitapInPasses(const Host& host, int lock, const std::function<std::set<std::string>()>& running) {
    const int table = open(nanora::kMultitapLock, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (table < 0) {
        ALOGW("retroarch multitap: cannot open %s: %s", nanora::kMultitapLock, strerror(errno));
        return;
    }
    if (flock(table, LOCK_EX | LOCK_NB) != 0) {   // another run is writing it
        close(table);
        return;
    }
    int total = 0;
    for (;;) {
        if (raMultitapLocked(host, running(), &total) != nanora::MultitapRan::kPart)
            break;
        flock(lock, LOCK_UN);
        bool back = false;
        for (int waited = 0; !back && waited < kMultitapGiveUpMs; waited += kMultitapGapMs) {
            usleep(kMultitapGapMs * 1000);
            back = flock(lock, LOCK_EX | LOCK_NB) == 0;
        }
        if (!back) break;
    }
    close(table);   // releases it
}

void provisionWith(const Host& host, const std::string& skipPkg) {
    // One run at a time, across the home and overlay processes; a later one waits (runs are cheap
    // and change nothing the second time), as an emulator may have closed since the first began.
    // At most one waits in each process: a run that hangs does not pile up threads. Beside the one that
    // waits and the one that runs there can be the run that writes the multitap table, between two of its
    // passes (raMultitapInPasses): no more, as the others leave the table to it.
    static std::atomic<bool> sWaiting{false};
    if (sWaiting.exchange(true)) return;
    const int lock = open(host.lock.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    const bool locked = lock >= 0 && flock(lock, LOCK_EX) == 0;
    sWaiting = false;
    if (!locked) { if (lock >= 0) close(lock); return; }
    // Not an emulator that is open (or still closing): it writes its settings when it closes.
    std::set<std::string> skip = runningOf(host);
    if (!skipPkg.empty()) skip.insert(skipPkg);
    // Nor one that is starting: it has read its settings, or is about to, and writes them back when it closes.
    // For a step recorded as done (MAME's profiles, the trigger pins) that would be for good.
    addLaunched(&skip);
    const RaFiles ra = filesOf(host);
    const std::string& raConfig = ra.launchCfg;
    const std::vector<Profile> profiles = loadProfilesFrom(host.profileDirs);
    if (ra.ready) {
        const bool raRunning = retroarchRuns(skip, profiles);
        mameProfilesOnce(raRunning, ra, host.sidecar);  // not a hotkey: with hotkeys off too
        if (host.coreOptions) coreOptionsIfUnset(raRunning, ra, host.coreOptions());   // nor these
    }
    shadersInPlace(host);                          // owner54-6, before the rules that select them
    // With Universal Hotkeys off only the rules marked "always" (a setting that is not a hotkey, such
    // as PPSSPP's External Display for Dual Screen) are provisioned.
    const bool hotkeysOn = property_get_bool("persist.gammaos.hotkeys.enable", true);
    ProvisionState state = host.state ? host.state() : provisionState();
    if (!host.androidSteps) onLinux(&state);
    if (!host.sidecar.empty()) state.sidecar = host.sidecar;
    const MovedFolders moved = movedFolders();
    // Looked at again before the steps that write into emulators' own files: one started since this
    // run began (a launch skips its own Dolphin step while this run holds the lock) is left (review53).
    auto runningNow = [&host, &skip]() {
        const std::set<std::string> now = host.androidSteps ? runningPackages() : runningOf(host);
        skip.insert(now.begin(), now.end());
        addLaunched(&skip);
        return skip;
    };
    if (host.androidSteps) {
        // Dolphin's slots56 rename of the old pad name comes first: the trigger pins' Dolphin step
        // looks for "Thimsy Player 1" and records itself done (padmerge56 review, Xm6).
        dolphinWiiLocked(runningNow());                     // Thimsy's Wii Remote layouts: with hotkeys off too
        triggerPinsLocked(runningNow(), raConfig, moved);   // not a hotkey: with hotkeys off too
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
    // RetroArch's menu combo, also with hotkeys off: that puts RetroArch's back. After the once-only step that
    // brings a config Thimsy's default ("3", which never moves): raMenuComboLocked on Android, a rule of the
    // profile on Linux, both with hotkeys off too. Before it, a "2" that is about to be replaced would first be
    // moved, and a "7" Nano moved is replaced as well, not put back to "2". The marker is cleared here once no
    // file holds Nano's "7".
    if (host.androidSteps && ra.ready) raMenuComboLocked(runningNow(), ra, profiles);
    if (ra.ready) raComboSyncLocked(runningNow(), ra, profiles);
    // Per-game multitap files, once: with hotkeys off too. Last: the lock is let go between its passes, so
    // what was read above under it (the running apps, the moved folders) no longer holds after it.
    // The table's core folders are the cores' library names, the same on both builds (OA-86).
    if (host.androidSteps || ra.ready) raMultitapInPasses(host, lock, runningNow);
    close(lock);   // releases the lock
}

bool launchMarkCovers(const std::string& mark, const Profile& p, long long nowMs) {
    const std::string pkg = markedPackage(mark, nowMs);
    return !pkg.empty() && namesPackage(p, pkg);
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
    // Polled: a run holding it is short, and the launch must not hang on one that is not.
    if (!nanora::raLockWithin(lock, in.waitMs)) {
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
            onLinux(&s);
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
    // Skipped only when it stays busy: no provisioning run knows the game, so none sets its watch.
    if (!nanora::raLockWithin(lock, kLaunchLockWaitMs)) {
        ALOGW("dolphin wii: the config lock stayed busy; this launch goes without");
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
    // Skipped only when it stays busy: the next launch writes what this one did not.
    if (!nanora::raLockWithin(lock, kLaunchLockWaitMs)) {
        ALOGW("arcade remap: the RetroArch config lock stayed busy; %s left for the next launch", romPath.c_str());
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
    // Only the build Nano launches: another one left open in the background does not write this game's
    // remap, and would cost every arcade game its layout.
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
    if (ra.ready) {
        const std::vector<Profile> profiles = loadProfilesFrom(host.profileDirs);
        const std::set<std::string> running = runningOf(host);
        std::set<std::string> launched = running;
        addLaunched(&launched);   // as provision: the step is for good, and RetroArch writes its config back
        if (host.androidSteps) raMenuComboLocked(launched, ra, profiles);
        raComboSyncLocked(running, ra, profiles);
    }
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

std::string folderThroughMoveLinks(const std::string& dir, const std::function<bool(const std::string&)>& allowed) {
    std::string d = dir;
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    std::string real = throughMoveLinks(d + "/", allowed);   // the slash: d is a folder on the way too
    while (real.size() > 1 && real.back() == '/') real.pop_back();
    return real;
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
    char enable[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.gamepad.enable", enable, "");
    // On where unset, a stored Off kept (nanoslots::enableOn, section 14).
    s.controllerEnable = enable[0] == '\0' || std::string(enable) == "1";
    char moved[PROPERTY_VALUE_MAX] = {};
    property_get(hkcombo::kRaComboMovedProp, moved, "0");
    s.raComboMoved = atoi(moved) != 0;
    s.sidecar = nanoowned::kOwnedFile;
    return s;
}

bool restoreSettings(const std::string& path, const std::string& text, const std::function<bool()>& write,
                     const ProvisionState& st, int waitMs) {
    using nanoprovision::namesSlot;
    using nanoprovision::onceDone;
    using nanoprovision::onceRestore;
    using nanoprovision::withoutPlayerKeys;
    nanoprovision::RuleState rs;
    rs.sidecar = st.sidecar;
    auto settled = [&](const std::set<std::string>& done) { return withoutPlayerKeys(done).size() != done.size(); };
    if (namesSlot(text) || !settled(onceDone(rs, path))) return write();   // nothing to do again: no lock
    const int lock = open(nanora::kRaConfigLock, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return write();
    // Held over the write too: a provisioning run in between would find the old file bound and record it again.
    if (!nanora::raLockWithin(lock, waitMs)) {
        ALOGW("hotkeys: %s: provisioning stayed busy; the card's copy is left for the next sync", path.c_str());
        close(lock);
        return false;
    }
    const std::set<std::string> done = onceDone(rs, path);   // as it is now, under the lock
    const bool again = settled(done);
    // Before the write: a process that ends here leaves a bound file, which the next run only records again.
    if (again) onceRestore(rs, path, withoutPlayerKeys(done));
    const bool ok = write();
    if (again && !ok) onceRestore(rs, path, done);
    if (again && ok) ALOGI("hotkeys: %s: the card's copy has no Thimsy players; they are set again", path.c_str());
    close(lock);   // releases the lock
    return ok;
}

void provisionFile(const std::string& path, const njson::Value& rule, const ProvisionState& state) {
    // Fail closed before anything is made or recorded (padmerge56 review): a rule Nano does not
    // understand creates no folder, no template file and no sidecar record.
    if (!nanoprovision::validRule(rule)) {
        ALOGW("hotkeys: %s: provision rule not understood; left alone", path.c_str());
        return;
    }
    nanoprovision::RuleState st;
    st.comboOnSticks = state.comboOnSticks;
    st.controllerEnable = state.controllerEnable;
    st.raComboMoved = state.raComboMoved;
    st.sidecar = state.sidecar;
    const bool raw = state.rawRequires;
    st.expandPath = [raw](const std::string& p) {
        const std::string e = expandProvisionPath(p);
        return raw ? nanora::raRawPath(e) : e;
    };
    nanoprovision::provisionFile(path, rule, st);
}

}  // namespace nanohotkeys
}  // namespace android
