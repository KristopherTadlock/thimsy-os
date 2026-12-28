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

// The Linux game pause (GamePause.h): the stage's `pause` and `resume` verbs, and the hook's gate.

#define LOG_TAG "ThimsyPause"

#include "GamePause.h"

#include <stdio.h>

#include <cutils/properties.h>

#include "NanoJson.h"
#include "NanoOrientToken.h"  // orienttoken::gameTurn (parity item 20)
#include "PanelTurn.h"        // programRotation
#include "display/AccelKey.h"

#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <utility>

#include <log/log.h>

namespace nanolinux {
namespace gamepause {

std::string stagePath(const std::string& configured) {
    if (!configured.empty()) return configured;
    const char* env = getenv(kStageEnv);
    return (env && *env) ? std::string(env) : std::string(kDefaultStagePath);
}

int closeKeepWaitMs(const std::string& status) {
    constexpr int kLeastMs = 8000, kMostMs = 65000;   // the longest grace a definition may ask, 60 s
    const size_t at = status.find(" close_ms=");
    if (at == std::string::npos) return kLeastMs;
    int ms = 0;
    for (size_t i = at + 10; i < status.size() && status[i] >= '0' && status[i] <= '9' && ms < kMostMs; i++)
        ms = ms * 10 + (status[i] - '0');
    return std::min(std::max(ms + 2000, kLeastMs), kMostMs);
}

namespace {
std::atomic<void (*)(bool)> gKeepPicture{nullptr};
}  // namespace

void setKeepPicture(void (*tell)(bool)) { gKeepPicture.store(tell); }

void keepPicture(bool keep) {
    if (void (*tell)(bool) = gKeepPicture.load()) tell(keep);
}

LinuxGamePause::LinuxGamePause(Options options)
    : stagePath_(stagePath(options.stagePath)),
      keepRunning_(std::move(options.keepRunning)),
      gate_(std::move(options.gate)) {}

bool sendStageVerb(const std::string& path, const char* verb, bool logFailure) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (verb == nullptr || path.empty() || path.size() >= sizeof addr.sun_path) {
        ALOGW("game pause: stage socket path too long or empty: %s", path.c_str());
        return false;
    }
    memcpy(addr.sun_path, path.data(), path.size());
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
    if (!ok && logFailure) {
        if (e == EAGAIN || e == EWOULDBLOCK)
            ALOGW("game pause: the stage at %s is busy; `%s` dropped", path.c_str(), verb);
        else
            ALOGI("game pause: `%s` not sent to %s (%s)", verb, path.c_str(), strerror(e));
    }
    return ok;
}

namespace {

long long monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// How often a full backlog is tried again, and the longest answer taken (`status` is one packet of
// about 200 bytes, more with a long ROM path).
constexpr int kConnectRetryMs = 10;
constexpr size_t kMaxAnswer = 1024;
// How long a `resume` is tried again while the stage is busy: the menu has just closed, so a short wait is
// better than a game left frozen until the next one.
constexpr int kResumeTryMs = 100;

bool gameClosing() {
    char closing[PROPERTY_VALUE_MAX] = {};
    property_get(kClosingKey, closing, "");
    return strcmp(closing, "1") == 0;
}

}  // namespace

bool requestStageVerb(const std::string& path, const char* verb, int timeoutMs, std::string* reply,
                      bool* late) {
    if (late) *late = false;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (verb == nullptr || path.empty() || path.size() >= sizeof addr.sun_path) {
        ALOGW("game pause: stage socket path too long or empty: %s", path.c_str());
        return false;
    }
    memcpy(addr.sun_path, path.data(), path.size());
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    // One deadline for the whole call: a full backlog (the stage busy for a moment) and the answer share it.
    const long long until = monotonicMs() + timeoutMs;
    bool ok = false;
    for (;;) {
        ok = connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) == 0;
        if (ok || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) break;
        const long long left = until - monotonicMs();
        if (left <= 0) {
            errno = EAGAIN;
            break;
        }
        poll(nullptr, 0, static_cast<int>(std::min<long long>(left, kConnectRetryMs)));
    }
    if (ok) {
        const size_t len = strlen(verb);
        ok = ::send(fd, verb, len, MSG_NOSIGNAL | MSG_DONTWAIT) == static_cast<ssize_t>(len);
    }
    if (!ok) {
        ALOGI("game pause: `%s` not sent to %s (%s)", verb, path.c_str(), strerror(errno));
        close(fd);
        return false;
    }
    struct pollfd p;
    p.fd = fd;
    p.events = POLLIN;
    p.revents = 0;
    int r;
    do {
        r = poll(&p, 1, static_cast<int>(std::max<long long>(until - monotonicMs(), 0)));
    } while (r < 0 && errno == EINTR);
    char buf[kMaxAnswer];
    const ssize_t n = r > 0 ? recv(fd, buf, sizeof buf, MSG_DONTWAIT) : -1;
    close(fd);
    if (n <= 0) {
        ALOGW("game pause: the stage did not answer `%s` within %d ms", verb, timeoutMs);
        if (late) *late = r == 0;   // else it closed the connection: refused, or it has gone
        return false;
    }
    if (reply) reply->assign(buf, static_cast<size_t>(n));
    return true;
}

