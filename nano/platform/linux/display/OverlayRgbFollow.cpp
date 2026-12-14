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


// Follow Screen over a game, the overlay's side (OverlayRgbFollow.h; W40-D12b, CU-W40-D12b-1).

#define LOG_TAG "ThimsyOverlayFollow"

#include "OverlayRgbFollow.h"

#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

#include <log/log.h>

namespace nanolinux {
namespace overlayfollow {

namespace {
struct Header {
    uint32_t magic, n, seq;
};
const uint8_t* slotOf(const void* map, uint32_t n, uint32_t seq) {
    return static_cast<const uint8_t*>(map) + kSampleHeader + static_cast<size_t>(seq & 1u) * n * n * 4u;
}
}  // namespace

size_t sampleBytes(int n) {
    if (n < kSampleNMin || n > kSampleNMax) return 0;
    return kSampleHeader + 2u * static_cast<size_t>(n) * static_cast<size_t>(n) * 4u;
}

uint32_t readSamples(const void* map, size_t size, uint8_t* out, size_t cap, int* n) {
    if (n) *n = 0;
    if (map == nullptr || size < kSampleHeader) return 0;
    const Header* h = static_cast<const Header*>(map);
    if (h->magic != kSampleMagic) return 0;
    const uint32_t hn = h->n;
    if (sampleBytes(static_cast<int>(hn)) == 0 || sampleBytes(static_cast<int>(hn)) > size) return 0;
    if (n) *n = static_cast<int>(hn);
    const size_t one = static_cast<size_t>(hn) * hn * 4u;
    if (out == nullptr || cap < one) return 0;
    // The hook's two slots: sample seq is in slot seq & 1, and seq is published after its slot is
    // written. While seq stays as it was read, the hook is at most writing the other slot, so the
    // copy is whole. One higher is not enough: once the hook has published seq + 1 it may already
    // be writing seq + 2 into the slot being copied. A copy the hook overtook is made again from
    // the newer sample, a few times (kSampleReadTries); after that, 0 and the next tick.
    for (int tries = 0; tries < kSampleReadTries; tries++) {
        const uint32_t seq = __atomic_load_n(&h->seq, __ATOMIC_ACQUIRE);
        if (seq == 0) return 0;
        memcpy(out, slotOf(map, hn, seq), one);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&h->seq, __ATOMIC_RELAXED) == seq) return seq;
    }
    return 0;
}

std::string sampleLine(const nanorgbfollow::GameRequest& r) {
    if (!r.on) return "sample off\n";
    const int n = std::max(kSampleNMin, std::min(kSampleNMax, r.n));
    const int fps = std::max(1, std::min(60, r.fps));
    return "sample " + std::to_string(n) + " " + std::to_string(fps) + " " + (r.preFx ? "1" : "0") + "\n";
}

GameFollow::GameFollow(Env env) : env_(std::move(env)) {
    if (!env_.rates) env_.rates = [] { return nanorgbfollow::readRates(); };
    if (!env_.screenLevel) env_.screenLevel = [] { return -1.0f; };
}

GameFollow::~GameFollow() { unmap(); }

void GameFollow::unmap() {
    if (map_ != nullptr) munmap(map_, bytes_);
    map_ = nullptr;
    bytes_ = 0;
    lastSeq_ = 0;
}

std::string GameFollow::tick(int64_t nowMs, bool connected, int* waitMs) {
    *waitMs = -1;
    if (!connected) {
        // No game's frames to sample; the hook's own `sample` state went with its connection.
        if (wasConnected_) onLost();
        wasConnected_ = false;
        return std::string();
    }
    if (!wasConnected_) {
        wasConnected_ = true;
        nextCheckMs_ = nowMs;   // a new connection: told at once
    }
    std::string line;
    if (nowMs >= nextCheckMs_) {
        nextCheckMs_ = nowMs + kRecheckMs;
        const nanorgbfollow::GameRequest r = env_.request ? env_.request() : nanorgbfollow::GameRequest();
        if (r.on) rates_ = env_.rates();
        if (!sentValid_ || r != sent_) {
            line = sampleLine(r);
            if (r.on && !(sentValid_ && sent_.on)) {
                ALOGI("follow: over the game, %dx%d at %d a second, %s", r.n, r.n, r.fps,
                      r.preFx ? "before the shader" : "as shown");
                nextSampleMs_ = nowMs;
            }
            if (!r.on && sentValid_ && sent_.on) ALOGI("follow: off over the game (%d samples read)", read_);
            // The gate closed: the colour is left alone, and the first sample after it goes out at once.
            if (!r.on) follower_.reset();
            sent_ = r;
            sentValid_ = true;
        }
    }
    int64_t next = nextCheckMs_;
    if (sent_.on && map_ != nullptr) {
        if (nowMs >= nextSampleMs_) {
            // Rounded up: the Follower samples only once a whole period (1000.0 / fps) has passed,
            // so a wake a fraction of a millisecond early (166 ms for 6 a second) would sample
            // nothing and the sample would come a whole wait later, at half the rate asked for.
            const int fps = std::max(1, sent_.fps);
            nextSampleMs_ = nowMs + (1000 + fps - 1) / fps;
            nanorgbfollow::Rates rates = rates_;
            rates.fps = sent_.fps;
            follower_.tick(static_cast<double>(nowMs), rates, env_.rampHere,
                           [this](int& R, int& G, int& B) { return sample(R, G, B); },
                           [this](const std::string& hex) {
                               if (env_.publish) env_.publish(hex);
                           });
        }
        next = std::min(next, nextSampleMs_);
    }
    *waitMs = static_cast<int>(std::max<int64_t>(0, next - nowMs));
    return line;
}

void GameFollow::unsent() { sentValid_ = false; }

bool GameFollow::sample(int& R, int& G, int& B) {
    int n = 0;
    readSamples(map_, bytes_, nullptr, 0, &n);
    if (n <= 0) return false;
    px_.resize(static_cast<size_t>(n) * n * 4u);
    const uint32_t seq = readSamples(map_, bytes_, px_.data(), px_.size(), &n);
    // None yet, a torn copy, or the one already read: the colour holds.
    if (seq == 0 || seq == lastSeq_) return false;
    lastSeq_ = seq;
    read_++;
    return nanorgbfollow::colourOf(px_.data(), n, n, n * 4, env_.screenLevel(), R, G, B);
}

void GameFollow::onSamples(int n, int fd) {
    const size_t want = sampleBytes(n);
    struct stat st;
    if (want == 0 || fstat(fd, &st) != 0 || static_cast<size_t>(st.st_size) != want) {
        ALOGW("follow: `samples %d` with a map of the wrong size: refused", n);
        close(fd);
        return;
    }
    void* map = mmap(nullptr, want, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (map == MAP_FAILED) {
        ALOGW("follow: cannot map the hook's samples");
        return;
    }
    unmap();
    map_ = map;
    bytes_ = want;
}

void GameFollow::onLost() {
    unmap();
    wasConnected_ = false;   // the next connection is told at once
    sentValid_ = false;
    sent_ = nanorgbfollow::GameRequest();
    follower_.reset();
}

}  // namespace overlayfollow
}  // namespace nanolinux
