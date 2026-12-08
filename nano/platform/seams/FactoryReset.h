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

// Restore Default Settings and Factory Reset (SEAM-SYS; docs/linux/IMPLEMENTATION.md B.10): erase
// the user's data and start again. The rows that call it are shown only where
// Platform::has(Cap::FactoryReset).
//
//   firmware  sys.gammaos.nano.factory_reset=1, as the Settings tree's Factory Reset wrote it
//             (Android's framework then wipes userdata).
//   linux     the thimsy-session request factory-reset (SESSION-SYS's FactoryReset module: it marks
//             /storage/.factory-reset and reboots; S00base empties the data partition's settings
//             before any service starts; the games drive is kept, as Android keeps the microSD:
//             OQ-RESET, answered 2026-12-07, OA-83).
//   host      recorded (platform/host/FakeSys.h).
//
// Any thread; does not block. The device restarts soon after on the firmware and Linux.
#pragma once

namespace nanoseam {
namespace factoryreset {

// Erases the user's data and restarts.
void request();

// Whether the XMB's System Settings > Restore Default Settings confirm calls request(). Its row did
// nothing on Android before (FEATURE-GAPS S-13). OQ-RESET's answer wires it on Android too, after a
// Cube check of the legacy Factory Reset path; until that check the firmware answers false and the
// row stays as it was. Linux and the host answer true. Does not block.
bool restoreDefaultsErases();

}  // namespace factoryreset
}  // namespace nanoseam
