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

// The firmware's nanoplat::GamePause (NanoPlatform.h; W28-android-pause, W34-1, OA-69 Q4, OA-71,
// OA-72): the game pauses while an overlay the user summoned is over it (the Quick Menu, Applications,
// the button map, the power-hold menu), and under the PSP clock's Freeze App Under Clock; Close Game
// closes it. The driver comes from the game's hotkey profile, {"pause": {"driver": ..., "fallback":
// ...}} (HOTKEYS.md), and its rules are NanoOverlayPause.h's:
//   appctl         the default (nano-144's suspend, d3cdd2ab): system_server's thimsy_app_control
//                  (NanoAppSuspendClient) freezes the app as Android's cached-app freezer does, binder
//                  first so calls into it fail fast rather than block their callers, then the cgroup v2
//                  freezer; it pauses the app's playing audio players just before and starts them
//                  again after the thaw (2b25591a). The drastic-nano session, which has no package,
//                  is frozen here by its cgroup (else SIGSTOP), recorded first in the frozen marker so
//                  the overlay's start-up pass and its SIGTERM handler thaw it. A suspend with no
//                  answer counts as held, so its resume still goes out; every request carries when it
//                  was made, and the service carries out only the latest per package.
//   lifecycle      ShaderControl's transparent NanoPauseActivity (singleInstance, its own task) is
//                  started in front of the game, which gets onPause and loses focus and pauses itself,
//                  audio included; the game's process stays responsive to binder. Undone by starting
//                  it again with the "finish" extra. Its own watchdog finishes it 60 s after the last
//                  start, so the worker starts it again every 30 s while it holds the game. The PSP
//                  clock's pause: its hold never freezes (overlaypause::clockChoice).
//   retroarch_cmd  GET_STATUS on RetroArch's command port (127.0.0.1:55355, network_cmd_enable), and
//                  PAUSE_TOGGLE only when it answers PLAYING; toggled back only if Nano toggled it and
//                  it is still PAUSED (NanoRetroArchCmd.h). No answer (the port is off, as Thimsy ships
//                  it): the fallback.
//   sigstop        SIGSTOP of the package's processes, recorded first in NanoMenuOverlay.cpp's frozen
//                  marker so its SIGTERM handler and its start-up pass continue them. Opt-in only.
//   none           nothing: the game runs under the menu.
//
// Everything that needs no device is shared and host-tested (NanoOverlayPause.h,
// test/unit/NanoOverlayPause_test.cpp): the queue (PauseQueue: the skipped pause-then-resume, a close
// that goes ahead of what waits, the tickets the blocking calls wait on), the worker's state
// (PauseWorker: the menu's and the clock's holds, the driver then its fallback, a pause with no answer
// counted as held, what abandon undoes, when the 30 s re-arm runs), the profile lookup
// (choiceForPackage) and the respawn record (formatRecord, parseRecord, recoverAction). This file is
// the Drivers they call (the binder calls, am start, the UDP socket, /proc, kill and file I/O), plus
// the thread and its mutex.
//
// Requests run in order on one worker thread, so the render thread never waits on binder or `am`, and
// a pause still being sent can never land after the resume that followed it. The PauseWorker and the
// driver fields below are touched by the worker alone. The platform is never destroyed
// (NanoPlatform.h), so the detached worker may keep `this`.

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
#include "NanoAppSuspendClient.h"
#include "NanoHotkeys.h"
#include "NanoJson.h"
#include "NanoLaunch.h"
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
using overlaypause::Sent;
using overlaypause::Target;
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
constexpr int kAppCtlCallMs = 1500;  // one thimsy_app_control call (nano-144's client worker)
// A terminate, then a force-stop when it had no answer, and the game gone before another driver's pause ends.
constexpr int kCloseWaitMs = kAppCtlCallMs + 3000 + kGoneWaitMs;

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

