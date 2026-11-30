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

// The EGL import attributes of a hardware-decoded frame (media/PrimeFrame.cpp; decision OA-64,
// A59). The frames are shaped like FFmpeg's v4l2-request output on Hantro: one dma-buf, NV12, the
// CbCr plane after the Y plane. Written, not compiled yet (decision OA-36).

#include <stdint.h>

#include <vector>

#include <gtest/gtest.h>

#include "media/PrimeFrame.h"

namespace media = nanolinux::media;
namespace tok = nanolinux::media::egltok;

using media::PrimeFrame;

namespace {

// 1280x720 NV12 in one buffer: Y at 0 with pitch 1280, CbCr after 1280x720 bytes.
PrimeFrame nv12() {
    PrimeFrame f;
    f.width = 1280;
    f.height = 720;
    f.fourcc = media::kDrmNv12;
    f.planeCount = 2;
    f.planes[0].fd = 7;
    f.planes[0].offset = 0;
    f.planes[0].pitch = 1280;
    f.planes[0].modifier = media::kDrmModLinear;
    f.planes[1].fd = 7;
    f.planes[1].offset = 1280 * 720;
    f.planes[1].pitch = 1280;
    f.planes[1].modifier = media::kDrmModLinear;
    return f;
}

// The value after `key` in an attribute list, or -1.
int32_t valueOf(const std::vector<int32_t>& a, int32_t key) {
    for (size_t i = 0; i + 1 < a.size(); i += 2)
        if (a[i] == key) return a[i + 1];
    return -1;
}

}  // namespace

TEST(PrimeFrameTest, Fourccs) {
    EXPECT_EQ(media::kDrmNv12, 0x3231564eu);   // drm_fourcc.h: fourcc_code('N', 'V', '1', '2')
    EXPECT_EQ(media::planesOf(media::kDrmNv12), 2);
    EXPECT_EQ(media::planesOf(media::kDrmNv15), 2);
    EXPECT_EQ(media::planesOf(media::kDrmP010), 2);
    EXPECT_EQ(media::planesOf(media::kDrmYuv420), 3);
    EXPECT_EQ(media::planesOf(media::drmFourcc('X', 'R', '2', '4')), 0);
}

TEST(PrimeFrameTest, Nv12WithoutModifiers) {
    std::vector<int32_t> a = media::primeAttribs(nv12(), false);
    const std::vector<int32_t> want = {
        tok::kWidth, 1280,
        tok::kHeight, 720,
        tok::kLinuxDrmFourcc, (int32_t)media::kDrmNv12,
        tok::kPlaneFd[0], 7, tok::kPlaneOffset[0], 0, tok::kPlanePitch[0], 1280,
        tok::kPlaneFd[1], 7, tok::kPlaneOffset[1], 1280 * 720, tok::kPlanePitch[1], 1280,
        tok::kYuvColorSpaceHint, tok::kItuRec709,
        tok::kSampleRangeHint, tok::kYuvNarrowRange,
        tok::kChromaHorizontalSitingHint, tok::kChromaSiting0,
        tok::kChromaVerticalSitingHint, tok::kChromaSiting0_5,
        tok::kNone,
    };
    EXPECT_EQ(a, want);
}

TEST(PrimeFrameTest, ModifiersForEveryPlaneWhenTheDisplayTakesThem) {
    PrimeFrame f = nv12();
    const uint64_t afbc = 0x0800000000000071ULL;   // an ARM AFBC modifier
    f.planes[0].modifier = afbc;
    f.planes[1].modifier = media::kDrmModInvalid;   // shares the frame's
    std::vector<int32_t> a = media::primeAttribs(f, true);
    ASSERT_FALSE(a.empty());
    EXPECT_EQ(valueOf(a, tok::kPlaneModifierLo[0]), 0x71);
    EXPECT_EQ(valueOf(a, tok::kPlaneModifierHi[0]), 0x08000000);
    EXPECT_EQ(valueOf(a, tok::kPlaneModifierLo[1]), 0x71);
    EXPECT_EQ(valueOf(a, tok::kPlaneModifierHi[1]), 0x08000000);
    EXPECT_EQ(a.back(), tok::kNone);
    // Without the modifiers extension, a non-linear buffer cannot be imported.
    EXPECT_TRUE(media::primeAttribs(f, false).empty());
}

