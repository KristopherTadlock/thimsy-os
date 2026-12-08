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

// The Wi-Fi and Bluetooth radios together (SEAM-SYS; docs/linux/IMPLEMENTATION.md B.10): Reset
// Options > Reset Wi-Fi & Bluetooth (Cap::ResetRadios) and Airplane Mode (Cap::AirplaneMode). One
// radio on its own stays nanoplat::SystemActions' setWifiEnabled and setBluetoothEnabled.
//
//   firmware  resetRadios: cmd wifi set-wifi-enabled disabled, cmd bluetooth_manager disable, 500 ms,
//             then enabled and enable, as the Settings tree ran them. setAirplaneMode: cmd
//             connectivity airplane-mode enable or disable, as the Quick Menu's toggle ran it
//             (Android's connectivity service turns the radios off and back).
//   linux     through SystemActions. resetRadios turns each radio that is on off, waits 500 ms, and
//             turns both on (Bluetooth only where ro.thimsy.device.bluetooth is true), as Android
//             ends with both on. setAirplaneMode(true) sets persist.thimsy.airplane=1, remembers
//             which radios were on (persist.thimsy.airplane.wifi and .bluetooth) and turns them
//             off; setAirplaneMode(false) sets it to 0 and turns back on the radios that were on.
//             While it is on, the Wi-Fi and Bluetooth rows read 0 (their switches are off), and a
//             radio the user turns on meanwhile stays on. D30net and D35bluetooth leave the radios
//             off at boot, since their switches are off.
//   host      recorded (platform/host/FakeSys.h).
//
// Call them from a worker thread, never the render thread: resetRadios blocks for at least 500 ms
// on every platform, and the firmware's commands take seconds. Linux's radio scripts run on
// SystemActions' own worker afterwards.
#pragma once

namespace nanoseam {
namespace radios {

// Turns Wi-Fi and Bluetooth off and on again.
void resetRadios();

// Turns airplane mode on (every radio off) or off (the radios back as they were).
void setAirplaneMode(bool on);

}  // namespace radios
}  // namespace nanoseam
