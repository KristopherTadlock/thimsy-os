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

// The GammaEQ chain (EqChain.h) on nano/GammaEqDsp.h's stages.

#include "EqChain.h"

#include <locale.h>
#include <math.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

// GammaEqDsp.h as Android compiles it: its property calls are compat/cutils/properties.h's (they read
// the PropScope's snapshot), its std::atomic and std::min come from the headers above (bionic's
// headers bring them in on Android). Warnings the header was never built against are not ours to
// fix here: the stages stay as AudioFlinger's copy has them (the header's own rule: "keep the two
// copies identical").
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#include "GammaEqDsp.h"
#pragma GCC diagnostic pop

namespace thimsyeq {

namespace {

// The calling thread in the "C" locale while this lives. The chain runs inside the game, which may
// have taken the System Language's locale: with its decimal comma the header's atof() reads "0.85"
// as 0, where Android's always reads a point. uselocale() changes this thread only, not the game.
class CLocale {
 public:
    CLocale() : old_(uselocale(c())) {}
    ~CLocale() { uselocale(old_); }
    CLocale(const CLocale&) = delete;
    CLocale& operator=(const CLocale&) = delete;

 private:
    static locale_t c() {
        static const locale_t loc = newlocale(LC_ALL_MASK, "C", (locale_t)0);
        return loc;   // 0, were it ever refused, leaves the thread's locale as it is
    }
    const locale_t old_;
};

}  // namespace

struct EqChain::Stages {
    gammaeq::SpeakerPEQ peq;
    gammaeq::StereoWidenerHB wide;
    gammaeq::CrystalizerLite cryst;
    gammaeq::LowBandProtector lbp;
    gammaeq::MidProtector mp;
};

EqChain::EqChain() : s_(new Stages()) {}

EqChain::~EqChain() = default;

void EqChain::load(const Snapshot& snap, unsigned rate) {
    PropScope scope(snap);
    const CLocale numbers;
    gammaeq::loadSpeakerPEQFromProps(s_->peq);
    gammaeq::wideLoad(s_->wide);
    gammaeq::crystLoad(s_->cryst);
    gammaeq::lbpLoad(s_->lbp);
    gammaeq::mpLoad(s_->mp);
    // AudioFlinger's global gains before and after the chain.
    preamp_ = gammaeq::db2lin(gammaeq::propFloat("persist.sys.gammaeq.preamp_db", 0.0f));
    postamp_ = gammaeq::db2lin(gammaeq::propFloat("persist.sys.gammaeq.postgain_db", 0.0f));
    const uint32_t sr = rate;
    s_->cryst.updateCoef(sr);
    s_->lbp.updateCoef(sr);
    s_->mp.updateCoef(sr);
    s_->wide.updateCoef(sr);
}

bool EqChain::active() const {
    return s_->peq.enabled || s_->wide.enabled || s_->cryst.enabled || s_->lbp.enabled || s_->mp.enabled ||
           preamp_ != 1.0f || postamp_ != 1.0f;
}

void EqChain::process(int16_t* x, size_t frames) {
    while (frames > 0) {
        const size_t nf = frames < kChunkFrames ? frames : kChunkFrames;
        const size_t n = nf * 2;
        for (size_t i = 0; i < n; i++) tmp_[i] = (float)x[i] * (1.0f / 32768.0f);
        if (preamp_ != 1.0f)
            for (size_t i = 0; i < n; i++) tmp_[i] *= preamp_;
        s_->peq.process(tmp_, nf, 2);
        s_->cryst.process(tmp_, nf, 2);
        s_->lbp.process(tmp_, nf, 2);
        s_->mp.process(tmp_, nf, 2);
        s_->wide.process(tmp_, nf, 2);
        if (postamp_ != 1.0f)
            for (size_t i = 0; i < n; i++) tmp_[i] *= postamp_;
        for (size_t i = 0; i < n; i++) {
            float v = tmp_[i] * 32768.0f;
            v = v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v);
            x[i] = (int16_t)lrintf(v);
        }
        x += n;
        frames -= nf;
    }
}

}  // namespace thimsyeq
