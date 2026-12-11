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

// Apps: stopping an emulator or app and letting it read shared storage, for the shared code that
// used Android's `am` and `appops` (C1, OA-4 follow-up; CU-W40-C1).
//
// Each platform:
//   Android (platform/firmware/Apps.cpp): the commands the shared code ran before, moved unchanged:
//     `am force-stop <package>` through the shell (the overlay's and the menus' stops), the same
//     without a shell and with a time limit (NanoSdMove's stops), and `appops set --uid <package>
//     MANAGE_EXTERNAL_STORAGE allow` (Move to microSD and the PS3 folder's grants).
//   Linux (platform/linux/Apps.cpp): no Android packages, so nothing to stop or grant. A launched game
//     runs only after Nano exits (Launcher::nanoExitsOnLaunch, REV4-1), and the session, not Nano,
//     owns it then (Close App is GamePause's); every program can read the drives. Each call returns at
//     once as having worked.
//   The host (platform/host/Apps.cpp): records each call (FakeSys.h's record), so a scenario can check
//     which stops and grants the shared code asked for.
//
// Threads: any. forceStop and forceStopWithin block until the stop has run (Android: until `am`
// returns, within timeoutMs for the second); allowAllFilesAccess blocks until `appops` returns. Never
// call them from the render loop: the callers run them on their own threads or on a user's action.
#pragma once

#include <string>

namespace nanoseam {
namespace apps {

// Stops `package` (an Android package name; the caller has checked its shape). Android: `am
// force-stop '<package>' >/dev/null 2>&1` through system(), as the overlay and the menus ran it
// (`am force-stop` writes nothing to its output, so the overlay's 2>/dev/null was the same). Linux:
// nothing. The host: records "forceStop <package>".
void forceStop(const std::string& package);

// The same without a shell, killed after timeoutMs (> 0): `/system/bin/am force-stop <package>` run
// as NanoSdMove's runArgv runs a program. The exit status; -1 when it could not run or was killed.
// Linux: 0. The host: records "forceStopWithin <package>" and returns 0.
int forceStopWithin(const std::string& package, int timeoutMs);

// Lets `package` read and write all of shared storage, as if the user had allowed All files access.
// Android: `appops set --uid <package> MANAGE_EXTERNAL_STORAGE allow >/dev/null 2>&1`. Linux:
// nothing (no permission is needed). The host: records "allowAllFilesAccess <package>".
void allowAllFilesAccess(const std::string& package);

}  // namespace apps
}  // namespace nanoseam
