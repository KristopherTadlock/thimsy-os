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

// The screen's colour (NanoDisplayColour.h, DISPLAY-2): Night Light's gains from the framework's
// coefficients, Saturation's and Reading Mode's matrices, their order, the DC dim, DRM's S31.32
// form, the gain LUT and the split between a CRTC's CTM and its gamma LUT. The expected numbers
// were worked out separately from the framework's formulas (ColorDisplayService's
// NightDisplayTintController and GlobalSaturationTintController, MATRIX_GRAYSCALE).

#include <gtest/gtest.h>

#include <stdint.h>

#include <vector>

#include "NanoDisplayColour.h"

using namespace android::nanocolour;

namespace {

constexpr double kEps = 1e-6;

void expectMatrix(const Matrix3& m, const double want[3][3]) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) EXPECT_NEAR(m.m[r][c], want[r][c], kEps) << "row " << r << " col " << c;
}

}  // namespace

TEST(DisplayColour, NightGainsFromTheFrameworksCoefficients) {
    const Gains def = nightGains(2850);
    EXPECT_NEAR(def.r, 1.0, kEps);
    EXPECT_NEAR(def.g, 0.748795235, kEps);
    EXPECT_NEAR(def.b, 0.509417025, kEps);
    const Gains warm = nightGains(2596);
    EXPECT_NEAR(warm.g, 0.723233763, kEps);
    EXPECT_NEAR(warm.b, 0.458798057, kEps);
    const Gains cool = nightGains(4082);
    EXPECT_NEAR(cool.g, 0.855160130, kEps);
    EXPECT_NEAR(cool.b, 0.720272007, kEps);
    // Outside the slider's window: clamped to it.
    const Gains below = nightGains(1000);
    EXPECT_NEAR(below.b, warm.b, kEps);
    const Gains above = nightGains(9000);
    EXPECT_NEAR(above.b, cool.b, kEps);
}

TEST(DisplayColour, SaturationMatrix) {
    EXPECT_TRUE(isIdentity(saturationMatrix(100)));
    EXPECT_TRUE(isIdentity(saturationMatrix(150)));  // clamped to 100
    const double half[3][3] = {{0.6155, 0.3575, 0.036}, {0.1155, 0.8575, 0.036}, {0.1155, 0.3575, 0.536}};
    expectMatrix(saturationMatrix(50), half);
    const double grey[3][3] = {{0.231, 0.715, 0.072}, {0.231, 0.715, 0.072}, {0.231, 0.715, 0.072}};
    expectMatrix(saturationMatrix(0), grey);
    expectMatrix(saturationMatrix(-5), grey);
}

TEST(DisplayColour, ReadingModeIsRec709Grey) {
    const double grey[3][3] = {{0.2126, 0.7152, 0.0722}, {0.2126, 0.7152, 0.0722}, {0.2126, 0.7152, 0.0722}};
    expectMatrix(readingMatrix(), grey);
}

TEST(DisplayColour, DefaultsAreTheIdentity) {
    const Settings s = settingsFrom("", "", "", "", "", "", "");
    EXPECT_FALSE(s.nightLight);
    EXPECT_EQ(s.nightK, kNightDefaultK);
    EXPECT_EQ(s.saturation, 100);
    EXPECT_TRUE(isIdentity(fullMatrix(s)));
    EXPECT_TRUE(isIdentity(channelGains(s)));
}

TEST(DisplayColour, SettingsFromTheRowsText) {
    const Settings s = settingsFrom("1", "3000\n", "80", "abc", "-4", "250", "true");
    EXPECT_TRUE(s.nightLight);
    EXPECT_EQ(s.nightK, 3000);
    EXPECT_EQ(s.calR, 80);
    EXPECT_EQ(s.calG, 100);  // not a number: the default
    EXPECT_EQ(s.calB, 0);    // clamped
    EXPECT_EQ(s.saturation, 100);
    EXPECT_TRUE(s.reading);
    EXPECT_EQ(settingsFrom("0", "100", "", "", "", "", "0").nightK, kNightMinK);
    EXPECT_FALSE(settingsFrom("0", "", "", "", "", "", "0").reading);
    EXPECT_FALSE(settingsFrom("yes", "", "", "", "", "", "").nightLight);
}

TEST(DisplayColour, GainsAfterTheCrossChannelPart) {
    Settings s;
    s.nightLight = true;
    s.saturation = 50;
    s.reading = true;
    s.calB = 50;
    // Saturation after Reading Mode: every row is 1.009 x the Rec. 709 weights (the saturation
    // matrix's rows each sum to 1.009).
    const Matrix3 cross = crossMatrix(s);
    for (int r = 0; r < 3; r++) {
        EXPECT_NEAR(cross.m[r][0], 0.2145134, kEps);
        EXPECT_NEAR(cross.m[r][1], 0.7216368, kEps);
        EXPECT_NEAR(cross.m[r][2], 0.0728498, kEps);
    }
    const Gains g = channelGains(s);
    EXPECT_NEAR(g.r, 1.0, kEps);
    EXPECT_NEAR(g.g, 0.748795235, kEps);
    EXPECT_NEAR(g.b, 0.5 * 0.509417025, kEps);
    // The gains scale each output row of the cross-channel part.
    const Matrix3 full = fullMatrix(s);
    EXPECT_NEAR(full.m[1][0], 0.748795235 * 0.2145134, kEps);
    EXPECT_NEAR(full.m[2][1], 0.5 * 0.509417025 * 0.7216368, kEps);
}

