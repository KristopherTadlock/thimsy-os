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

// The firmware's HotkeyPaths (nano/platform/seams/HotkeyPaths.h, CU-W40-D2-2): Android's two folders,
// moved here unchanged from NanoHotkeys.cpp's loadProfiles.

#include "platform/seams/HotkeyPaths.h"

#include "platform/seams/ShaderCompile.h"

namespace nanoseam {

std::vector<std::string> hotkeyProfileDirs() {
    return {"/system/etc/gammaos/hotkeys", "/data/system/gammaos/hotkeys"};
}

bool hotkeyAndroidEmulatorFiles() { return true; }

std::vector<std::string> hotkeyLaunchRoots() { return {"/data/data/"}; }

// The /proc scan in NanoHotkeys.cpp names Android packages; nothing to add.
std::set<std::string> hotkeyRunningEmulators() { return {}; }

// mods/54-shaders.sh's folder, copied into GammaShader (the folder the Android rules name).
std::pair<std::string, std::string> hotkeyShaderCopy() {
    return {"/system/etc/nano_shaders", shadercompile::rootPath(shadercompile::Root::GammaShader)};
}

}  // namespace nanoseam
