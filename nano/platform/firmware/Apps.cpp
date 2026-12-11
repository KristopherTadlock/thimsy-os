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

// The firmware's Apps (platform/seams/Apps.h; CU-W40-C1): the commands the shared code ran before the
// seam, moved here unchanged. forceStop is the overlay's and the menus' `am force-stop` through the
// shell (NanoMenuOverlay.cpp, NanoMenuPS3Folder.cpp, NanoControlCenter.cpp, NanoSdMove.cpp's ES-DE
// stop); forceStopWithin is NanoSdMove's stop without a shell (runArgv, NanoSdMove.cpp);
// allowAllFilesAccess is the `appops` grant of Move to microSD and the PS3 folder.

#include "platform/seams/Apps.h"

#include <stdlib.h>

#include <string>

#include "NanoLaunch.h"   // shellQuote
#include "NanoSdMove.h"   // runArgv

namespace nanoseam {
namespace apps {

void forceStop(const std::string& package) {
    (void)system(("am force-stop " + nanolaunch::shellQuote(package) + " >/dev/null 2>&1").c_str());
}

int forceStopWithin(const std::string& package, int timeoutMs) {
    return android::runArgv({"/system/bin/am", "force-stop", package}, nullptr, timeoutMs);
}

void allowAllFilesAccess(const std::string& package) {
    (void)system(("appops set --uid " + nanolaunch::shellQuote(package) +
                  " MANAGE_EXTERNAL_STORAGE allow >/dev/null 2>&1").c_str());
}

}  // namespace apps
}  // namespace nanoseam
