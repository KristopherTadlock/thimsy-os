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

// The firmware's nanoplat::GamePause (NanoPlatform.h; W28-android-pause, OA-69 Q4, OA-71, OA-72):
// the game pauses while the Quick Menu or the button map is over it. The driver comes from the
// game's hotkey profile, {"pause": {"driver": ..., "fallback": ...}} (HOTKEYS.md), and its rules are
// NanoOverlayPause.h's:
//   lifecycle      ShaderControl's transparent NanoPauseActivity (singleInstance, its own task) is
//                  started in front of the game, which gets onPause and loses focus and pauses itself,
//                  audio included; the game's process stays responsive to binder. Undone by starting
//                  it again with the "finish" extra. Its own watchdog finishes it 60 s after the last
//                  start, so the worker starts it again every 30 s while it holds the game. This is
//                  the path pspClockFreezeApp used, now shared by the clock and the menu.
//   retroarch_cmd  GET_STATUS on RetroArch's command port (127.0.0.1:55355, network_cmd_enable), and
//                  PAUSE_TOGGLE only when it answers PLAYING; toggled back only if Nano toggled it and
//                  it is still PAUSED. RetroArch keeps its focus, and a game the player paused stays
//                  paused. No answer (the port is off, as Thimsy ships it): the fallback.
//   sigstop        SIGSTOP of the package's processes, recorded first in NanoMenuOverlay.cpp's frozen
//                  marker so its SIGTERM handler and its start-up pass continue them. Opt-in only.
//   none           nothing: the game runs under the menu.
// Requests run in order on one worker thread, so the render thread never waits on `am`, and a pause
// still being sent can never land after the resume that followed it. The worker's own fields (the
// package, the driver, what it did) are touched by the worker alone. The platform is never
// destroyed (NanoPlatform.h), so the detached worker may keep `this`.

#define LOG_TAG "GammaOSNano"

#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <utils/Log.h>
#include <utils/SystemClock.h>

#include "GamePause.h"
#include "NanoHotkeys.h"
#include "NanoJson.h"
#include "NanoMenu.h"   // nanoThreadNormalPriority
#include "NanoOverlayPause.h"
#include "NanoPlatform.h"

