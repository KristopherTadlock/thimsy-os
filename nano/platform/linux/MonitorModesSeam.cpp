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

// Linux's side of the MonitorModes seam (platform/seams/MonitorModes.h): the held mode's verbs and
// re-splash (MonitorModes.h, CU-W40-D7-2) and the display's live retarget to the output the session
// names (display/Display.h followRoute, W40-D7c, CU-W40-D7-3). Either one splashes again in the same
// process; the shared NanoMenu then takes the new size (monitorOutputTick).

#define LOG_TAG "ThimsyMonitorModes"

#include <string>

#include <log/log.h>
#include <nanocompat/nanocompat.h>

#include "NanoPlatform.h"
#include "platform/linux/MonitorModes.h"
#include "platform/linux/SysSeams.h"
#include "platform/linux/display/Display.h"
#include "platform/seams/MonitorModes.h"

namespace {

// After a move to another output or mode: with the screen given up and not taken back nothing is lit, and
// nothing here would try again. The process ends, and the session starts a new Nano (its back-off
// between two), whose splash lights what is there.
void endWithoutAScreen() {
    if (nanolinux::display::homeScreen().shown) return;
    ALOGE("no screen after the move: ending, for the session to start Nano again");
    nanocompat::endProcess(1);
}

}  // namespace

namespace nanoseam {
namespace monitormodes {

bool displayCommand(const char* verb, const std::string& args, std::string* out) {
    // Main Screen is the session's DualScreen module (DUAL-2, CU-DUAL-14), at the home and in the
    // overlay alike.
    if (std::string(verb) == "gammaos-main")
        return nanolinux::monitormodes::mainCommand(args, nanolinux::sysseams::asker(), out);
    return nanolinux::monitormodes::output().command(verb, args, out);
}

bool renderTick() {
    // Another output named: the take-back lights it, at the mode its monitor holds (the pick).
    if (nanolinux::display::followRoute()) {
        endWithoutAScreen();
        return true;
    }
    if (!nanolinux::monitormodes::output().tick()) return false;
    // The re-splash: as around a game (releaseForChild, reacquire), whose take-back asks the pick again.
    nanoplat::Display* display = nanoplat::get().display.get();
    if (display == nullptr) return false;
    ALOGI("monitor mode: splashing again at the held mode");
    if (!display->releaseForChild()) return false;
    for (int i = 0; i < 3; i++) {
        if (display->reacquire()) return true;
    }
    ALOGE("monitor mode: the screen could not be taken back");
    endWithoutAScreen();
    return true;   // the size may have changed all the same
}

// colourSettling: a colour change is set by a present, which a settled home would not make (Display.h).
bool busy() {
    return nanolinux::monitormodes::output().busy() || nanolinux::display::routePending() ||
           nanolinux::display::colourSettling();
}

}  // namespace monitormodes
}  // namespace nanoseam
