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

// Linux's dsLayoutPlaces (nano/platform/seams/EmulatorPaths.h; parity-17, DECISIONS.md
// CU-SEEDLESS-LINUX-7): the DS screen layout step's places for a SeedlessDS launch. What it decides
// is EmulatorPaths.cpp's dsLayoutPlacesFor, which emulators_test checks; this file only measures:
// the output the game will run on (the overlay's own prediction, CU-OVERLAY-NANO-3: the docked
// connector's mode, else the built-in panel's, as SDL's KMSDRM keeps it), the frontend's
// prefs-version and the launcher's running emulators. Called once per launch on the launch path,
// never per frame.

#define LOG_TAG "ThimsyDsLayout"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <set>
#include <string>
#include <utility>

#include <cutils/properties.h>

#include "Emulators.h"
#include "NanoDsLayout.h"
#include "display/DisplayOverlayPlane.h"
#include "platform/seams/EmulatorPaths.h"
#include "platform/seams/HotkeyPaths.h"

namespace {

std::string readSmall(const char* path) {
    std::string out;
    const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return out;
    char buf[64];
    const ssize_t n = read(fd, buf, sizeof buf);
    close(fd);
    if (n > 0) out.assign(buf, (size_t)n);
    return out;
}

// The output a game started now runs on, as SDL sees it: the docked connector (rotation 0, the TV's
// mode) or the built-in panel, turned landscape as the firmware's screensNow turns a portrait-native
// panel (Thimsy SDL turns the game's window, rotation.mode sdl).
android::nanodsl::Screens screensNow() {
    android::nanodsl::Screens s;
    char output[PROPERTY_VALUE_MAX] = {};
    property_get("sys.thimsy.display.output", output, "");
    const bool docked = property_get_bool("sys.thimsy.display.docked", false) && output[0]
                        && std::string(output) != "panel";
    const nanolinux::overlayplane::Size size =
            nanolinux::overlayplane::predictSize("/sys/class/drm", docked ? std::string(output) : std::string());
    android::nanodsl::Size main{size.w, size.h};
    if (docked) {
        s.mode = android::nanodsl::Mode::kDocked;
        s.main = main;
        const nanolinux::overlayplane::Size panel = nanolinux::overlayplane::predictSize("/sys/class/drm", std::string());
        s.panel = {panel.w, panel.h};
    } else {
        if (main.w < main.h) std::swap(main.w, main.h);
        s.mode = android::nanodsl::Mode::kHandheld;
        s.main = main;
        s.panel = main;
    }
    if (s.panel.w < s.panel.h) std::swap(s.panel.w, s.panel.h);
    return s;
}

}  // namespace

namespace nanoseam {

void dsLayoutPlaces(const std::string& pkg, android::nanodsl::Places* p) {
    if (pkg != nanolinux::kSeedlessPackage) return;
    nanolinux::dsLayoutPlacesFor(pkg, nanolinux::emulatorDefinitions().defs, nanolinux::deviceFacts(), std::string(),
                                 screensNow(), readSmall(nanolinux::kSeedlessPrefsVersionFile),
                                 hotkeyRunningEmulators(), p);
}

}  // namespace nanoseam