TEST(PrimeFrameTest, LinearWithModifiersNamesThem) {
    std::vector<int32_t> a = media::primeAttribs(nv12(), true);
    EXPECT_EQ(valueOf(a, tok::kPlaneModifierLo[0]), 0);
    EXPECT_EQ(valueOf(a, tok::kPlaneModifierHi[1]), 0);
}

TEST(PrimeFrameTest, NoModifierAtAllNamesNone) {
    PrimeFrame f = nv12();
    f.planes[0].modifier = f.planes[1].modifier = media::kDrmModInvalid;
    std::vector<int32_t> a = media::primeAttribs(f, true);
    ASSERT_FALSE(a.empty());
    EXPECT_EQ(valueOf(a, tok::kPlaneModifierLo[0]), -1);
}

TEST(PrimeFrameTest, ColourHints) {
    PrimeFrame f = nv12();
    f.space = media::YuvSpace::kBt2020;
    f.range = media::YuvRange::kFull;
    f.siting = media::ChromaSiting::kTopLeft;
    std::vector<int32_t> a = media::primeAttribs(f, false);
    EXPECT_EQ(valueOf(a, tok::kYuvColorSpaceHint), tok::kItuRec2020);
    EXPECT_EQ(valueOf(a, tok::kSampleRangeHint), tok::kYuvFullRange);
    EXPECT_EQ(valueOf(a, tok::kChromaHorizontalSitingHint), tok::kChromaSiting0);
    EXPECT_EQ(valueOf(a, tok::kChromaVerticalSitingHint), tok::kChromaSiting0);
    f.siting = media::ChromaSiting::kCenter;
    a = media::primeAttribs(f, false);
    EXPECT_EQ(valueOf(a, tok::kChromaHorizontalSitingHint), tok::kChromaSiting0_5);
    EXPECT_EQ(valueOf(a, tok::kChromaVerticalSitingHint), tok::kChromaSiting0_5);
    // Unknown space: BT.601 below 720 rows (a snap), BT.709 from 720.
    PrimeFrame snap = nv12();
    snap.width = 640;
    snap.height = 480;
    EXPECT_EQ(valueOf(media::primeAttribs(snap, false), tok::kYuvColorSpaceHint), tok::kItuRec601);
    snap.space = media::YuvSpace::kBt709;
    EXPECT_EQ(valueOf(media::primeAttribs(snap, false), tok::kYuvColorSpaceHint), tok::kItuRec709);
}

TEST(PrimeFrameTest, ThreePlanes) {
    PrimeFrame f;
    f.width = 640;
    f.height = 480;
    f.fourcc = media::kDrmYuv420;
    f.planeCount = 3;
    for (int i = 0; i < 3; i++) {
        f.planes[i].fd = 3 + i;
        f.planes[i].pitch = i == 0 ? 640 : 320;
    }
    std::vector<int32_t> a = media::primeAttribs(f, false);
    EXPECT_EQ(valueOf(a, tok::kPlaneFd[2]), 5);
    EXPECT_EQ(valueOf(a, tok::kPlanePitch[2]), 320);
}

TEST(PrimeFrameTest, RefusesWhatCannotImport) {
    PrimeFrame f = nv12();
    f.width = 0;
    EXPECT_TRUE(media::primeAttribs(f, true).empty());
    f = nv12();
    f.fourcc = 0;
    EXPECT_TRUE(media::primeAttribs(f, true).empty());
    f = nv12();
    f.planeCount = 1;   // NV12 has two planes
    EXPECT_TRUE(media::primeAttribs(f, true).empty());
    f = nv12();
    f.planeCount = 4;
    EXPECT_TRUE(media::primeAttribs(f, true).empty());
    f = nv12();
    f.planes[1].fd = -1;
    EXPECT_TRUE(media::primeAttribs(f, true).empty());
    f = nv12();
    f.planes[0].pitch = 0;
    EXPECT_TRUE(media::primeAttribs(f, true).empty());
    // An unknown layout passes with the planes it says; EGL decides.
    f = nv12();
    f.fourcc = media::drmFourcc('Q', 'Q', 'Q', 'Q');
    f.planeCount = 1;
    EXPECT_FALSE(media::primeAttribs(f, true).empty());
}
