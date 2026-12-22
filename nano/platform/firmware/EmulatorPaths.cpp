/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The firmware's EmulatorPaths (nano/platform/seams/EmulatorPaths.h, CU-EMU-DEFS): the Android
// constants and checks the shared code used before, moved here verbatim. Nothing here changes what
// Android does.

#include "platform/seams/EmulatorPaths.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <set>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <gui/SurfaceComposerClient.h>
#include <ui/DisplayMode.h>
#include <ui/DisplayState.h>
#include <utils/Log.h>

#include "NanoAppFiles.h"
#include "NanoBiosWorker.h"
#include "NanoDisplayTargetSf.h"
#include "NanoDsLayout.h"
#include "NanoRaConfig.h"
#include "NanoRomSeed.h"        // the writers' packages and file names (romSeedSettingsFile)
#include "NanoSdMove.h"         // runArgv (the DS layout step's restorecon)
#include "NanoMenuUtils.h"      // isPrimaryStorageReady, readSelfMounts (romSeedReady)
#include "NanoScummvmList.h"
#include "NanoSystemsHeal.h"    // nanosys::drivesServed (romSeedReady)

namespace android {
bool nanoNetBridgeUp();   // NanoMenuSettings.cpp

namespace nanodsl {
namespace {

// The DS screen layout step's gathering (NanoDsLayoutApply.cpp before the EmulatorPaths seam,
// parity-17), moved verbatim: the files as root reads and writes them, the displays as SurfaceFlinger
// has them, the apps' versionCode from the package manager, the running packages from /proc.

bool readFile(const std::string& path, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > (16 << 20)) {
        close(fd);
        return false;
    }
    out->clear();
    char buf[16384];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) out->append(buf, (size_t)n);
    close(fd);
    return n == 0;
}

// The packages with a running process (an emulator still open, or still closing).
std::set<std::string> runningPackages() {
    std::set<std::string> out;
    DIR* d = opendir("/proc");
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        std::string cmd;
        if (!readFile(std::string("/proc/") + e->d_name + "/cmdline", &cmd) || cmd.empty()) continue;
        cmd = cmd.c_str();
        out.insert(cmd.substr(0, cmd.find(':')));
    }
    closedir(d);
    return out;
}

Size stateSize(const sp<IBinder>& token) {
    ui::DisplayState state;
    if (token == nullptr || SurfaceComposerClient::getDisplayState(token, &state) != NO_ERROR) return Size{};
    return Size{(int)state.layerStackSpaceRect.getWidth(), (int)state.layerStackSpaceRect.getHeight()};
}

