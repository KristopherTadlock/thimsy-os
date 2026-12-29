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

// NanoEsdeMenuInk.h: the text on the ES-DE menu's selected row, on any accent.

#include "NanoEsdeMenuInk.h"

#include <gtest/gtest.h>

#include <cmath>

using android::esdeink::Ink;
using android::esdeink::luma;
using android::esdeink::onBar;

namespace {

const float kPanel[3] = {0.098f, 0.098f, 0.098f};      // ES-DE's dark panel
const float kNavy[3] = {0.102f, 0.102f, 0.180f};       // the shipped Background Colour, 1a1a2e
const float kRed[3] = {0.800f, 0.240f, 0.240f};
const float kYellow[3] = {1.000f, 0.957f, 0.000f};
const float kBlack[3] = {0.039f, 0.039f, 0.047f};
const float kWhite[3] = {0.949f, 0.949f, 0.961f};

}  // namespace

TEST(EsdeMenuInk, WhiteOnADarkAccentAndBlackOnALightOne) {
    EXPECT_EQ(onBar(kRed, kNavy).text, 1.0f);
    EXPECT_EQ(onBar(kBlack, kNavy).text, 1.0f);
    EXPECT_EQ(onBar(kYellow, kNavy).text, 0.0f);
    EXPECT_EQ(onBar(kWhite, kNavy).text, 0.0f);
}

TEST(EsdeMenuInk, ARowThatIsNotAvailableIsBetweenTheBarAndTheText) {
    for (const float* bar : {kRed, kYellow, kBlack, kWhite}) {
        const Ink ink = onBar(bar, kPanel);
        const float text = std::fabs(ink.text - luma(bar)), note = std::fabs(ink.note - luma(bar)),
                    off = std::fabs(ink.off - luma(bar));
        EXPECT_GT(off, 0.18f);           // still to be seen on the bar
        EXPECT_LT(off, text * 0.6f);     // and not taken for a row that works
        EXPECT_GT(note, off);
        EXPECT_LT(note, text);
    }
}

TEST(EsdeMenuInk, ABarInThePanelsColourGetsAMark) {
    EXPECT_FALSE(onBar(kRed, kNavy).edge);
    EXPECT_FALSE(onBar(kRed, kPanel).edge);
    EXPECT_TRUE(onBar(kBlack, kPanel).edge);
    EXPECT_TRUE(onBar(kWhite, kWhite).edge);
    EXPECT_TRUE(onBar(kNavy, kNavy).edge);
}

// Presets of Colour on presets of Background Colour, near each other but not equal.
TEST(EsdeMenuInk, BlackOnTheShippedBackgroundColourGetsAMark) {
    EXPECT_TRUE(onBar(kBlack, kNavy).edge);
}

TEST(EsdeMenuInk, BlackOnSlateAndCrimsonOnCrimsonGetAMark) {
    const float slate[3] = {0.125f, 0.133f, 0.169f};          // 20222b
    const float crimsonPanel[3] = {0.702f, 0.071f, 0.169f};   // b3122b
    const float crimson[3] = {0.863f, 0.078f, 0.235f};
    EXPECT_TRUE(onBar(kBlack, slate).edge);
    EXPECT_TRUE(onBar(crimson, crimsonPanel).edge);
}

TEST(EsdeMenuInk, ABarThatIsLighterThanThePanelGetsNoMark) {
    const float amber[3] = {0.824f, 0.412f, 0.118f};          // d2691e
    const float orange[3] = {1.000f, 0.541f, 0.165f};
    EXPECT_FALSE(onBar(orange, amber).edge);
}
