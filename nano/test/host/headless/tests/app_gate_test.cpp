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

// platform/android/AppGate.h: what the system says about the app while Nano waits behind a game (AL-06). One
// test for each thing that can happen.

#include "platform/android/AppGate.h"

#include <chrono>
#include <thread>

#include <gtest/gtest.h>

using nanoapp::AppGate;
using Event = AppGate::Event;
using std::chrono::milliseconds;
using std::chrono::seconds;

TEST(AppGate, AwayAndBackIsFront) {
    AppGate gate;
    gate.expectAway(seconds(60));
    EXPECT_TRUE(gate.wait(milliseconds(5)) == Event::None);   // the game's window is not there yet
    gate.away();
    EXPECT_TRUE(gate.wait(milliseconds(5)) == Event::None);
    gate.front();
    EXPECT_TRUE(gate.wait(milliseconds(0)) == Event::Front);
}

TEST(AppGate, AGameThatWasFasterThanNano) {
    AppGate gate;
    gate.away();
    gate.expectAway(milliseconds(0));   // no patience: it is away already, so there is nothing to give up
    EXPECT_TRUE(gate.wait(milliseconds(5)) == Event::None);
    gate.front();
    EXPECT_TRUE(gate.wait(milliseconds(0)) == Event::Front);
}

TEST(AppGate, WhatWasBeforeTheLaunchDoesNotCount) {
    AppGate gate;
    gate.away();
    gate.lowMemory();
    gate.front();
    gate.expectAway(seconds(60));
    EXPECT_TRUE(gate.wait(milliseconds(5)) == Event::None);
}

TEST(AppGate, NothingCameInFront) {
    AppGate gate;
    gate.expectAway(milliseconds(20));
    EXPECT_TRUE(gate.wait(milliseconds(0)) == Event::None);
    EXPECT_TRUE(gate.wait(milliseconds(5000)) == Event::NeverLeft);   // well before the wait's own end
}

TEST(AppGate, LowMemoryIsSaidOnceEachTime) {
    AppGate gate;
    gate.expectAway(seconds(60));
    gate.away();
    gate.lowMemory();
    EXPECT_TRUE(gate.wait(milliseconds(0)) == Event::LowMemory);
    EXPECT_TRUE(gate.wait(milliseconds(5)) == Event::None);
    gate.lowMemory();
    EXPECT_TRUE(gate.wait(milliseconds(0)) == Event::LowMemory);
}

TEST(AppGate, FrontGoesBeforeLowMemory) {
    AppGate gate;
    gate.expectAway(seconds(60));
    gate.away();
    gate.lowMemory();
    gate.front();
    EXPECT_TRUE(gate.wait(milliseconds(0)) == Event::Front);
}

TEST(AppGate, TheWaitEndsWhenTheAppComesBack) {
    AppGate gate;
    gate.expectAway(seconds(60));
    gate.away();
    std::thread system([&] {
        std::this_thread::sleep_for(milliseconds(20));
        gate.front();
    });
    const auto start = AppGate::Clock::now();
    EXPECT_TRUE(gate.wait(seconds(30)) == Event::Front);
    EXPECT_LT((AppGate::Clock::now() - start).count(), AppGate::Clock::duration(seconds(20)).count());
    system.join();
}
