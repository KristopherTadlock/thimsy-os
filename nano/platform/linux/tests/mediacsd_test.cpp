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

// Codec-specific data between Android's csd buffers and FFmpeg's extradata, and the key-frame test
// of the hardware fallback (media/MediaCsd.cpp; CU-MEDIA-CORE). The buffers are shaped like the
// ones Nano's demuxers build (NanoIcyDemux's Vorbis, Opus and FLAC csd, NanoAacDec's
// AudioSpecificConfig). Written, not compiled yet (decision OA-36).

#include <stdint.h>

#include <vector>

#include <gtest/gtest.h>

#include "media/MediaCsd.h"

namespace media = nanolinux::media;

using media::Bytes;

TEST(MediaCsdTest, AnnexbNalsWithThreeAndFourByteStartCodes) {
    const Bytes b = {0, 0, 0, 1, 0x67, 0xAA, 0xBB, 0, 0, 1, 0x68, 0xCC, 0, 0, 0, 1, 0x65, 0xDD, 0xEE};
    const std::vector<media::NalSpan> n = media::annexbNals(b.data(), b.size());
    ASSERT_EQ(n.size(), 3u);
    EXPECT_EQ(n[0].offset, 4u);
    EXPECT_EQ(n[0].size, 3u);   // 67 AA BB
    EXPECT_EQ(n[1].offset, 10u);
    EXPECT_EQ(n[1].size, 2u);   // 68 CC (the next code's leading zero is not part of it)
    EXPECT_EQ(n[2].offset, 16u);
    EXPECT_EQ(n[2].size, 3u);
    EXPECT_TRUE(media::annexbNals(nullptr, 0).empty());
}

TEST(MediaCsdTest, H264CsdSplitsSpsAndPps) {
    const Bytes x = {0, 0, 1, 0x67, 1, 2, 0, 0, 1, 0x68, 3, 0, 0, 1, 0x06, 9};
    Bytes sps, pps;
    ASSERT_TRUE(media::h264Csd(x.data(), x.size(), &sps, &pps));
    EXPECT_EQ(sps, (Bytes{0, 0, 0, 1, 0x67, 1, 2}));
    EXPECT_EQ(pps, (Bytes{0, 0, 0, 1, 0x68, 3}));
    const Bytes noPps = {0, 0, 1, 0x67, 1};
    EXPECT_FALSE(media::h264Csd(noPps.data(), noPps.size(), &sps, &pps));
}

TEST(MediaCsdTest, HevcCsdKeepsTheParameterSets) {
    // VPS (32 << 1 = 0x40), SPS (0x42), PPS (0x44), then a prefix SEI (39 << 1 = 0x4E).
    const Bytes x = {0, 0, 1, 0x40, 1, 7, 0, 0, 1, 0x42, 1, 8, 0, 0, 1, 0x44, 1, 9, 0, 0, 1, 0x4E, 1, 5};
    const Bytes c = media::hevcCsd(x.data(), x.size());
    EXPECT_EQ(c, (Bytes{0, 0, 0, 1, 0x40, 1, 7, 0, 0, 0, 1, 0x42, 1, 8, 0, 0, 0, 1, 0x44, 1, 9}));
    const Bytes noSps = {0, 0, 1, 0x40, 1, 7};
    EXPECT_TRUE(media::hevcCsd(noSps.data(), noSps.size()).empty());
}

TEST(MediaCsdTest, XiphRoundTrip) {
    Bytes ident(30, 1), comment(300, 2), setup(40, 3);
    ident[0] = 0x01;
    const Bytes laced = media::joinXiph({ident, comment, setup});
    // 2, then 30, then 300 as 255 + 45, then the three headers.
    ASSERT_GE(laced.size(), 5u);
    EXPECT_EQ(laced[0], 2);
    EXPECT_EQ(laced[1], 30);
    EXPECT_EQ(laced[2], 255);
    EXPECT_EQ(laced[3], 45);
    EXPECT_EQ(laced.size(), 4u + 30u + 300u + 40u);
    std::vector<Bytes> h;
    ASSERT_TRUE(media::splitXiph(laced.data(), laced.size(), &h));
    ASSERT_EQ(h.size(), 3u);
    EXPECT_EQ(h[0], ident);
    EXPECT_EQ(h[1], comment);
    EXPECT_EQ(h[2], setup);
}

