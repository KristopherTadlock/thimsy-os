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

// NanoFedQueue: the coded pictures on their way from a demuxer (.ts, .avi, a live channel) to NanoVideo's
// decoder. Every seek starts a new generation, so a picture from before it never reaches the decoder
// after it, and one from after it is never dropped. Header only, host-tested
// (test/unit/NanoFedQueue_test.cpp).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace nanovideo {

struct FedUnit {
    std::vector<uint8_t> es;
    int64_t ptsUs = 0;
    uint32_t gen = 0;   // the seek it belongs to
};

class FedQueue {
public:
    static constexpr size_t kMaxUnits = 24;             // about 0.8 s of pictures; holds the demuxer back
    static constexpr size_t kMaxBytes = 16u << 20;      // far above 24 pictures of a 100 Mbit/s clip's 0.8 s

    // Demuxer: one picture. Waits while the queue is full. False when the player is going away.
    bool push(const uint8_t* es, size_t len, int64_t ptsUs) {
        std::unique_lock<std::mutex> lk(mx_);
        const uint32_t gen = gen_;
        waiting_ = !room();
        cv_.wait(lk, [&] { return closed_ || gen_ != gen || room(); });
        waiting_ = false;
        if (closed_) return false;
        if (gen_ != gen) return true;   // a seek came while it waited: this picture is from before it
        appendLocked(es, len, ptsUs);
        lk.unlock();
        cv_.notify_all();
        return true;
    }

    // Demuxer: the same without waiting, for one that has sound to feed too. False: not taken, there is no
    // room now or the player is going away.
    bool tryPush(const uint8_t* es, size_t len, int64_t ptsUs) {
        {
            std::lock_guard<std::mutex> lk(mx_);
            if (closed_ || !room()) return false;
            appendLocked(es, len, ptsUs);
        }
        cv_.notify_all();
        return true;
    }

    // Demuxer: nothing more comes.
    void pushEos() {
        eos_.store(true);
        cv_.notify_all();
    }

    // Any thread: a seek. Empties the queue; the decoder flushes itself at its next takeFlush().
    void flush(double baseSec) {
        {
            std::lock_guard<std::mutex> lk(mx_);
            clearLocked();
            ++gen_;
            eos_.store(false);
            flushBase_ = baseSec;
            flush_.store(true);
        }
        cv_.notify_all();
    }
    bool flushPending() const { return flush_.load(); }

    // Decoder: true once per flush, with the time it goes to. What is queued by then is from after the seek.
    bool takeFlush(double* baseSec) {
        if (!flush_.load()) return false;
        std::lock_guard<std::mutex> lk(mx_);
        flush_.store(false);
        *baseSec = flushBase_;
        return true;
    }

    // Decoder: the next picture, waiting at most timeoutMs. False when there is none.
    bool pop(FedUnit& out, int timeoutMs) {
        std::unique_lock<std::mutex> lk(mx_);
        if (q_.empty()) {
            cv_.wait_for(lk, std::chrono::milliseconds(timeoutMs),
                         [this] { return !q_.empty() || closed_ || flush_.load(); });
        }
        if (q_.empty()) return false;
        out = std::move(q_.front());
        q_.pop_front();
        bytes_ -= out.es.size();
        lk.unlock();
        cv_.notify_all();
        return true;
    }

    // Decoder: it had no buffer for this one; it is the next again, unless a seek came in between.
    void giveBack(FedUnit&& u) {
        std::lock_guard<std::mutex> lk(mx_);
        if (u.gen != gen_) return;
        bytes_ += u.es.size();
        q_.push_front(std::move(u));
    }

    // Decoder: it was built again and starts at the next key picture; what waits is of no use to it,
    // except after a seek it has not seen yet, where the key picture itself waits.
    void drop() {
        {
            std::lock_guard<std::mutex> lk(mx_);
            if (!flush_.load()) clearLocked();
        }
        cv_.notify_all();
    }

    bool eos() const { return eos_.load(); }

    // The player goes away: nobody waits here any longer. open() makes the queue ready for a title.
    void close() {
        {
            std::lock_guard<std::mutex> lk(mx_);
            closed_ = true;
        }
        cv_.notify_all();
    }
    void open() {
        std::lock_guard<std::mutex> lk(mx_);
        clearLocked();
        closed_ = false;
        eos_.store(false);
        flush_.store(false);
    }

    size_t size() const {
        std::lock_guard<std::mutex> lk(mx_);
        return q_.size();
    }
    bool demuxerWaits() const {
        std::lock_guard<std::mutex> lk(mx_);
        return waiting_;
    }

private:
    bool room() const { return q_.empty() || (q_.size() < kMaxUnits && bytes_ < kMaxBytes); }
    void appendLocked(const uint8_t* es, size_t len, int64_t ptsUs) {
        FedUnit u;
        u.es.assign(es, es + len);
        u.ptsUs = ptsUs;
        u.gen = gen_;
        bytes_ += len;
        q_.push_back(std::move(u));
    }
    void clearLocked() {
        q_.clear();
        bytes_ = 0;
    }

    mutable std::mutex mx_;
    std::condition_variable cv_;
    std::deque<FedUnit> q_;
    size_t bytes_ = 0;
    uint32_t gen_ = 0;
    double flushBase_ = 0.0;
    bool closed_ = false;
    bool waiting_ = false;
    std::atomic<bool> eos_{false};
    std::atomic<bool> flush_{false};   // read without the lock by the decoder's short waits
};

}  // namespace nanovideo