void LinuxGamePause::gate(bool on) {
    const char* verb = on ? "pause on" : "pause off";
    if (!gate_) {
        ALOGI("game pause: no hook connection; `%s` not sent", verb);
        return;
    }
    if (!gate_(on)) ALOGW("game pause: `%s` not sent to the hook", verb);
}

void LinuxGamePause::setGate(Gate gate) {
    std::lock_guard<std::mutex> lock(mu_);
    gate_ = std::move(gate);
}

void LinuxGamePause::setVerbSender(VerbSender sender) {
    std::lock_guard<std::mutex> lock(mu_);
    verbSender_ = std::move(sender);
}

// Parity item 20, section 6: turn the running program as the overlay hides. launch.json says how
// it was launched (its rotation, rotation_mode, sdl_program, close); the new launch rotation is
// the panel's plus the token's turn, counter-clockwise as launch.json has it (PanelTurn.h).
// RetroArch turns itself (THIMSY_ROTATION through the stage's
// `ra` verb), Thimsy's SDL turns itself (`rotation <deg>` on overlay.sock, read at its next swap; for a
// Vulkan window, whose turn is the plane hook's, the hook takes the same line, CU-TURN-7),
// and a program that only took its turn at launch is turned by the hook's copy (`turn <delta>`,
// the per-frame GPU work Q9 accepts for those programs until their next launch).
bool LinuxGamePause::turnLive(const std::string& token) {
    const char* path = getenv("THIMSY_LAUNCH_JSON");
    std::string content;
    if (FILE* f = fopen(path && *path ? path : "/run/thimsy/launch.json", "re")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) content.append(buf, n);
        fclose(f);
    }
    android::njson::Value root;
    if (!android::njson::parse(content, &root) || !root.isObject()) {
        ALOGW("live turn: no launch.json to read; the next launch turns");
        return false;
    }
    auto str = [&root](const char* key) {
        const android::njson::Value* v = root.find(key);
        return v && v->isString() ? v->str : std::string();
    };
    if (!str("output").empty()) return false;  // a monitor is never turned
    const android::njson::Value* rot = root.find("rotation");
    const int launch = rot && rot->type == android::njson::Type::Number ? (int)rot->num : 0;
    char pb[PROPERTY_VALUE_MAX] = {};
    property_get("ro.thimsy.device.panel.rotation", pb, "0");
    const int panel = atoi(pb);
    property_get(display::kAccelTurnKey, pb, "");   // what a token of "auto" turns by
    const int now = programRotation(android::orienttoken::gameTurn(panel, token, atoi(pb)));
    VerbSender sender;
    {
        std::lock_guard<std::mutex> lock(mu_);
        sender = verbSender_;
    }
    if (str("close") == "retroarch") {
        const std::string verb = "ra THIMSY_ROTATION " + std::to_string(now / 90);
        const bool ok = send(verb.c_str());
        // RetroArch turns its picture in its own last pass; the hook's global shader follows the
        // new turn from the same `rotation` line Thimsy's SDL reads (RetroArch links no SDL).
        const bool told = ok && sender && sender("rotation " + std::to_string(now));
        ALOGI("live turn: RetroArch rotation %d (%s; the hook %s)", now, ok ? "sent" : "not sent",
              told ? "told" : "not told");
        return ok;
    }
    if (!sender) {
        ALOGW("live turn: no hook connection; the next launch turns");
        return false;
    }
    const std::string line = (str("rotation_mode") == "sdl" && str("sdl_program") == "1")
                                     ? "rotation " + std::to_string(now)
                                     : "turn " + std::to_string((now - launch + 360) % 360);
    const bool ok = sender(line);
    ALOGI("live turn: `%s` (%s)", line.c_str(), ok ? "sent" : "not sent");
    return ok;
}