namespace android {
namespace {

using overlaypause::Choice;
using overlaypause::Driver;
using overlaypause::RaStatus;
using overlaypause::Undo;

constexpr const char* kPauseActivity = "com.gammaos.shadercontrol/.NanoPauseActivity";
// What the worker holds, "<driver> <toggled> <package>", written before it acts, so a later overlay
// process undoes it (recover()) if this one dies while it holds the game.
constexpr const char* kPausedMarker = "/data/local/tmp/.nano_overlay_paused";
// NanoMenuOverlay.cpp's record of SIGSTOPped pids (kOverlayFrozenMarker), one per line: its SIGTERM
// handler and overlayInitLayer continue every pid in it.
constexpr const char* kFrozenMarker = "/data/local/tmp/.nano_overlay_frozen";
constexpr uint16_t kRetroArchPort = 55355;
constexpr int kRetroArchReplyMs = 200;
constexpr int kRearmMs = 30000;      // half of NanoPauseActivity's 60 s watchdog
constexpr int kFrontWaitMs = 1500;   // the game back in front after the finish, before its exit key
constexpr int kGoneWaitMs = 3000;    // the closing game's processes ending, before the finish
constexpr int kAbandonWaitMs = kGoneWaitMs + 3000;   // and the am calls around it

// A profile's package entry: exact, or a prefix ending in '*' (gammapad's rule, as the button map's).
bool packageMatches(const std::string& entry, const std::string& pkg) {
    if (!entry.empty() && entry.back() == '*') return pkg.compare(0, entry.size() - 1, entry, 0, entry.size() - 1) == 0;
    return !entry.empty() && entry == pkg;
}

Choice choiceOf(const njson::Value& profile) {
    const njson::Value* p = profile.find("pause");
    if (!p || !p->isObject()) return Choice();
    return overlaypause::choiceFrom(p->getString("driver"), p->getString("fallback"));
}

// The driver of the profile whose packages name `pkg`; the "*" profile's (fallback.json) otherwise.
Choice choiceFor(const std::string& pkg) {
    const std::vector<nanohotkeys::Profile> profiles = nanohotkeys::loadProfiles();
    const njson::Value* any = nullptr;
    for (const auto& p : profiles) {
        for (const auto& e : p.packages) {
            if (e == "*") {
                any = &p.json;
                continue;
            }
            if (packageMatches(e, pkg)) return choiceOf(p.json);
        }
    }
    return any ? choiceOf(*any) : Choice();
}

// Every process of the package: its main process (cmdline is the package) and its named ones
// ("<package>:<name>"). Nano runs as root, so /proc shows them all.
std::set<int> pidsOf(const std::string& pkg) {
    std::set<int> pids;
    if (pkg.empty()) return pids;
    DIR* d = opendir("/proc");
    if (!d) return pids;
    while (dirent* e = readdir(d)) {
        char* end = nullptr;
        const long pid = strtol(e->d_name, &end, 10);
        if (pid <= 1 || end == e->d_name || *end != '\0') continue;
        char path[64];
        snprintf(path, sizeof(path), "/proc/%ld/cmdline", pid);
        const int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        char buf[256];
        const ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n <= 0) continue;
        buf[n] = '\0';   // the first argument ends at its NUL
        if (strlen(buf) >= pkg.size() && strncmp(buf, pkg.c_str(), pkg.size()) == 0 &&
            (buf[pkg.size()] == '\0' || buf[pkg.size()] == ':'))
            pids.insert(static_cast<int>(pid));
    }
    closedir(d);
    return pids;
}

void waitGone(const std::string& pkg, int ms) {
    const int64_t until = uptimeMillis() + ms;
    while (!pidsOf(pkg).empty() && uptimeMillis() < until) usleep(50000);
}

// The first line of a shell command's output, trimmed.
std::string firstLine(const char* cmd) {
    std::string out;
    FILE* f = popen(cmd, "r");
    if (!f) return out;
    char line[512];
    if (fgets(line, sizeof(line), f)) out = line;
    while (fgets(line, sizeof(line), f)) {}   // read to the end so the pipe never breaks
    pclose(f);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    return out;
}

// Waits until ActivityManager reports the package's activity resumed again (it has focus, so an
// exit key reaches it, and the next app starts over it rather than over the pause activity), up to
// `ms`.
void waitInFront(const std::string& pkg, int ms) {
    const std::string needle = " " + pkg + "/";
    const int64_t until = uptimeMillis() + ms;
    for (;;) {
        const std::string top = firstLine("dumpsys activity activities 2>/dev/null | grep -m1 ResumedActivity");
        if (top.find(needle) != std::string::npos) return;
        if (uptimeMillis() >= until) {
            ALOGW("pause: %s not back in front after %d ms; going on anyway", pkg.c_str(), ms);
            return;
        }
        usleep(100000);
    }
}

bool startPauseActivity(bool finish) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "am start --user 0 -n %s --activity-no-animation%s >/dev/null 2>&1",
             kPauseActivity, finish ? " --ez finish true" : "");
    const int rc = system(cmd);
    return rc != -1 && WIFEXITED(rc) && WEXITSTATUS(rc) == 0;
}

bool pauseActivityRunning() {
    return atoi(firstLine("dumpsys activity activities 2>/dev/null | grep -c NanoPauseActivity").c_str()) > 0;
}

int retroArchSocket() {
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(kRetroArchPort);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

bool retroArchSend(const char* command) {
    const int fd = retroArchSocket();
    if (fd < 0) return false;
    const size_t len = strlen(command);
    const ssize_t n = send(fd, command, len, 0);
    close(fd);
    return n == static_cast<ssize_t>(len);
}

// RetroArch's answer to GET_STATUS, sent back to the asking socket. A closed port answers with
// ECONNREFUSED on loopback, so "no answer" is quick there.
RaStatus retroArchStatus() {
    const int fd = retroArchSocket();
    if (fd < 0) return RaStatus::kNoAnswer;
    static const char kAsk[] = "GET_STATUS";
    RaStatus s = RaStatus::kNoAnswer;
    if (send(fd, kAsk, sizeof(kAsk) - 1, 0) == static_cast<ssize_t>(sizeof(kAsk) - 1)) {
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, kRetroArchReplyMs) == 1 && (p.revents & POLLIN)) {
            char buf[512];
            const ssize_t n = recv(fd, buf, sizeof(buf) - 1, 0);
            if (n > 0) {
                buf[n] = '\0';
                s = overlaypause::parseRaStatus(buf);
            }
        }
    }
    close(fd);
    return s;
}

void writeFile(const char* path, const std::string& text) {
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        ALOGW("pause: cannot write %s", path);
        return;
    }
    (void)!write(fd, text.data(), text.size());
    close(fd);
}