TEST(MediaCsdTest, XiphSixteenBitSizes) {
    // Matroska's other form: three big-endian 16-bit sizes, the first 30 (Vorbis's ident header).
    Bytes x = {0, 30};
    x.insert(x.end(), 30, 1);
    x.push_back(0);
    x.push_back(2);
    x.insert(x.end(), 2, 2);
    x.push_back(0);
    x.push_back(3);
    x.insert(x.end(), 3, 3);
    std::vector<Bytes> h;
    ASSERT_TRUE(media::splitXiph(x.data(), x.size(), &h));
    EXPECT_EQ(h[0].size(), 30u);
    EXPECT_EQ(h[1], (Bytes{2, 2}));
    EXPECT_EQ(h[2], (Bytes{3, 3, 3}));
    const Bytes bad = {5, 1, 1};
    EXPECT_FALSE(media::splitXiph(bad.data(), bad.size(), &h));
}

TEST(MediaCsdTest, VorbisCommentIsValid) {
    const Bytes c = media::vorbisEmptyComment();
    ASSERT_EQ(c.size(), 16u);
    EXPECT_EQ(c[0], 3);
    EXPECT_EQ(c[1], 'v');
    EXPECT_EQ(c[15], 1);   // the framing bit
}

TEST(MediaCsdTest, VorbisPacketWithoutThePagesSampleCount) {
    const Bytes radio = {0x42, 0x10, 0xFF, 0xFF, 0xFF, 0xFF};   // NanoIcyDemux's: -1 behind the packet
    EXPECT_EQ(media::vorbisPacketSize(radio.data(), radio.size()), 2u);
    const Bytes silence = {0x00, 0xFF, 0xFF, 0xFF, 0xFF};
    EXPECT_EQ(media::vorbisPacketSize(silence.data(), silence.size()), 1u);
    const Bytes extractors = {0x42, 0x10, 0x07, 0xFF, 0xFF, 0xFF};   // as it is
    EXPECT_EQ(media::vorbisPacketSize(extractors.data(), extractors.size()), 6u);
    EXPECT_EQ(media::vorbisPacketSize(radio.data(), 1), 1u);
    EXPECT_EQ(media::vorbisPacketSize(radio.data(), 0), 0u);
}

TEST(MediaCsdTest, FlacCsdIsAndroidsForm) {
    // NanoIcyDemux's csd-0: "fLaC" + a STREAMINFO block (FFmpeg takes it whole).
    const Bytes si(34, 7);
    const Bytes c = media::flacCsd(si.data(), si.size());
    ASSERT_EQ(c.size(), 42u);
    EXPECT_EQ(c[0], 'f');
    EXPECT_EQ(c[3], 'C');
    EXPECT_EQ(c[4], 0x80);   // last block, STREAMINFO
    EXPECT_EQ(c[7], 34);
    EXPECT_EQ(c[8], 7);
    EXPECT_TRUE(media::flacCsd(si.data(), 33).empty());
}

TEST(MediaCsdTest, AacConfigAsNanoAacDecBuildsIt) {
    // AAC LC (object type 2), 44.1 kHz (index 4), stereo: 0x12 0x10.
    EXPECT_EQ(media::aacConfig(2, 44100, 2), (Bytes{0x12, 0x10}));
    // HE-AAC's base: object type 5 at 24 kHz (index 6), mono: 0x2B 0x08.
    EXPECT_EQ(media::aacConfig(5, 24000, 1), (Bytes{0x2B, 0x08}));
    EXPECT_TRUE(media::aacConfig(2, 44000, 2).empty());
    EXPECT_EQ(media::aacRateIndex(48000), 3);
    EXPECT_EQ(media::aacRateIndex(1234), 15);
}

TEST(MediaCsdTest, AdtsConfigKeepsSbrAndPsImplicit) {
    // AAC LC (ADTS object type 2), 44.1 kHz, stereo: as aacConfig.
    EXPECT_EQ(media::adtsConfig(2, false, false, 44100, 2), (Bytes{0x12, 0x10}));
    // An unknown object type is AAC LC.
    EXPECT_EQ(media::adtsConfig(-99, false, false, 44100, 2), (Bytes{0x12, 0x10}));
    // HE-AAC at 44.1 kHz out: AAC LC at 22.05 kHz (index 7), stereo: 0x13 0x90.
    EXPECT_EQ(media::adtsConfig(2, true, false, 44100, 2), (Bytes{0x13, 0x90}));
    // HE-AACv2 at 48 kHz out, stereo: AAC LC at 24 kHz (index 6), mono core: 0x13 0x08.
    EXPECT_EQ(media::adtsConfig(2, true, true, 48000, 2), (Bytes{0x13, 0x08}));
    // 7.1 is channel configuration 7; 7 channels have none (0, the stream's program config).
    EXPECT_EQ(media::adtsConfig(2, false, false, 48000, 8), (Bytes{0x11, 0xB8}));
    EXPECT_EQ(media::adtsConfig(2, false, false, 48000, 7), (Bytes{0x11, 0x80}));
    EXPECT_TRUE(media::adtsConfig(2, false, false, 44000, 2).empty());
}

