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

#define LOG_TAG "NanoDsLayout"

#include "NanoDsLayoutApply.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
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
#include "NanoDisplayTargetSf.h"
#include "NanoDsLayout.h"
#include "NanoOwnedFiles.h"
#include "NanoRaConfig.h"
#include "NanoSdMove.h"

namespace android {
namespace nanodsl {

namespace {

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

// The game the launch starts, as setLaunchGame recorded it (NanoMenuUtils.h): the property, or the
// file beside it when the path is too long for a property.
std::string launchedRom() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.launch_game", v, "");
    std::string r = v;
    if (r.empty()) {
        std::string f;
        char t[PROPERTY_VALUE_MAX] = {};
        property_get("sys.gammaos.nano.launch_time", t, "");
        const std::string ts = t;
        if (!ts.empty() && readFile("/data/system/nano_launch_game.txt", &f) && f.size() > ts.size()
            && f.compare(0, ts.size() + 1, ts + "\n") == 0)
            r = f.substr(ts.size() + 1);
    }
    if (r.empty()) {
        property_get("sys.gammaos.nano.launch_rom", v, "");
        r = v;
    }
    while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
    return r;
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

void beforeLaunch(const std::string& pkg) {
    bool known = false;
    consoleOf(pkg, &known);
    if (!known) return;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const int lock = open(nanora::kRaConfigLock, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock < 0) return;
    // Provisioning holds the same lock; a launch waits for it a little, never long.
    bool locked = false;
    for (int i = 0; i < 20 && !(locked = flock(lock, LOCK_EX | LOCK_NB) == 0); i++) usleep(10 * 1000);
    if (!locked) {
        ALOGW("ds layouts: the config lock is busy; %s keeps its last layout", pkg.c_str());
        close(lock);
        return;
    }
    Places p;
    p.pkg = pkg;
    p.romPath = launchedRom();
    p.screens = screensNow();
    p.sidecar = nanoowned::kOwnedFile;
    p.running = runningPackages();
    p.melonVersion = pkg == kMelonPkg ? versionCode(kMelonPkg) : -1;
    p.seedlessVersion = pkg == kSeedlessPkg ? versionCode(kSeedlessPkg) : -1;
    // On unless set to 0 (owner54-6: sharp bilinear in every emulator that has shaders).
    p.melonShader = property_get_bool(kMelonShaderProp, true);
    p.azaharShader = property_get_bool(kAzaharShaderProp, false);
    p.seedlessDual = property_get_bool(kSeedlessDualProp, false);
    if (pkg == kAzaharPkg) {
        std::string prefs, uri;
        const std::string dir = readFile(appdef::kAzaharPrefs, &prefs) ? azaharDir(prefs, &uri) : std::string();
        if (!dir.empty()) p.azaharUser = nanora::raRawPath(dir);
        azaharDriverListed(p.azaharUser);
    }
    p.io = deviceIo();
    const Result r = run(p);
    close(lock);
    // What Nano wrote in the app's own data gets the app's own SELinux label: every file is a new one
    // (a temporary renamed over the old), made with Nano's label, which lacks the app's categories
    // (review54), and a shader folder Nano made. No shell: a folder name comes from the app's files.
    // Each by name, no -R: restorecon does not go into an app's data folders without -D (and -D would
    // walk the whole shader pack at every launch), so a shader file's folders are named too.
    std::vector<std::string> relabel = {"/system/bin/restorecon"};
    std::set<std::string> named;
    for (const auto& f : r.written) {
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
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const long ms = (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
    ALOGI("ds layouts: %s %s, %s %dx%d%s, %s%s, %ld ms", pkg.c_str(), ranName(r.ran),
          p.screens.mode == Mode::kDual ? (p.screens.secondBuiltIn ? "two panels" : p.screens.panelMain ? "dual, panel main" : "dual")
          : p.screens.mode == Mode::kDocked ? "docked" : "handheld",
          p.screens.main.w, p.screens.main.h, p.screens.mode == Mode::kDual ? " + second" : "",
          profileId(r.geometry.profile), r.geometry.swap ? " swapped" : "", ms);
    for (const auto& f : r.written) ALOGI("ds layouts: wrote %s", f.c_str());
    for (const auto& n : r.notes) ALOGW("ds layouts: %s", n.c_str());
}

}  // namespace nanodsl
}  // namespace android
