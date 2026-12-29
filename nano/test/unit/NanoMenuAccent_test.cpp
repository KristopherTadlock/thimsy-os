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

float luminance(const Rgb& c) { return 0.2126f * linear(c.r) + 0.7152f * linear(c.g) + 0.0722f * linear(c.b); }

// WCAG's contrast of the colour with white, and with the prompt's near-black.
float againstWhite(const Rgb& c) { return 1.05f / (luminance(c) + 0.05f); }
float againstDark(const Rgb& c) { return (luminance(c) + 0.05f) / (luminance({0.05f, 0.05f, 0.05f}) + 0.05f); }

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
}

// The presets as kPs3ColorOpts has them (NanoMenuPS3Menu.cpp), the ones near the change-over and both ends.
TEST(NanoMenuAccent, TextOnAPresetIsTheOneThatReadsBetter) {
    const struct { const char* name; Rgb c; bool dark; } kCases[] = {
        {"Black", {0.039f, 0.039f, 0.047f}, false},
        {"Blue", {0.000f, 0.231f, 1.000f}, false},
        {"Brown", {0.545f, 0.235f, 0.000f}, false},
        {"Violet", {0.541f, 0.169f, 0.886f}, false},
        {"Crimson", {0.863f, 0.078f, 0.235f}, false},
        {"Light Purple", {0.667f, 0.290f, 1.000f}, true},
        {"Red", {1.000f, 0.180f, 0.180f}, true},
        {"Dark Green", {0.000f, 0.600f, 0.000f}, true},
        {"Magenta", {1.000f, 0.000f, 1.000f}, true},
        {"Pink", {1.000f, 0.235f, 0.553f}, true},
        {"Gray", {0.549f, 0.561f, 0.620f}, true},
        {"Teal", {0.000f, 0.760f, 0.690f}, true},
        {"Cyan", {0.000f, 0.737f, 0.831f}, true},
        {"Yellow", {1.000f, 0.957f, 0.000f}, true},
    };
    for (const auto& t : kCases) {
        EXPECT_EQ(darkTextOn(t.c.r, t.c.g, t.c.b), t.dark) << t.name;
        EXPECT_EQ(againstDark(t.c) > againstWhite(t.c), t.dark) << t.name;
    }
}
