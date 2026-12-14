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


// Follow Screen over a game, `nano --overlay`'s side (W40-D12b; docs/linux/DECISIONS.md CU-W40-D12b-1).
// At the home, Nano samples its own presented frame (NanoMenuRgbFollow.cpp). Over a game the frames
// are the game's, and only the plane hook inside it holds them (linux/src/libthimsy-plane,
// src/shell/sample.c), so the work is split the way Android splits it with SurfaceFlinger:
//
//   - the overlay asks for samples on overlay.sock (`sample <n> <fps> <prefx>`, or `sample off`)
//     with the shared rules (nanorgbfollow::readGameRequest: the gate, Sample Size, Sampling FPS,
//     Pre-FX Sampling), at connect and whenever they change (looked at once a second while a hook is
//     connected: no key is read per frame);
//   - the hook draws the game's frame into n x n pixels at that rate and hands them over in shared
//     memory (`samples <n>` + one sealed memfd: a header and two slots under a seqlock);
//   - the overlay runs the shared Follower over each new sample with the shared colourOf, and the
//     colour goes out through platform/seams/RgbFollow.h's Linux part (sys.thimsy.leds.follow), the
//     same key and the same pipeline as at the home.
//
// The samples' layout and lines are reimplemented here from the hook's documentation
// (core/menu_proto.h; I5: Nano's Apache code and the MIT hook share no source); overlay_plane_test
// checks them against the bytes and lines the hook writes.
//
// Threads: one GameFollow belongs to the plane's link thread. tick() is called outside the plane's
// lock (it reads keys and writes the colour); onSamples() and onLost() under it, all on that thread.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

#include "NanoRgbFollow.h"

namespace nanolinux {
namespace overlayfollow {

// The shared samples (the hook's core/menu_proto.h): a 64-byte header (u32 magic 'TSMP', u32 n, u32
// seq, zeros), then two slots of n x n RGBA pixels (byte 0 R), sample seq in slot seq & 1.
constexpr uint32_t kSampleMagic = 0x504d5354u;
constexpr size_t kSampleHeader = 64;
constexpr int kSampleNMin = 8;
constexpr int kSampleNMax = 256;

// The map's size for n samples a side; 0 when n is out of range.
size_t sampleBytes(int n);

// How often one read copies again when the hook published a sample during the copy.
constexpr int kSampleReadTries = 3;

// The newest whole sample copied into out (n * n * 4 bytes): its seq, or 0 when there is none yet,
// the map is not one, out is too small, or the hook published a sample during each of
// kSampleReadTries copies (read again later). Whole: seq was the same before and after the copy.
uint32_t readSamples(const void* map, size_t size, uint8_t* out, size_t cap, int* n);

// overlay.sock's `sample` line for a request (with its newline): `sample off` when it is off.
std::string sampleLine(const nanorgbfollow::GameRequest& r);

// What GameFollow needs from the platform (main_linux: the Linux Follow Screen seam; tests: fakes).
struct Env {
    std::function<nanorgbfollow::GameRequest()> request;   // the gate and the keys now
    std::function<nanorgbfollow::Rates()> rates;           // Sampling FPS and the ramp's
    std::function<float()> screenLevel;                    // 0..1, < 0 unknown
    std::function<void(const std::string& hex)> publish;   // "#RRGGBB", only on a change
    bool rampHere = false;                                 // the seam's rampHere()
};

// How often the keys are looked at again while a hook is connected.
constexpr int kRecheckMs = 1000;

class GameFollow {
 public:
    explicit GameFollow(Env env);
    ~GameFollow();
    GameFollow(const GameFollow&) = delete;
    GameFollow& operator=(const GameFollow&) = delete;

    // Once per link-loop pass, outside the plane's lock. connected: a hook is connected. Returns the
    // `sample` line to send now ("" when nothing changed); *waitMs is how long the link thread may
    // sleep before the next call (-1: until something else wakes it).
    std::string tick(int64_t nowMs, bool connected, int* waitMs);
    // The line tick() returned could not be sent: it is sent again at the next look.
    void unsent();
    // `samples <n>` with its fd (taken: closed here). A map of the wrong size is refused.
    void onSamples(int n, int fd);
    // The hook's connection went.
    void onLost();

    bool mapped() const { return map_ != nullptr; }
    int samplesRead() const { return read_; }

 private:
    void unmap();
    bool sample(int& R, int& G, int& B);

    Env env_;
    nanorgbfollow::GameRequest sent_;
    bool sentValid_ = false;
    bool wasConnected_ = false;
    int64_t nextCheckMs_ = 0;
    int64_t nextSampleMs_ = 0;
    nanorgbfollow::Rates rates_;
    nanorgbfollow::Follower follower_;
    void* map_ = nullptr;
    size_t bytes_ = 0;
    uint32_t lastSeq_ = 0;
    int read_ = 0;
    std::vector<uint8_t> px_;
};

}  // namespace overlayfollow
}  // namespace nanolinux
