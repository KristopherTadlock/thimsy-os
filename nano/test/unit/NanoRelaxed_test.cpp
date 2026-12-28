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

// NanoRelaxed and NanoStatusText (CU-NANO-HEAP): what a worker reads or writes beside the render
// thread. The two-thread cases are for the sanitizers: on the types they replace (a plain int64_t, a
// bare std::string) ThreadSanitizer names the race, and AddressSanitizer the string's freed memory.
#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <thread>

#include "NanoRelaxed.h"

using android::NanoRelaxed;
using android::NanoStatusText;

namespace {
enum Screen { MAIN, WIFI, BT };
}  // namespace

TEST(NanoRelaxed, IsUsedAsThePlainType) {
    static_assert(sizeof(NanoRelaxed<int64_t>) == sizeof(int64_t), "no lock beside the number");
    static_assert(sizeof(NanoRelaxed<bool>) == sizeof(bool), "no lock beside the flag");
    NanoRelaxed<int64_t> last{5};
    int64_t pointer = 0;
    pointer = last = 7;   // NanoMenuInput.cpp chains the stamps
    EXPECT_EQ(pointer, 7);
    EXPECT_EQ(10 - last, 3);
    NanoRelaxed<Screen> screen{MAIN};
    screen = BT;
    EXPECT_TRUE(screen == BT && screen != WIFI);
    switch (screen) {
        case BT: break;
        default: ADD_FAILURE();
    }
    NanoRelaxed<bool> on;
    EXPECT_FALSE(on);
    const bool open = pointer == 7 ? on : true;   // as the themes choose a dialog's flag
    EXPECT_FALSE(open);
}

TEST(NanoRelaxed, IsReadByAWorkerWhileItChanges) {
    NanoRelaxed<int64_t> last{0};
    std::atomic<bool> stop{false};
    int64_t seen = 0;
    bool back = false;
    std::thread poll([&] {
        while (!stop.load()) { const int64_t v = last; back = back || v < seen; seen = v; }
    });
    for (int64_t i = 1; i <= 100000; i++) last = i;
    stop.store(true);
    poll.join();
    EXPECT_FALSE(back);
    EXPECT_LE(seen, 100000);
}

TEST(NanoStatusText, IsShownUntilItsTimeIsOver) {
    NanoStatusText s;
    EXPECT_EQ(s.shown(0), "");
    s.set("Connecting...", 2000, 1000);
    EXPECT_EQ(s.shown(1000), "Connecting...");
    EXPECT_EQ(s.shown(2999), "Connecting...");
    EXPECT_EQ(s.shown(3000), "");
    s.set("Paired", 3000, 3000);   // the later one replaces it, with its own time
    EXPECT_EQ(s.shown(5999), "Paired");
    s.clear();
    EXPECT_EQ(s.shown(4000), "");
    s.set("Scan complete", 2000, 4500);   // a worker that ends after the clear still says so
    EXPECT_EQ(s.shown(5000), "Scan complete");
}

// The pairing worker's "Pair failed", the discovery worker's "Scan complete" and the frame that draws.
TEST(NanoStatusText, TwoWorkersSetItWhileAFrameDrawsIt) {
    const std::string a(40, 'a'), b(90, 'b');   // longer than a string keeps in itself
    NanoStatusText s;
    auto worker = [&s](const std::string& text) {
        for (int i = 0; i < 20000; i++) s.set(text, 60000);
    };
    std::thread one(worker, a), two(worker, b);
    int wrong = 0;
    for (int i = 0; i < 20000; i++) {
        const std::string now = s.shown();
        if (!now.empty() && now != a && now != b) wrong++;
    }
    one.join();
    two.join();
    EXPECT_EQ(wrong, 0);
}
