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

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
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
#include "platform/seams/LaunchWatch.h"
#include "thimsy/padd_protocol.h"   // kGameDefinitionKey, kGamePidKey: the session's keys

namespace nanoseam {
namespace overlaylaunch {
namespace {

bool stageRequest(const std::string& path, const char* verb, std::string* reply) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof addr.sun_path) return false;
    memcpy(addr.sun_path, path.data(), path.size());
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    bool ok = connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) == 0;
    if (ok) {
        const size_t len = strlen(verb);
        ok = ::send(fd, verb, len, MSG_NOSIGNAL) == static_cast<ssize_t>(len);
    }
    if (ok && reply) {
        char buf[1024];
        const ssize_t n = recv(fd, buf, sizeof buf - 1, 0);
        if (n <= 0) {
            ok = false;
        } else {
            reply->assign(buf, static_cast<size_t>(n));
        }
    }
    close(fd);
    return ok;
}

// The definition the last switch started (start(), from the session's key once it answered `next`
// with ok): the game in front is that one once its pid is set. Cleared at each close.
std::mutex gMu;
std::string gStarted;

std::string startedDefinition() {
    std::lock_guard<std::mutex> lock(gMu);
    return gStarted;
}

void setStartedDefinition(const std::string& definition) {
    std::lock_guard<std::mutex> lock(gMu);
    gStarted = definition;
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
    if (!stageRequest(path, "close keep", &reply)) {
        if (why) *why = "no stage";
        ALOGW("overlay launch: close keep not sent to %s", path.c_str());
        return Closed::Refused;   // nothing was sent to the game: it stays held (the gate closed)
    }
    if (reply.compare(0, 5, "error") == 0) {
        if (why) *why = reply.size() > 6 ? reply.substr(6) : reply;
        return Closed::Refused;
    }
    // The stage took it and has written QUIT (RetroArch) or sent SIGTERM: a game held for the menu is
    // stopped at the hook's gate and would read neither, so the ladder would end in cgroup.kill with
    // no save. Open the gate now, with no `resume` (GamePause.h's stopping: RetroArch quits paused),
    // as Android's overlayCloseRunningApp lets the game through before its stop. The menu's hold
    // record was already let go (overlayGameRelease); the Gone branch's abandon(false) finds nothing.
    nanoplat::get().pause->stopping();
    // The wait follows the stage's own ladder: a program with a longer grace (Joey64's 15 s) is still
    // writing its saves after 8 s, and giving up then would drop the launch the user picked.
    const long long start = nowMs();
    int waitMs = nanolinux::gamepause::closeKeepWaitMs(std::string());
    int failures = 0;
    while (nowMs() - start < waitMs) {
        std::string status;
        if (stageRequest(path, "status", &status)) {
            failures = 0;
            waitMs = std::max(waitMs, nanolinux::gamepause::closeKeepWaitMs(status));
            if (status.find("state=between") != std::string::npos) return Closed::Gone;
            if (status.find("state=gone") != std::string::npos) return Closed::Ended;
        } else if (++failures >= 3) {
            return Closed::Ended;  // the stage finished instead
        }
        usleep(100000);
    }
    if (why) *why = "the game did not close in " + std::to_string(waitMs / 1000) + " s";
    return Closed::Ended;
}

bool start(const std::string& /*pkg*/, const std::string& /*amCmd*/, std::string* why, bool parkOld) {
    if (parkOld) setStartedDefinition("");   // no closeForSwitch came before
    if (!nanolinux::launcher::switchFromHandshake(why, parkOld)) return false;
    if (parkOld) {
        // The session has the next launch. The old app is parked, or closed by its ladder when the
        // stage cannot freeze it; either way the session starts the next one, and the stage ends this
        // process, so the switch's guard is let go here and not by the caller's wait.
        property_set("sys.gammaos.nano.killing", "0");
        if (!nanoplat::get().pause->park()) {
            ALOGW("overlay launch: the kept app could not be parked: it is closed");
            nanolinux::gamepause::sendStageVerb(nanolinux::gamepause::stagePath(""), "close");
        }
        return true;
    }
    // The session answered ok after the stage's spawn, with the new definition already written.
    setStartedDefinition(android::base::GetProperty(::thimsy::padd::kGameDefinitionKey, ""));
    return true;
}

void giveUp(const std::string& /*pkg*/) {
    nanolinux::gamepause::sendStageVerb(nanolinux::gamepause::stagePath(""), "close now");
}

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

}  // namespace overlaylaunch
}  // namespace nanoseam
