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
// The stages are nano/GammaEqDsp.h's, compiled as they are: a copy of AudioFlinger's
// GammaEQ modules. EqChain.cpp is the only file that includes it. process() is the apply step
// after the gate, in AudioFlinger's order:
//
//     S16 -> float (/ 32768), preamp, speaker PEQ (its pregain, stage 1, stage 2, soft limit),
//     CrystalizerLite, Low Band Protector, Mid Protector, StereoWidenerHB, postgain,
//     float -> S16 (* 32768, clamped, lrintf)
//
// Two differences, neither changing a sample: the stages' parameters are loaded when a key changes
// (load()), not polled once a second, and each stage's coefficients are worked out at that load
// rather than once per buffer (updateCoef reads only the parameters and the rate). The sample rate
// is the stream's (48000 on every Thimsy dmix; Android always passes 48000).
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

    // Loads every stage's parameters and the two global gains from snap, through GammaEqDsp.h's own
    // loaders (loadSpeakerPEQFromProps, crystLoad, lbpLoad, mpLoad, wideLoad), and works out the
    // coefficients for rate. A stage's filter state is kept, as on Android: the PEQ clears its own
    // when it is switched on from off. The numbers are read with a decimal point whatever locale the
    // game has set.
    void load(const Snapshot& snap, unsigned rate);

    // False when no stage is on and both gains are 0 dB: Android's sink then leaves the buffer as
    // it is, and so does the plugin (a plain copy).
    bool active() const;

    // The chain over `frames` interleaved stereo S16 frames, in place.
    void process(int16_t* interleaved, size_t frames);

 private:
    struct Stages;
    std::unique_ptr<Stages> s_;
    float preamp_ = 1.0f;
    float postamp_ = 1.0f;
    float tmp_[2 * kChunkFrames];
};

}  // namespace thimsyeq