class FirmwareGamePause : public nanoplat::GamePause {
 public:
    void pause(const std::string& package) override { post(Request{Kind::kPause, package, false, false}); }
    void resume() override { post(Request{Kind::kResume, std::string(), false, false}); }
    void abandon(bool exitKey) override { postAndWait(Request{Kind::kAbandon, std::string(), exitKey, false}); }
    void resumeKept() override { postAndWait(Request{Kind::kAbandon, std::string(), false, true}); }
    void recover() override { post(Request{Kind::kRecover, std::string(), false, false}); }

 private:
    enum class Kind { kPause, kResume, kAbandon, kRecover };
    struct Request {
        Kind kind;
        std::string package;
        bool exitKey;
        bool keptRunning;   // kAbandon from resumeKept: the game stays, so its pause is undone
    };

    // abandon and resumeKept: block until the worker has carried the request out (bounded).
    void postAndWait(Request r) {
        const uint64_t ticket = post(std::move(r));
        std::unique_lock<std::mutex> lk(mu_);
        if (!cv_.wait_for(lk, std::chrono::milliseconds(kAbandonWaitMs), [&] { return done_ >= ticket; }))
            ALOGW("pause: abandon still running after %d ms", kAbandonWaitMs);
    }

    uint64_t post(Request r) {
        std::lock_guard<std::mutex> lk(mu_);
        queue_.push_back(std::move(r));
        const uint64_t ticket = ++posted_;
        cv_.notify_all();
        if (!worker_) {
            worker_ = true;
            std::thread([this] { run(); }).detach();
        }
        return ticket;
    }

    void run() {
        // Started from the render thread (SCHED_FIFO): not the policy for `am` and its children.
        nanoThreadNormalPriority();
        std::unique_lock<std::mutex> lk(mu_);
        for (;;) {
            if (queue_.empty()) {
                if (held_ && driver_ == Driver::kLifecycle) {
                    if (!cv_.wait_for(lk, std::chrono::milliseconds(kRearmMs), [this] { return !queue_.empty(); })) {
                        lk.unlock();
                        startPauseActivity(false);   // re-arms its watchdog; it is already in front
                        lk.lock();
                        continue;
                    }
                } else {
                    cv_.wait(lk, [this] { return !queue_.empty(); });
                }
            }
            Request r = std::move(queue_.front());
            queue_.pop_front();
            uint64_t handled = 1;
            // A pause with its resume right behind it, the menu opened and closed before the first
            // reached the game: neither needs to run.
            const bool skip = r.kind == Kind::kPause && !held_ && !queue_.empty() && queue_.front().kind == Kind::kResume;
            if (skip) {
                queue_.pop_front();
                handled = 2;
            }
            lk.unlock();
            if (!skip) handle(r);
            lk.lock();
            done_ += handled;
            cv_.notify_all();
        }
    }

    void handle(const Request& r) {
        switch (r.kind) {
        case Kind::kPause:
            take(r.package);
            break;
        case Kind::kResume:
            if (held_) {
                undo();
                ALOGI("pause: %s resumed (%s)", package_.c_str(), overlaypause::driverName(driver_));
                forget();
            }
            break;
        case Kind::kAbandon:
            if (held_) {
                leave(r.exitKey, r.keptRunning);
                if (r.keptRunning)
                    ALOGI("pause: %s resumed, kept running under the next app (%s)", package_.c_str(),
                          overlaypause::driverName(driver_));
                else
                    ALOGI("pause: %s left paused for its close (%s, exit key %d)", package_.c_str(),
                          overlaypause::driverName(driver_), r.exitKey ? 1 : 0);
                forget();
            }
            break;
        case Kind::kRecover:
            recoverFromMarker();
            break;
        }
    }

    void take(const std::string& pkg) {
        if (held_ || pkg.empty()) return;
        const Choice c = choiceFor(pkg);
        Driver d = c.first;
        if (!engage(d, pkg)) {
            ALOGW("pause: %s could not hold %s; %s instead", overlaypause::driverName(d), pkg.c_str(),
                  overlaypause::driverName(c.fallback));
            d = engage(c.fallback, pkg) ? c.fallback : Driver::kNone;
        }
        package_ = pkg;
        driver_ = d;
        held_ = d != Driver::kNone;
        ALOGI("pause: %s %s (%s)", pkg.c_str(), held_ ? "paused" : "left running", overlaypause::driverName(d));
    }

