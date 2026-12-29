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
// settings sync, fade hold, start watch) stays in NanoMenuOverlay.cpp; only the old game's close,
// the new one's start and the two facts the start watch judges it by are the platform's.
//
//   Android (platform/firmware/OverlayLaunch.cpp): closeForSwitch answers Shared, so the shared
//     overlayCloseRunningApp runs as before; start is system(amCmd), moved unchanged; giveUp is the
//     detached apps::forceStop thread overlayLaunchFailed ran; startedDrawn and startedInFront are
//     the comparisons the shared code made (launchwatch::drawn(), system_server's win_drawn_pkg, and
//     the resumed package against the target).
//   Linux (platform/linux/OverlayLaunch.cpp): closeForSwitch asks thimsy-stage `close keep`; once
//     the stage took it, the held game is let through to its QUIT or SIGTERM (GamePause::stopping:
//     the hook's gate opens; a gated game reads neither), then `status` is polled until
//     state=between (Gone). Refused on an error or no stage (nothing was sent to the game, which
//     stays held); a stage that only answers late is asked for its `status` first, which says whether it
//     took the close. Ended when the stage finishes instead (10 s after the kill of a game that does
//     not go) or no longer answers. start is launcher::switchFromHandshake
//     (amCmd ignored); giveUp sends stage `close now`, so the launch ends and the home starts with
//     the launch_failed notice. No package is ever drawn or in front on Linux, so the start watch
//     reads the stage's keys: drawn when sys.thimsy.game.drawn names the running definition with a
//     game pid set (the stage clears drawn between games), in front when a game pid is set for the
//     definition the switch started. How long it may take is the new launch.json's first_frame_timeout_s,
//     30 s at least, and a port is never given up (startLimit): its first start may unpack for long with
//     no picture, and one the plane hook does not reach draws unseen (overlay.md 4.5).
//     A kept app (GamePause::parks, its package on Keep Running's list) is not closed at all, as
//     Android leaves it running: start with parkOld hands the next launch to the session first
//     (`next:park`), then has the stage park the old app; the session starts the next one instead
//     of the home. The stage ends this overlay with the park.
//   cleanCloseMs: Android's is nanoappctl's list (Flycast, up to 6 s; ThimsyCleanClose.java is what
//     lets it end itself). Linux: 0, the stage lets it end itself at `close now` (launch.json's
//     close_clean) and a game under the overlay is gone before closeForSwitch answers.
//   The host (platform/host/OverlayLaunch.cpp): scripted by sys.thimsy.host.overlay_launch_close
//     (shared|gone|refused|ended, default gone) and sys.thimsy.host.overlay_launch_start (ok|fail),
//     and records each call; startedDrawn and startedInFront answer as the firmware's, from the
//     host's property store (win_drawn_pkg), with sys.thimsy.host.overlay_launch_front standing in
//     for the resumed package, which the host's dumpsys never names.
//
// Threads: closeForSwitch and start on the launch worker (close blocks up to 8 s, on Linux longer for a
// program whose definition asks a longer close grace; start up to ~5 s);
// giveUp on the poll thread and does not block; startedDrawn and startedInFront read a few
// properties and never block (the poll thread while a start is watched, and the worker). startLimit
// (the poll thread) reads nothing: start has it ready when it answers.
#pragma once

#include <string>

#include "NanoLaunchGuard.h"  // StartLimit

namespace nanoseam {
namespace overlaylaunch {

enum class Closed {
    Shared,   // run the shared overlayCloseRunningApp (Android)
    Gone,     // the old game is gone, the overlay kept (Linux Between)
    Refused,  // nothing was closed; the old game still runs held
    Ended,    // the launch/stage ended instead; this process ends with it
};

Closed closeForSwitch(std::string* why);
// parkOld (Linux only; Keep Running, KEEPRUN): the app under the overlay stays, so closeForSwitch was
// not called: the platform parks it and starts `pkg` over it. False: nothing was started or parked.
bool start(const std::string& pkg, const std::string& amCmd, std::string* why, bool parkOld = false);
void giveUp(const std::string& pkg);
// Quit to the home: the app under the overlay is closed with nothing started after it. Android: the
// force-stop (blocks for it, as before). Linux: the stage's `close`, whose ladder lets the game save; it
// does not wait, and the session brings the home back once the game has gone. The caller has let a held
// game through first (GamePause::stopping).
void quit(const std::string& pkg);

// How long `pkg` may still be ending itself after it was told to close (it writes the end of a save
// only then); 0: it is stopped at once. The launch worker waits for such an app before it starts it
// again (overlayWaitCleanClose). Reads nothing.
int cleanCloseMs(const std::string& pkg);

// The start watch's facts about `pkg`, the app or game the overlay started (NanoLaunchGuard.h's
// launchReady and startFailed judge them; the rule stays shared): it has drawn its first frame, and
// it is the one in front. resolvedForeground is the shared overlayResolveForegroundPkg().
bool startedDrawn(const std::string& pkg);
bool startedInFront(const std::string& pkg, const std::string& resolvedForeground);
// How long the app or game started last may go without a first frame, and whether it is then left
// running. Android and the host: 30 s, given up.
nanolaunchguard::StartLimit startLimit();

}  // namespace overlaylaunch
}  // namespace nanoseam