// How thimsy_app_control's status ends a request (nano-144's client): no answer (stuck, or the call
// failed on the way) is kUnknown, since the call may still land. A resume that found nothing frozen,
// or lost to a later request, ended this process's suspension all the same.
Sent appctlSent(uint32_t code, int status) {
    const overlaypause::AppCtlOp op = code == nanoappctl::kSuspend ? overlaypause::AppCtlOp::kSuspend
                                      : code == nanoappctl::kResume ? overlaypause::AppCtlOp::kResume
                                                                     : overlaypause::AppCtlOp::kTerminate;
    return overlaypause::sentOutcome(op, status);
}

const char* appctlWhat(uint32_t code) {
    return code == nanoappctl::kSuspend ? "suspend" : code == nanoappctl::kResume ? "resume" : "terminate";
}

// One thimsy_app_control call for a package, logged as nano-144's client logged it.
Sent appctlCall(uint32_t code, const std::string& pkg, int64_t madeNs) {
    const int64_t t0 = uptimeMillis();
    const int status = nanoappctl::call(code, pkg, kAppCtlCallMs, madeNs);
    ALOGI("appctl: %s %s: %s (%lld ms)", appctlWhat(code), pkg.c_str(), nanoappctl::statusName(status),
          (long long)(uptimeMillis() - t0));
    return appctlSent(code, status);
}

// A native session's freeze goes in the frozen marker first ("<pid> <its cgroup.freeze>"), so a crash
// still thaws it (NanoMenuOverlay.cpp's start-up pass and SIGTERM handler).
void writeNativeMarker(int pid) {
    const std::string cg = nanoappctl::cgroupPathOf(pid);
    writeFile(kFrozenMarker, std::to_string(pid) +
                                 (cg.empty() ? std::string() : " /sys/fs/cgroup" + cg + "/cgroup.freeze") + "\n");
}

class FirmwareGamePause : public nanoplat::GamePause, private overlaypause::Drivers {
 public:
    FirmwareGamePause() : core_(*this) {}

    void pause(const std::string& package, int pid, unsigned reasons) override {
        Request r = request(Kind::kPause);
        r.target = target(package, pid);
        r.reasons = reasons;
        post(std::move(r));
    }
    void resume() override { post(request(Kind::kResume)); }
    void resumeTarget(const std::string& package, int pid) override {
        Request r = request(Kind::kResume);
        r.target = target(package, pid);
        if (r.target.valid()) post(std::move(r));
    }
    bool held(const std::string& package, int pid) override {
        const Target t = target(package, pid);
        if (!t.valid()) return false;
        std::lock_guard<std::mutex> lk(mu_);
        return heldMenu_ == t || heldClock_ == t || pending_ == t || queue_.retryTarget() == t;
    }
    void abandon(bool exitKey) override {
        Request r = request(Kind::kAbandon);
        r.exitKey = exitKey;
        postAndWait(std::move(r), kAbandonWaitMs, "abandon");
    }
    // A force-stop and a terminate are hard kills, of a frozen app too: nothing to let through first;
    // abandon(false) after it clears the pause.
    void stopping() override {}
    void resumeKept() override {
        Request r = request(Kind::kAbandon);
        r.keptRunning = true;
        postAndWait(std::move(r), kAbandonWaitMs, "resumeKept");
    }
    bool letRun(int timeoutMs) override { return postAndWait(request(Kind::kLetRun), timeoutMs, "letRun"); }
    bool waitSent(int timeoutMs) override { return postAndWait(request(Kind::kWait), timeoutMs, "waitSent"); }
    // nano-144: Close Game / Close App asks No / Yes first (D12), opening on No.
    bool closeAsksFirst() const override { return true; }
    void closeGame(const std::string& package, int pid) override {
        Request r = request(Kind::kClose);
        r.target = target(package, pid);
        if (!r.target.valid()) return;
        postAndWait(std::move(r), kCloseWaitMs, "closeGame");
    }
    void recover() override { post(request(Kind::kRecover)); }

