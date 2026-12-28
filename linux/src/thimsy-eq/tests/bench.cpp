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

// The chain's cost per 512-frame period at 48 kHz (make bench; TODO.md, EQ: the Phase 0
// measurement on an A55 and on the H700). Prints, for each set of stages, the median and the
// worst time per period over ten seconds of audio, and that time as a share of the period
// (10.67 ms). The plain copy the plugin makes with the EQ off is the first line.

#include <stdio.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "EqChain.h"
#include "EqProps.h"

using namespace thimsyeq;

namespace {

constexpr unsigned kRate = 48000;
constexpr size_t kPeriod = 512;
constexpr size_t kPeriods = kRate * 10 / kPeriod;

double nowUs() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

void report(const char* what, std::vector<double>* us) {
    std::sort(us->begin(), us->end());
    const double median = (*us)[us->size() / 2];
    const double worst = us->back();
    const double periodUs = 1e6 * kPeriod / kRate;
    printf("%-28s median %8.2f us (%5.2f %%)  worst %8.2f us (%5.2f %%)\n", what, median, 100.0 * median / periodUs,
           worst, 100.0 * worst / periodUs);
}

}  // namespace

int main() {
    std::vector<int16_t> in(kPeriod * 2), out(kPeriod * 2);
    unsigned state = 1;
    for (auto& s : in) {
        state = state * 1103515245u + 12345u;
        s = static_cast<int16_t>(static_cast<int>((state >> 16) % 40001) - 20000);
    }
    std::vector<double> us;

    // The EQ off: the plugin's copy.
    for (size_t p = 0; p < kPeriods; p++) {
        const double t0 = nowUs();
        memcpy(out.data(), in.data(), in.size() * sizeof(int16_t));
        us.push_back(nowUs() - t0);
    }
    report("off (plain copy)", &us);

    const std::vector<std::pair<const char*, std::map<std::string, std::string>>> sets = {
        {"gains only", {{"persist.sys.gammaeq.preamp_db", "-3"}}},
        {"five bands", {{"persist.sys.spk.eq.bass", "6"}, {"persist.sys.spk.eq.low_mid", "-3"},
                        {"persist.sys.spk.eq.mid", "2"}, {"persist.sys.spk.eq.high_mid", "-2"},
                        {"persist.sys.spk.eq.treble", "4"}}},
        {"crystalizer", {{"persist.sys.spk.cryst", "1"}}},
        {"bass limiter", {{"persist.sys.spk.lbp", "1"}, {"persist.sys.spk.lbp.thr", "0.05"}}},
        {"mid protector", {{"persist.sys.spk.mp", "1"}, {"persist.sys.spk.mp.thr", "0.05"}}},
        {"stereo widener", {{"persist.sys.spk.wide", "1"}, {"persist.sys.spk.wide.limit", "0.5"}}},
        {"every stage", {{"persist.sys.gammaeq.preamp_db", "-3"}, {"persist.sys.gammaeq.postgain_db", "2"},
                         {"persist.sys.spk.eq.bass", "6"}, {"persist.sys.spk.eq.low_mid", "-3"},
                         {"persist.sys.spk.eq.mid", "2"}, {"persist.sys.spk.eq.high_mid", "-2"},
                         {"persist.sys.spk.eq.treble", "4"}, {"persist.sys.spk.cryst", "1"},
                         {"persist.sys.spk.lbp", "1"}, {"persist.sys.spk.lbp.thr", "0.05"},
                         {"persist.sys.spk.mp", "1"}, {"persist.sys.spk.mp.thr", "0.05"}, {"persist.sys.spk.wide", "1"},
                         {"persist.sys.spk.wide.limit", "0.5"}}},
    };
    for (const auto& set : sets) {
        Snapshot snap;
        for (const auto& kv : set.second) snap.values.emplace(kv.first, kv.second);
        EqChain chain;
        chain.start(&snap, kRate);
        us.clear();
        for (size_t p = 0; p < kPeriods; p++) {
            memcpy(out.data(), in.data(), in.size() * sizeof(int16_t));
            const double t0 = nowUs();
            chain.process(out.data(), kPeriod);
            us.push_back(nowUs() - t0);
        }
        report(set.first, &us);
    }
    return 0;
}
