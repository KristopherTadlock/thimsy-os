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

// PadAxes: the codes the pad Nano reads sends its right stick on, for the calibration wizard and the
// controller test (Gamepad Settings > Calibrate & Test). The wizard saves the right stick's calibration
// under these codes, and the platform's controller service looks it up by them.
//
// Each platform:
//   Android (platform/firmware/PadAxes.cpp): false. gammapad's virtual pad has an Xbox Wireless
//     Controller's axes, the right stick on ABS_Z/ABS_RZ (NanoPadAxes.h has the rule and its one exception).
//   Linux (platform/linux/PadAxes.cpp): true. thimsy-padd's pads follow the kernel's gamepad.rst: the
//     right stick on ABS_RX/ABS_RY, the analog triggers on ABS_Z/ABS_RZ (docs/linux/controls.md 11.8;
//     CU-PADD-XFORM-6).
//   The host (platform/host/PadAxes.cpp): false, as Android.
//
// A constant of the platform: any thread, never blocks.
#pragma once

namespace nanoseam {
namespace padaxes {

// True where the right stick is always ABS_RX/ABS_RY and the triggers are ABS_Z/ABS_RZ.
bool rightStickOnRxRy();

}  // namespace padaxes
}  // namespace nanoseam
