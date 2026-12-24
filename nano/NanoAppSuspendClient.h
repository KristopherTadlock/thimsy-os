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

// Nano's side of thimsy_app_control (PLAN.md section 1): the overlay and nano-rescue suspend, resume
// and close the app with focus through system_server (com.android.server.am.ThimsyAppControlService),
// which freezes it the way Android's cached-app freezer does (binder, then cgroup v2). A native
// session has no package: it is frozen here directly, through its cgroup v2 freezer. Android only:
// the firmware's GamePause (platform/firmware/GamePause.cpp, its `appctl` driver) and nano-rescue
// call it; the Linux and host builds never compile it (nano/build/sources.txt [firmware], W34-1).
//
// Calls are bounded: a binder call runs on a helper thread and the caller waits at most timeoutMs, so
// a stuck system_server never stalls the overlay's pause worker or nano-rescue. The overlay sends its
// requests from one worker in order (the firmware GamePause's, NanoOverlayPause.h's PauseQueue), so a
// resume never lands before the suspend it follows.
//
// A call the caller stopped waiting for is not cancelled (binder cannot): it may still run when
// system_server gets to it. So every suspend, resume and close carries when it was made
// (requestClockNs, CLOCK_BOOTTIME, the clock of SystemClock.elapsedRealtimeNanos), and the service
// carries out only the latest of them for a package: a suspend that lands after a later resume, from
// this process or another, is dropped as kSuperseded instead of freezing the app again.
#pragma once

#include <binder/IBinder.h>
#include <stdint.h>
#include <sys/types.h>

#include <string>

#include "NanoOverlayPause.h"   // overlaypause::status: the same values (CU-SYNC54)

namespace android {
namespace nanoappctl {

constexpr const char* kService = "thimsy_app_control";
constexpr const char* kDescriptor = "org.thimsy.IAppControl";

// Transaction codes (ThimsyAppControlService).
constexpr uint32_t kSuspend = android::IBinder::FIRST_CALL_TRANSACTION;
constexpr uint32_t kResume = android::IBinder::FIRST_CALL_TRANSACTION + 1;
constexpr uint32_t kTerminate = android::IBinder::FIRST_CALL_TRANSACTION + 2;
constexpr uint32_t kState = android::IBinder::FIRST_CALL_TRANSACTION + 3;
constexpr uint32_t kPing = android::IBinder::FIRST_CALL_TRANSACTION + 4;

// The service's statuses (NanoAppSuspendPolicy), and the client's own (negative).
constexpr int kOk = 0;
constexpr int kPartial = 1;
constexpr int kUnsupported = 2;
constexpr int kRefused = 3;
constexpr int kNotRunning = 4;
constexpr int kDenied = 5;
constexpr int kSuperseded = 6;   // a later resume, suspend or close for the package was carried out
constexpr int kNotFrozen = 7;    // a suspend froze nothing (the app's binder busy every try): ask again
constexpr int kNoService = -1;   // not registered (Android mode, system_server restarting)
constexpr int kTimedOut = -2;    // no answer in time (system_server stuck)
constexpr int kTransport = -3;   // the binder call failed
static_assert(kOk == overlaypause::status::kOk && kPartial == overlaypause::status::kPartial &&
              kUnsupported == overlaypause::status::kUnsupported && kRefused == overlaypause::status::kRefused &&
              kNotRunning == overlaypause::status::kNotRunning && kDenied == overlaypause::status::kDenied &&
              kSuperseded == overlaypause::status::kSuperseded && kNotFrozen == overlaypause::status::kNotFrozen &&
              kNoService == overlaypause::status::kNoService && kTimedOut == overlaypause::status::kTimedOut &&
              kTransport == overlaypause::status::kTransport,
              "NanoOverlayPause.h's statuses are the service's");

const char* statusName(int status);

// When a request is made: CLOCK_BOOTTIME in ns, the clock the service compares requests on.
int64_t requestClockNs();

// One call, waiting at most timeoutMs. requestNs is when the request was made (0: now).
int call(uint32_t code, const std::string& pkg, int timeoutMs, int64_t requestNs = 0);
// Whether system_server answers within timeoutMs (nano-rescue's check before a hold takes over).
bool ping(int timeoutMs);

// Whether a close may fall back to killing the app another way after status: only when the service
// gave no answer (stuck, restarting, the call failed, or it failed inside). An explicit answer - it
// refused, the caller may not ask, nothing runs, or a later request won - is final.
bool closeFallbackAllowed(int status);

// The packages system_server lets end themselves before it stops them (ThimsyCleanClose.java, the same
// list and the same longest time): Flycast, which writes the end of a save only then.
constexpr const char* kCleanClosePackages[] = {"com.flycast.emulator"};
constexpr int kCleanCloseMs = 6000;

inline bool closesCleanly(const std::string& pkg) {
    for (const char* p : kCleanClosePackages) {
        if (pkg == p) return true;
    }
    return false;
}

// How long to wait for a close of pkg, where baseMs is enough for a plain force-stop. Giving up sooner
// would kill the app in the middle of its save.
inline int closeTimeoutMs(const std::string& pkg, int baseMs) {
    return closesCleanly(pkg) ? baseMs + kCleanCloseMs : baseMs;
}

// Undoes the binder freeze of pid (as system_server's thaw does first), for nano-rescue's thaw when
// system_server does not answer. false: the kernel refused or pid has no binder.
bool unfreezeBinder(int pid);

// After a thaw done without system_server (nano-rescue), or a resume system_server did not answer (the
// firmware's GamePause): sends pkg's resume (made at requestNs, when the thaw or that resume was)
// on a background thread, again every second while system_server does not answer, for up to
// timeoutMs, so its freezer state (CachedAppOptimizer's frozen flag, the stickiness, the registry)
// catches up with the thaw. A suspend made after requestNs wins over it, so it never thaws a newer
// freeze.
void resumeWhenAnswering(const std::string& pkg, int64_t requestNs, int timeoutMs = 120000);

// Thaws one process of an app system_server froze, without it: its cgroup v2 freezer
// (/sys/fs/cgroup/<path>/cgroup.freeze from /proc/<pid>/cgroup), else SIGCONT. After unfreezeBinder.
bool thawProcess(int pid);
// The cgroup v2 path of pid ("/uid_0/pid_123"), empty when it has none. procRoot and the cgroup root
// are parameters for the host tests.
std::string cgroupPathOf(int pid, const std::string& procRoot = "/proc");

}  // namespace nanoappctl
}  // namespace android