// The displays now: Handheld (the panel, Mirror too: the app sees the panel alone), Docked (the
// monitor alone) or Dual Screen (display 0 and the other one), and the panel's size as apps see it.
Screens screensNow() {
    Screens s;
    const std::vector<PhysicalDisplayId> ids = SurfaceComposerClient::getPhysicalDisplayIds();
    const std::vector<nanodisplay::Display> displays = nanodisplay::sfDisplays(ids);
    const nanodisplay::Choice c = nanodisplay::sfChoose(displays);
    auto tokenOf = [&](int i) {
        return i >= 0 && i < (int)ids.size() ? SurfaceComposerClient::getPhysicalDisplayToken(ids[i]) : sp<IBinder>();
    };
    for (size_t i = 0; i < displays.size(); i++) {
        if (!displays[i].internal || displays[i].ghost) continue;
        const sp<IBinder> t = tokenOf((int)i);
        s.panel = stateSize(t);
        if (s.panel.w <= 0) {
            ui::DisplayMode mode;
            if (t != nullptr && SurfaceComposerClient::getActiveDisplayMode(t, &mode) == NO_ERROR)
                s.panel = {mode.resolution.width, mode.resolution.height};
        }
        if (s.panel.w < s.panel.h) std::swap(s.panel.w, s.panel.h);   // a portrait-native panel, used sideways
        break;
    }
    if (c.target < 0) {
        s.main = s.panel;
        return s;
    }
    s.main = stateSize(tokenOf(c.target));
    char mode[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.display.mode", mode, "docked");
    const bool dualMode = strcmp(mode, "dual") == 0;
    const int panelBeside = c.second >= 0 ? c.second : c.blankSecond;
    if (!c.monitor && c.second >= 0 && c.second < (int)displays.size() && displays[c.second].internal
        && displays[c.second].hasLayerStack && displays[c.second].layerStack != nanodisplay::kBlankLayerStack) {
        // Two built-in screens (AYN Thor class): one console screen per screen, as Dual Screen.
        s.mode = Mode::kDual;
        s.secondBuiltIn = true;
        s.second = stateSize(tokenOf(c.second));
    } else if (c.monitor && dualMode && panelBeside >= 0) {
        s.mode = Mode::kDual;
        s.second = stateSize(tokenOf(panelBeside));
        if (s.second.w <= 0) s.second = s.panel;
    } else if (!c.monitor && dualMode && c.secondMonitor >= 0) {
        // Main Screen = Built-in Screen: the panel is display 0, the monitor the second screen.
        s.mode = Mode::kDual;
        s.panelMain = true;
        s.second = stateSize(tokenOf(c.secondMonitor));
    } else {
        s.mode = c.monitor ? Mode::kDocked : Mode::kHandheld;
    }
    if (s.main.w <= 0) s.main = s.panel;
    if (s.mode == Mode::kDual && s.second.w <= 0) s.mode = s.panelMain || s.secondBuiltIn ? Mode::kHandheld : Mode::kDocked;
    return s;
}

constexpr const char* kVersionCache = "/data/system/nano_ds_versions.txt";

// An app's versionCode (WatermelonDS, SeedlessDS): asked of the package manager only when its APK
// changed (its path, size and time are kept beside the answer, one line per app), so a launch costs
// a stat.
long long versionCode(const std::string& pkg) {
    std::string apk;
    DIR* app = opendir("/data/app");
    if (app) {
        while (dirent* e = readdir(app)) {
            if (e->d_name[0] == '.') continue;
            const std::string outer = std::string("/data/app/") + e->d_name;
            DIR* in = opendir(outer.c_str());
            if (!in) continue;
            while (dirent* f = readdir(in)) {
                const std::string n = f->d_name;
                if (n.rfind(pkg + "-", 0) == 0) { apk = outer + "/" + n + "/base.apk"; break; }
            }
            closedir(in);
            if (!apk.empty()) break;
        }
        closedir(app);
    }
    struct stat st;
    if (apk.empty() || stat(apk.c_str(), &st) != 0) return -1;
    const std::string key = apk + "|" + std::to_string((long long)st.st_size) + "|"
                            + std::to_string((long long)st.st_mtime);
    // Lines "<key>\t<code>"; the other apps' lines kept.
    std::string cache, others;
    if (readFile(kVersionCache, &cache)) {
        size_t pos = 0;
        while (pos < cache.size()) {
            size_t nl = cache.find('\n', pos);
            if (nl == std::string::npos) nl = cache.size();
            const std::string line = cache.substr(pos, nl - pos);
            pos = nl + 1;
            const size_t tab = line.find('\t');
            if (tab == std::string::npos) continue;   // the old one-app format: asked again
            if (line.substr(0, tab) == key) return atoll(line.c_str() + tab + 1);
            if (line.rfind("/data/app/", 0) == 0 && line.find("/" + pkg + "-") == std::string::npos) others += line + "\n";
        }
    }
    long long code = -1;
    const std::string cmd = "cmd package list packages --show-versioncode " + pkg + " 2>/dev/null";
    if (FILE* p = popen(cmd.c_str(), "r")) {
        char line[512];
        while (fgets(line, sizeof line, p)) {
            const std::string l = line;
            if (l.find("package:" + pkg + " ") != 0) continue;
            const size_t at = l.find("versionCode:");
            if (at != std::string::npos) code = atoll(l.c_str() + at + 12);
        }
        pclose(p);
    }
    if (code >= 0) {
        const std::string text = others + key + "\t" + std::to_string(code) + "\n";
        // A fresh temp, never through a link planted in /data/system (Nano writes it as root; review54).
        const std::string tmp = std::string(kVersionCache) + ".tmp";
        unlink(tmp.c_str());
        const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0) {
            const bool ok = write(fd, text.data(), text.size()) == (ssize_t)text.size() && fsync(fd) == 0;
            close(fd);
            if (!ok || rename(tmp.c_str(), kVersionCache) != 0) unlink(tmp.c_str());
        }
    }
    return code;
}

int mkdirsLike(const std::string& path) {
    std::vector<std::string> todo;
    std::string p = path;
    struct stat st;
    while (!p.empty() && lstat(p.c_str(), &st) != 0) {
        todo.push_back(p);
        p = p.substr(0, p.find_last_of('/'));
    }
    for (auto it = todo.rbegin(); it != todo.rend(); ++it)
        if (const int err = nanora::raMakeDirLike(*it)) return err;
    return 0;
}