    // Takes hold of the game with `d`; false when that driver cannot (the caller tries the fallback).
    bool engage(Driver d, const std::string& pkg) {
        switch (d) {
        case Driver::kLifecycle:
            marker(d, false, pkg);   // before the start: a crash right after it is still undone
            if (startPauseActivity(false)) return true;
            unlink(kPausedMarker);
            return false;
        case Driver::kRetroArchCmd: {
            const RaStatus s = retroArchStatus();
            if (s == RaStatus::kNoAnswer) return false;
            toggled_ = false;
            if (overlaypause::raToggleAtPause(s)) {
                marker(d, true, pkg);
                toggled_ = retroArchSend("PAUSE_TOGGLE");
                if (!toggled_) unlink(kPausedMarker);
            } else {
                ALOGI("pause: RetroArch was not playing (%s); left as it is",
                      s == RaStatus::kPaused ? "paused" : "no content");
            }
            return true;
        }
        case Driver::kSigStop: {
            stopped_ = pidsOf(pkg);
            if (stopped_.empty()) return false;
            std::string pids;
            for (int pid : stopped_) pids += std::to_string(pid) + "\n";
            writeFile(kFrozenMarker, pids);   // before the signals, as overlaySignalPackage does
            for (int pid : stopped_) kill(pid, SIGSTOP);
            return true;
        }
        case Driver::kNone:
            return true;
        }
        return false;
    }

    // Undoes what engage did, as a menu close does.
    void undo() {
        switch (driver_) {
        case Driver::kLifecycle:
            startPauseActivity(true);
            break;
        case Driver::kRetroArchCmd:
            if (toggled_ && overlaypause::raToggleAtResume(true, retroArchStatus())) retroArchSend("PAUSE_TOGGLE");
            break;
        case Driver::kSigStop:
            for (int pid : stopped_) kill(pid, SIGCONT);
            unlink(kFrozenMarker);
            break;
        case Driver::kNone:
            break;
        }
    }

    // The game is closing: never resumed as a menu close resumes it; or it is kept running under the
    // next app, and resumed as a menu close resumes it (NanoOverlayPause.h abandonUndo).
    void leave(bool exitKey, bool keptRunning) {
        switch (overlaypause::abandonUndo(driver_, exitKey, keptRunning)) {
        case Undo::kNothing:
            break;
        case Undo::kBeforeExitKey:
            undo();
            if (driver_ == Driver::kLifecycle) waitInFront(package_, kFrontWaitMs);
            break;
        case Undo::kAfterGameGone:
            waitGone(package_, kGoneWaitMs);
            undo();
            break;
        case Undo::kResume:
            undo();   // RetroArch's PAUSE_TOGGLE back too: it keeps running, not paused by Nano
            if (driver_ == Driver::kLifecycle) waitInFront(package_, kFrontWaitMs);
            break;
        }
    }

    void forget() {
        held_ = false;
        toggled_ = false;
        stopped_.clear();
        driver_ = Driver::kNone;
        package_.clear();
        unlink(kPausedMarker);
    }

    void marker(Driver d, bool toggled, const std::string& pkg) {
        writeFile(kPausedMarker, std::string(overlaypause::driverName(d)) + (toggled ? " 1 " : " 0 ") + pkg + "\n");
    }

    // A pause an earlier overlay process left: the activity still in front, or RetroArch still
    // toggled. (Stopped pids are NanoMenuOverlay.cpp's frozen marker, continued before this runs.)
    void recoverFromMarker() {
        FILE* f = fopen(kPausedMarker, "re");
        if (!f) return;
        char driver[32] = {}, pkg[256] = {};
        int toggled = 0;
        const int got = fscanf(f, "%31s %d %255s", driver, &toggled, pkg);
        fclose(f);
        unlink(kPausedMarker);
        if (got < 2) return;
        const Driver d = overlaypause::driverFromName(driver, Driver::kNone);
        ALOGW("pause: undoing the %s pause of %s an earlier overlay left", driver, got == 3 ? pkg : "?");
        if (d == Driver::kLifecycle && pauseActivityRunning()) {
            startPauseActivity(true);
        } else if (d == Driver::kRetroArchCmd && toggled &&
                   overlaypause::raToggleAtResume(true, retroArchStatus())) {
            retroArchSend("PAUSE_TOGGLE");
        }
    }

    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Request> queue_;   // guarded by mu_
    uint64_t posted_ = 0;         // guarded by mu_
    uint64_t done_ = 0;           // guarded by mu_
    bool worker_ = false;         // guarded by mu_
    // The worker thread's alone.
    bool held_ = false;
    Driver driver_ = Driver::kNone;
    std::string package_;
    bool toggled_ = false;        // retroarch_cmd: Nano sent PAUSE_TOGGLE
    std::set<int> stopped_;       // sigstop: the pids it stopped
};

}  // namespace
}  // namespace android

std::unique_ptr<nanoplat::GamePause> nanofirmware::createGamePause() {
    return std::unique_ptr<nanoplat::GamePause>(new android::FirmwareGamePause);
}
