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

// Linux's Apps (platform/seams/Apps.h; CU-W40-C1). Linux has no Android packages: a launched game
// runs only after Nano has exited (Launcher::nanoExitsOnLaunch), and thimsy-session owns it until it
// ends. So the one thing to stop is the launch in front, named by LaunchWatch's runningPackage: that is
// the stage's `close` (Close Game is the GamePause seam's). Nothing else is Nano's; every program
// may read the drives, so nothing is granted; and there is no Android app for the Control Center
// to start on a panel (its compound command was refused by the shell gate before CU-W40-C1-4, so
// nothing launched there either). Each call returns at once, as having worked.

#include "platform/seams/Apps.h"

#include <string>

#include "GamePause.h"
#include "platform/seams/LaunchWatch.h"

namespace nanoseam {
namespace apps {

// The overlay's way home from an app it could not keep (overlayQuitToHome): without the close the menu
// went away and the game ran on.
void forceStop(const std::string& package) {
    if (package.empty() || package != launchwatch::runningPackage()) return;
    nanolinux::gamepause::sendStageVerb(nanolinux::gamepause::stagePath(), "close");
}

int forceStopWithin(const std::string& /*package*/, int /*timeoutMs*/) { return 0; }

void allowAllFilesAccess(const std::string& /*package*/) {}

void launchReplacing(const std::string& /*stopPackage*/, const std::string& /*package*/) {}

void launchOnDisplay(const std::string& /*stopPackage*/, const std::string& /*package*/,
                     int /*display*/) {}

bool appPresent(const std::string& /*package*/) { return false; }

const char* plainAppIntentFile() { return ""; }

// owner54-7 (CU-SYNC56-5): no package installer; every program updates with the A/B image.
void refreshImageApps() {}

void waitWhileAppRefreshes(const std::string& /*package*/) {}

const char* androidGamesIconDir() { return ""; }

bool nothingToOpen(const std::string& /*package*/) { return false; }

}  // namespace apps
}  // namespace nanoseam
