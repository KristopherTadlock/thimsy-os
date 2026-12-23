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

// The HotkeyPaths seam (W40-D2, DECISIONS.md CU-W40-D2-2; nano/platform/seams/README.md): the folders
// the universal hotkey profiles (NanoHotkeys.h loadProfiles) are read from on this platform, in the
// order read: a later folder's profile replaces an earlier one with the same id.
#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

namespace nanoseam {

//   - Firmware: /system/etc/gammaos/hotkeys (the image's, mods/55-hotkeys.sh), then
//     /data/system/gammaos/hotkeys (the user's), as NanoHotkeys.cpp read them before.
//   - Linux: /usr/share/thimsy/hotkeys (the image's, package thimsy-hotkeys), then
//     /storage/.config/thimsy/hotkeys (the user's), the folders thimsy-padd's hotkey router reads
//     (HotkeyRouter.h kShippedHotkeyDir, kUserHotkeyDir); the user's is left out in safe mode
//     (sys.thimsy.safe_mode), as padd and the emulator definitions leave it out.
//   - Host: the firmware's.
// Any thread; reads one property on Linux and never blocks.
std::vector<std::string> hotkeyProfileDirs();

// The Android emulators' own settings files are on this platform (the trigger-pin move and
// Dolphin's Wii layouts write into them; NanoHotkeys.cpp Host::androidSteps, CU-SYNC54):
// firmware and host true, Linux false (its emulators are packages; slices 3/10 wire theirs).
bool hotkeyAndroidEmulatorFiles();

// The roots the launch-time provisioning run is kept to (NanoHotkeys.h provisionBeforeLaunch,
// SYNC54 slice 3), each ending in "/": where the launched emulators keep their own settings, so a
// first game already has its hotkeys and the launch never waits on shared storage or a card.
// Firmware and host: "/data/data/" (the app's private folder, NanoHotkeys.h kAppDataRoot). Linux:
// "/storage/.config/" and "/storage/.local/share/", where the definitions' config homes are
// (Joey64's is in the second); test_hotkey_profiles.py holds the Linux overlays' rules
// (mods/hotkeys/linux/) to them. Never empty. Any thread; reads nothing.
std::vector<std::string> hotkeyLaunchRoots();

// The emulators running now, by Nano's id for them, as the platform's launcher knows them
// (SYNC54 slice 3): the launch-time run unions this into its running set, so it never edits
// a running emulator's settings. Firmware and host: none (NanoHotkeys.cpp's /proc scan names
// Android packages there). Linux: the launcher's list (a Linux game's process is not named
// by package, so the scan could never see it). Any thread; reads the session's game pid.
std::set<std::string> hotkeyRunningEmulators();

// Thimsy's shaders the image ships for the emulators' shader rules (owner54-6, mods/54-shaders.sh),
// and the folder provisioning copies them into, file by file where missing, before the rules run
// (NanoHotkeys.h Host::shaderImage/shaderFolder; CU-SYNC56-4). Firmware and host:
// {"/system/etc/nano_shaders", GammaShader on internal storage as the ShaderCompile seam names it
// (rootPath(Root::GammaShader), "/data/media/0/GammaShader")}. Linux: {"", ""}, no copy: its rules
// name the files the retroarch package installs (/usr/share/retroarch/shaders/shaders_glsl/thimsy).
// Any thread; reads nothing.
std::pair<std::string, std::string> hotkeyShaderCopy();

}  // namespace nanoseam
