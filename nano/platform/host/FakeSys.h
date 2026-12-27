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

// The host's system seams (SEAM-SYS; nano/platform/seams/PerfMode.h, FactoryReset.h, Radios.h,
// Clock.h): fakes that record what Nano asked and change nothing. Each call is one line of
// sysRecord() and one {"ev":"sys","call":...} event (HostControl.h), so a scenario can assert that
// a menu asked for it:
//
//   "perf <mode>", "perf <mode> wait"        PerfMode's applyMode and applyModeAndWait
//   "factory-reset"                          FactoryReset's request
//   "radios reset", "airplane on|off"        Radios
//   "time set <epochMs>", "time sync"        Clock's setTimeManually and setFromInternet
//   "zone manual <tz>", "zone auto <tz>",    Clock's setTimeZoneManually, setAutoTimeZone (the zone
//   "zone <tz>"                              may be empty) and setTimeZone
//   "overlayLaunch closeForSwitch <answer>", OverlayLaunch (platform/host/OverlayLaunch.cpp, parity
//   "overlayLaunch start <pkg>" and          item 4): the scripted close's answer, the start with
//   "overlayLaunch command <cmd>",           Android's command on a line of its own, and the
//   "overlayLaunch giveUp <pkg>"             give-up
//   "language <locale>"                      SystemLocale's languagePicked (SystemLocale.cpp)
//   "game-menu menu"                         GameMenu's runGameMenuAction (GameMenu.cpp, parity item 21)
//
// restoreDefaultsErases answers true, as Linux. setFromInternet answers what setFakeInternetTime
// set (true by default).
#pragma once

#include <string>
#include <vector>

namespace nanohost {

// Every system seam call so far, in order (FakePerfMode.cpp keeps the record for all four).
std::vector<std::string> sysRecord();
void clearSysRecord();

// What the fake setFromInternet answers from now on.
void setFakeInternetTime(bool ok);

// Adds a line to the record and sends its event (the four fakes' own use).
void recordSys(const std::string& call);

}  // namespace nanohost
