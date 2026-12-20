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

// OverlayLaunch: launching another game/app from the Quick Menu over a running one (parity item 4).
// The shared sequence (checks, Recently Played, commitLaunch, disc settle, arcade remap, emulator
// settings sync, fade hold, start watch) stays in NanoMenuOverlay.cpp; only the old game's close and
// the new one's start are the platform's.
//
//   Android (platform/firmware/OverlayLaunch.cpp): closeForSwitch answers Shared, so the shared
//     overlayCloseRunningApp runs as before; start is system(amCmd), moved unchanged; giveUp is the
//     detached apps::forceStop thread overlayLaunchFailed ran.
//   Linux (platform/linux/OverlayLaunch.cpp): closeForSwitch asks thimsy-stage `close keep` and
//     polls `status` until state=between (Gone), Refused on an error/no stage, Ended when the stage
//     finishes instead; start is launcher::switchFromHandshake (amCmd ignored); giveUp sends stage
//     `close now`, so the launch ends and the home starts with the launch_failed notice.
//   The host (platform/host/OverlayLaunch.cpp): scripted by sys.thimsy.host.overlay_launch_close
//     (shared|gone|refused|ended, default gone) and records each call.
//
// Threads: closeForSwitch and start on the launch worker (close blocks up to 8 s, start up to ~5 s);
// giveUp on the poll thread and does not block.
#pragma once

#include <string>

namespace nanoseam {
namespace overlaylaunch {

enum class Closed {
    Shared,   // run the shared overlayCloseRunningApp (Android)
    Gone,     // the old game is gone, the overlay kept (Linux Between)
    Refused,  // nothing was closed; the old game still runs held
    Ended,    // the launch/stage ended instead; this process ends with it
};

Closed closeForSwitch(std::string* why);
bool start(const std::string& pkg, const std::string& amCmd, std::string* why);
void giveUp(const std::string& pkg);

}  // namespace overlaylaunch
}  // namespace nanoseam
