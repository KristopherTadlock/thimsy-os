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
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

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
        case kNotFrozen: return "not frozen";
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
    // One time for every try: stamped anew each second it would win over a suspend made since.
    if (requestNs <= 0) requestNs = requestClockNs();
    std::thread([pkg, requestNs, timeoutMs] {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;) {
            const int st = call(kResume, pkg, 1000, requestNs);
            if (st != kTimedOut && st != kTransport) {
                ALOGI("appctl: the repeated resume of %s: %s", pkg.c_str(), statusName(st));
                return;
            }
            if (std::chrono::steady_clock::now() >= until) {
                ALOGW("appctl: system_server never answered the repeated resume of %s", pkg.c_str());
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

}  // namespace nanoappctl
}  // namespace android
