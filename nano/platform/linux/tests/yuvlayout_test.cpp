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

// The copy path's uploads and colour conversion (media/YuvLayout.cpp; decision OA-64, A59;
// CU-MEDIA-CORE): what the two-plane (NV12, P010) and three-plane shaders get. The conversion is
// checked as the shader computes it, rgb = matrix * (yuv * sampleScale - offset), on black, white
// and the primaries. Written, not compiled yet (decision OA-36).

#include <stdint.h>

#include <gtest/gtest.h>

#include "media/YuvLayout.h"

namespace media = nanolinux::media;

using media::YuvLayout;
using media::YuvMatrix;
using media::YuvRange;
using media::YuvSpace;

namespace {

struct Rgb {
    float r, g, b;
};

// The shader's arithmetic on samples as the textures give them (8-bit: code / 255; 16-bit: the
// 16-bit value / 65535).
Rgb convert(const YuvMatrix& m, float y, float u, float v) {
    const float in[3] = {y * m.sampleScale - m.offset[0], u * m.sampleScale - m.offset[1],
                         v * m.sampleScale - m.offset[2]};
    Rgb out;
    out.r = m.matrix[0] * in[0] + m.matrix[3] * in[1] + m.matrix[6] * in[2];
    out.g = m.matrix[1] * in[0] + m.matrix[4] * in[1] + m.matrix[7] * in[2];
    out.b = m.matrix[2] * in[0] + m.matrix[5] * in[1] + m.matrix[8] * in[2];
    return out;
}

float eight(int code) {
    return code / 255.0f;
}

float p010(int code10) {
    return (float)(code10 << 6) / 65535.0f;
}

float low10(int code10) {
    return (float)code10 / 65535.0f;
}

}  // namespace

TEST(YuvLayoutTest, Nv12Upload) {
    const int linesize[3] = {1920, 1920, 0};
    const media::UploadPlan p = media::planUpload(YuvLayout::kNv12, 1920, 1080, linesize);
    ASSERT_EQ(p.planes, 2);
    EXPECT_FALSE(p.nearest);
    EXPECT_EQ(p.plane[0].glFormat, media::kGlLuminance);
    EXPECT_EQ(p.plane[0].texWidth, 1920);
    EXPECT_EQ(p.plane[0].texHeight, 1080);
    EXPECT_FLOAT_EQ(p.plane[0].uScale, 1.0f);
    EXPECT_EQ(p.plane[1].glFormat, media::kGlLuminanceAlpha);
    EXPECT_EQ(p.plane[1].texWidth, 960);
    EXPECT_EQ(p.plane[1].texHeight, 540);
}

TEST(YuvLayoutTest, PaddedRowsScaleTheCoordinate) {
    // 854x480 I420 with rows padded to 896 and 448 bytes, as FFmpeg aligns them.
    const int linesize[3] = {896, 448, 448};
    const media::UploadPlan p = media::planUpload(YuvLayout::kI420, 854, 480, linesize);
    ASSERT_EQ(p.planes, 3);
    EXPECT_EQ(p.plane[0].texWidth, 896);
    EXPECT_FLOAT_EQ(p.plane[0].uScale, 854.0f / 896.0f);
    EXPECT_EQ(p.plane[1].texWidth, 448);
    EXPECT_FLOAT_EQ(p.plane[1].uScale, 427.0f / 448.0f);
    EXPECT_EQ(p.plane[2].texHeight, 240);
}

TEST(YuvLayoutTest, DeepLayoutsUseTwoBytesAndNearest) {
    const int p010Lines[3] = {3840, 3840, 0};
    const media::UploadPlan p = media::planUpload(YuvLayout::kP010, 1920, 1080, p010Lines);
    ASSERT_EQ(p.planes, 2);
    EXPECT_TRUE(p.nearest);
    EXPECT_EQ(p.plane[0].glFormat, media::kGlLuminanceAlpha);
    EXPECT_EQ(p.plane[0].texWidth, 1920);
    EXPECT_EQ(p.plane[1].glFormat, media::kGlRgba);
    EXPECT_EQ(p.plane[1].texWidth, 960);
    const int tenLines[3] = {1280, 640, 640};
    const media::UploadPlan t = media::planUpload(YuvLayout::kI420Ten, 640, 360, tenLines);
    ASSERT_EQ(t.planes, 3);
    EXPECT_TRUE(t.nearest);
    EXPECT_EQ(t.plane[2].texWidth, 320);
}

