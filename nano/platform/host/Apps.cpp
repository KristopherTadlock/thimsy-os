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

// The host's Apps (platform/seams/Apps.h; CU-W40-C1): records each call in the system seams' record
// (FakeSys.h), so a scenario can assert which stops and grants the shared code asked for, and changes
// nothing: "forceStop <package>", "forceStopWithin <package>", "allowAllFilesAccess <package>",
// "launchReplacing <stopPackage> <package>", "launchOnDisplay <stopPackage> <package> <display>".

#include "platform/seams/Apps.h"

#include <string>

#include "FakeSys.h"

namespace nanoseam {
namespace apps {

void forceStop(const std::string& package) { nanohost::recordSys("forceStop " + package); }

int forceStopWithin(const std::string& package, int /*timeoutMs*/) {
    nanohost::recordSys("forceStopWithin " + package);
    return 0;
}

void allowAllFilesAccess(const std::string& package) { nanohost::recordSys("allowAllFilesAccess " + package); }

void launchReplacing(const std::string& stopPackage, const std::string& package) {
    nanohost::recordSys("launchReplacing " + stopPackage + " " + package);
}

void launchOnDisplay(const std::string& stopPackage, const std::string& package, int display) {
    nanohost::recordSys("launchOnDisplay " + stopPackage + " " + package + " " +
                        std::to_string(display));
}

bool appPresent(const std::string& package) {
    nanohost::recordSys("appPresent " + package);
    return true;
}

const char* plainAppIntentFile() { return "/data/system/nano_launch_intent.txt"; }

void refreshImageApps() { nanohost::recordSys("refreshImageApps"); }

void waitWhileAppRefreshes(const std::string& package) { nanohost::recordSys("waitWhileAppRefreshes " + package); }

const char* androidGamesIconDir() { return "/data/media/0/Android/data/org.thimsy.androidgames/files/icons"; }

bool nothingToOpen(const std::string& package) {
    nanohost::recordSys("nothingToOpen " + package);
    return false;
}

}  // namespace apps
}  // namespace nanoseam