void LinuxGamePause::pause(const std::string& package, unsigned /*reasons*/) {
    std::lock_guard<std::mutex> lock(mu_);
    if (paused_) return;   // one pause for any set of reasons
    // Asked to end, the game must run to save: behind the gate, or toggled into its pause, it would sit
    // there until the stage's ladder kills it.
    if (gameClosing()) {
        ALOGI("game pause: %s is closing; it is not held, so it can save", package.c_str());
        return;
    }
    paused_ = send("pause");
    if (!paused_) {
        ALOGW("game pause: %s is not held; it keeps running under the menu", package.c_str());
        return;
    }
    package_ = package;
    gate(true);
    if (gameClosing()) {
        // The close began between the check above and the gate: let the game go again.
        gate(false);
        paused_ = false;
        package_.clear();
        ALOGI("game pause: %s began to close; let go, so it can save", package.c_str());
        return;
    }
    ALOGI("game pause: the stage holds %s (reason menu), gate closed", package.c_str());
}

void LinuxGamePause::resume() {
    std::lock_guard<std::mutex> lock(mu_);
    resumeLocked();
}

void LinuxGamePause::resumeLocked() {
    if (!paused_) return;
    gate(false);       // first: a gated game would not read RetroArch's PAUSE_TOGGLE
    bool sent = send("resume");
    for (int waited = 0; !sent && waited < kResumeTryMs; waited += kConnectRetryMs) {
        poll(nullptr, 0, kConnectRetryMs);
        sent = sendStageVerb(stagePath_, "resume", /*logFailure=*/false);
    }
    if (!sent) {
        // The stage never took it (busy, gone): the game is still held, so
        // keep the hold -- and the gate closed -- for a later retry, as a
        // dropped `pause` keeps the game unheld. Clearing here would leave
        // a frozen game nothing thinks it holds.
        gate(true);
        ALOGW("game pause: %s is not resumed; it stays held, and the next hide tries again", package_.c_str());
        return;
    }
    paused_ = false;
    package_.clear();
}

void LinuxGamePause::resumeTarget(const std::string& package) {
    // Check and resume under one lock: releasing it between them would let
    // another thread resume this game and pause a different one, which
    // this call would then thaw -- the thing resumeTarget exists to prevent.
    std::lock_guard<std::mutex> lock(mu_);
    if (!paused_ || package_ != package) return;   // not this game: leave it
    resumeLocked();
}

bool LinuxGamePause::held(const std::string& package) {
    std::lock_guard<std::mutex> lock(mu_);
    return paused_ && package_ == package;
}

void LinuxGamePause::abandon(bool) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!paused_) return;
    gate(false);       // the exit key, QUIT or SIGTERM must reach the game; no `resume` (GamePause.h)
    paused_ = false;
    package_.clear();  // the stage drops reason `menu` with the game's `close`; an abandon(false) after
                       // stopping finds nothing left
}

void LinuxGamePause::closeGame(const std::string& package) {
    // Close Game / Close App closes at once (OA-80): the stage's `close now` kills the game's cgroup
    // with no QUIT, Esc or SIGTERM, so it does not save, as nano-144's terminate does. Not the ladder
    // (`close`), which the other exits keep. The stage drops reason `menu` with the game. Flycast alone is
    // asked to end itself and waited for there (launch.json's close_clean, CU-CLOSE58-1): stopping() has
    // lifted the gate, so it can.
    if (!send("close now")) {
        ALOGW("game pause: `close now` of %s not sent to the stage", package.c_str());
        return;
    }
    ALOGI("game pause: the stage closes %s now (close now)", package.c_str());
    std::lock_guard<std::mutex> lock(mu_);
    if (package_ == package) {
        paused_ = false;
        package_.clear();
    }
}

bool LinuxGamePause::park() {
    // Only where the image keeps apps (the marker, and not a low-memory device): elsewhere every way
    // home closes the app, as before (parity item 19, section 1).
    if (!keepRunning_ || !keepRunning_()) return false;
    std::string reply;
    if (!requestStageVerb(stagePath_, "park", kParkAnswerMs, &reply)) return false;
    while (!reply.empty() && (reply.back() == '\n' || reply.back() == '\r')) reply.pop_back();
    if (reply != "ok") {
        ALOGW("game pause: the stage did not park the game (%s); going home closes it", reply.c_str());
        return false;
    }
    ALOGI("game pause: the game is frozen behind the home (park)");
    return true;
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