Io deviceIo() {
    Io io;
    io.read = readFile;
    io.write = [](const std::string& path, const std::string& text) {
        return nanora::raEditFile(path, [&](std::string* t) {
            if (*t == text) return false;
            *t = text;
            return true;
        });
    };
    io.create = [](const std::string& path, const std::string& text) {
        return nanora::raReplaceFile(path, text, [](bool, const std::string&) { return true; });
    };
    io.isDir = [](const std::string& path) {
        struct stat st;
        return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    };
    io.mkdirs = mkdirsLike;
    return io;
}

// What Nano wrote in the app's own data gets the app's own SELinux label: every file is a new one
// (a temporary renamed over the old), made with Nano's label, which lacks the app's categories
// (review54), and a shader folder Nano made. No shell: a folder name comes from the app's files.
// Each by name, no -R: restorecon does not go into an app's data folders without -D (and -D would
// walk the whole shader pack at every launch), so a shader file's folders are named too.
void relabelWritten(const std::vector<std::string>& written) {
    std::vector<std::string> relabel = {"/system/bin/restorecon"};
    std::set<std::string> named;
    for (const auto& f : written) {
        if (f.rfind("/data/data/", 0) != 0 && f.rfind("/data/user/", 0) != 0 && f.rfind("/data/user_de/", 0) != 0)
            continue;
        const size_t at = f.find("/retroarch-shaders/");
        if (at != std::string::npos) {
            for (size_t slash = at + 18; slash != std::string::npos && slash < f.size(); slash = f.find('/', slash + 1)) {
                const std::string dir = f.substr(0, slash);
                if (named.insert(dir).second) relabel.push_back(dir);
            }
        }
        if (named.insert(f).second) relabel.push_back(f);
    }
    if (relabel.size() > 1 && runArgv(relabel, nullptr, 60000) != 0) ALOGW("ds layouts: restorecon failed");
}

// owner54-2: the driver setup unpacked as Azahar's driver in use (mods/45-azahar-malisx2.sh, which leaves
// files/gpu_driver/.thimsy_package naming the zip) is listed in Azahar's GPU driver screen: the zip in the user
// folder's gpu_drivers. That screen marks the driver in use only when a listed zip matches it, and with none it
// reads entry -1 when it closes (2127.1.1 DriverViewModel.onCloseDriverManager): leaving it without a tap closed
// Azahar. Only while that driver is still in use (Azahar deletes the folder when another is picked), only when
// the user folder has no file of that name, owned like the folder. The caller holds kRaConfigLock.
constexpr const char* kAzaharDriverNote = "/data/data/org.azahar_emu.azahar/files/gpu_driver/.thimsy_package";

void azaharDriverListed(const std::string& user) {
    if (user.empty()) return;
    std::string name;
    if (!readFile(kAzaharDriverNote, &name)) return;
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r' || name.back() == ' ')) name.pop_back();
    if (name.empty() || name.size() > 64 || name[0] == '.' || name.size() < 5 ||
        name.compare(name.size() - 4, 4, ".zip") != 0 ||
        name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") != std::string::npos)
        return;
    // Only into a user folder that is there (a card that is not mounted yet, or a folder the user deleted, is
    // not made again; review), and only its gpu_drivers folder is made.
    struct stat st;
    if (lstat(user.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return;
    const std::string dir = user + "/gpu_drivers";
    const std::string dst = dir + "/" + name;
    if (lstat(dst.c_str(), &st) == 0 || errno != ENOENT) return;
    std::string zip;
    if (!readFile("/system/etc/" + name, &zip)) return;
    if (const int err = nanora::raMakeDirLike(dir)) {
        ALOGW("azahar driver: %s not made (%s)", dir.c_str(), strerror(err));
        return;
    }
    const int err = nanora::raReplaceFile(dst, zip, [](bool exists, const std::string&) { return !exists; });
    if (err) ALOGW("azahar driver: %s not listed (%s)", dst.c_str(), strerror(err));
    else ALOGI("azahar driver: listed %s", dst.c_str());
}

}  // namespace
}  // namespace nanodsl
}  // namespace android