 private:
    // Made now: thimsy_app_control orders a package's requests by when they were made.
    static Request request(Kind kind) {
        Request r;
        r.kind = kind;
        r.madeNs = nanoappctl::requestClockNs();
        return r;
    }
    static Target target(const std::string& package, int pid) {
        Target t;
        t.pkg = package;
        if (package.empty()) t.pid = pid;
        return t;
    }

    // The blocking calls: wait until the worker has carried the request out (bounded); false when it
    // had not in time.
    bool postAndWait(Request r, int timeoutMs, const char* what) {
        const uint64_t ticket = post(std::move(r));
        std::unique_lock<std::mutex> lk(mu_);
        if (cv_.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return queue_.done(ticket); })) return true;
        ALOGW("pause: %s still running after %d ms", what, timeoutMs);
        return false;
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
            // Idle, or only a scheduled retry waiting (SYNC54 slice 5): sleep until a post wakes
            // the worker or the retry is due, whichever first. A resume posted meanwhile cancels
            // the retry in the queue and runs at once, never behind its tries.
            const int64_t due = queue_.empty() ? 0 : queue_.nextDueMs(uptimeMillis());
            if (queue_.empty() || due > 0) {
                const int64_t waitMs = due > 0 ? due - uptimeMillis() : (core_.rearmDue() ? kRearmMs : -1);
                auto runnable = [this] { return !queue_.empty() && queue_.nextDueMs(uptimeMillis()) == 0; };
                if (waitMs < 0) {
                    cv_.wait(lk, runnable);
                } else if (!cv_.wait_for(lk, std::chrono::milliseconds(waitMs), runnable)) {
                    if (queue_.empty() && core_.rearmDue()) {
                        lk.unlock();
                        startPauseActivity(false);   // re-arms its watchdog; it is already in front
                        lk.lock();
                    }
                    continue;
                }
            }
            const PauseQueue::Next next = queue_.take(core_.remembers(), uptimeMillis());
            lk.unlock();
            Outcome outcome;
            if (next.run) {
                outcome = core_.handle(next.request);
                report(outcome);
            }
            lk.lock();
            if (outcome.retry) {
                // Scheduled, not slept out here: the ticket settles when the retry is carried
                // out, given up, or cancelled by a later request (PauseQueue).
                if (!queue_.scheduleRetry(next, outcome.retryRequest,
                                          uptimeMillis() + outcome.retryDelayMs))
                    ALOGI("pause: %s is let go; its scheduled suspend is cancelled",
                          name(outcome.target).c_str());
            } else {
                queue_.finish(next);
            }
            publishHeld();
            cv_.notify_all();
        }
    }

    // The worker's state for held(), published under mu_ after every request it carries out.
    void publishHeld() {
        heldMenu_ = core_.menuTarget();
        heldClock_ = core_.clockTarget();
        pending_ = core_.pending();
    }

    static std::string name(const Target& t) {
        return t.native() ? "drastic-nano (pid " + std::to_string(t.pid) + ")" : t.pkg;
    }

    static void report(const Outcome& o) {
        const char* d = overlaypause::driverName(o.driver);
        const char* hold = o.clock ? "clock" : "menu";
        const std::string who = name(o.target);
        if (o.fellBack)
            ALOGW("pause: %s could not hold %s; %s instead", overlaypause::driverName(o.tried), who.c_str(), d);
        if (o.retry)
            ALOGI("pause: %s did not freeze (its binder is busy); trying again in %lld ms", who.c_str(),
                  (long long)o.retryDelayMs);
        switch (o.what) {
        case Outcome::kNothing:
        case Outcome::kRecovered:
            break;
        case Outcome::kPaused:
            ALOGI("pause: %s paused for the %s (%s)", who.c_str(), hold, d);
            break;
        case Outcome::kLeftRunning:
            ALOGI("pause: %s left running for the %s (%s)", who.c_str(), hold, d);
            break;
        case Outcome::kResumed:
            ALOGI("pause: %s resumed (%s)", who.c_str(), d);
            break;
        case Outcome::kStillPaused:
            ALOGW("pause: %s not resumed (%s); the next hide tries again", who.c_str(), d);
            break;
        case Outcome::kLeftForClose:
            ALOGI("pause: %s left paused for its close (%s, exit key %d)", who.c_str(), d, o.exitKey ? 1 : 0);
            break;
        case Outcome::kResumedKept:
            ALOGI("pause: %s resumed, kept running under the next app (%s)", who.c_str(), d);
            break;
        case Outcome::kLetRun:
            ALOGI("pause: %s resumed before acting on it (%s)", who.c_str(), d);
            break;
        case Outcome::kClosed:
            ALOGI("pause: %s closed", who.c_str());
            break;
        }
    }

    // ---- overlaypause::Drivers, called by core_ on the worker thread ----

    Choice choiceFor(const std::string& pkg) override { return overlaypause::choiceForPackage(pauseProfiles(), pkg); }

    Sent engage(Driver d, const Target& t, int64_t madeNs) override {
        switch (d) {
        case Driver::kAppCtl:
            if (t.native()) {
                writeNativeMarker(t.pid);   // before the freeze: a crash right after it still thaws it
                const bool ok = nanoappctl::freezeNative(t.pid, true);
                ALOGI("appctl: suspend native pid %d: %s", t.pid, ok ? "ok" : "failed");
                if (!ok) unlink(kFrozenMarker);
                return ok ? Sent::kOk : Sent::kFailed;
            }
            // A suspend that froze nothing (NOT_FROZEN, the app's binder busy) answers kRetry:
            // the worker schedules it again after overlaypause::suspendRetryDelayMs, carrying
            // when it was first made so anything made after it still wins in system_server
            // (nano-144's scheduled retries; SYNC54 slice 5: a resume queued meanwhile cancels
            // it instead of waiting out the tries on this worker).
            return appctlCall(nanoappctl::kSuspend, t.pkg, madeNs);
        case Driver::kLifecycle:
            record(d, false, t.pkg);   // before the start: a crash right after it is still undone
            if (startPauseActivity(false)) return Sent::kOk;
            unlink(kPausedMarker);
            return Sent::kFailed;
        case Driver::kRetroArchCmd: {
            const RaStatus s = retroArchStatus();
            if (s == RaStatus::kNoAnswer) return Sent::kFailed;
            toggled_ = false;
            if (overlaypause::raToggleAtPause(s)) {
                record(d, true, t.pkg);
                toggled_ = retroArchSend("PAUSE_TOGGLE");
                if (!toggled_) unlink(kPausedMarker);
            } else {
                ALOGI("pause: RetroArch was not playing (%s); left as it is",
                      s == RaStatus::kPaused ? "paused" : "no content");
            }
            return Sent::kOk;
        }
        case Driver::kSigStop: {
            stopped_ = pidsOf(t.pkg);
            if (stopped_.empty()) return Sent::kFailed;
            std::string pids;
            for (int pid : stopped_) pids += std::to_string(pid) + "\n";
            writeFile(kFrozenMarker, pids);   // before the signals, as overlaySignalPackage does
            for (int pid : stopped_) kill(pid, SIGSTOP);
            return Sent::kOk;
        }
        case Driver::kNone:
            return Sent::kOk;
        }
        return Sent::kFailed;
    }

    Sent undo(Driver d, const Target& t, int64_t madeNs) override {
        switch (d) {
        case Driver::kAppCtl:
            if (t.native()) {
                const bool ok = nanoappctl::freezeNative(t.pid, false);
                ALOGI("appctl: resume native pid %d: %s", t.pid, ok ? "ok" : "failed");
                return ok ? Sent::kOk : Sent::kFailed;
            }
            return appctlCall(nanoappctl::kResume, t.pkg, madeNs);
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
        return Sent::kOk;
    }

    // Only system_server can leave an undo unanswered (sentOutcome's kUnknown). Its call may still land,
    // or never have been sent (too many calls waiting already): the resume is sent again until
    // system_server answers, so the game does not stay frozen with the menu gone. It carries when it was
    // made, so a later suspend of the game wins over it.
    void undoLater(Driver d, const Target& t, int64_t madeNs) override {
        if (d != Driver::kAppCtl) return;
        ALOGW("pause: no answer to the resume of %s; sent again until system_server answers", t.pkg.c_str());
        nanoappctl::resumeWhenAnswering(t.pkg, madeNs);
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

    void waitGone(const Target& t) override {
        const int64_t until = uptimeMillis() + kGoneWaitMs;
        if (t.native()) {
            while (kill(t.pid, 0) == 0 && uptimeMillis() < until) usleep(50000);
            return;
        }
        while (!pidsOf(t.pkg).empty() && uptimeMillis() < until) usleep(50000);
    }

    // Close Game / Close App (nano-144, PLAN.md 2.3): terminated while still frozen; a frozen or hung
    // app dies the same. Only when the service gave no answer does `am force-stop` follow: an explicit
    // refusal is final.
    void close(const Target& t, int64_t madeNs) override {
        if (t.native()) {
            // drastic-nano's own exit path tidies its session up when the process ends.
            nanoappctl::freezeNative(t.pid, false);
            const bool ok = kill(t.pid, SIGKILL) == 0;
            unlink(kFrozenMarker);
            ALOGI("appctl: terminate native pid %d: %s", t.pid, ok ? "ok" : "failed");
            return;
        }
        if (t.pkg.empty()) return;
        const int64_t t0 = uptimeMillis();
        const int st = nanoappctl::call(nanoappctl::kTerminate, t.pkg, kAppCtlCallMs, madeNs);
        ALOGI("appctl: terminate %s: %s (%lld ms)", t.pkg.c_str(), nanoappctl::statusName(st),
              (long long)(uptimeMillis() - t0));
        if (nanoappctl::closeFallbackAllowed(st)) {
            ALOGW("overlay: thimsy_app_control close of %s: %s, force-stopping", t.pkg.c_str(),
                  nanoappctl::statusName(st));
            const std::string cmd = "am force-stop " + nanolaunch::shellQuote(t.pkg) + " 2>/dev/null";
            system(cmd.c_str());
        } else if (st != nanoappctl::kOk) {
            ALOGW("overlay: thimsy_app_control close of %s: %s: not closed", t.pkg.c_str(),
                  nanoappctl::statusName(st));
        }
    }

    void forget(Driver d) override {
        switch (d) {
        case Driver::kAppCtl:
            unlink(kFrozenMarker);   // a native session's; the service keeps a package's own state
            break;
        case Driver::kLifecycle:
            unlink(kPausedMarker);
            break;
        case Driver::kRetroArchCmd:
            toggled_ = false;
            unlink(kPausedMarker);
            break;
        case Driver::kSigStop:
            stopped_.clear();
            break;
        case Driver::kNone:
            break;
        }
    }

    // A pause an earlier overlay process left: the activity still in front, or RetroArch still
    // toggled (overlaypause::recoverAction). A frozen native session is the frozen marker's, thawed by
    // the overlay's start-up pass before this runs; a package's freeze is resumed by system_server when
    // the process that asked for it dies.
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
    Target heldMenu_;             // guarded by mu_: publishHeld's snapshot, for held()
    Target heldClock_;            // guarded by mu_
    Target pending_;              // guarded by mu_: a suspend scheduled to be tried again
    // The worker thread's alone (it reads core_.remembers() under mu_ for queue_.take).
    PauseWorker core_;
    bool toggled_ = false;        // retroarch_cmd: Nano sent PAUSE_TOGGLE
    std::set<int> stopped_;       // sigstop: the pids it stopped
};

}  // namespace
}  // namespace android

std::unique_ptr<nanoplat::GamePause> nanofirmware::createGamePause() {
    return std::unique_ptr<nanoplat::GamePause>(new android::FirmwareGamePause);
}
