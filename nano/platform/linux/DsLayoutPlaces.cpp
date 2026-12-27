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
// the output the game will run on (the overlay's own prediction, CU-OVERLAY-NANO-3: the monitor's
// mode, else the built-in panel's, as SDL's KMSDRM keeps it) with the turn of this launch, the frontend's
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
#include "Launcher.h"
#include "MonitorModes.h"   // kMonitorModeProp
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

// The output a game started now runs on, at the size its window has there: the monitor's mode, which is
// never turned, or the built-in panel's, turned as the launcher turns this launch (launchRotation: the
// panel's own rotation and the app's Screen Orientation). The panel as a screen of the device is
// landscape, as the firmware's screensNow turns a portrait-native one.
android::nanodsl::Screens screensNow(const std::string& pkg, bool appLaunch) {
    namespace launcher = nanolinux::launcher;
    android::nanodsl::Screens s;
    launcher::GameFacts facts = launcher::gameFactsNow();
    facts.orientToken = launcher::orientTokenFor(pkg, appLaunch);
    const bool monitor = launcher::onMonitor(facts);
    const nanolinux::overlayplane::Size panel = nanolinux::overlayplane::predictSize("/sys/class/drm", std::string());
    s.panel = {panel.w, panel.h};
    if (monitor) {
        char held[PROPERTY_VALUE_MAX] = {};
        property_get(nanolinux::monitormodes::kMonitorModeProp, held, "");
        const nanolinux::overlayplane::Size out =
                nanolinux::overlayplane::predictSize("/sys/class/drm", facts.output, held);
        s.mode = android::nanodsl::Mode::kDocked;
        s.main = {out.w, out.h};
    } else {
        s.mode = android::nanodsl::Mode::kHandheld;
        s.main = nanolinux::launchedSize(s.panel, launcher::launchRotation(facts));
    }
    if (s.panel.w < s.panel.h) std::swap(s.panel.w, s.panel.h);
    return s;
}

}  // namespace

namespace nanoseam {

void dsLayoutPlaces(const std::string& pkg, android::nanodsl::Places* p) {
    if (pkg != nanolinux::kSeedlessPackage) return;
    nanolinux::dsLayoutPlacesFor(pkg, nanolinux::emulatorDefinitions().defs, nanolinux::deviceFacts(), std::string(),
                                 screensNow(pkg, p->romPath.empty()), readSmall(nanolinux::kSeedlessPrefsVersionFile),
                                 hotkeyRunningEmulators(), p);
}

}  // namespace nanoseam
