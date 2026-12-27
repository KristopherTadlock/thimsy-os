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

// LaunchWatch: what the launch guard (NanoLaunchGuard.h, nano-144 launchhang) judges a launch by:
// the app Nano launched, the app whose first frame was drawn, and when the launch started (C3,
// CU-W40-C3). The decision table stays in NanoLaunchGuard.h; only where its three facts come from is
// the platform's.
//
// Each platform:
//   Android (platform/firmware/LaunchWatch.cpp): the properties the shared code read before, moved
//     unchanged: sys.gammaos.nano.launch_app, win_drawn_pkg (system_server writes it when the app Nano
//     launched draws its first window, ActivityRecord.onFirstWindowDrawn) and launch_start_ms
//     (elapsedRealtime, written by the overlay's launch).
//   Linux (platform/linux/LaunchWatch.cpp): the keys thimsy-stage keeps for the launch it runs. app is
//     sys.thimsy.game.definition (the session's, for the launch's length), drawn is
//     sys.thimsy.game.drawn (the stage writes the launch's definition there when the game's first
//     frame reaches the plane hook, "" at its start), startMs is sys.thimsy.game.start_ms (the
//     stage's start on CLOCK_BOOTTIME, the clock elapsedRealtime reads). The launcher clears
//     launch_app at the hand-off, so Android's keys say nothing about a running Linux game.
//   The host (platform/host/LaunchWatch.cpp): Android's keys, from the host's property store, so the
//     headless scenarios drive the guard as the firmware does.
//
// Threads: any. current() reads three keys and drawn() one; neither blocks. current() runs on the
// launch worker; drawn() in the overlay's poll while a start is watched, as the property read it
// replaces did.
#pragma once

#include <stdint.h>

#include <string>

namespace nanoseam {
namespace launchwatch {

struct Signals {
    std::string app;      // the app Nano launched (nanolaunchguard::drewFrom's LAUNCH_APP), "" for none
    std::string drawn;    // the app whose first frame was drawn (DRAWN_PKG), "" for none yet
    int64_t startMs = 0;  // when that launch started, elapsedRealtime's clock; 0 when unknown
};

// The launch the guard can judge now.
Signals current();

// Whether the app or game with focus is still there, for the Close Game / Close App row
// (NanoCloseLabel.h's focusGone, the one rule; SYNC54 slice 5): only the facts are the
// platform's. front: the app in front now (Android: sys.gammaos.gamepad.fg_pkg; Linux: the
// focus named, while the session's game runs: one game at a time is the one in front).
// published: front's source has spoken, so an empty front means nothing is in front, not
// "not known yet". frontGone: front's task is not in front or its process does not run
// (Android: fg_live, NanoFocus.h's fgGone; Linux: sys.thimsy.game.pid empty or dead).
// prevGone: the app system_server says finished behind another (fg_prev_gone; Linux: none).
struct LiveFacts {
    bool published = false;
    std::string front;
    bool frontGone = false;
    std::string prevGone;
};
LiveFacts liveFacts(const std::string& pkg);

// The launch that runs in front, where the platform itself runs the launches, for the overlay's focus
// (NanoFocus.h's runningPkg) and the over-game Button Map. Linux: sys.thimsy.game.package while the
// game's pid lives, else its definition, as thimsy-padd's Router::frontPackage has it; "" with no
// game. "" on Android and the host, where fg_pkg names the app in front.
std::string runningPackage();

// current().drawn alone: one key read, for the overlay's launch check, which runs while a start is
// watched.
std::string drawn();

}  // namespace launchwatch
}  // namespace nanoseam
