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

// NanoPageLock.h: the home's start-up page lock on its own thread. No page is locked here; the calls
// are the tests' own.
#include <gtest/gtest.h>

#include <errno.h>
#include <pthread.h>
#include <sched.h>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

#include "NanoPageLock.h"

namespace {

// The process's lock, with a gate to hold the thread inside it.
struct Kernel {
    std::mutex mu;
    std::condition_variable cv;
    bool hold = false, inLock = false, locked = false;
    int rc = 0, waitedMs = -1, policy = -1, doneErr = -1;
    int dones = 0;
    pthread_t locker = {};

    nanopagelock::Calls calls() {
        nanopagelock::Calls c;
        c.wait = [this](int ms) {
            std::lock_guard<std::mutex> l(mu);
            waitedMs = ms;
        };
        c.lock = [this] {
            std::unique_lock<std::mutex> l(mu);
            sched_param sp = {};
            pthread_getschedparam(pthread_self(), &policy, &sp);
            locker = pthread_self();
            inLock = true;
            cv.notify_all();
            cv.wait(l, [this] { return !hold; });
            locked = rc == 0;
            if (rc != 0) errno = EPERM;
            return rc;
        };
        return c;
    }
    std::function<void(int, long)> done() {
        return [this](int err, long) {
            std::lock_guard<std::mutex> l(mu);
            doneErr = err;
            dones++;
            cv.notify_all();
        };
    }
    bool until(const std::function<bool()>& f) {
        std::unique_lock<std::mutex> l(mu);
        return cv.wait_for(l, std::chrono::seconds(10), f);
    }
};

}  // namespace

// The RG ARC-D's 1.4 s between "entering main loop" and the menu: the render thread is not held.
TEST(NanoPageLock, TheCallerDoesNotWaitForTheLock) {
    static Kernel k;   // static: the detached thread may still be returning when the test ends
    k.hold = true;
    ASSERT_TRUE(nanopagelock::lockLater(nanopagelock::kAfterMenuMs, k.done(), k.calls()));
    ASSERT_TRUE(k.until([] { return k.inLock; }));   // here while the lock is held up
    {
        std::lock_guard<std::mutex> l(k.mu);
        EXPECT_EQ(k.waitedMs, nanopagelock::kAfterMenuMs);   // after the menu's first pictures
        EXPECT_EQ(k.dones, 0);
        EXPECT_FALSE(pthread_equal(k.locker, pthread_self()));
        EXPECT_EQ(k.policy, SCHED_OTHER);
        k.hold = false;
        k.cv.notify_all();
    }
    ASSERT_TRUE(k.until([] { return k.dones == 1; }));
    EXPECT_TRUE(k.locked);
    EXPECT_EQ(k.doneErr, 0);
}

TEST(NanoPageLock, ARefusedLockIsReported) {
    static Kernel k;
    k.rc = -1;
    ASSERT_TRUE(nanopagelock::lockLater(0, k.done(), k.calls()));
    ASSERT_TRUE(k.until([] { return k.dones == 1; }));
    EXPECT_EQ(k.doneErr, EPERM);
    EXPECT_FALSE(k.locked);
}
