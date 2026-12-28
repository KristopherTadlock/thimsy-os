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

// The GammaEQ chain on interleaved stereo S16 (FEATURE-GAPS S-15; DECISIONS.md CU-EQ-2).
//
// The chain is nano/GammaEqDsp.h's, the same file Android's AudioFlinger is to run; EqChain.cpp is the
// only file here that includes it. This class turns S16 into float (/ 32768) and back (* 32768, clamped,
// lrintf), and reads the settings from a snapshot. The order of the stages, the fade and the limiter are
// in the header.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <memory>

#include "EqProps.h"

namespace thimsyeq {

class EqChain {
 public:
    // Frames converted to float at a time (the work buffer is 2 * kChunkFrames floats).
    static constexpr size_t kChunkFrames = 256;

    EqChain();
    ~EqChain();
    EqChain(const EqChain&) = delete;
    EqChain& operator=(const EqChain&) = delete;

    // A stream opened, or its rate is known now: snap's settings from the first sample on, no fade.
    // nullptr: the gate is closed, the plain input. The numbers are read with a decimal point whatever
    // locale the game has set.
    void start(const Snapshot* snap, unsigned rate);

    // The settings, or the gate (nullptr: closed), while the stream plays. What changes fades in over
    // fadeFrames(); nothing happens when the sound stays the same.
    void set(const Snapshot* snap);

    // False when nothing is on and no fade runs: the samples would stay as they are, and the plugin makes
    // a plain copy.
    bool busy() const;

    // The length of a fade, 20 ms.
    size_t fadeFrames() const;

    // The chain over `frames` interleaved stereo S16 frames, in place.
    void process(int16_t* interleaved, size_t frames);

 private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    float tmp_[2 * kChunkFrames];
};

}  // namespace thimsyeq
