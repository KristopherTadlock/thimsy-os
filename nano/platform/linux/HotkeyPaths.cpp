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

// Linux's HotkeyPaths (nano/platform/seams/HotkeyPaths.h, CU-W40-D2-2): the folders thimsy-padd's
// hotkey router reads, so Nano lists and provisions the profiles padd runs.

#include "HotkeyPaths.h"

#include <cutils/properties.h>

#include "NanoEmuDefs.h"
#include "NanoPlatform.h"   // Launcher::runningEmulators (SYNC54 slice 3)
#include "platform/seams/HotkeyPaths.h"

namespace nanolinux {
namespace hotkeypaths {

std::vector<std::string> dirsFor(bool safeMode) {
    if (safeMode) return {kShippedDir};
    return {kShippedDir, kUserDir};
}

}  // namespace hotkeypaths
}  // namespace nanolinux

namespace nanoseam {

bool hotkeyAndroidEmulatorFiles() { return false; }

// The definitions' config homes (SYNC54 slice 3): every Linux overlay rule is under it.
std::vector<std::string> hotkeyLaunchRoots() { return {"/storage/.config/", "/storage/.local/share/"}; }

// A Linux game's process is not named by package; the launcher names it by the same id.
std::set<std::string> hotkeyRunningEmulators() {
    const nanoplat::Platform& plat = nanoplat::get();
    return plat.launcher ? plat.launcher->runningEmulators() : std::set<std::string>();
}

// No copy: the Linux rules name the shaders the retroarch package installs
// (/usr/share/retroarch/shaders/shaders_glsl/thimsy, CU-SYNC56-4), and Linux has no GammaShader for them.
std::pair<std::string, std::string> hotkeyShaderCopy() { return {std::string(), std::string()}; }

std::vector<std::string> hotkeyProfileDirs() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(android::nanoemudefs::kSafeModeKey, v, "");
    return nanolinux::hotkeypaths::dirsFor(android::nanoemudefs::safeModeOn(v));
}

}  // namespace nanoseam
