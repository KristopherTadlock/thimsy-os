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

// Linux's OverlayLaunch (platform/seams/OverlayLaunch.h; parity item 4).

#define LOG_TAG "ThimsyOverlayLaunch"

#include "platform/seams/OverlayLaunch.h"

#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <string>

#include <android-base/properties.h>
#include <cutils/properties.h>
#include <log/log.h>

#include "GamePause.h"
#include "Launcher.h"
#include "NanoPlatform.h"
#include "display/DisplayOverlayPlane.h"   // nextGame
#include "platform/seams/LaunchWatch.h"
#include "thimsy/padd_protocol.h"   // kGameDefinitionKey, kGamePidKey: the session's keys

namespace nanoseam {
namespace overlaylaunch {
namespace {

// How long the stage has to answer `close keep` and each `status`.
constexpr int kStageAnswerMs = 1000;

// The definition the last switch started (start(), from the session's key once it answered `next`
// with ok): the game in front is that one once its pid is set. Cleared at each close.
std::mutex gMu;
std::string gStarted;
nanolaunchguard::StartLimit gLimit;   // startLimit()'s answer: the last start's

std::string startedDefinition() {
    std::lock_guard<std::mutex> lock(gMu);
    return gStarted;
}

void setStartedDefinition(const std::string& definition) {
    std::lock_guard<std::mutex> lock(gMu);
    gStarted = definition;
}

void setStartLimit(const nanolaunchguard::StartLimit& limit) {
    std::lock_guard<std::mutex> lock(gMu);
    gLimit = limit;
}

long long nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

}  // namespace

Closed closeForSwitch(std::string* why) {
    setStartedDefinition("");
    const std::string path = nanolinux::gamepause::stagePath("");
    std::string reply;
    bool late = false;   // sent, and not answered in time: the stage still reads it when it gets to it
    nanolinux::gamepause::keepPicture(false);
    if (!nanolinux::gamepause::requestStageVerb(path, "close keep", kStageAnswerMs, &reply, &late) && !late) {
        if (why) *why = "no stage";
        ALOGW("overlay launch: close keep not sent to %s", path.c_str());
        nanolinux::gamepause::keepPicture(true);
        return Closed::Refused;   // nothing was sent to the game: it stays held (the gate closed)
    }
    if (reply.compare(0, 5, "error") == 0) {
        if (why) *why = reply.size() > 6 ? reply.substr(6) : reply;
        nanolinux::gamepause::keepPicture(true);
        return Closed::Refused;
    }
    // The stage took it and has written QUIT (RetroArch) or sent SIGTERM: a game held for the menu is
    // stopped at the hook's gate and would read neither, so the ladder would end in cgroup.kill with
    // no save. Open the gate now, with no `resume` (GamePause.h's stopping: RetroArch quits paused),
    // as Android's overlayCloseRunningApp lets the game through before its stop. The menu's hold
    // record was already let go (overlayGameRelease); the Gone branch's abandon(false) finds nothing.
    // Not yet after a late answer: the next `status` says whether the stage took the close, as it reads
    // its connections in order. Called a refusal, the game would stay at the gate through the ladder.
    if (!late) nanoplat::get().pause->stopping();
    // The stage ends the wait: its ladder kills a game that does not go, and 10 s after the kill it gives up
    // (state=gone). Until then the game may still go (its last write hangs on a slow card) and the picked one
    // start, so waitMs counts only from the last answer that showed the close at work.
    long long heard = nowMs();
    int waitMs = nanolinux::gamepause::closeKeepWaitMs(std::string());
    int failures = 0;
    while (nowMs() - heard < waitMs) {
        std::string status;
        bool slow = false;
        if (nanolinux::gamepause::requestStageVerb(path, "status", kStageAnswerMs, &status, &slow)) {
            failures = 0;
            if (late) {
                if (status.find("state=running") != std::string::npos &&
                    status.find(" ladder=idle") != std::string::npos) {
                    if (why) *why = "the stage did not take the close";
                    nanolinux::gamepause::keepPicture(true);
                    return Closed::Refused;   // no close is under way: the game stays held
                }
                late = false;
                nanoplat::get().pause->stopping();
            }
            waitMs = std::max(waitMs, nanolinux::gamepause::closeKeepWaitMs(status));
            if (status.find("state=between") != std::string::npos) return Closed::Gone;
            if (status.find("state=gone") != std::string::npos) return Closed::Ended;
            if (status.find(" ladder=") != std::string::npos && status.find(" ladder=idle") == std::string::npos)
                heard = nowMs();
        } else if (!slow && ++failures >= 3) {
            return Closed::Ended;  // the stage finished instead (one that is only slow is waited for)
        }
        usleep(100000);
    }
    // The stage says nothing any more: the launch is dropped. A `close keep` it reads after all must find a
    // game that can save. No `close` is sent: the stage would take it for the player's own (Back held) and
    // end with status 0, and the home would not say that the picked game did not start.
    if (late) nanoplat::get().pause->stopping();
    if (why) *why = "the stage did not answer for " + std::to_string(waitMs / 1000) + " s";
    return Closed::Ended;
}

bool start(const std::string& /*pkg*/, const std::string& /*amCmd*/, std::string* why, bool parkOld) {
    if (parkOld) setStartedDefinition("");   // no closeForSwitch came before
    setStartLimit(nanolaunchguard::StartLimit());
    if (!nanolinux::launcher::switchFromHandshake(why, parkOld)) return false;
    if (parkOld) {
        // The session has the next launch. The old app is parked, or closed by its ladder when the
        // stage cannot freeze it; either way the session starts the next one, and the stage ends this
        // process, so the switch's guard is let go here and not by the caller's wait.
        property_set("sys.gammaos.nano.killing", "0");
        nanolinux::gamepause::keepPicture(false);
        if (!nanoplat::get().pause->park()) {
            ALOGW("overlay launch: the kept app could not be parked: it is closed");
            nanolinux::gamepause::sendStageVerb(nanolinux::gamepause::stagePath(""), "close");
        }
        return true;
    }
    // The session answered ok after the stage's spawn, with the new definition already written.
    setStartedDefinition(android::base::GetProperty(::thimsy::padd::kGameDefinitionKey, ""));
    // Its launch.json, written by the switch: how long it may take to draw. A port is not stopped then: it
    // may be unpacking, or draw where the hook does not see it.
    const nanolinux::overlayplane::NextGame next = nanolinux::overlayplane::nextGame();
    nanolaunchguard::StartLimit limit;
    limit.ms = std::max(limit.ms, static_cast<int64_t>(next.firstFrameTimeoutMs));
    limit.leaveRunning = next.port;
    setStartLimit(limit);
    return true;
}

void giveUp(const std::string& /*pkg*/) {
    nanolinux::gamepause::sendStageVerb(nanolinux::gamepause::stagePath(""), "close now");
}

void quit(const std::string& /*pkg*/) {
    nanolinux::gamepause::sendStageVerb(nanolinux::gamepause::stagePath(""), "close");
}

// The stage waits, not Nano (CU-CLOSE58-1): a program that must end itself is asked by `close now`, and the
// launch goes on until it has. closeForSwitch's `close keep` joins that close and answers once the game is
// gone, and at the home there is no home before the launch ends.
int cleanCloseMs(const std::string& /*pkg*/) { return 0; }

// The package names Nano launches by are Android's; on Linux the stage writes the launch's
// definition at the game's first frame (sys.thimsy.game.drawn, cleared between games) and the
// session the game's pid at its spawn (cleared between games). `pkg` is never what either holds.
bool startedDrawn(const std::string& /*pkg*/) {
    const std::string pid = android::base::GetProperty(::thimsy::padd::kGamePidKey, "");
    const std::string def = android::base::GetProperty(::thimsy::padd::kGameDefinitionKey, "");
    return !pid.empty() && !def.empty() && nanoseam::launchwatch::drawn() == def;
}

bool startedInFront(const std::string& /*pkg*/, const std::string& /*resolvedForeground*/) {
    const std::string started = startedDefinition();
    if (started.empty()) return false;
    return !android::base::GetProperty(::thimsy::padd::kGamePidKey, "").empty() &&
           android::base::GetProperty(::thimsy::padd::kGameDefinitionKey, "") == started;
}

nanolaunchguard::StartLimit startLimit() {
    std::lock_guard<std::mutex> lock(gMu);
    return gLimit;
}

}  // namespace overlaylaunch
}  // namespace nanoseam
