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

// The Minima look's accent (NanoMenuAccent.h), with the Colour setting's 21 presets (Original is 0) and
// Custom after them.
#include <gtest/gtest.h>

#include <cmath>

#include "NanoMenuAccent.h"

using namespace android::menuaccent;

namespace {

constexpr int kPresets = 21;

float linear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

// WCAG's contrast of the colour with white.
float againstWhite(const Rgb& c) {
    return 1.05f / (0.2126f * linear(c.r) + 0.7152f * linear(c.g) + 0.0722f * linear(c.b) + 0.05f);
}

}  // namespace

TEST(NanoMenuAccent, OriginalIsAnbernicsDarkRed) {
    EXPECT_EQ(std::lround(kOriginal.r * 255.0f), 0xCA);
    EXPECT_EQ(std::lround(kOriginal.g * 255.0f), 0x1B);
    EXPECT_EQ(std::lround(kOriginal.b * 255.0f), 0x22);
}

TEST(NanoMenuAccent, OriginalUnsetAndOutOfRangeAreTheRed) {
    for (int idx : {0, -1, kPresets + 1, 1000}) {
        EXPECT_EQ(source(idx, kPresets, false), Source::Original) << idx;
        EXPECT_EQ(source(idx, kPresets, true), Source::Original) << idx;
    }
}

TEST(NanoMenuAccent, AChosenColourWins) {
    for (int idx : {1, 11, kPresets - 1}) EXPECT_EQ(source(idx, kPresets, true), Source::Preset) << idx;
}

TEST(NanoMenuAccent, CustomNeedsAColourThatCanBeRead) {
    EXPECT_EQ(source(kPresets, kPresets, true), Source::Custom);
    EXPECT_EQ(source(kPresets, kPresets, false), Source::Original);
}

TEST(NanoMenuAccent, TextOnTheRedIsWhiteAndReads) {
    EXPECT_FALSE(darkTextOn(kOriginal.r, kOriginal.g, kOriginal.b));
    EXPECT_GE(againstWhite(kOriginal), 4.5f);
    EXPECT_TRUE(darkTextOn(1.0f, 0.957f, 0.0f));   // the Yellow preset
}
