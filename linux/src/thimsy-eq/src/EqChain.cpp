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

// The GammaEQ chain (EqChain.h) on nano/GammaEqDsp.h.

#include "EqChain.h"

#include <locale.h>
#include <math.h>

// Its property calls are compat/cutils/properties.h's: they read the PropScope's snapshot.
#include "GammaEqDsp.h"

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

gammaeq::Params paramsOf(const Snapshot& snap) {
    const PropScope scope(snap);
    const CLocale numbers;
    return gammaeq::loadParams();
}

}  // namespace

struct EqChain::Impl {
    gammaeq::Chain chain;
};

EqChain::EqChain() : impl_(new Impl()) {}

EqChain::~EqChain() = default;

void EqChain::start(const Snapshot* snap, unsigned rate) {
    impl_->chain.start(snap != nullptr ? paramsOf(*snap) : gammaeq::Params(), rate);
}

void EqChain::set(const Snapshot* snap) {
    if (snap != nullptr)
        impl_->chain.set(paramsOf(*snap));
    else
        impl_->chain.bypass();
}

bool EqChain::busy() const { return impl_->chain.busy(); }

size_t EqChain::fadeFrames() const { return impl_->chain.fadeFrames(); }

void EqChain::process(int16_t* x, size_t frames) {
    while (frames > 0) {
        const size_t nf = frames < kChunkFrames ? frames : kChunkFrames;
        const size_t n = nf * 2;
        for (size_t i = 0; i < n; i++) tmp_[i] = (float)x[i] * (1.0f / 32768.0f);
        impl_->chain.process(tmp_, nf);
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
