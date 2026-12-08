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

// AC-3 and E-AC-3 frame headers (media/Ac3Frame.cpp; CU-MEDIA-CORE), which the Linux NanoAc3 sizes
// whole frames with, against A/52's table 5.18 and annex E. Written, not compiled yet (decision OA-36).

#include <stdint.h>

#include <gtest/gtest.h>

#include "media/Ac3Frame.h"

namespace media = nanolinux::media;

using media::Ac3Header;

namespace {

bool parse(uint8_t b2, uint8_t b3, uint8_t b4, uint8_t b5, Ac3Header* h) {
    const uint8_t d[8] = {0x0B, 0x77, b2, b3, b4, b5, 0, 0};
    return media::parseAc3Header(d, 8, h);
}

}  // namespace

TEST(Ac3FrameTest, Ac3SizesFromTheTable) {
    Ac3Header h;
    // 48 kHz, 192 kbit/s (frmsizecod 20), bsid 8: 384 words.
    ASSERT_TRUE(parse(0, 0, 0x14, 0x40, &h));
    EXPECT_EQ(h.frameBytes, 768);
    EXPECT_EQ(h.sampleRate, 48000);
    EXPECT_FALSE(h.eac3);
    // 44.1 kHz, 192 kbit/s, the padded size (frmsizecod 21): 418 words.
    ASSERT_TRUE(parse(0, 0, 0x55, 0x40, &h));
    EXPECT_EQ(h.frameBytes, 836);
    EXPECT_EQ(h.sampleRate, 44100);
    // 44.1 kHz, 640 kbit/s, unpadded (frmsizecod 36): 1393 words.
    ASSERT_TRUE(parse(0, 0, 0x40 | 36, 0x40, &h));
    EXPECT_EQ(h.frameBytes, 2786);
    // 32 kHz, 32 kbit/s (frmsizecod 0): 96 words.
    ASSERT_TRUE(parse(0, 0, 0x80, 0x40, &h));
    EXPECT_EQ(h.frameBytes, 192);
    EXPECT_EQ(h.sampleRate, 32000);
    // 32 kHz, 640 kbit/s: 1920 words, liba52's largest frame.
    ASSERT_TRUE(parse(0, 0, 0x80 | 37, 0x40, &h));
    EXPECT_EQ(h.frameBytes, 3840);
}

TEST(Ac3FrameTest, HalfRate) {
    Ac3Header h;
    ASSERT_TRUE(parse(0, 0, 0x14, 9 << 3, &h));
    EXPECT_EQ(h.sampleRate, 24000);
    EXPECT_EQ(h.frameBytes, 768);
}

TEST(Ac3FrameTest, Eac3) {
    Ac3Header h;
    // Independent, frmsiz 383: 768 bytes; 48 kHz; bsid 16.
    ASSERT_TRUE(parse(0x01, 0x7F, 0x34, 16 << 3, &h));
    EXPECT_TRUE(h.eac3);
    EXPECT_FALSE(h.dependent);
    EXPECT_EQ(h.frameBytes, 768);
    EXPECT_EQ(h.sampleRate, 48000);
    // A dependent substream (strmtyp 1).
    ASSERT_TRUE(parse(0x41, 0x7F, 0x34, 16 << 3, &h));
    EXPECT_TRUE(h.dependent);
    // fscod 3: the reduced rate fscod2 names (1: 22.05 kHz).
    ASSERT_TRUE(parse(0x01, 0x7F, 0xD0, 16 << 3, &h));
    EXPECT_EQ(h.sampleRate, 22050);
}

TEST(Ac3FrameTest, RefusesWhatIsNoHeader) {
    Ac3Header h;
    EXPECT_FALSE(parse(0, 0, 0xC0, 0x40, &h));          // AC-3 fscod 3
    EXPECT_FALSE(parse(0, 0, 38, 0x40, &h));            // frmsizecod 38
    EXPECT_FALSE(parse(0xC1, 0x7F, 0x34, 16 << 3, &h)); // E-AC-3 strmtyp 3
    EXPECT_FALSE(parse(0x01, 0x7F, 0xF0, 16 << 3, &h)); // E-AC-3 fscod2 3
    EXPECT_FALSE(parse(0, 0, 0x14, 17 << 3, &h));       // bsid 17
    const uint8_t noSync[8] = {0x0B, 0x78, 0, 0, 0x14, 0x40, 0, 0};
    EXPECT_FALSE(media::parseAc3Header(noSync, 8, &h));
    const uint8_t shortBuf[5] = {0x0B, 0x77, 0, 0, 0x14};
    EXPECT_FALSE(media::parseAc3Header(shortBuf, 5, &h));
    EXPECT_FALSE(media::parseAc3Header(nullptr, 8, &h));
}
