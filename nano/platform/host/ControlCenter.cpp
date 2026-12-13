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


// The host's Control Center seam (platform/seams/ControlCenter.h, CU-DUAL-PANEL-6): records each
// change in the system seams' record (FakeSys.h), "ccSetVolume <level>", "ccSetPanelVolumes
// <bottom> <top>" and "ccScreenshot", and changes nothing. It reads no volume (the Control Center
// keeps its starting 0 of 15) and keeps no volume per panel; the backlights and the screenshot tile
// are the firmware's (backlight at the bottom, backlight1 at the top).

#include "platform/seams/ControlCenter.h"

#include <string>

#include "FakeSys.h"

namespace nanoseam {
namespace controlcenter {

bool readVolume(Volume* /*out*/) { return false; }

void setVolume(int level) { nanohost::recordSys("ccSetVolume " + std::to_string(level)); }

bool readPanelVolumes(int /*master*/, int /*max*/, int* /*bottom*/, int* /*top*/) { return false; }

void setPanelVolumes(int bottom, int top) {
    nanohost::recordSys("ccSetPanelVolumes " + std::to_string(bottom) + " " + std::to_string(top));
}

std::string backlightName(bool bottom) { return bottom ? "backlight" : "backlight1"; }

std::string touchName(bool bottom) { return bottom ? "gt9xx-0" : "gt9xx-1"; }

bool canScreenshot() { return true; }

void screenshot() { nanohost::recordSys("ccScreenshot"); }

}  // namespace controlcenter
}  // namespace nanoseam
