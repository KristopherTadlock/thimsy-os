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

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include <cutils/properties.h>
#include <utils/Log.h>

#include "NanoDsLayout.h"
#include "NanoOwnedFiles.h"
#include "NanoRaConfig.h"
#include "platform/seams/EmulatorPaths.h"
#include "platform/seams/Folders.h"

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
        if (!ts.empty() && readFile(NANO_STATE("nano_launch_game.txt"), &f) && f.size() > ts.size()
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
    p.sidecar = nanoowned::kOwnedFile;
    // The platform's places (the EmulatorPaths seam, parity-17): the screens, the running apps, the
    // apps' versions and folders, and how files are written. No Io: not on this platform.
    nanoseam::dsLayoutPlaces(pkg, &p);
    if (!p.io.read) {
        close(lock);
        return;
    }
    const Result r = run(p);
    close(lock);
    if (p.io.relabel) p.io.relabel(r.written);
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
