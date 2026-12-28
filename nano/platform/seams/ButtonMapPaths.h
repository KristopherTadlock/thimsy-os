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

// The ButtonMapPaths seam (CU-BMAP; nano/platform/seams/README.md): where the button map's readers
// (NanoButtonMapReaders.cpp) find each emulator's files on this platform, and in which input space
// the emulators store their binds. The readers are shared with the host tests, so
// they take the answer as data (bmap::ReaderPaths in NanoButtonMap.h); NanoMenuButtonMap.cpp asks
// this seam for it each time the map opens.
#pragma once

#include <string>

namespace android {
namespace bmap {
struct ReaderPaths;   // NanoButtonMap.h
}  // namespace bmap
}  // namespace android

namespace nanoseam {

// Fills *out with this platform's places.
//   - Firmware: leaves *out as it is (every field empty), so the readers keep Android's constants
//     (kRaCfg, kRaAutoconfig, kRaCores, appdef::kScummvmIni ...) and the map is unchanged. Reads
//     nothing.
//   - Linux: plain paths; RetroArch's launch config, config folder and "~/" from
//     Launcher::retroarchFiles, padd's autoconfig folder (/run/thimsy/input/autoconfig), saves and
//     history beside that config, the cores the launcher loads
//     (/usr/lib/libretro, <core>_libretro.so) with their build commits, the udev joypad driver with
//     Thimsy Gamepad's keys and axes (player 1's event node), SDL's pads for the standalones, and
//     PPSSPP's and ScummVM's files and the Ports system (platform/linux/ButtonMapPaths.cpp).
//   - Host: the firmware's.
// The menu thread calls it once per opening of the map, never per frame. Linux's opens one evdev
// node (up to 32, event0 to event31, when player 1's key is unset) and reads one key; nothing blocks for long.
void buttonMapPaths(android::bmap::ReaderPaths* out);

// Whether the hotkeys take L2 and R2 from a pad in hand whose triggers are axes only (no BTN_TL2 /
// BTN_TR2, an Xbox pad), when no virtual pad stands in front of it (GamepadState::axisHotkeys).
//   - Firmware: false. With gammapad off such a pad never gives PhoneWindowManager key 104/105, so
//     its L2/R2 hotkeys cannot happen; with it on, the virtual pad's triggers count anyway.
//   - Linux: true. padd's trigger gate gives every pad of player 1's the hotkeys' L2/R2 at half
//     pull (linux/src/thimsy-padd core/TriggerGate.h; CU-PARITY-10).
//   - Host: the firmware's.
// A constant: no read, no file.
bool axisTriggerHotkeys();

// The name printed on the handheld's own button that sends evdev (a gamepad.rst code: BTN_SOUTH the
// bottom one), for the pad service's device while its built-in controls are in hand
// (bmap::padModelForPadd); "" when it is not known, and the button keeps its name by position.
//   - Firmware: "": the built-in pad's names come from the button map's pads.json.
//   - Linux: device.json's pad.labels (ro.thimsy.device.button_label.<button>, thimsy-prop boot).
//   - Host: the firmware's.
// One key read, on the menu thread when a pad's model is made; never per frame.
std::string builtInButtonLabel(int evdev);

}  // namespace nanoseam
