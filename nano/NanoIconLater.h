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

// Icon textures made later. A menu's rows hold their icons' textures by value, so the menu can't be
// built before the textures have names; their pixels (a PNG each, 10 to 30 ms on an A55) can come
// after. The render thread makes the names and gives each picture's work here; worker threads do it,
// oldest first, and the render thread uploads what is done (next). What is drawn before its pixels
// are there is asked for by its name (take): made on the spot, or waited for if a worker is at it.
// No GL here. Every call is the render thread's; the workers touch only the jobs.
#pragma once

#include <pthread.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "NanoThreadPriority.h"

namespace android {
namespace iconlater {

struct Pixels {
    std::vector<uint8_t> px;   // RGBA
    int w = 0, h = 0;
    bool mip = false;          // drawn much smaller than it is
};

// Fills an icon's picture (px[0]) and, for a job of two textures, its normal map (px[1]). On any thread,
// so it holds what it needs by value. False: nothing to show.
using Make = std::function<bool(Pixels* px)>;

struct Made {
    unsigned tex[2] = {0, 0};   // 0: none, or deleted meanwhile
    Pixels px[2];
    bool ok = false;
};

class Later {
 public:
    static constexpr int kWorkers = 3;      // beside the render thread
    static constexpr int kMostDone = 12;    // made but not uploaded: the workers wait then

    Later() = default;
    Later(const Later&) = delete;
    Later& operator=(const Later&) = delete;
    ~Later() { stop(); }

    // Work still to be made or uploaded: one compare, for the draw calls.
    bool any() const { return !jobs_.empty(); }
    size_t left() const { return jobs_.size(); }

    void add(unsigned tex, unsigned second, Make make) {
        auto job = std::make_shared<Job>();
        job->out.tex[0] = tex;
        job->out.tex[1] = second;
        job->make = std::move(make);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            jobs_.push_back(std::move(job));
        }
        work_.notify_one();
    }

    // The job of `tex`, for a draw that needs it now. False: it has its pixels, or is not one of these.
    bool take(unsigned tex, Made* out) {
        if (tex == 0 || jobs_.empty()) return false;
        std::unique_lock<std::mutex> lock(mutex_);
        for (auto it = jobs_.begin(); it != jobs_.end(); ++it) {
            const std::shared_ptr<Job> job = *it;
            if (job->out.tex[0] != tex && job->out.tex[1] != tex) continue;
            if (job->state == State::Waiting) {
                job->state = State::Making;
                lock.unlock();
                job->out.ok = job->make(job->out.px);
                lock.lock();
            } else {
                made_.wait(lock, [&] { return job->state == State::Done; });
                done_--;
            }
            remove(job);
            *out = std::move(job->out);
            lock.unlock();
            work_.notify_all();   // there may be room again
            return true;
        }
        return false;
    }

    // The oldest job that is done. With no worker (none could be started) the oldest is made here.
    bool next(Made* out) {
        if (jobs_.empty()) return false;
        std::unique_lock<std::mutex> lock(mutex_);
        for (const auto& job : jobs_) {
            if (job->state != State::Done) continue;
            const std::shared_ptr<Job> done = job;
            done_--;
            remove(done);
            *out = std::move(done->out);
            lock.unlock();
            work_.notify_all();
            return true;
        }
        if (!threads_.empty()) return false;
        const unsigned tex = jobs_.front()->out.tex[0] ? jobs_.front()->out.tex[0] : jobs_.front()->out.tex[1];
        lock.unlock();
        return take(tex, out);
    }

    // `tex` is deleted: GL gives its name to another texture, which this work must not reach.
    void cancel(unsigned tex) {
        if (tex == 0 || jobs_.empty()) return;
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& it : jobs_) {
            const std::shared_ptr<Job> job = it;
            unsigned* t = job->out.tex;
            if (t[0] != tex && t[1] != tex) continue;
            (t[0] == tex ? t[0] : t[1]) = 0;
            if (t[0] || t[1]) return;
            if (job->state == State::Done) done_--;
            job->dropped = true;
            remove(job);
            return;
        }
    }

    // Starts the workers, unless they are there or nothing is left.
    void start(int workers = kWorkers) {
        if (jobs_.empty() || !threads_.empty()) return;
        ending_ = false;
        for (int i = 0; i < workers; i++) {
            pthread_t t;
            if (nanoSmallThread(&t, &Later::entry, this) == 0) threads_.push_back(t);
        }
    }
    bool working() const { return !threads_.empty(); }

    // Ends the workers, each after the picture it is at. What is left stays to be made.
    void stop() {
        if (threads_.empty()) return;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ending_ = true;
        }
        work_.notify_all();
        for (pthread_t t : threads_) pthread_join(t, nullptr);
        threads_.clear();
    }

 private:
    enum class State { Waiting, Making, Done };
    struct Job {
        Made out;
        Make make;
        State state = State::Waiting;
        bool dropped = false;   // both its textures are gone while a worker is at it
    };

    static void* entry(void* self) {
        nanoThreadNormalPriority();   // not the render thread's SCHED_FIFO
        setpriority(PRIO_PROCESS, (int)syscall(SYS_gettid), 10);
        static_cast<Later*>(self)->work();
        return nullptr;
    }

    void work() {
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            std::shared_ptr<Job> job;
            if (ending_) return;
            if (done_ < kMostDone)
                for (const auto& j : jobs_)
                    if (j->state == State::Waiting) { job = j; break; }
            if (!job) {
                work_.wait(lock);
                continue;
            }
            job->state = State::Making;
            lock.unlock();
            const bool ok = job->make(job->out.px);
            lock.lock();
            job->out.ok = ok;
            job->state = State::Done;
            if (!job->dropped) done_++;
            made_.notify_all();
        }
    }

    // mutex_ is held.
    void remove(const std::shared_ptr<Job>& job) {
        for (auto it = jobs_.begin(); it != jobs_.end(); ++it)
            if (*it == job) { jobs_.erase(it); return; }
    }

    std::deque<std::shared_ptr<Job>> jobs_;   // changed by the render thread alone, under mutex_
    std::vector<pthread_t> threads_;          // the render thread's
    std::mutex mutex_;                        // the jobs' states, done_, ending_, and jobs_ against the workers
    std::condition_variable work_, made_;
    int done_ = 0;
    bool ending_ = false;
};

}  // namespace iconlater
}  // namespace android
