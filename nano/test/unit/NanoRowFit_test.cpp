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

// The Bluetooth device list's rows (test 57: the name and the type were drawn over each other).
// Widths are the Cube's (720x720, Rodin, Font Size 1.0), in device pixels.
#include <gtest/gtest.h>

#include "NanoRowFit.h"

using android::rowfit::fit;
using android::rowfit::Scales;
using android::rowfit::shrink;
using android::rowfit::shrinkLine;

namespace {
constexpr float kRoom = 627.9f, kGap = 25.7f;   // Minima: x 57.9 to 685.7, 12 units between the texts

void expectApart(float nameW, float detailW) {
    const Scales s = fit(kRoom, kGap, nameW, detailW);
    EXPECT_LE(nameW * s.name + kGap + detailW * s.detail, kRoom + 0.01f);
    EXPECT_GT(s.name, 0.0f);
    EXPECT_GT(s.detail, 0.0f);
}
}  // namespace

TEST(NanoRowFit, XboxControllerAndItsTypeNoLongerOverlap) {
    // "Xbox Wireless Controller" 412 px, "Human Interface Device" 310 px: 94 px over each other in test 57.
    expectApart(412.0f, 310.0f);
    const Scales s = fit(kRoom, kGap, 412.0f, 310.0f);
    EXPECT_NEAR(s.name, 0.877f, 0.01f);
    EXPECT_NEAR(s.detail, 0.777f, 0.01f);
}

TEST(NanoRowFit, PairedControllerKeepsItsSize) {
    const Scales s = fit(kRoom, kGap, 412.0f, 103.0f);   // "(Paired)"
    EXPECT_NEAR(s.name, 1.0f, 0.0001f);
    EXPECT_NEAR(s.detail, 1.0f, 0.0001f);
}

TEST(NanoRowFit, LongNameAndLongTranslationStayApart) {
    expectApart(655.0f, 310.0f);   // "8BitDo Ultimate 2C Wireless Controller"
    expectApart(655.0f, 103.0f);   // the same pad, paired
    expectApart(412.0f, 592.0f);   // the Russian type
    expectApart(655.0f, 592.0f);
}

TEST(NanoRowFit, ShortNameLeavesItsRoomToTheDetail) {
    const Scales s = fit(kRoom, kGap, 236.0f, 421.0f);   // "Pro Controller", the Portuguese type
    EXPECT_NEAR(s.name, 1.0f, 0.0001f);
    EXPECT_NEAR(s.detail, (kRoom - kGap - 236.0f) / 421.0f, 0.001f);
}

TEST(NanoRowFit, AFooterChangesOnlyWhenItIsCut) {
    EXPECT_EQ(shrinkLine(720.0f, 500.0f), 1.0f);
    EXPECT_EQ(shrinkLine(720.0f, 710.0f), 1.0f);     // near the edges, but whole: as it was
    EXPECT_NEAR(shrinkLine(480.0f, 600.0f) * 600.0f, 460.8f, 0.01f);
    EXPECT_EQ(shrinkLine(0.0f, 100.0f), 1.0f);
}

TEST(NanoRowFit, NoRoomOrNoTextChangesNothing) {
    EXPECT_NEAR(fit(10.0f, 20.0f, 100.0f, 100.0f).name, 1.0f, 0.0001f);
    EXPECT_NEAR(shrink(0.0f, 100.0f), 1.0f, 0.0001f);
    EXPECT_NEAR(shrink(100.0f, 0.0f), 1.0f, 0.0001f);
}
