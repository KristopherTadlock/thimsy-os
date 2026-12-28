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

// The EQ's settings from builds before its five bands. Two of them could make every sound quieter, and do
// not any more: the Parametric EQs, which are gone, and the thresholds of Bass Limiter and Mid Protector,
// which held nearly the whole sound. So the update would bring such a sound back at full level. Instead
// Preamp goes down once, by about as much (NanoMenu::olderImageStateClear).
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>

namespace android {
namespace nanoeq {

// One Parametric EQ: a filter by its raw numbers.
struct OldFilter {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
};

// The settings as the older builds read them, with their defaults.
struct OldEq {
    double preampDb = 0.0;
    bool peq = false, peq2 = false;   // the second ran only while the first was on
    double pregain = 1.0;             // the first's
    OldFilter filter, filter2;
    bool bass = false, mid = false;
    double bassThr = 0.85, midThr = 0.90;
};

// How much louder the Parametric EQs made pink noise at 48 kHz, as a factor (24 third-octave points, as
// GammaEqDsp.h's headroomDb).
inline double oldParametricGain(const OldEq& o) {
    if (!o.peq) return 1.0;
    static constexpr double kPoints[] = {63,   80,   100,  125,  160,  200,  250,  315,  400,  500,  630,   800,
                                         1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000, 12500};
    double sum = 0.0;
    int points = 0;
    for (const double hz : kPoints) {
        const std::complex<double> z = std::polar(1.0, -2.0 * 3.14159265358979323846 * hz / 48000.0);
        const auto power = [&z](const OldFilter& f) {
            return std::norm(f.b0 + z * (f.b1 + z * f.b2)) / std::norm(1.0 + z * (f.a1 + z * f.a2));
        };
        sum += power(o.filter) * (o.peq2 ? power(o.filter2) : 1.0);
        points++;
    }
    return std::fabs(o.pregain) * std::sqrt(sum / points);
}

// The Preamp (whole dB, in its slider's range) with which the new EQ is about as loud as these settings
// were. False: leave Preamp alone, as the old sound was no more than 3 dB quieter. Never a higher one.
inline bool preampAfterUpdate(const OldEq& o, int* preampDb) {
    double loudest = std::pow(10.0, o.preampDb / 20.0);   // of a full-scale sound
    const double before = loudest;
    const double gain = oldParametricGain(o);
    if (gain < 1.0) loudest *= gain;                 // also false for a gain that is no number
    if (o.bass) loudest = std::min(loudest, o.bassThr);
    if (o.mid) loudest = std::min(loudest, o.midThr);
    const double db = loudest > 0.0 ? 20.0 * std::log10(loudest) : -24.0;
    if (!(loudest < before) || o.preampDb - db < 3.0) return false;
    *preampDb = static_cast<int>(std::lround(std::min(std::max(db, -24.0), 6.0)));
    return *preampDb < o.preampDb;
}

}  // namespace nanoeq
}  // namespace android
