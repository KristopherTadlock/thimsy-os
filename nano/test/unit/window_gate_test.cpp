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

// platform/android/WindowGate.h: the window handed between the system's thread and Nano's (AL-05). One test
// for each thing that can happen, in the order the two sides can do it in.

#include "platform/android/WindowGate.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

using nanoapp::WindowGate;
using std::chrono::milliseconds;
using Change = nanoapp::WindowGate::Change;

namespace {

std::shared_ptr<void> aWindow() { return std::make_shared<int>(0); }

}  // namespace

TEST(WindowGate, HoldingWaitsForTheFirstWindow) {
    WindowGate gate;
    WindowGate::Held held;
    EXPECT_FALSE(gate.hold(&held, milliseconds(5)));
    std::thread system([&] {
        std::this_thread::sleep_for(milliseconds(30));
        gate.given(aWindow(), 1280, 720);
    });
    EXPECT_TRUE(gate.hold(&held, milliseconds(5000)));
    system.join();
    EXPECT_TRUE(held.window != nullptr);
    EXPECT_EQ(held.width, 1280);
    EXPECT_EQ(held.height, 720);
    EXPECT_TRUE(gate.change() == Change::None);
}

TEST(WindowGate, AWindowWithoutASizeIsNone) {
    WindowGate gate;
    gate.given(aWindow(), 0, 720);
    gate.given(aWindow(), 1280, 0);
    gate.given(nullptr, 1280, 720);
    WindowGate::Held held;
    EXPECT_FALSE(gate.hold(&held, milliseconds(0)));
}

TEST(WindowGate, TakenWaitsUntilNanoLetsGo) {
    WindowGate gate;
    gate.given(aWindow(), 1280, 720);
    WindowGate::Held held;
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    std::atomic<bool> letGo{false}, returned{false};
    std::thread system([&] {
        EXPECT_TRUE(gate.taken(milliseconds(5000)));
        EXPECT_TRUE(letGo.load());
        returned = true;
    });
    while (gate.change() != Change::Taken) std::this_thread::yield();
    std::this_thread::sleep_for(milliseconds(30));
    EXPECT_FALSE(returned.load());
    letGo = true;
    gate.released();
    system.join();
    EXPECT_TRUE(returned.load());
}

TEST(WindowGate, TakenGivesUpOnANanoThatDoesNotAnswer) {
    WindowGate gate;
    std::shared_ptr<void> window = aWindow();
    const std::weak_ptr<void> watch = window;
    gate.given(std::move(window), 1280, 720);
    WindowGate::Held held;
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    EXPECT_FALSE(gate.taken(milliseconds(20)));
    EXPECT_FALSE(watch.expired());   // Nano still draws on it, so it must still be there
    held = {};
    gate.released();
    EXPECT_TRUE(watch.expired());
}

TEST(WindowGate, TakenDoesNotWaitForAWindowNobodyHolds) {
    WindowGate gate;
    EXPECT_TRUE(gate.taken(milliseconds(0)));
    gate.given(aWindow(), 1280, 720);
    EXPECT_TRUE(gate.taken(milliseconds(0)));
    WindowGate::Held held;
    EXPECT_FALSE(gate.hold(&held, milliseconds(0)));
}

TEST(WindowGate, AnotherSizeIsReportedUntilTheWindowIsHeldAgain) {
    WindowGate gate;
    const std::shared_ptr<void> window = aWindow();
    gate.given(window, 1280, 720);
    WindowGate::Held held;
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    gate.given(window, 720, 1280);
    EXPECT_TRUE(gate.change() == Change::Resized);
    EXPECT_TRUE(gate.change() == Change::Resized);
    gate.released();
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    EXPECT_EQ(held.width, 720);
    EXPECT_EQ(held.height, 1280);
    EXPECT_TRUE(gate.change() == Change::None);
}

TEST(WindowGate, TheSameSizeAgainIsNoChange) {
    WindowGate gate;
    const std::shared_ptr<void> window = aWindow();
    gate.given(window, 1280, 720);
    WindowGate::Held held;
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    gate.given(window, 1280, 720);
    EXPECT_TRUE(gate.change() == Change::None);
}

TEST(WindowGate, AnotherWindowInItsPlaceIsALoss) {
    WindowGate gate;
    gate.given(aWindow(), 1280, 720);
    WindowGate::Held held;
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    const std::shared_ptr<void> second = aWindow();
    gate.given(second, 1280, 720);
    EXPECT_TRUE(gate.change() == Change::Taken);
    gate.released();
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    EXPECT_TRUE(held.window == second);
}

TEST(WindowGate, TakenAndGivenBackBeforeNanoLooksIsStillALoss) {
    WindowGate gate;
    const std::shared_ptr<void> window = aWindow();
    gate.given(window, 1280, 720);
    WindowGate::Held held;
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    EXPECT_FALSE(gate.taken(milliseconds(0)));
    gate.given(window, 1280, 720);
    EXPECT_TRUE(gate.change() == Change::Taken);   // its surface is of the one that went
}

TEST(WindowGate, WaitingForItsReturn) {
    WindowGate gate;
    gate.given(aWindow(), 1280, 720);
    WindowGate::Held held;
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    EXPECT_FALSE(gate.taken(milliseconds(0)));
    gate.released();
    EXPECT_FALSE(gate.waitGiven(milliseconds(5)));
    EXPECT_TRUE(gate.change() == Change::None);
    gate.given(aWindow(), 960, 720);
    EXPECT_TRUE(gate.change() == Change::Given);
    EXPECT_TRUE(gate.waitGiven(milliseconds(0)));
    ASSERT_TRUE(gate.hold(&held, milliseconds(0)));
    EXPECT_EQ(held.width, 960);
}

// The two sides at full speed: a taken() that says so returned with the window let go, every time.
TEST(WindowGate, ManyLossesInARow) {
    WindowGate gate;
    std::atomic<bool> stop{false};
    std::thread nano([&] {
        WindowGate::Held held;
        while (!stop) {
            if (!held.window) {
                gate.hold(&held, milliseconds(1));
            } else if (gate.change() == Change::Taken) {
                held = {};
                gate.released();
            }
        }
        held = {};
        gate.released();
    });
    for (int i = 0; i < 2000; i++) {
        std::shared_ptr<void> window = aWindow();
        const std::weak_ptr<void> watch = window;
        gate.given(std::move(window), 1280, 720);
        if (i % 3 == 0) std::this_thread::yield();
        ASSERT_TRUE(gate.taken(milliseconds(5000)));
        ASSERT_TRUE(watch.expired());
    }
    stop = true;
    nano.join();
}
