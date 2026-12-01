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
//                  it is still PAUSED (NanoRetroArchCmd.h). RetroArch keeps its focus, and a game the
//                  player paused stays paused. No answer (the port is off, as Thimsy ships it): the
//                  fallback.
//   sigstop        SIGSTOP of the package's processes, recorded first in NanoMenuOverlay.cpp's frozen
//                  marker so its SIGTERM handler and its start-up pass continue them. Opt-in only.
//   none           nothing: the game runs under the menu.
//
// Everything that needs no device is shared and host-tested (NanoOverlayPause.h,
// test/unit/NanoOverlayPause_test.cpp): the queue (PauseQueue: the skipped pause-then-resume, the
// tickets abandon and resumeKept wait on), the worker's state (PauseWorker: the driver then its
// fallback, what abandon undoes, when the 30 s re-arm runs), the profile lookup (choiceForPackage)
// and the respawn record (formatRecord, parseRecord, recoverAction). This file is the Drivers they
// call (am start, the UDP socket, /proc, kill and file I/O), plus the thread and its mutex.
//
// Requests run in order on one worker thread, so the render thread never waits on `am`, and a pause
// still being sent can never land after the resume that followed it. The PauseWorker and the driver
// fields below are touched by the worker alone. The platform is never destroyed (NanoPlatform.h), so
// the detached worker may keep `this`.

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
#include "NanoOverlayPause.h"
#include "NanoPlatform.h"
#include "NanoThreadPriority.h"

