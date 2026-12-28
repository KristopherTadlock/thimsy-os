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

#include <gtest/gtest.h>

#include <map>
#include <string>

#include "NanoEqUpdate.h"

using android::nanoeq::fastMixerSettings;
using android::nanoeq::OldEq;
using android::nanoeq::preampAfterUpdate;

namespace {

constexpr int kLeft = 99;   // Preamp stays as it is

int preampOf(const OldEq& o) {
    int db = kLeft;
    return preampAfterUpdate(o, &db) ? db : kLeft;
}

using Props = std::map<std::string, std::string>;

// What the update writes over these settings of the fast mixer's chain.
Props written(const Props& props) {
    Props out;
    for (const auto& setting : fastMixerSettings([&props](const char* key) {
             const auto it = props.find(key);
             return it == props.end() ? std::string() : it->second;
         })) {
        out[setting.first] = setting.second;
    }
    return out;
}

}  // namespace

TEST(NanoEqUpdate, NothingSetLeavesPreampAlone) {
    OldEq o;
    EXPECT_EQ(preampOf(o), kLeft);
    // Band values with their switch off were not heard, nor was the second EQ without the first.
    o.filter.b0 = 0.3;
    o.filter2.b0 = 0.3;
    o.peq2 = true;
    o.bassThr = o.midThr = 0.05;
    EXPECT_EQ(preampOf(o), kLeft);
}

TEST(NanoEqUpdate, AParametricEqThatLoweredTheSoundLowersPreamp) {
    OldEq o;
    o.peq = true;
    o.filter.b0 = 0.3;   // -10.5 dB
    EXPECT_EQ(preampOf(o), -10);
    o.preampDb = -5.0;
    EXPECT_EQ(preampOf(o), -15);
    o.preampDb = 0.0;
    o.filter.b0 = 0.5;
    o.peq2 = true;
    o.filter2.b0 = 0.5;
    EXPECT_EQ(preampOf(o), -12);
    o.filter.b0 = 0.0;   // silence: as low as the slider goes
    EXPECT_EQ(preampOf(o), -24);
}

TEST(NanoEqUpdate, ALimiterThatHeldTheWholeSoundLowersPreamp) {
    OldEq o;
    o.bass = true;
    EXPECT_EQ(preampOf(o), kLeft);   // its default, 0.85: 1.4 dB
    o.bassThr = 0.3;
    EXPECT_EQ(preampOf(o), -10);
    o.mid = true;
    o.midThr = 0.2;
    EXPECT_EQ(preampOf(o), -14);
    o.bassThr = 0.05;
    EXPECT_EQ(preampOf(o), -24);
    o.bassThr = 0.0;
    EXPECT_EQ(preampOf(o), -24);
    // A Preamp that is below the threshold already.
    o.bassThr = 0.3;
    o.mid = false;
    o.preampDb = -12.0;
    EXPECT_EQ(preampOf(o), kLeft);
}

TEST(NanoEqUpdate, PreampNeverGoesUp) {
    OldEq o;
    o.peq = true;
    o.filter.b0 = 3.0;   // louder before: that boost is gone
    EXPECT_EQ(preampOf(o), kLeft);
    o.filter.b0 = 0.8;   // 1.9 dB: hardly heard
    EXPECT_EQ(preampOf(o), kLeft);
    o.filter = {1.0, 0.0, 0.0, -2.0, 1.0};   // no usable filter
    EXPECT_EQ(preampOf(o), kLeft);
}

// Android's fast mixer: its limiters left the rest of the sound at its level, its Parametric EQs did not.
TEST(NanoEqUpdate, TheFastMixersLimitersLeavePreampAlone) {
    OldEq o;
    o.limitersHeldAll = false;
    o.bass = o.mid = true;
    o.bassThr = 0.3;
    o.midThr = 0.2;
    EXPECT_EQ(preampOf(o), kLeft);
    o.peq = true;
    o.filter.b0 = 0.5;
    EXPECT_EQ(preampOf(o), -6);
}

TEST(NanoEqUpdate, TheFastMixerPlayedNoWidenerPreGainOrLimit) {
    EXPECT_EQ(written({}), Props());
    EXPECT_EQ(written({{"persist.sys.spk.wide", "1"}, {"persist.sys.spk.wide.mix", "0.60"}}), Props());
    for (const char* db : {"0", "-3", "2", "6"}) {
        EXPECT_EQ(written({{"persist.sys.spk.wide.pre", db}}), (Props{{"persist.sys.spk.wide.pre", "1.00"}})) << db;
    }
    EXPECT_EQ(written({{"persist.sys.spk.wide.limit", "0.30"}}), (Props{{"persist.sys.spk.wide.limit", "1.00"}}));
}

TEST(NanoEqUpdate, TheFastMixersMidThresholdEndedAtAHalf) {
    EXPECT_EQ(written({{"persist.sys.spk.mp.thr", "0.20"}}), (Props{{"persist.sys.spk.mp.thr", "0.50"}}));
    EXPECT_EQ(written({{"persist.sys.spk.mp.thr", "0.50"}}), Props());
    EXPECT_EQ(written({{"persist.sys.spk.mp.thr", "0.92"}}), Props());
}

TEST(NanoEqUpdate, AnUntouchedCrystalizerKeepsTheFastMixersValues) {
    EXPECT_EQ(written({{"persist.sys.spk.cryst", "0"}}), Props());
    const Props all = {{"persist.sys.spk.cryst.amount", "0.5"},
                       {"persist.sys.spk.cryst.mix", "1.00"},
                       {"persist.sys.spk.cryst.hz", "3500"},
                       {"persist.sys.spk.cryst.pregain_db", "-6"},
                       {"persist.sys.spk.cryst.postgain_db", "-6"}};
    EXPECT_EQ(written({{"persist.sys.spk.cryst", "1"}}), all);
    // A slider the player moved stays.
    Props rest = all;
    rest.erase("persist.sys.spk.cryst.amount");
    EXPECT_EQ(written({{"persist.sys.spk.cryst", "1"}, {"persist.sys.spk.cryst.amount", "2.4"}}), rest);
}
