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

// The host's OverlayLaunch: scripted close, recorded calls (FakeSys.h's record).

#include "platform/seams/OverlayLaunch.h"

#include <string>

#include <android-base/properties.h>

#include "FakeSys.h"
#include "platform/seams/LaunchWatch.h"

namespace nanoseam {
namespace overlaylaunch {

Closed closeForSwitch(std::string* why) {
    const std::string v = android::base::GetProperty("sys.thimsy.host.overlay_launch_close", "gone");
    nanohost::recordSys("overlayLaunch closeForSwitch " + v);
    if (v == "shared") return Closed::Shared;
    if (v == "refused") {
        if (why) *why = "no game";
        return Closed::Refused;
    }
    if (v == "ended") return Closed::Ended;
    return Closed::Gone;
}

bool start(const std::string& pkg, const std::string& amCmd, std::string* why, bool parkOld) {
    // Lines of their own, so a scenario matches the start by its package alone (an event's fields match whole).
    nanohost::recordSys("overlayLaunch start " + pkg);
    if (parkOld) nanohost::recordSys("overlayLaunch parkOld " + pkg);   // the kept app parked for it
    nanohost::recordSys("overlayLaunch command " + amCmd);
    if (android::base::GetProperty("sys.thimsy.host.overlay_launch_start", "ok") == "fail") {
        if (why) *why = "scripted start failure";
        return false;
    }
    return true;
}

void giveUp(const std::string& pkg) { nanohost::recordSys("overlayLaunch giveUp " + pkg); }

void quit(const std::string& pkg) { nanohost::recordSys("overlayLaunch quit " + pkg); }

// As Linux's: no app is waited for before it starts again.
int cleanCloseMs(const std::string& /*pkg*/) { return 0; }

// As the firmware's (the host's LaunchWatch reads Android's win_drawn_pkg from the property store).
// The host's dumpsys names no resumed package, so a scenario says which one is in front with
// sys.thimsy.host.overlay_launch_front.
bool startedDrawn(const std::string& pkg) { return nanoseam::launchwatch::drawn() == pkg; }

bool startedInFront(const std::string& pkg, const std::string& resolvedForeground) {
    return resolvedForeground == pkg ||
           (!pkg.empty() && android::base::GetProperty("sys.thimsy.host.overlay_launch_front", "") == pkg);
}

nanolaunchguard::StartLimit startLimit() { return nanolaunchguard::StartLimit(); }

}  // namespace overlaylaunch
}  // namespace nanoseam
