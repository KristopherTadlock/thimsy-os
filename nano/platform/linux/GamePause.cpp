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

// The Linux game pause (GamePause.h): the stage's `pause` and `resume` verbs.

#define LOG_TAG "ThimsyPause"

#include "GamePause.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <utility>

#include <log/log.h>

namespace nanolinux {
namespace gamepause {

namespace {

std::string stagePathFor(const Options& options) {
    if (!options.stagePath.empty()) return options.stagePath;
    const char* env = getenv(kStageEnv);
    return (env && *env) ? std::string(env) : std::string(kDefaultStagePath);
}

}  // namespace

LinuxGamePause::LinuxGamePause(Options options) : stagePath_(stagePathFor(options)) {}

bool LinuxGamePause::send(const char* verb) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (stagePath_.empty() || stagePath_.size() >= sizeof addr.sun_path) {
        ALOGW("game pause: stage socket path too long: %s", stagePath_.c_str());
        return false;
    }
    memcpy(addr.sun_path, stagePath_.data(), stagePath_.size());
    // Non-blocking (NanoPlatform.h: the calls return at once): a local AF_UNIX connect either
    // completes at once or fails with EAGAIN when the stage's backlog is full, and a send with no
    // room fails with EAGAIN too. Either drops the request rather than stall the render thread.
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    bool ok = connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) == 0;
    if (ok) {
        const size_t len = strlen(verb);
        ok = ::send(fd, verb, len, MSG_NOSIGNAL | MSG_DONTWAIT) == static_cast<ssize_t>(len);
    }
    const int e = errno;
    close(fd);
    if (!ok) {
        if (e == EAGAIN || e == EWOULDBLOCK)
            ALOGW("game pause: the stage at %s is busy; `%s` dropped, the game keeps running", stagePath_.c_str(), verb);
        else
            ALOGI("game pause: `%s` not sent to %s (%s); the game keeps running", verb, stagePath_.c_str(), strerror(e));
    }
    return ok;
}

void LinuxGamePause::pause(const std::string& package) {
    std::lock_guard<std::mutex> lock(mu_);
    if (paused_) return;
    paused_ = send("pause");
    if (paused_) ALOGI("game pause: the stage holds %s (reason menu)", package.c_str());
}

void LinuxGamePause::resume() {
    std::lock_guard<std::mutex> lock(mu_);
    if (!paused_) return;
    send("resume");
    paused_ = false;
}

void LinuxGamePause::abandon(bool) {
    std::lock_guard<std::mutex> lock(mu_);
    paused_ = false;   // the stage drops reason `menu` with the game (GamePause.h)
}

bool LinuxGamePause::paused() const {
    std::lock_guard<std::mutex> lock(mu_);
    return paused_;
}

std::unique_ptr<LinuxGamePause> create(Options options) {
    return std::unique_ptr<LinuxGamePause>(new LinuxGamePause(std::move(options)));
}

}  // namespace gamepause
}  // namespace nanolinux
