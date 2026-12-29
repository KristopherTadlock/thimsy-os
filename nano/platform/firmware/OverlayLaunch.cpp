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

// The firmware's OverlayLaunch (platform/seams/OverlayLaunch.h): Android's behaviour, unchanged.

#include "platform/seams/OverlayLaunch.h"

#include <stdlib.h>

#include <string>
#include <thread>

#include "NanoAppSuspendClient.h"  // closesCleanly
#include "NanoLaunch.h"  // isValidPackageName
#include "platform/seams/Apps.h"
#include "platform/seams/LaunchWatch.h"

namespace nanoseam {
namespace overlaylaunch {

Closed closeForSwitch(std::string* /*why*/) { return Closed::Shared; }

bool start(const std::string& /*pkg*/, const std::string& amCmd, std::string* /*why*/, bool /*parkOld*/) {
    system(amCmd.c_str());
    return true;
}

void giveUp(const std::string& pkg) {
    if (nanolaunch::isValidPackageName(pkg)) {
        std::thread([pkg]() { nanoseam::apps::forceStop(pkg); }).detach();
    }
}

void quit(const std::string& pkg) { nanoseam::apps::forceStop(pkg); }

int cleanCloseMs(const std::string& pkg) {
    return android::nanoappctl::closesCleanly(pkg) ? android::nanoappctl::kCleanCloseMs : 0;
}

// The overlay poll's and the worker's comparisons, moved unchanged: system_server's win_drawn_pkg,
// and the resumed package.
bool startedDrawn(const std::string& pkg) { return nanoseam::launchwatch::drawn() == pkg; }

bool startedInFront(const std::string& pkg, const std::string& resolvedForeground) {
    return resolvedForeground == pkg;
}

nanolaunchguard::StartLimit startLimit() { return nanolaunchguard::StartLimit(); }

}  // namespace overlaylaunch
}  // namespace nanoseam
