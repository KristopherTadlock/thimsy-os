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

// NanoMenu's detached workers that wait for their next job on one of its condition variables (the media
// metadata writer, the music player's commands, the DS banners), and those that look at something again
// and again (the USB-C port, the write buffer). They are never joined, since a job can stall on storage
// or on the audio server, so they were still waiting when the home left for a game and ~NanoMenu
// destroyed what they wait on. bionic lets that pass; glibc's pthread_cond_destroy waits for
// the last waiter, so on Linux the home never ended and the game never started.
//
// Each worker holds enter()'s token for as long as its thread runs and ends when quitting() turns true;
// ~NanoMenu says quit(), wakes each condition variable and gives them a moment.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

namespace android {

class NanoWorkerExit {
 public:
    // One running worker: the thread's function object holds it, so it goes when the thread ends. It
    // may outlive this object (a worker still busy after waitEnded's time).
    using Token = std::shared_ptr<void>;

    Token enter() {
        std::shared_ptr<State> s = mState;
        {
            std::lock_guard<std::mutex> lk(s->mu);
            s->running++;
        }
        return Token(s.get(), [s](void*) {
            std::lock_guard<std::mutex> lk(s->mu);
            s->running--;
            s->ended.notify_all();
        });
    }

    bool quitting() const { return mQuit.load(std::memory_order_acquire); }
    const std::atomic<bool>& quitFlag() const { return mQuit; }   // quitting(), for a long read that is given a flag
    // quitting() for a worker that can outlive this object (a download ends when the network lets it): asked
    // before it uses anything of the menu's.
    std::function<bool()> quitAsker() const {
        return [s = mState] {
            std::lock_guard<std::mutex> lk(s->mu);
            return s->quit;
        };
    }
    void quit() {
        mQuit.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lk(mState->mu);
            mState->quit = true;
        }
        mState->pause.notify_all();
    }

    // A worker's pause of `ms` between two looks, cut short by quit(): false when the worker is to end.
    bool pauseMs(int64_t ms) const {
        std::shared_ptr<State> s = mState;
        std::unique_lock<std::mutex> lk(s->mu);
        return !s->pause.wait_for(lk, std::chrono::milliseconds(ms), [&s] { return s->quit; });
    }

    // Wakes the workers that wait on `cv` under `mu`, after quit(): the lock closes the gap between a
    // worker's look at quitting() and its wait.
    static void wake(std::mutex& mu, std::condition_variable& cv) {
        { std::lock_guard<std::mutex> lk(mu); }
        cv.notify_all();
    }

    // Whether every worker has ended, waiting up to `ms` for the ones in the middle of a job.
    bool waitEnded(int ms) const {
        std::unique_lock<std::mutex> lk(mState->mu);
        return mState->ended.wait_for(lk, std::chrono::milliseconds(ms), [this] { return mState->running == 0; });
    }

 private:
    struct State {
        std::mutex mu;
        std::condition_variable ended, pause;
        int running = 0;
        bool quit = false;
    };
    std::shared_ptr<State> mState = std::make_shared<State>();
    std::atomic<bool> mQuit{false};
};

}  // namespace android