TEST(YuvLayoutTest, RefusesRowsThatAreNoWholeTexels) {
    const int odd[3] = {3841, 3840, 0};
    EXPECT_EQ(media::planUpload(YuvLayout::kP010, 1920, 1080, odd).planes, 0);
    const int narrow[3] = {1000, 1000, 0};
    EXPECT_EQ(media::planUpload(YuvLayout::kNv12, 1920, 1080, narrow).planes, 0);
    const int fine[3] = {64, 64, 64};
    EXPECT_EQ(media::planUpload(YuvLayout::kNone, 64, 64, fine).planes, 0);
    EXPECT_EQ(media::planUpload(YuvLayout::kI420, 0, 64, fine).planes, 0);
}

TEST(YuvLayoutTest, EightBitNarrowBt601) {
    const YuvMatrix m = media::yuvMatrix(YuvLayout::kNv12, YuvSpace::kBt601, YuvRange::kNarrow, 480);
    Rgb black = convert(m, eight(16), eight(128), eight(128));
    EXPECT_NEAR(black.r, 0.0f, 1e-4);
    EXPECT_NEAR(black.g, 0.0f, 1e-4);
    EXPECT_NEAR(black.b, 0.0f, 1e-4);
    Rgb white = convert(m, eight(235), eight(128), eight(128));
    EXPECT_NEAR(white.r, 1.0f, 1e-4);
    EXPECT_NEAR(white.g, 1.0f, 1e-4);
    EXPECT_NEAR(white.b, 1.0f, 1e-4);
    // BT.601 red: Y 81, Cb 90, Cr 240.
    Rgb red = convert(m, eight(81), eight(90), eight(240));
    EXPECT_NEAR(red.r, 1.0f, 0.01);
    EXPECT_NEAR(red.g, 0.0f, 0.01);
    EXPECT_NEAR(red.b, 0.0f, 0.01);
}

TEST(YuvLayoutTest, UnknownSpaceFollowsTheHeight) {
    // BT.709 green at 720 rows and more: Y 173, Cb 42, Cr 26.
    const YuvMatrix hd = media::yuvMatrix(YuvLayout::kI420, YuvSpace::kUnknown, YuvRange::kUnknown, 720);
    Rgb green = convert(hd, eight(173), eight(42), eight(26));
    EXPECT_NEAR(green.r, 0.0f, 0.01);
    EXPECT_NEAR(green.g, 1.0f, 0.01);
    EXPECT_NEAR(green.b, 0.0f, 0.01);
    const YuvMatrix sd = media::yuvMatrix(YuvLayout::kI420, YuvSpace::kUnknown, YuvRange::kUnknown, 576);
    const YuvMatrix bt601 = media::yuvMatrix(YuvLayout::kI420, YuvSpace::kBt601, YuvRange::kNarrow, 576);
    for (int i = 0; i < 9; i++) EXPECT_FLOAT_EQ(sd.matrix[i], bt601.matrix[i]);
}

TEST(YuvLayoutTest, FullRange) {
    const YuvMatrix m = media::yuvMatrix(YuvLayout::kI420, YuvSpace::kBt601, YuvRange::kFull, 480);
    Rgb black = convert(m, eight(0), eight(128), eight(128));
    EXPECT_NEAR(black.r, 0.0f, 0.005);
    Rgb white = convert(m, eight(255), eight(128), eight(128));
    EXPECT_NEAR(white.g, 1.0f, 0.005);
}

TEST(YuvLayoutTest, TenBitInBothContainers) {
    // P010 (the code in the top 10 bits) and yuv420p10le (in the bottom 10): the same picture.
    const YuvMatrix p = media::yuvMatrix(YuvLayout::kP010, YuvSpace::kBt2020, YuvRange::kNarrow, 2160);
    const YuvMatrix l = media::yuvMatrix(YuvLayout::kI420Ten, YuvSpace::kBt2020, YuvRange::kNarrow, 2160);
    Rgb pb = convert(p, p010(64), p010(512), p010(512));
    Rgb lb = convert(l, low10(64), low10(512), low10(512));
    EXPECT_NEAR(pb.r, 0.0f, 1e-3);
    EXPECT_NEAR(lb.r, 0.0f, 1e-3);
    Rgb pw = convert(p, p010(940), p010(512), p010(512));
    Rgb lw = convert(l, low10(940), low10(512), low10(512));
    EXPECT_NEAR(pw.g, 1.0f, 1e-3);
    EXPECT_NEAR(lw.g, 1.0f, 1e-3);
    EXPECT_NEAR(pw.b, lw.b, 1e-4);
}
