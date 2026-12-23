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

// Hands the window between the system, which gives it and takes it away on a thread of its own (the app's main
// thread, in the callbacks of the SurfaceView), and Nano, which draws on it on the render thread (AL-05).
//
//   - given() and taken() are the system's side. taken() waits until Nano no longer draws on the window, for
//     a bounded time: Android destroys the window when its callback returns, and a callback that never
//     returned would freeze the app.
//   - The rest is Nano's side. While nothing happens a frame costs one atomic read here, no lock.
//
// Whoever holds the window keeps a reference (the shared_ptr), so a Nano that is late still draws on a window
// that exists, whatever the system did with it. The Android app and the host share this file; the unit test
// is nano/test/unit/window_gate_test.cpp.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

namespace nanoapp {

class WindowGate {
public:
    enum class Change {
        None,
        Taken,     // the window Nano holds is no longer the system's: let it go
        Given,     // Nano holds none and there is one
        Resized,   // the window Nano holds has another size
    };
    struct Held {
        std::shared_ptr<void> window;
        int width = 0;
        int height = 0;
    };

    // --- the system's side ---

    // A window to draw on, or another size of the one given last.
    void given(std::shared_ptr<void> window, int width, int height) {
        if (!window || width <= 0 || height <= 0) return;
        std::lock_guard<std::mutex> lock(mMu);
        if (window.get() != mWindow.get()) mSerial++;
        mWindow = std::move(window);
        mWidth = width;
        mHeight = height;
        touchedLocked();
    }

    // The window goes away. true once Nano has let it go, false when it had not within `limit`.
    bool taken(std::chrono::milliseconds limit) {
        std::unique_lock<std::mutex> lock(mMu);
        mWindow.reset();
        mSerial++;
        touchedLocked();
        return mCv.wait_for(lock, limit, [this] { return !mHeld.window; });
    }

    // --- Nano's side: the render thread ---

    // Takes hold of the window; waits for one for `limit`. false when there was none.
    bool hold(Held* out, std::chrono::milliseconds limit) {
        std::unique_lock<std::mutex> lock(mMu);
        if (!mCv.wait_for(lock, limit, [this] { return mWindow != nullptr; })) return false;
        mHeld = Held{mWindow, mWidth, mHeight};
        mHeldSerial = mSerial;
        mSeen = mVersion.load(std::memory_order_relaxed);
        *out = mHeld;
        return true;
    }

    // What the system did since hold() or released(). Resized is reported until the window is held again.
    Change change() {
        if (mVersion.load(std::memory_order_acquire) == mSeen) return Change::None;
        std::lock_guard<std::mutex> lock(mMu);
        if (mHeld.window) {
            if (mSerial != mHeldSerial) return Change::Taken;
            if (mWidth != mHeld.width || mHeight != mHeld.height) return Change::Resized;
        } else if (mWindow) {
            return Change::Given;
        }
        mSeen = mVersion.load(std::memory_order_relaxed);
        return Change::None;
    }

    // Nano draws on the window no more: the system's taken() may return.
    void released() {
        std::shared_ptr<void> last;   // its reference goes outside the lock
        std::lock_guard<std::mutex> lock(mMu);
        last.swap(mHeld.window);
        mHeld = Held{};
        mCv.notify_all();
    }

    // Waits for a window while Nano holds none.
    bool waitGiven(std::chrono::milliseconds limit) {
        std::unique_lock<std::mutex> lock(mMu);
        return mCv.wait_for(lock, limit, [this] { return mWindow != nullptr; });
    }

private:
    void touchedLocked() {
        mVersion.fetch_add(1, std::memory_order_release);
        mCv.notify_all();
    }

    std::mutex mMu;
    std::condition_variable mCv;
    std::shared_ptr<void> mWindow;   // the system's window now, or null
    int mWidth = 0, mHeight = 0;
    uint64_t mSerial = 0;            // goes up when the window is another one, or none
    Held mHeld;                      // what Nano holds
    uint64_t mHeldSerial = 0;
    std::atomic<uint32_t> mVersion{0};
    uint32_t mSeen = 0;              // the render thread's
};

}  // namespace nanoapp
