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


// Linux's Control Center seam (platform/seams/ControlCenter.h, DUAL-PANEL-b2, CU-DUAL-PANEL-6):
//
// - The media volume is thimsy-session's (it runs amixer, keeps a level per output and persists it).
//   Its mirror for Nano's volume bar is the index persist.gammaos.nano.volume out of
//   persist.gammaos.nano.volmax (the session's level / 5 out of 20); setVolume asks the session for
//   the level that index stands for, "volume:<0-100>" (linux/docs/session.md), through
//   controlkeys::sessionRequest, which does not block.
// - No volume per panel: readPanelVolumes is false.
// - The backlights: device.json's panels.backlight, by video port (ro.thimsy.device.panels.backlight.<port>);
//   the main panel (ro.thimsy.device.panels.main, 0 without it) is the top one, the first other port
//   named the bottom one. A name with a '/' or a leading '.' is not a backlight's and reads as "".
// - The touch screens (DUAL-PANEL-b3, CU-DUAL-PANEL-7): device.json's panels.touch, by video port
//   (ro.thimsy.device.panels.touch.<port>), each an evdev name, chosen as the backlights are.
// - The Screenshot tile (parity-09): canScreenshot is true, as Android's is; screenshot() asks the
//   overlay's plane connection for one picture of the game's panel (the hook's `shot`, written by
//   Screenshot.cpp). The tile only shows over a hooked game on a two-panel device, so there is
//   always a hook to ask; a tap while one is pending is ignored and logged by the plane. The seam
//   header's "Linux has none yet" predates this: it is on the Android surface, so its text waits
//   for the next reviewed change there (review of #130).

#include "platform/seams/ControlCenter.h"

#include <stdlib.h>

#include <cutils/properties.h>

#include "ControlKeys.h"
#include "display/DisplayOverlayPlane.h"

namespace nanoseam {
namespace controlcenter {
namespace {

constexpr const char kVolumeKey[] = "persist.gammaos.nano.volume";
constexpr const char kVolmaxKey[] = "persist.gammaos.nano.volmax";
constexpr const char kMainKey[] = "ro.thimsy.device.panels.main";
constexpr const char kBacklightPrefix[] = "ro.thimsy.device.panels.backlight.";
constexpr const char kTouchPrefix[] = "ro.thimsy.device.panels.touch.";

bool readInt(const char* key, int* out) {
    char v[PROPERTY_VALUE_MAX] = {};
    if (property_get(key, v, "") <= 0) return false;
    char* end = nullptr;
    const long n = strtol(v, &end, 10);
    if (end == v || *end != '\0' || n < 0 || n > 1000) return false;
    *out = static_cast<int>(n);
    return true;
}

std::string nameOf(const char* prefix, int port) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get((std::string(prefix) + std::to_string(port)).c_str(), v, "");
    return v;
}

std::string backlightOf(int port) {
    const std::string name = nameOf(kBacklightPrefix, port);
    if (name.empty() || name[0] == '.' || name.find('/') != std::string::npos) return "";
    return name;
}

std::string touchOf(int port) { return nameOf(kTouchPrefix, port); }

// The top panel's (the main one's) name, or the first other port's that has one for the bottom.
std::string panelName(bool bottom, std::string (*of)(int)) {
    int main = 0;
    if (!readInt(kMainKey, &main) || main > 3) main = 0;
    if (!bottom) return of(main);
    for (int port = 0; port <= 3; ++port) {
        if (port == main) continue;
        const std::string name = of(port);
        if (!name.empty()) return name;
    }
    return "";
}

}  // namespace

bool readVolume(Volume* out) {
    int max = 0, cur = 0;
    if (!readInt(kVolmaxKey, &max) || max <= 0 || !readInt(kVolumeKey, &cur)) return false;
    out->cur = cur > max ? max : cur;
    out->min = 0;
    out->max = max;
    return true;
}

void setVolume(int level) {
    int max = 0;
    if (!readInt(kVolmaxKey, &max) || max <= 0) max = 20;   // the session's range
    if (level < 0) level = 0;
    if (level > max) level = max;
    const int percent = (level * 100 + max / 2) / max;
    nanolinux::controlkeys::sessionRequest("volume:" + std::to_string(percent));
}

bool readPanelVolumes(int /*master*/, int /*max*/, int* /*bottom*/, int* /*top*/) { return false; }

void setPanelVolumes(int /*bottom*/, int /*top*/) {}

std::string backlightName(bool bottom) { return panelName(bottom, backlightOf); }

std::string touchName(bool bottom) { return panelName(bottom, touchOf); }

bool canScreenshot() { return true; }

void screenshot() { nanolinux::overlayplane::requestShot(); }

}  // namespace controlcenter
}  // namespace nanoseam
