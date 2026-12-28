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

// nano-rescue's layer, kept off its recovery loop (PLAN.md section 4). The loop that reads the
// controller, watches the overlay and closes the stuck app must never wait on SurfaceFlinger: when
// the display is stuck too, Surface::lock (dequeueBuffer), unlockAndPost or a transaction can block
// for good, and the menu would stop taking input before its blind-mode timer even started.
//
// So the loop paints into a frame of its own memory (lock), and post hands a copy to a render thread,
// which alone makes the SurfaceFlinger calls (SurfaceBackend): it locks the layer's buffer, copies the
// frame in, posts it, applies show and hide, and counts the frames that reached the screen. Nothing
// the loop calls waits for that thread; when it is stuck, the newest frame and the wanted visibility
// wait for it, presentedFrames stops moving, and the core goes blind after kPresentMs as it does when
// the present signal alone is missing.
//
// The same thread follows the screen (follow): every second while hidden, four times a second while
// shown, and at once when the layer shows, so the menu is always on the screen that shows now (a
// monitor that took the main screen, a panel that went off) and moves with it while it is up. The
// menu's first frame goes before the show, or the layer would come up with the last menu's picture;
// the look comes after both, so a SurfaceFlinger slow to answer it holds neither back.
#pragma once

#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "NanoCpuRaster.h"
#include "NanoRescueCore.h"

namespace android {
namespace nanorescuecore {

// The layer's buffer: its size in buffer pixels and the rotation the menu is drawn at.
struct Geometry {
    int w = 0, h = 0, rot = 0;
    bool operator==(const Geometry& o) const { return w == o.w && h == o.h && rot == o.rot; }
    bool operator!=(const Geometry& o) const { return !(*this == o); }
};

// What a look at the displays found.
struct DisplayCheck {
    bool changed = false;   // the displays changed since the last look (one added or gone, a layer stack moved)
    bool moved = false;     // the layer was set up again, for g (shown at once when it is up)
    Geometry g;
};

// The SurfaceFlinger side. Called from AsyncSurface's render thread only; any call may block.
class SurfaceBackend {
public:
    virtual ~SurfaceBackend() = default;
    // The whole next buffer (its pixels, size and stride). false: none.
    virtual bool lock(nanoraster::Canvas* out) = 0;
    virtual void post() = 0;
    virtual void show(bool on) = 0;
    virtual uint64_t presentedFrames() = 0;
    // The displays may have changed (a monitor, a screen switched off or on, the rotation): the layer
    // goes on the screen that shows now (nanodisplay::rescuePlace). shown: the layer is up, so a new
    // one shows at once.
    virtual DisplayCheck follow(bool shown) = 0;
};

class AsyncSurface : public Surface {
public:
    // How often the render thread looks at the present signal while shown, and at the displays while
    // hidden and while shown.
    static constexpr int64_t kShownPollMs = 50;
    static constexpr int64_t kIdlePollMs = 1000;
    static constexpr int64_t kShownFollowMs = 250;

    // threadInit runs first on the render thread (the device raises its priority and connects to
    // SurfaceFlinger there). A backend that has no size before that is given an empty g: the first look
    // at the displays, right after threadInit, brings it.
    AsyncSurface(SurfaceBackend& backend, Geometry g, std::function<void()> threadInit = nullptr)
        : mBackend(backend), mGeometry(g) {
        mThread = std::thread([this, threadInit] {
            if (threadInit) threadInit();
            run();
        });
    }
    // Waits for the render thread: the backend must return from the call it is in.
    ~AsyncSurface() override {
        {
            std::lock_guard<std::mutex> lk(mMutex);
            mStop = true;
        }
        mCv.notify_all();
        if (mThread.joinable()) mThread.join();
    }

    // The loop's frame, in its own memory: never waits on the render thread.
    bool lock(nanoraster::Canvas* out, const std::vector<nanoraster::Rect>&) override {
        Geometry g;
        {
            std::lock_guard<std::mutex> lk(mMutex);
            g = mGeometry;
        }
        if (g.w <= 0 || g.h <= 0) return false;
        if (g != mFrameGeometry) {
            mFrame.assign((size_t)g.w * g.h, 0);
            mFrameGeometry = g;
        }
        *out = nanoraster::Canvas{mFrame.data(), g.w, g.h, g.w, g.rot};
        return true;
    }

    // Hands the frame to the render thread (the newest wins over one it has not taken yet).
    void post() override {
        {
            std::lock_guard<std::mutex> lk(mMutex);
            mPending = mFrame;
            mPendingGeometry = mFrameGeometry;
            mHavePending = true;
        }
        mCv.notify_all();
    }