TEST(DisplayColour, DcDim) {
    // At or above the floor, or off: the backlight is the level, the picture untouched.
    DcDim d = dcDim(0.5, 0.25);
    EXPECT_NEAR(d.backlight, 0.5, kEps);
    EXPECT_NEAR(d.factor, 1.0, kEps);
    d = dcDim(0.25, 0.25);
    EXPECT_NEAR(d.factor, 1.0, kEps);
    d = dcDim(0.0, 0.25);
    EXPECT_NEAR(d.backlight, 0.0, kEps);
    EXPECT_NEAR(d.factor, 1.0, kEps);
    d = dcDim(0.1, 0.0);  // no floor: nothing to keep
    EXPECT_NEAR(d.backlight, 0.1, kEps);
    // Below: the floor, and the picture dimmed to the same light ((0.1 / 0.25)^(1 / 2.2)).
    d = dcDim(0.1, 0.25);
    EXPECT_NEAR(d.backlight, 0.25, kEps);
    EXPECT_NEAR(d.factor, 0.659353290, kEps);
    // The dim is a gain on every channel.
    Settings s;
    s.dim = d.factor;
    const Gains g = channelGains(s);
    EXPECT_NEAR(g.r, d.factor, kEps);
    EXPECT_NEAR(g.b, d.factor, kEps);
}

TEST(DisplayColour, S3132SignMagnitude) {
    EXPECT_EQ(toS3132(1.0), 0x100000000ULL);
    EXPECT_EQ(toS3132(0.5), 0x80000000ULL);
    EXPECT_EQ(toS3132(-0.75), 0x80000000C0000000ULL);  // the sign bit, not two's complement
    EXPECT_EQ(toS3132(0.0), 0ULL);
    EXPECT_EQ(toS3132(-0.0), 0ULL);
    EXPECT_NEAR(fromS3132(toS3132(0.748795235)), 0.748795235, 1e-9);
    EXPECT_NEAR(fromS3132(toS3132(-1.25)), -1.25, 1e-9);
    uint64_t ctm[9];
    toCtm(identity(), ctm);
    for (int i = 0; i < 9; i++) EXPECT_EQ(ctm[i], (i % 4 == 0) ? 0x100000000ULL : 0ULL) << i;
}

TEST(DisplayColour, GainLut) {
    EXPECT_TRUE(gainLut(1, Gains()).empty());
    const std::vector<LutEntry> ramp = gainLut(4, Gains());
    ASSERT_EQ(ramp.size(), 4u);
    EXPECT_EQ(ramp[0].red, 0);
    EXPECT_EQ(ramp[1].green, 21845);
    EXPECT_EQ(ramp[3].blue, 65535);
    const std::vector<LutEntry> night = gainLut(1024, nightGains(2850));
    ASSERT_EQ(night.size(), 1024u);
    EXPECT_EQ(night[1023].red, 65535);
    EXPECT_EQ(night[1023].green, 49072);
    EXPECT_EQ(night[512].blue, 16709);
    EXPECT_EQ(night[0].green, 0);
    static_assert(sizeof(LutEntry) == 8, "drm_color_lut's layout");
}

TEST(DisplayColour, PlanSplitsBetweenTheCtmAndTheLut) {
    Settings s;
    s.nightLight = true;
    s.saturation = 50;
    CrtcColour both;
    both.hasCtm = true;
    both.lutSize = 256;
    Plan p = planFor(s, both);
    EXPECT_TRUE(p.touchCtm);
    EXPECT_TRUE(p.touchLut);
    EXPECT_FALSE(p.crossDropped);
    const double half[3][3] = {{0.6155, 0.3575, 0.036}, {0.1155, 0.8575, 0.036}, {0.1155, 0.3575, 0.536}};
    expectMatrix(p.ctm, half);  // the cross-channel part alone
    EXPECT_NEAR(p.lutGains.b, 0.509417025, kEps);
    EXPECT_FALSE(p.lutIdentity);

    CrtcColour ctmOnly;
    ctmOnly.hasCtm = true;
    p = planFor(s, ctmOnly);
    EXPECT_TRUE(p.touchCtm);
    EXPECT_FALSE(p.touchLut);
    EXPECT_NEAR(p.ctm.m[2][2], 0.509417025 * 0.536, kEps);  // the gains folded in

    CrtcColour lutOnly;
    lutOnly.lutSize = 1024;
    p = planFor(s, lutOnly);
    EXPECT_FALSE(p.touchCtm);
    EXPECT_TRUE(p.touchLut);
    EXPECT_TRUE(p.crossDropped);  // Saturation cannot show on a LUT alone

    p = planFor(s, CrtcColour());
    EXPECT_FALSE(p.touchCtm);
    EXPECT_FALSE(p.touchLut);

    // At the defaults both parts are cleared, not left as they were.
    p = planFor(Settings(), both);
    EXPECT_TRUE(p.touchCtm);
    EXPECT_TRUE(p.ctmIdentity);
    EXPECT_TRUE(p.touchLut);
    EXPECT_TRUE(p.lutIdentity);
}