namespace nanoseam {

namespace {

// drastic-nano's own data folder (NanoSdMove.cpp kDrasticNanoDefDir, NanoButtonMapReaders.cpp).
constexpr const char* kDrasticNanoDefDir = "/storage/emulated/0/drastic-nano";

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

}  // namespace

// NanoMenuPS3Data.h's text, unchanged (the translations key on it).
const char kDrasticDataFolderDesc[] =
    "Where the DS core keeps your saves, save states and shader overrides. Default is drastic-nano on internal "
    "storage; pick any folder on internal storage, the SD card, removable media or a network share and DS games "
    "will read and write there. Existing files are not moved. Applies to the next game launch. Pick Use Default "
    "Folder to reset.";
const char kDrasticCheatsFolderDesc[] =
    "Where you can add your own DS cheat databases (usrcheat.dat files). Every file in this folder is merged with "
    "the built-in cheats when a DS game starts, and the in-game Cheats page can show built-in and custom cheats "
    "separately. Default is the cheats folder inside the DraStic data folder. Pick Use Default Folder to reset.";

bool scummvmListsGames(const std::string& package) { return android::nanoscummvm::isScummvmPkg(package); }

std::string scummvmIniPath(const std::string& package) { return android::nanoscummvm::iniPath(package); }

bool scummvmGone(const std::string& package) {
    struct stat st;
    return stat(("/data/data/" + package).c_str(), &st) != 0 && errno == ENOENT;
}

bool drasticFolderRows() { return false; }   // drastic-nano's gate (drasticNanoAvailable) decides alone

std::string drasticDataDir() {
    const std::string v = prop("persist.gammaos.drastic.data_dir");
    return !v.empty() && v[0] == '/' ? v : std::string(kDrasticNanoDefDir);
}

std::string drasticCheatsDir() {
    const std::string v = prop("persist.gammaos.drastic.cheats_dir");
    return !v.empty() && v[0] == '/' ? v : drasticDataDir() + "/cheats";
}

std::string contentExtensions(const std::string& /*coreSo*/, const std::string& /*package*/) {
    return std::string();   // the system's and the emulator catalog's lists decide, as before
}

void biosLayout(android::nanobios::Layout* /*layout*/) {}   // Android's places: the defaults

std::string biosManifestDir() { return android::nanobios::Layout().manifestDir; }

// NanoMenuRomSeed.cpp's install check and NanoRomSeed.cpp's writer files, before the seam (CU-W40-C1).
bool romSeedInstalled(const std::string& package) {
    struct stat st;
    return stat(("/data/data/" + package).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool romSeedWriterOnPlatform(const std::string& /*package*/) { return true; }

// NanoMenuRomSeed.cpp's readyForSeeding test, before the seam, unchanged: storage, the drives apps
// see and the bridge are up (a cold boot: the home starts before them).
bool romSeedReady() {
    return property_get_bool("sys.boot_completed", false) && android::isPrimaryStorageReady()
            && android::nanosys::drivesServed("/mnt/media_rw", android::readSelfMounts()) && android::nanoNetBridgeUp();
}

// NanoMenu::splitFoldersHealTick's test, before the seam, unchanged.
bool romFoldersReady() {
    return android::isPrimaryStorageReady()
            && android::nanosys::drivesServed("/mnt/media_rw", android::readSelfMounts());
}

std::string romSeedSettingsFile(const std::string& package) {
    namespace nanoromseed = android::nanoromseed;
    namespace nanora = android::nanora;
    if (package == nanoromseed::kFlycastPkg) {
        // Flycast's emu.cfg is in its home folder (home_directory, on the card when the emulator
        // files are kept there), reached through the raw mount as RetroArch's config is. A file
        // that is not there yet is waited for, never made: Flycast writes it when it closes.
        // home_directory is Flycast's word (its own prefs): its folder is resolved and used
        // only on shared storage or a card's raw mount, so root edits no emu.cfg elsewhere
        // and follows no link Flycast planted on the way (review 52).
        std::string prefs;
        const std::string home = android::flycastHomeAt(std::string(), &prefs);
        if (home.empty()) return std::string();
        char real[PATH_MAX];
        if (realpath(nanora::raRawPath(home).c_str(), real) == nullptr) return std::string();
        const std::string r = nanora::raRawPath(real);
        // A volume's root itself (Flycast's home at the top of the storage) has no slash after it.
        const std::string rs = r + "/";
        const bool shared = rs.compare(0, 14, "/data/media/0/") == 0;
        const bool card = rs.compare(0, 14, "/mnt/media_rw/") == 0 && rs.size() > 15;   // a volume in it
        if (!shared && !card) return std::string();
        return r + "/" + nanoromseed::kFlycastCfgName;
    }
    if (package == nanoromseed::kPpssppPkg) {
        // PPSSPP's ppsspp.ini is on its memory stick (memstick_dir.txt; "" for one picked through
        // Android, a content:// address Nano does not edit), resolved and used only on shared
        // storage or a card's raw mount, as Flycast's. Never made: PPSSPP writes it.
        const std::string stick = android::ppssppMemstickAt(std::string());
        if (stick.empty()) return std::string();
        char real[PATH_MAX];
        if (realpath(nanora::raRawPath(stick).c_str(), real) == nullptr) return std::string();
        const std::string r = nanora::raRawPath(real);
        const std::string rs = r + "/";
        const bool shared = rs.compare(0, 14, "/data/media/0/") == 0;
        const bool card = rs.compare(0, 14, "/mnt/media_rw/") == 0 && rs.size() > 15;
        if (!shared && !card) return std::string();
        return r + nanoromseed::kPpssppIniRel;
    }
    static const struct {
        const char* package;
        const char* file;
    } kFiles[] = {
        {"com.armsx2", "/data/data/com.armsx2/shared_prefs/ARMSX2.xml"},
        {"org.dolphinemu.dolphinemu",
         "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/Dolphin.ini"},
        {"org.azahar_emu.azahar",
         "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml"},
        {"me.magnum.melondualds",
         "/data/data/me.magnum.melondualds/shared_prefs/me.magnum.melondualds_preferences.xml"},
        {"com.seedlessds.app", "/data/data/com.seedlessds.app/shared_prefs/rom_library.xml"},
        {"com.joeysretro.joey64",
         "/data/data/com.joeysretro.joey64/files/datastore/launcher_settings.preferences_pb"},
        {"org.mupen64plusae.v3.fzurita", "/data/data/org.mupen64plusae.v3.fzurita/files/romInfoCache.cfg"},
        {"org.devmiyax.yabasanshioro2",
         "/data/data/org.devmiyax.yabasanshioro2/shared_prefs/org.devmiyax.yabasanshioro2_preferences.xml"},
    };
    for (const auto& f : kFiles)
        if (package == f.package) return f.file;
    return std::string();
}

// Android's apps read folders through grants: every writer keeps its Android form (CU-JOEY64-LINUX-5).
bool romSeedPlainFolders(const std::string& /*package*/) { return false; }

std::string romSeedVersionNoteFile(const std::string& package) {
    // YabaSanshiro 2's app_metadata.xml (NanoRomSeed.h mergeVersionNote; SYNC54 slice 2).
    return package == "org.devmiyax.yabasanshioro2"
               ? "/data/data/org.devmiyax.yabasanshioro2/shared_prefs/app_metadata.xml"
               : std::string();
}

// NanoMenuXmb.cpp's discLdciPath and discStatePath, before the seam: the Cube's RetroArch defaults.
std::string retroarchDefaultSaveDir() { return "/storage/emulated/0/RetroArch/saves"; }
std::string retroarchDefaultStateDir() { return "/storage/emulated/0/RetroArch/states"; }

// SeedlessDS's app data folder (parity-17): the Android app's, the constant the shared code named.
std::string seedlessDataDir() { return "/data/data/com.seedlessds.app"; }

// NanoDsLayoutApply.cpp's beforeLaunch gathering before the seam, unchanged.
void dsLayoutPlaces(const std::string& pkg, android::nanodsl::Places* p) {
    namespace nanodsl = android::nanodsl;
    p->screens = nanodsl::screensNow();
    p->running = nanodsl::runningPackages();
    p->melonVersion = pkg == nanodsl::kMelonPkg ? nanodsl::versionCode(nanodsl::kMelonPkg) : -1;
    p->seedlessVersion = pkg == nanodsl::kSeedlessPkg ? nanodsl::versionCode(nanodsl::kSeedlessPkg) : -1;
    p->seedlessData = seedlessDataDir();
    // On unless set to 0 (owner54-6: sharp bilinear in every emulator that has shaders).
    p->melonShader = property_get_bool(nanodsl::kMelonShaderProp, true);
    p->azaharShader = property_get_bool(nanodsl::kAzaharShaderProp, false);
    p->seedlessDual = property_get_bool(nanodsl::kSeedlessDualProp, false);
    if (pkg == nanodsl::kAzaharPkg) {
        std::string prefs, uri;
        const std::string dir =
                nanodsl::readFile(android::appdef::kAzaharPrefs, &prefs) ? android::azaharDir(prefs, &uri) : std::string();
        if (!dir.empty()) p->azaharUser = android::nanora::raRawPath(dir);
        nanodsl::azaharDriverListed(p->azaharUser);
    }
    p->io = nanodsl::deviceIo();
    p->io.relabel = nanodsl::relabelWritten;
}

}  // namespace nanoseam
