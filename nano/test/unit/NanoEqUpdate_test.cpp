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

#include "NanoEqUpdate.h"

using android::nanoeq::OldEq;
using android::nanoeq::preampAfterUpdate;

namespace {

constexpr int kLeft = 99;   // Preamp stays as it is

int preampOf(const OldEq& o) {
    int db = kLeft;
    return preampAfterUpdate(o, &db) ? db : kLeft;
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
