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

// Nano's side of thimsy_app_control (NanoAppSuspendClient.h).

#define LOG_TAG "GammaOSNano"

#include "NanoAppSuspendClient.h"

#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <memory>

#include <binder/Binder.h>
#include <binder/IPCThreadState.h>
#include <binder/IServiceManager.h>
#include <binder/Parcel.h>
#include <utils/Log.h>
#include <utils/String16.h>

namespace android {
namespace nanoappctl {

const char* statusName(int status) {
    switch (status) {
        case kOk: return "ok";
        case kPartial: return "partial";
        case kUnsupported: return "unsupported";
        case kRefused: return "refused";
        case kNotRunning: return "not running";
        case kDenied: return "denied";
        case kSuperseded: return "superseded";
        case kNoService: return "no service";
        case kTimedOut: return "timed out";
        case kTransport: return "transport error";
    }
    return "?";
}

// The token a suspension belongs to: system_server resumes what this process suspended if it dies.
static sp<IBinder> deathToken() {
    static sp<IBinder> sToken = sp<BBinder>::make();
    return sToken;
}

static sp<IBinder> service() {
    // checkService never waits (getService would, for seconds, with system_server restarting).
    return defaultServiceManager()->checkService(String16(kService));
}

int64_t requestClockNs() {
    timespec ts{};
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static int callNow(uint32_t code, const std::string& pkg, int64_t requestNs) {
    const sp<IBinder> b = service();
    if (b == nullptr) return kNoService;
    Parcel data, reply;
    data.writeInterfaceToken(String16(kDescriptor));
    if (code == kSuspend) data.writeStrongBinder(deathToken());
    if (code != kPing) data.writeString16(String16(pkg.c_str()));
    if (code == kSuspend || code == kResume || code == kTerminate) data.writeInt64(requestNs);
    const status_t st = b->transact(code, data, &reply);
    if (st != NO_ERROR) return kTransport;
    if (reply.readExceptionCode() != 0) return kTransport;
    int32_t status = kTransport;
    if (reply.readInt32(&status) != NO_ERROR) return kTransport;
    return status;
}

// Calls still running past their caller's wait (system_server stuck). Past a few, new calls return
// at once instead of piling up threads behind the stuck ones.
static std::atomic<int> sStuckCalls{0};
constexpr int kMaxStuckCalls = 4;

int call(uint32_t code, const std::string& pkg, int timeoutMs, int64_t requestNs) {
    if (requestNs <= 0) requestNs = requestClockNs();
    if (sStuckCalls.load() >= kMaxStuckCalls) return kTimedOut;
    struct Shared {
        std::mutex m;
        std::condition_variable cv;
        bool done = false;
        int result = kTimedOut;
    };
    auto sh = std::make_shared<Shared>();
    std::thread([sh, code, pkg, requestNs] {
        const int r = callNow(code, pkg, requestNs);
        std::lock_guard<std::mutex> lk(sh->m);
        sh->result = r;
        sh->done = true;
        sh->cv.notify_all();
    }).detach();
    std::unique_lock<std::mutex> lk(sh->m);
    if (!sh->cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return sh->done; })) {
        // Count it until it ends (it may never).
        sStuckCalls++;
        std::thread([sh] {
            std::unique_lock<std::mutex> l(sh->m);
            sh->cv.wait(l, [&] { return sh->done; });
            sStuckCalls--;
        }).detach();
        return kTimedOut;
    }
    return sh->result;
}

bool ping(int timeoutMs) {
    return call(kPing, "", timeoutMs) == kOk;
}

bool closeFallbackAllowed(int status) {
    switch (status) {
        case kTimedOut:
        case kNoService:
        case kTransport:
        case kPartial:   // the service failed inside (an exception): the close may not have happened
            return true;
        default:
            return false;
    }
}

bool unfreezeBinder(int pid) {
    if (pid <= 1) return false;
    const status_t st = IPCThreadState::freeze(pid, false, 0);
    if (st != NO_ERROR) ALOGW("appctl: binder unfreeze of pid %d: %d", pid, (int)st);
    return st == NO_ERROR;
}

void resumeWhenAnswering(const std::string& pkg, int64_t requestNs, int timeoutMs) {
    if (pkg.empty()) return;
    std::thread([pkg, requestNs, timeoutMs] {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;) {
            const int st = call(kResume, pkg, 1000, requestNs);
            if (st != kTimedOut && st != kTransport) {
                ALOGI("appctl: resume of %s after the direct thaw: %s", pkg.c_str(), statusName(st));
                return;
            }
            if (std::chrono::steady_clock::now() >= until) {
                ALOGW("appctl: system_server never answered the resume of %s after the direct thaw", pkg.c_str());
                return;
            }
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }).detach();
}

std::string cgroupPathOf(int pid, const std::string& procRoot) {
    std::ifstream f(procRoot + "/" + std::to_string(pid) + "/cgroup");
    std::string line;
    while (std::getline(f, line)) {
        // cgroup v2: "0::/uid_0/pid_123"
        if (line.compare(0, 3, "0::") == 0) {
            std::string p = line.substr(3);
            if (p.empty() || p == "/") return std::string();
            return p;
        }
    }
    return std::string();
}

static bool writeFile(const std::string& path, const char* text) {
    const int fd = open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t n = write(fd, text, strlen(text));
    close(fd);
    return n == (ssize_t)strlen(text);
}

bool freezeNative(int pid, bool freeze) {
    if (pid <= 1) return false;
    const std::string cg = cgroupPathOf(pid);
    if (!cg.empty() && writeFile("/sys/fs/cgroup" + cg + "/cgroup.freeze", freeze ? "1" : "0")) {
        ALOGI("appctl: %s native pid %d (cgroup %s)", freeze ? "froze" : "thawed", pid, cg.c_str());
        return true;
    }
    const bool ok = kill(pid, freeze ? SIGSTOP : SIGCONT) == 0;
    ALOGI("appctl: %s native pid %d by signal (%s)", freeze ? "stopped" : "continued", pid, ok ? "ok" : "failed");
    return ok;
}

// ---- Client --------------------------------------------------------------------------------------

// How the service's status ends a request of the queue. No answer (stuck, or the call failed on the
// way) is Unknown: a suspend may still land, so a resume must follow it. A resume that found nothing
// frozen, or lost to a later request, ended this process's suspension all the same.
static nanosuspend::Sent sentOutcome(nanosuspend::Op op, int status) {
    if (status == kTimedOut || status == kTransport) return nanosuspend::Sent::Unknown;
    switch (op) {
        case nanosuspend::Op::Suspend:
            return status == kOk || status == kPartial ? nanosuspend::Sent::Ok : nanosuspend::Sent::Failed;
        case nanosuspend::Op::Resume:
            return status == kOk || status == kNotRunning || status == kSuperseded ? nanosuspend::Sent::Ok
                                                                                   : nanosuspend::Sent::Failed;
        case nanosuspend::Op::Terminate:
            return status == kOk || status == kNotRunning ? nanosuspend::Sent::Ok : nanosuspend::Sent::Failed;
    }
    return nanosuspend::Sent::Failed;
}

constexpr int kCallTimeoutMs = 1500;

Client& Client::get() {
    static Client* sClient = new Client();
    return *sClient;
}

void Client::push(nanosuspend::Op op, const nanosuspend::Target& t) {
    std::lock_guard<std::mutex> lk(mMutex);
    if (!mQueue.push(op, t, requestClockNs())) return;
    mCv.notify_all();
    if (mWorker) return;
    mWorker = true;
    std::thread([this] { worker(); }).detach();
}

void Client::suspend(const nanosuspend::Target& t) { push(nanosuspend::Op::Suspend, t); }
void Client::resume(const nanosuspend::Target& t) { push(nanosuspend::Op::Resume, t); }
void Client::terminate(const nanosuspend::Target& t) { push(nanosuspend::Op::Terminate, t); }

bool Client::suspended(const nanosuspend::Target& t) {
    std::lock_guard<std::mutex> lk(mMutex);
    return mQueue.effective(t);
}

void Client::forget(const nanosuspend::Target& t) {
    std::lock_guard<std::mutex> lk(mMutex);
    mQueue.forget(t);
    mCv.notify_all();
}

bool Client::resumeAndWait(const nanosuspend::Target& t, int timeoutMs) {
    std::unique_lock<std::mutex> lk(mMutex);
    const bool queued = mQueue.push(nanosuspend::Op::Resume, t, requestClockNs());
    if (!queued && !mQueue.inFlight() && mQueue.empty()) return true;   // nothing frozen
    mCv.notify_all();
    if (!mWorker) {
        mWorker = true;
        std::thread([this] { worker(); }).detach();
    }
    // Until nothing for t is waiting or in flight and it is not suspended.
    return mCv.wait_for(lk, std::chrono::milliseconds(timeoutMs),
                        [&] { return !mQueue.inFlight() && mQueue.empty() && !mQueue.suspended(t); });
}

void Client::resumeAll() {
    std::set<nanosuspend::Target> all;
    {
        std::lock_guard<std::mutex> lk(mMutex);
        all = mQueue.suspendedTargets();
    }
    for (const auto& t : all) resume(t);
}

void Client::worker() {
    std::unique_lock<std::mutex> lk(mMutex);
    for (;;) {
        nanosuspend::Request r;
        if (!mQueue.pop(&r)) {
            mCv.wait(lk, [&] { return !mQueue.empty(); });
            continue;
        }
        lk.unlock();
        nanosuspend::Sent how;
        const char* what = r.op == nanosuspend::Op::Suspend ? "suspend"
                           : r.op == nanosuspend::Op::Resume ? "resume" : "terminate";
        if (r.target.native()) {
            bool ok;
            if (r.op == nanosuspend::Op::Terminate) {
                freezeNative(r.target.pid, false);
                ok = kill(r.target.pid, SIGKILL) == 0;
            } else {
                ok = freezeNative(r.target.pid, r.op == nanosuspend::Op::Suspend);
            }
            how = ok ? nanosuspend::Sent::Ok : nanosuspend::Sent::Failed;
            ALOGI("appctl: %s native pid %d: %s", what, r.target.pid, ok ? "ok" : "failed");
        } else {
            const uint32_t code = r.op == nanosuspend::Op::Suspend ? kSuspend
                                  : r.op == nanosuspend::Op::Resume ? kResume : kTerminate;
            const int64_t t0 = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
            const int status = call(code, r.target.pkg, kCallTimeoutMs, r.requestNs);
            const int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count() - t0;
            how = sentOutcome(r.op, status);
            ALOGI("appctl: %s %s: %s (%lld ms)", what, r.target.pkg.c_str(), statusName(status), (long long)ms);
        }
        lk.lock();
        mQueue.sent(r, how);
        mCv.notify_all();
    }
}

}  // namespace nanoappctl
}  // namespace android