namespace android {
namespace {

using overlaypause::Choice;
using overlaypause::Driver;
using overlaypause::Kind;
using overlaypause::Outcome;
using overlaypause::PauseQueue;
using overlaypause::PauseRecord;
using overlaypause::PauseWorker;
using overlaypause::RaStatus;
using overlaypause::Recovery;
using overlaypause::Request;
using overlaypause::kPauseActivity;   // shared, so the overlay's foreground resolve never takes it for the game
// The respawn record (overlaypause::PauseRecord), written before the worker acts, so a later overlay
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

// The hotkey profiles' "pause" objects, for overlaypause::choiceForPackage.
std::vector<overlaypause::ProfilePause> pauseProfiles() {
    std::vector<overlaypause::ProfilePause> out;
    for (const auto& p : nanohotkeys::loadProfiles()) {
        overlaypause::ProfilePause pp;
        pp.packages = p.packages;
        const njson::Value* pause = p.json.find("pause");
        if (pause && pause->isObject()) {
            pp.driver = pause->getString("driver");
            pp.fallback = pause->getString("fallback");
        }
        out.push_back(std::move(pp));
    }
    return out;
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

// The whole of a small file (the first 4 KB at most); "" when it cannot be read.
std::string readFile(const char* path) {
    std::string out;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return out;
    char buf[512];
    ssize_t n;
    while (out.size() < 4096 && (n = read(fd, buf, sizeof(buf))) > 0) out.append(buf, static_cast<size_t>(n));
    close(fd);
    return out;
}

class FirmwareGamePause : public nanoplat::GamePause, private overlaypause::Drivers {
 public:
    FirmwareGamePause() : core_(*this) {}

    void pause(const std::string& package) override { post(request(Kind::kPause, package, false, false)); }
    void resume() override { post(request(Kind::kResume, std::string(), false, false)); }
    void abandon(bool exitKey) override { postAndWait(request(Kind::kAbandon, std::string(), exitKey, false)); }
    // A force-stop is a hard kill: nothing to let through first; abandon(false) after it clears the pause.
    void stopping() override {}
    void resumeKept() override { postAndWait(request(Kind::kAbandon, std::string(), false, true)); }
    void recover() override { post(request(Kind::kRecover, std::string(), false, false)); }

 private:
    static Request request(Kind kind, const std::string& package, bool exitKey, bool keptRunning) {
        Request r;
        r.kind = kind;
        r.package = package;
        r.exitKey = exitKey;
        r.keptRunning = keptRunning;
        return r;
    }

    // abandon and resumeKept: block until the worker has carried the request out (bounded).
    void postAndWait(Request r) {
        const uint64_t ticket = post(std::move(r));
        std::unique_lock<std::mutex> lk(mu_);
        if (!cv_.wait_for(lk, std::chrono::milliseconds(kAbandonWaitMs), [&] { return queue_.done(ticket); }))
            ALOGW("pause: abandon still running after %d ms", kAbandonWaitMs);
    }

    uint64_t post(Request r) {
        std::lock_guard<std::mutex> lk(mu_);
        const uint64_t ticket = queue_.post(std::move(r));
        cv_.notify_all();
        if (!started_) {
            started_ = true;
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
                if (core_.rearmDue()) {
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
            const PauseQueue::Next next = queue_.take(core_.held());
            lk.unlock();
            if (next.run) report(core_.handle(next.request));
            lk.lock();
            queue_.finish(next);
            cv_.notify_all();
        }
    }

    static void report(const Outcome& o) {
        const char* d = overlaypause::driverName(o.driver);
        if (o.fellBack)
            ALOGW("pause: %s could not hold %s; %s instead", overlaypause::driverName(o.tried), o.package.c_str(), d);
        switch (o.what) {
        case Outcome::kNothing:
        case Outcome::kRecovered:
            break;
        case Outcome::kPaused:
            ALOGI("pause: %s paused (%s)", o.package.c_str(), d);
            break;
        case Outcome::kLeftRunning:
            ALOGI("pause: %s left running (%s)", o.package.c_str(), d);
            break;
        case Outcome::kResumed:
            ALOGI("pause: %s resumed (%s)", o.package.c_str(), d);
            break;
        case Outcome::kLeftForClose:
            ALOGI("pause: %s left paused for its close (%s, exit key %d)", o.package.c_str(), d, o.exitKey ? 1 : 0);
            break;
        case Outcome::kResumedKept:
            ALOGI("pause: %s resumed, kept running under the next app (%s)", o.package.c_str(), d);
            break;
        }
    }

    // ---- overlaypause::Drivers, called by core_ on the worker thread ----

    Choice choiceFor(const std::string& pkg) override { return overlaypause::choiceForPackage(pauseProfiles(), pkg); }

    bool engage(Driver d, const std::string& pkg) override {
        switch (d) {
        case Driver::kLifecycle:
            record(d, false, pkg);   // before the start: a crash right after it is still undone
            if (startPauseActivity(false)) return true;
            unlink(kPausedMarker);
            return false;
        case Driver::kRetroArchCmd: {
            const RaStatus s = retroArchStatus();
            if (s == RaStatus::kNoAnswer) return false;
            toggled_ = false;
            if (overlaypause::raToggleAtPause(s)) {
                record(d, true, pkg);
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

    void undo(Driver d) override {
        switch (d) {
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

    // Until ActivityManager reports the package's activity resumed again (it has focus, so an exit
    // key reaches it, and the next app starts over it rather than over the pause activity).
    void waitInFront(const std::string& pkg) override {
        const std::string needle = " " + pkg + "/";
        const int64_t until = uptimeMillis() + kFrontWaitMs;
        for (;;) {
            const std::string top = firstLine("dumpsys activity activities 2>/dev/null | grep -m1 ResumedActivity");
            if (top.find(needle) != std::string::npos) return;
            if (uptimeMillis() >= until) {
                ALOGW("pause: %s not back in front after %d ms; going on anyway", pkg.c_str(), kFrontWaitMs);
                return;
            }
            usleep(100000);
        }
    }

    void waitGone(const std::string& pkg) override {
        const int64_t until = uptimeMillis() + kGoneWaitMs;
        while (!pidsOf(pkg).empty() && uptimeMillis() < until) usleep(50000);
    }

    void forget() override {
        toggled_ = false;
        stopped_.clear();
        unlink(kPausedMarker);
    }

    // A pause an earlier overlay process left: the activity still in front, or RetroArch still
    // toggled (overlaypause::recoverAction).
    void recoverRecord() override {
        const std::string text = readFile(kPausedMarker);
        unlink(kPausedMarker);
        PauseRecord r;
        if (text.empty() || !overlaypause::parseRecord(text, &r)) return;
        ALOGW("pause: undoing the %s pause of %s an earlier overlay left", overlaypause::driverName(r.driver),
              r.package.empty() ? "?" : r.package.c_str());
        switch (overlaypause::recoverAction(r, pauseActivityRunning, retroArchStatus)) {
        case Recovery::kNothing:
            break;
        case Recovery::kFinishActivity:
            startPauseActivity(true);
            break;
        case Recovery::kToggleBack:
            retroArchSend("PAUSE_TOGGLE");
            break;
        }
    }

    void record(Driver d, bool toggled, const std::string& pkg) {
        PauseRecord r;
        r.driver = d;
        r.toggled = toggled;
        r.package = pkg;
        writeFile(kPausedMarker, overlaypause::formatRecord(r));
    }

    std::mutex mu_;
    std::condition_variable cv_;
    PauseQueue queue_;            // guarded by mu_
    bool started_ = false;        // guarded by mu_: the worker thread runs
    // The worker thread's alone (it reads core_.held() under mu_ for queue_.take).
    PauseWorker core_;
    bool toggled_ = false;        // retroarch_cmd: Nano sent PAUSE_TOGGLE
    std::set<int> stopped_;       // sigstop: the pids it stopped
};

}  // namespace
}  // namespace android

std::unique_ptr<nanoplat::GamePause> nanofirmware::createGamePause() {
    return std::unique_ptr<nanoplat::GamePause>(new android::FirmwareGamePause);
}