TEST(MediaCsdTest, AdtsHeaders) {
    const Bytes noCrc = {0xFF, 0xF1, 0x50, 0x80, 0x02, 0x1F, 0xFC};
    EXPECT_EQ(media::adtsHeaderSize(noCrc.data(), noCrc.size()), 7u);
    const Bytes crc = {0xFF, 0xF0, 0x50, 0x80, 0x02, 0x1F, 0xFC, 0x12, 0x34};
    EXPECT_EQ(media::adtsHeaderSize(crc.data(), crc.size()), 9u);
    const Bytes raw = {0x21, 0x10, 0x05};
    EXPECT_EQ(media::adtsHeaderSize(raw.data(), raw.size()), 0u);
}

TEST(MediaCsdTest, Le64AsOpusCsd) {
    // NanoIcyDemux's csd-1: the pre-skip of 312 samples at 48 kHz in nanoseconds.
    const int64_t ns = 312LL * 1000000000LL / 48000;
    const Bytes b = media::le64(ns);
    ASSERT_EQ(b.size(), 8u);
    EXPECT_EQ(media::readLe64(b.data(), b.size()), ns);
    EXPECT_EQ(media::readLe64(b.data(), 7), 0);
}

TEST(MediaCsdTest, KeyPackets) {
    const Bytes idr = {0, 0, 0, 1, 0x67, 1, 0, 0, 1, 0x65, 2};
    const Bytes nonIdr = {0, 0, 0, 1, 0x41, 2};
    EXPECT_EQ(media::isKeyPacket("h264", idr.data(), idr.size()), 1);
    EXPECT_EQ(media::isKeyPacket("h264", nonIdr.data(), nonIdr.size()), 0);
    const Bytes lengthPrefixed = {0x00, 0x00, 0x02, 0x41, 0x9A};
    EXPECT_EQ(media::isKeyPacket("h264", lengthPrefixed.data(), lengthPrefixed.size()), -1);

    const Bytes cra = {0, 0, 1, 21 << 1, 1, 9};   // CRA_NUT
    const Bytes trail = {0, 0, 1, 1 << 1, 1, 9};
    EXPECT_EQ(media::isKeyPacket("hevc", cra.data(), cra.size()), 1);
    EXPECT_EQ(media::isKeyPacket("hevc", trail.data(), trail.size()), 0);

    // MPEG-2: a picture header with picture_coding_type 1 (I) and 2 (P).
    const Bytes iPic = {0, 0, 1, 0x00, 0x00, 0x08, 0xFF};
    const Bytes pPic = {0, 0, 1, 0x00, 0x00, 0x10, 0xFF};
    const Bytes seq = {0, 0, 1, 0xB3, 0x14, 0x00};
    EXPECT_EQ(media::isKeyPacket("mpeg2video", iPic.data(), iPic.size()), 1);
    EXPECT_EQ(media::isKeyPacket("mpeg2video", pPic.data(), pPic.size()), 0);
    EXPECT_EQ(media::isKeyPacket("mpeg2video", seq.data(), seq.size()), 1);

    const Bytes iVop = {0, 0, 1, 0xB6, 0x10};
    const Bytes pVop = {0, 0, 1, 0xB6, 0x50};
    EXPECT_EQ(media::isKeyPacket("mpeg4", iVop.data(), iVop.size()), 1);
    EXPECT_EQ(media::isKeyPacket("mpeg4", pVop.data(), pVop.size()), 0);

    const Bytes vp8Key = {0x10, 0x02, 0x00};
    const Bytes vp8Inter = {0x11, 0x02, 0x00};
    EXPECT_EQ(media::isKeyPacket("vp8", vp8Key.data(), vp8Key.size()), 1);
    EXPECT_EQ(media::isKeyPacket("vp8", vp8Inter.data(), vp8Inter.size()), 0);

    // VP9 profile 0: frame_marker 10, profile bits 00, show_existing 0, frame_type 0 (key) or 1.
    const Bytes vp9Key = {0x80};
    const Bytes vp9Inter = {0x84};
    EXPECT_EQ(media::isKeyPacket("vp9", vp9Key.data(), vp9Key.size()), 1);
    EXPECT_EQ(media::isKeyPacket("vp9", vp9Inter.data(), vp9Inter.size()), 0);

    EXPECT_EQ(media::isKeyPacket("aac", idr.data(), idr.size()), -1);
}