    void show(bool on) override {
        {
            std::lock_guard<std::mutex> lk(mMutex);
            mWantShown = on;
        }
        mCv.notify_all();
    }

    uint64_t presentedFrames() override { return mPresented.load(); }

    void logicalSize(int* lw, int* lh) override {
        Geometry g;
        {
            std::lock_guard<std::mutex> lk(mMutex);
            g = mGeometry;
        }
        const bool swap = g.rot == 90 || g.rot == 270;
        *lw = swap ? g.h : g.w;
        *lh = swap ? g.w : g.h;
    }

    uint64_t displayChanges() override { return mDisplayChanges.load(); }
    uint64_t layerMoves() override { return mLayerMoves.load(); }

    // Frames the render thread has handed to the backend (for tests and logs).
    uint64_t framesSent() const { return mSent.load(); }

private:
    void run() {
        bool shown = false;
        bool sized;
        {
            std::lock_guard<std::mutex> lk(mMutex);
            sized = mGeometry.w > 0 && mGeometry.h > 0;
        }
        if (!sized) follow(false);
        auto lastFollow = std::chrono::steady_clock::now();
        std::vector<nanoraster::Pixel> work;
        for (;;) {
            bool frame = false;
            Geometry fg;
            {
                std::unique_lock<std::mutex> lk(mMutex);
                const auto wait = std::chrono::milliseconds(shown || mWantShown ? kShownPollMs : kIdlePollMs);
                mCv.wait_for(lk, wait, [&] { return mStop || mHavePending || mWantShown != shown; });
                if (mStop) return;
                if (mHavePending) {
                    work.swap(mPending);
                    fg = mPendingGeometry;
                    mHavePending = false;
                    frame = true;
                }
            }
            if (frame) send(work, fg);
            // Read after the frame, whose buffer can take a while: a show asked for meanwhile goes out
            // now, not behind a look at the displays.
            bool want;
            {
                std::lock_guard<std::mutex> lk(mMutex);
                want = mWantShown;
            }
            const bool showing = want && !shown;
            if (want != shown) {
                mBackend.show(want);
                shown = want;
            }
            mPresented.store(mBackend.presentedFrames());
            const auto now = std::chrono::steady_clock::now();
            // As the layer shows, and then regularly: on the screen that shows now (the core repaints
            // for a move).
            if (showing || now - lastFollow >= std::chrono::milliseconds(shown ? kShownFollowMs : kIdlePollMs)) {
                lastFollow = now;
                follow(shown);
            }
        }
    }

    void follow(bool shown) {
        const DisplayCheck c = mBackend.follow(shown);
        if (!c.changed && !c.moved) return;
        std::lock_guard<std::mutex> lk(mMutex);
        if (c.moved) mGeometry = c.g;
        // After the geometry: the core that sees either lays out for the new one. A move alone (the
        // layer following the overlay's UI in dual screen) is no display change for the stall detector.
        if (c.changed) mDisplayChanges++;
        else mLayerMoves++;
    }

    void send(const std::vector<nanoraster::Pixel>& px, const Geometry& g) {
        nanoraster::Canvas buf;
        if (!mBackend.lock(&buf)) return;
        // A frame painted for another geometry (the layer was set up again meanwhile) is not copied;
        // the buffer is still posted, so the queue moves on.
        if (buf.px != nullptr && buf.w == g.w && buf.h == g.h && px.size() >= (size_t)g.w * g.h) {
            for (int y = 0; y < g.h; y++)
                memcpy(buf.px + (size_t)y * buf.stride, px.data() + (size_t)y * g.w, (size_t)g.w * sizeof(nanoraster::Pixel));
        }
        mBackend.post();
        mSent++;
    }

    SurfaceBackend& mBackend;
    std::mutex mMutex;
    std::condition_variable mCv;
    bool mStop = false;
    Geometry mGeometry;                       // under mMutex
    std::vector<nanoraster::Pixel> mPending;  // under mMutex
    Geometry mPendingGeometry;                // under mMutex
    bool mHavePending = false;                // under mMutex
    bool mWantShown = false;                  // under mMutex
    std::atomic<uint64_t> mPresented{0};
    std::atomic<uint64_t> mSent{0};
    std::atomic<uint64_t> mDisplayChanges{0};
    std::atomic<uint64_t> mLayerMoves{0};
    // The loop's own frame.
    std::vector<nanoraster::Pixel> mFrame;
    Geometry mFrameGeometry;
    std::thread mThread;
};

}  // namespace nanorescuecore
}  // namespace android
