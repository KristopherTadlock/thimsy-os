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

// What the system says about the app (AppState.h), kept for a Nano that waits behind a game (AL-06). The
// Android app and the host share this file; the unit test is
// nano/test/host/headless/tests/app_gate_test.cpp.
#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>

#include "platform/seams/AppState.h"

namespace nanoapp {

class AppGate {
public:
    using Event = nanoseam::appstate::Event;
    using Clock = std::chrono::steady_clock;

    // --- the system's side ---
    void away() {
        std::lock_guard<std::mutex> lock(mMu);
        mFront = false;
        mWasAway = true;
    }
    void front() {
        std::lock_guard<std::mutex> lock(mMu);
        mFront = true;
        mCv.notify_all();
    }
    void lowMemory() {
        std::lock_guard<std::mutex> lock(mMu);
        mLowMemory = true;
        mCv.notify_all();
    }

    // --- Nano's side: the render thread ---

    // The game may already be in front when Nano gets here: then the app is away now.
    void expectAway(std::chrono::milliseconds patience) {
        std::lock_guard<std::mutex> lock(mMu);
        mWasAway = !mFront;
        mLowMemory = false;
        mGiveUp = Clock::now() + patience;
    }

    Event wait(std::chrono::milliseconds limit) {
        std::unique_lock<std::mutex> lock(mMu);
        const Clock::time_point until = Clock::now() + limit;
        for (;;) {
            if (mFront && mWasAway) return Event::Front;
            if (mLowMemory) {
                mLowMemory = false;
                return Event::LowMemory;
            }
            const Clock::time_point now = Clock::now();
            if (mFront && now >= mGiveUp) return Event::NeverLeft;
            if (now >= until) return Event::None;
            mCv.wait_until(lock, mFront && mGiveUp < until ? mGiveUp : until);
        }
    }

private:
    std::mutex mMu;
    std::condition_variable mCv;
    bool mFront = true;
    bool mWasAway = false;     // since expectAway()
    bool mLowMemory = false;
    Clock::time_point mGiveUp;
};

}  // namespace nanoapp
