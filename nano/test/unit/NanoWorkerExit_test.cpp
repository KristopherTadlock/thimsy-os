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

// nano/NanoWorkerExit.h: the end of NanoMenu's detached workers, before the condition variables they
// wait on go. On glibc a worker still waiting would hang the destructor, and with it this program.

#include "NanoWorkerExit.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>

using android::NanoWorkerExit;

namespace {

// A menu with one worker of the kind NanoMenu has: detached, waiting for jobs on a member.
struct Menu {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<int> queue;
    int done = 0;
    NanoWorkerExit exit;

    void start() {
        std::thread([this, running = exit.enter()] {
            for (;;) {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [this] { return exit.quitting() || !queue.empty(); });
                if (exit.quitting()) return;
                queue.pop_front();
                done++;
                cv.notify_all();
            }
        }).detach();
    }
    bool stop(int ms) {
        exit.quit();
        NanoWorkerExit::wake(mu, cv);
        return exit.waitEnded(ms);
    }
};

}  // namespace

TEST(NanoWorkerExit, AWaitingWorkerEndsBeforeItsConditionVariableGoes) {
    for (int i = 0; i < 50; i++) {   // also before the worker first waits
        auto menu = std::make_unique<Menu>();
        menu->start();
        EXPECT_TRUE(menu->stop(10000));
        menu.reset();
    }
}

TEST(NanoWorkerExit, AWorkerThatDidAJobEndsToo) {
    auto menu = std::make_unique<Menu>();
    menu->start();
    {
        std::unique_lock<std::mutex> lk(menu->mu);
        menu->queue.push_back(1);
        menu->cv.notify_all();
        ASSERT_TRUE(menu->cv.wait_for(lk, std::chrono::seconds(10), [&] { return menu->done == 1; }));
    }
    EXPECT_FALSE(menu->exit.quitting());
    EXPECT_TRUE(menu->stop(10000));
}

TEST(NanoWorkerExit, NoWorkerIsNoWait) {
    Menu menu;   // nothing was played, no DS game: no worker was started
    EXPECT_TRUE(menu.stop(0));
}

TEST(NanoWorkerExit, EveryWorkerIsWaitedFor) {
    NanoWorkerExit exit;
    NanoWorkerExit::Token a = exit.enter(), b = exit.enter();
    EXPECT_FALSE(exit.waitEnded(0));
    a.reset();
    EXPECT_FALSE(exit.waitEnded(0));
    b.reset();
    EXPECT_TRUE(exit.waitEnded(0));
}

TEST(NanoWorkerExit, AWorkerPausedBetweenLooksEndsAtOnce) {
    NanoWorkerExit exit;
    EXPECT_TRUE(exit.pauseMs(1));   // the pause ran out: the worker looks again
    std::thread([&exit, running = exit.enter()] {
        while (exit.pauseMs(60000)) {}
    }).detach();
    exit.quit();   // also before the worker first pauses
    EXPECT_TRUE(exit.waitEnded(10000));
    EXPECT_FALSE(exit.pauseMs(60000));
}

TEST(NanoWorkerExit, ABusyWorkerIsLeftAfterTheTimeAndMayOutliveTheMenu) {
    NanoWorkerExit::Token job;   // a job stalled on storage: the token is still held
    {
        NanoWorkerExit exit;
        job = exit.enter();
        exit.quit();
        const auto t0 = std::chrono::steady_clock::now();
        EXPECT_FALSE(exit.waitEnded(50));
        EXPECT_GE(std::chrono::steady_clock::now() - t0, std::chrono::milliseconds(50));
    }
    job.reset();   // it ends after the menu has gone
}

TEST(NanoWorkerExit, ADownloadThatOutlivesTheMenuCanStillAskWhetherItWent) {
    std::function<bool()> quit;
    {
        NanoWorkerExit exit;
        quit = exit.quitAsker();
        EXPECT_FALSE(quit());
        exit.quit();
    }
    EXPECT_TRUE(quit());
}
