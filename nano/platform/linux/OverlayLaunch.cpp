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

#include <string>

#include <log/log.h>

#include "GamePause.h"
#include "Launcher.h"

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

long long nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

}  // namespace

Closed closeForSwitch(std::string* why) {
    const std::string path = nanolinux::gamepause::stagePath("");
    std::string reply;
    if (!stageRequest(path, "close keep", &reply)) {
        if (why) *why = "no stage";
        ALOGW("overlay launch: close keep not sent to %s", path.c_str());
        return Closed::Refused;
    }
    if (reply.compare(0, 5, "error") == 0) {
        if (why) *why = reply.size() > 6 ? reply.substr(6) : reply;
        return Closed::Refused;
    }
    const long long until = nowMs() + 8000;
    int failures = 0;
    while (nowMs() < until) {
        std::string status;
        if (stageRequest(path, "status", &status)) {
            failures = 0;
            if (status.find("state=between") != std::string::npos) return Closed::Gone;
            if (status.find("state=gone") != std::string::npos) return Closed::Ended;
        } else if (++failures >= 3) {
            return Closed::Ended;  // the stage finished instead
        }
        usleep(100000);
    }
    if (why) *why = "the game did not close in 8 s";
    return Closed::Ended;
}

bool start(const std::string& /*pkg*/, const std::string& /*amCmd*/, std::string* why) {
    return nanolinux::launcher::switchFromHandshake(why);
}

void giveUp(const std::string& /*pkg*/) {
    nanolinux::gamepause::sendStageVerb(nanolinux::gamepause::stagePath(""), "close now");
}

}  // namespace overlaylaunch
}  // namespace nanoseam
