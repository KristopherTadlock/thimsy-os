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

// The hardware decode policy (media/HwDecode.cpp; decision OA-64, A59) over decoder lists shaped
// like the RK3566's: Hantro today (mainline rockchip_vpu_hw.c: H.264 and MPEG-2 to 1920x1088, VP8
// to 3840x2160, at least 48x48), and rkvdec's VDPU346 once the kernel has it. Written, not
// compiled yet (decision OA-36).

#include <string>
#include <vector>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "media/HwDecode.h"

using nanolinux::media::Choice;
using nanolinux::media::Codec;
using nanolinux::media::Decoder;
using nanolinux::media::Failure;
using nanolinux::media::HwDecodePolicy;
using nanolinux::media::HwTrial;
using nanolinux::media::Output;
using nanolinux::media::Settings;
using nanolinux::media::Stream;

namespace media = nanolinux::media;

namespace {

Decoder::Format fmt(uint32_t fourcc, int maxW, int maxH, int minW = 48, int minH = 48) {
    Decoder::Format f;
    f.fourcc = fourcc;
    f.minWidth = minW;
    f.minHeight = minH;
    f.maxWidth = maxW;
    f.maxHeight = maxH;
    return f;
}

Decoder hantro() {
    Decoder d;
    d.node = "/dev/video1";
    d.driver = "hantro-vpu";
    d.card = "rockchip,rk3568-vpu-dec";
    d.requests = true;
    d.formats = {fmt(media::kFmtH264Slice, 1920, 1088), fmt(media::kFmtMpeg2Slice, 1920, 1088),
                 fmt(media::kFmtVp8Frame, 3840, 2160)};
    return d;
}

// The VDPU346 as Hewitt's series describes it (guess at the sizes until it is merged).
Decoder rkvdec() {
    Decoder d;
    d.node = "/dev/video2";
    d.driver = "rkvdec";
    d.card = "rkvdec";
    d.requests = true;
    d.formats = {fmt(media::kFmtHevcSlice, 4096, 2304), fmt(media::kFmtH264Slice, 4096, 2304),
                 fmt(media::kFmtVp9Frame, 4096, 2304)};
    return d;
}

Stream stream(Codec c, int w, int h, int depth = 8) {
    Stream s;
    s.codec = c;
    s.width = w;
    s.height = h;
    s.bitDepth = depth;
    return s;
}

HwDecodePolicy today() {
    return HwDecodePolicy({hantro()}, Settings());
}

}  // namespace

TEST(HwDecodeTest, StatelessFormatsAreTheKernelFourccs) {
    // videodev2.h: v4l2_fourcc('S', '2', '6', '4') and so on; V4l2Probe.cpp asserts the same.
    EXPECT_EQ(media::kFmtH264Slice, 0x34363253u);
    EXPECT_EQ(media::statelessFormat(Codec::kH264), media::kFmtH264Slice);
    EXPECT_EQ(media::statelessFormat(Codec::kHevc), media::kFmtHevcSlice);
    EXPECT_EQ(media::statelessFormat(Codec::kVp9), media::kFmtVp9Frame);
    EXPECT_EQ(media::statelessFormat(Codec::kVp8), media::kFmtVp8Frame);
    EXPECT_EQ(media::statelessFormat(Codec::kMpeg2), media::kFmtMpeg2Slice);
    EXPECT_EQ(media::statelessFormat(Codec::kAv1), media::kFmtAv1Frame);
    EXPECT_EQ(media::statelessFormat(Codec::kOther), 0u);
    EXPECT_STREQ(media::codecName(Codec::kHevc), "HEVC");
}

TEST(HwDecodeTest, SettingText) {
    EXPECT_TRUE(media::hardwareAllowed(""));
    EXPECT_TRUE(media::hardwareAllowed("auto"));
    EXPECT_TRUE(media::hardwareAllowed("on"));
    EXPECT_TRUE(media::hardwareAllowed("1"));
    EXPECT_FALSE(media::hardwareAllowed("off"));
    EXPECT_FALSE(media::hardwareAllowed("OFF"));
    EXPECT_FALSE(media::hardwareAllowed("0"));
    EXPECT_FALSE(media::hardwareAllowed("false"));
    EXPECT_FALSE(media::hardwareAllowed("No"));
}

class HwDecodeSettingsTest : public compat_test::StoreTest {};

TEST_F(HwDecodeSettingsTest, PropertyTurnsHardwareOff) {
    EXPECT_TRUE(media::readSettings().hardware);
    ASSERT_EQ(property_set(media::kHwdecKey, "off"), 0);
    EXPECT_FALSE(media::readSettings().hardware);
    ASSERT_EQ(property_set(media::kHwdecKey, "auto"), 0);
    EXPECT_TRUE(media::readSettings().hardware);
}

TEST(HwDecodeTest, Rk3566TodayH264InHardware) {
    HwDecodePolicy p = today();
    Choice c = p.choose(stream(Codec::kH264, 1280, 720));
    EXPECT_EQ(c.output, Output::kHardwareZeroCopy);
    EXPECT_EQ(c.node, "/dev/video1");
    EXPECT_NE(c.reason.find("rockchip,rk3568-vpu-dec"), std::string::npos) << c.reason;
    // A snap: small, still in hardware.
    EXPECT_EQ(p.choose(stream(Codec::kH264, 320, 240)).output, Output::kHardwareZeroCopy);
    // Exactly the block's largest (1080p is coded as 1088 rows).
    EXPECT_EQ(p.choose(stream(Codec::kH264, 1920, 1088)).output, Output::kHardwareZeroCopy);
    EXPECT_EQ(p.choose(stream(Codec::kMpeg2, 720, 576)).output, Output::kHardwareZeroCopy);
    EXPECT_EQ(p.choose(stream(Codec::kVp8, 3840, 2160)).output, Output::kHardwareZeroCopy);
}

TEST(HwDecodeTest, Rk3566TodayHevcAndVp9InSoftware) {
    HwDecodePolicy p = today();
    Choice c = p.choose(stream(Codec::kHevc, 1280, 720));
    EXPECT_EQ(c.output, Output::kSoftware);
    EXPECT_TRUE(c.node.empty());
    EXPECT_EQ(c.reason, "no V4L2 stateless decoder for HEVC");
    EXPECT_EQ(p.choose(stream(Codec::kVp9, 640, 360)).output, Output::kSoftware);
    EXPECT_EQ(p.choose(stream(Codec::kOther, 640, 480)).output, Output::kSoftware);
    EXPECT_EQ(p.choose(stream(Codec::kAv1, 640, 480)).output, Output::kSoftware);
}

TEST(HwDecodeTest, SizesOutsideTheBlockGoToSoftware) {
    HwDecodePolicy p = today();
    Choice big = p.choose(stream(Codec::kH264, 3840, 2160));
    EXPECT_EQ(big.output, Output::kSoftware);
    EXPECT_EQ(big.reason, "3840x2160 is larger than /dev/video1's 1920x1088");
    Choice tall = p.choose(stream(Codec::kH264, 1080, 1920));   // a portrait video
    EXPECT_EQ(tall.output, Output::kSoftware);
    Choice tiny = p.choose(stream(Codec::kH264, 32, 32));
    EXPECT_EQ(tiny.output, Output::kSoftware);
    EXPECT_EQ(tiny.reason, "32x32 is smaller than /dev/video1's 48x48");
}

TEST(HwDecodeTest, UnreportedSizesDoNotLimit) {
    Decoder d = hantro();
    for (Decoder::Format& f : d.formats) f.minWidth = f.minHeight = f.maxWidth = f.maxHeight = 0;
    HwDecodePolicy p({d}, Settings());
    EXPECT_EQ(p.choose(stream(Codec::kH264, 3840, 2160)).output, Output::kHardwareZeroCopy);
}

TEST(HwDecodeTest, TenBitOnlyWhereTheBlockHasIt) {
    HwDecodePolicy p({hantro(), rkvdec()}, Settings());
    Choice h264 = p.choose(stream(Codec::kH264, 1920, 1080, 10));
    EXPECT_EQ(h264.output, Output::kSoftware);
    EXPECT_EQ(h264.reason, "10-bit H.264 has no hardware decoder");
    EXPECT_EQ(p.choose(stream(Codec::kVp9, 1920, 1080, 12)).output, Output::kSoftware);
    // An unknown depth counts as 8.
    EXPECT_EQ(p.choose(stream(Codec::kH264, 1280, 720, 0)).output, Output::kHardwareZeroCopy);
    // A block with 10-bit HEVC whose driver is not rkvdec is used.
    Decoder other = rkvdec();
    other.driver = "other";
    HwDecodePolicy q({other}, Settings());
    EXPECT_EQ(q.choose(stream(Codec::kHevc, 1920, 1080, 10)).output, Output::kHardwareZeroCopy);
}

TEST(HwDecodeTest, WithVdpu346HevcAndVp9InHardware) {
    HwDecodePolicy p({hantro(), rkvdec()}, Settings());
    EXPECT_EQ(p.choose(stream(Codec::kHevc, 1920, 1080)).node, "/dev/video2");
    EXPECT_EQ(p.choose(stream(Codec::kVp9, 1920, 1080)).node, "/dev/video2");
    // H.264 that Hantro cannot take, rkvdec can.
    Choice c = p.choose(stream(Codec::kH264, 3840, 2160));
    EXPECT_EQ(c.output, Output::kHardwareZeroCopy);
    EXPECT_EQ(c.node, "/dev/video2");
    // The first decoder that fits, in probe order.
    EXPECT_EQ(p.choose(stream(Codec::kH264, 1280, 720)).node, "/dev/video1");
}

TEST(HwDecodeTest, DecoderWithoutRequestsIsSkipped) {
    Decoder d = hantro();
    d.requests = false;
    HwDecodePolicy p({d}, Settings());
    Choice c = p.choose(stream(Codec::kH264, 1280, 720));
    EXPECT_EQ(c.output, Output::kSoftware);
    EXPECT_EQ(c.reason, "no V4L2 stateless decoder for H.264");
}

TEST(HwDecodeTest, NoDecoders) {
    HwDecodePolicy p({}, Settings());
    Choice c = p.choose(stream(Codec::kH264, 1280, 720));
    EXPECT_EQ(c.output, Output::kSoftware);
    EXPECT_EQ(c.reason, "no V4L2 stateless decoder");
}

TEST(HwDecodeTest, SettingOffMeansSoftware) {
    Settings s;
    s.hardware = false;
    HwDecodePolicy p({hantro()}, s);
    Choice c = p.choose(stream(Codec::kH264, 1280, 720));
    EXPECT_EQ(c.output, Output::kSoftware);
    EXPECT_EQ(c.reason, "persist.thimsy.video.hwdec is off");
}

TEST(HwDecodeTest, OpenFailuresStopOneCodec) {
    HwDecodePolicy p({hantro()}, Settings());
    p.report(Codec::kH264, Failure::kOpen);
    EXPECT_EQ(p.choose(stream(Codec::kH264, 1280, 720)).output, Output::kHardwareZeroCopy);
    p.report(Codec::kH264, Failure::kOpen);
    Choice c = p.choose(stream(Codec::kH264, 1280, 720));
    EXPECT_EQ(c.output, Output::kSoftware);
    EXPECT_EQ(c.reason, "hardware H.264 failed earlier in this run (2 starts, 0 decodes)");
    // Other codecs keep trying.
    EXPECT_EQ(p.choose(stream(Codec::kMpeg2, 720, 576)).output, Output::kHardwareZeroCopy);
}

TEST(HwDecodeTest, DecodeFailuresStopOneCodec) {
    HwDecodePolicy p({hantro()}, Settings());
    for (int i = 0; i < HwDecodePolicy::kMaxDecodeFailures - 1; i++) p.report(Codec::kVp8, Failure::kDecode);
    EXPECT_EQ(p.choose(stream(Codec::kVp8, 640, 360)).output, Output::kHardwareZeroCopy);
    p.report(Codec::kVp8, Failure::kDecode);
    EXPECT_EQ(p.choose(stream(Codec::kVp8, 640, 360)).output, Output::kSoftware);
    EXPECT_EQ(p.choose(stream(Codec::kH264, 640, 360)).output, Output::kHardwareZeroCopy);
}

TEST(HwDecodeTest, ImportFailureMeansCopiesForEveryCodec) {
    HwDecodePolicy p({hantro()}, Settings());
    p.report(Codec::kH264, Failure::kImport);
    Choice c = p.choose(stream(Codec::kH264, 1280, 720));
    EXPECT_EQ(c.output, Output::kHardwareCopy);
    EXPECT_EQ(c.node, "/dev/video1");
    EXPECT_EQ(p.choose(stream(Codec::kMpeg2, 720, 576)).output, Output::kHardwareCopy);
    // Still software where hardware has nothing.
    EXPECT_EQ(p.choose(stream(Codec::kHevc, 1280, 720)).output, Output::kSoftware);
    EXPECT_STREQ(media::outputName(Output::kHardwareCopy), "hardware (copied)");
}

TEST(HwDecodeTest, UnknownSizeDoesNotRuleHardwareOut) {
    // A fed stream (NanoTsDemux, NanoAviDemux) may be configured before its size is known; the
    // media back end asks with 0x0 then (CU-MEDIA-CORE).
    HwDecodePolicy p({hantro()}, Settings());
    EXPECT_EQ(p.choose(stream(Codec::kH264, 0, 0)).output, Output::kHardwareZeroCopy);
    EXPECT_EQ(p.choose(stream(Codec::kMpeg2, 0, 480)).output, Output::kHardwareZeroCopy);
    // Still software when no decoder has the codec.
    EXPECT_EQ(p.choose(stream(Codec::kHevc, 0, 0)).output, Output::kSoftware);
}

TEST(HwDecodeTest, ImportReportsFromAnyCodecTurnEveryVideoToCopies) {
    // GlConsumerLinux reports a refused import without the codec (Codec::kOther).
    HwDecodePolicy p({hantro()}, Settings());
    p.report(Codec::kOther, Failure::kImport);
    EXPECT_EQ(p.choose(stream(Codec::kVp8, 640, 360)).output, Output::kHardwareCopy);
}

TEST(HwDecodeTest, FullColourVideoGoesToSoftwareAndLeavesHardwareToOthers) {
    // x264's yuv444p or yuv422p, which Hantro refuses.
    HwDecodePolicy p = today();
    Stream full = stream(Codec::kH264, 1280, 720);
    full.chroma420 = false;
    for (int i = 0; i < 3; i++) {
        Choice c = p.choose(full);
        EXPECT_EQ(c.output, Output::kSoftware);
        EXPECT_EQ(c.reason, "H.264 that is not 4:2:0 has no hardware decoder");
    }
    EXPECT_EQ(p.choose(stream(Codec::kH264, 1280, 720)).output, Output::kHardwareZeroCopy);
}

TEST(HwDecodeTest, TakesSaysWhatTheBlockDecodesWhateverFailed) {
    // Asked about the first frame of a fed stream, which was opened without knowing its format.
    HwDecodePolicy p = today();
    Stream full = stream(Codec::kH264, 1280, 720);
    full.chroma420 = false;
    EXPECT_FALSE(p.takes(full));
    EXPECT_FALSE(p.takes(stream(Codec::kH264, 1280, 720, 10)));
    EXPECT_FALSE(p.takes(stream(Codec::kH264, 3840, 2160)));
    EXPECT_FALSE(p.takes(stream(Codec::kHevc, 1280, 720)));
    EXPECT_FALSE(p.takes(stream(Codec::kOther, 1280, 720)));
    for (int i = 0; i < HwDecodePolicy::kMaxOpenFailures; i++) p.report(Codec::kH264, Failure::kOpen);
    EXPECT_EQ(p.choose(stream(Codec::kH264, 1280, 720)).output, Output::kSoftware);
    EXPECT_TRUE(p.takes(stream(Codec::kH264, 1280, 720)));
}

TEST(HwDecodeTest, FailuresWithAGoodVideoBetweenDoNotAddUp) {
    HwDecodePolicy p = today();
    const Stream s = stream(Codec::kH264, 1280, 720);
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < HwDecodePolicy::kMaxDecodeFailures - 1; i++) p.report(Codec::kH264, Failure::kDecode);
        for (int i = 0; i < HwDecodePolicy::kMaxOpenFailures - 1; i++) p.report(Codec::kH264, Failure::kOpen);
        EXPECT_EQ(p.choose(s).output, Output::kHardwareZeroCopy) << round;
        p.worked(Codec::kH264);
    }
    // In a row they still count.
    for (int i = 0; i < HwDecodePolicy::kMaxDecodeFailures; i++) p.report(Codec::kH264, Failure::kDecode);
    EXPECT_EQ(p.choose(s).output, Output::kSoftware);
}

TEST(HwDecodeTest, WorkedIsForItsOwnCodecAndNotForTheGpuImport) {
    HwDecodePolicy p = today();
    for (int i = 0; i < HwDecodePolicy::kMaxDecodeFailures; i++) p.report(Codec::kVp8, Failure::kDecode);
    p.report(Codec::kH264, Failure::kImport);
    p.worked(Codec::kH264);
    EXPECT_EQ(p.choose(stream(Codec::kVp8, 640, 360)).output, Output::kSoftware);
    EXPECT_EQ(p.choose(stream(Codec::kH264, 640, 360)).output, Output::kHardwareCopy);
}

TEST(HwDecodeTest, TenBitOnRkvdecDecodesInSoftware) {
    // rkvdec's 10-bit is NV15: no copy path, and its import is unproven.
    HwDecodePolicy p({hantro(), rkvdec()}, Settings());
    for (Codec codec : {Codec::kHevc, Codec::kVp9}) {
        Choice c = p.choose(stream(codec, 1280, 720, 10));
        EXPECT_EQ(c.output, Output::kSoftware);
        EXPECT_NE(c.reason.find("as NV15"), std::string::npos) << c.reason;
        EXPECT_FALSE(p.takes(stream(codec, 0, 0, 10)));
        EXPECT_EQ(p.choose(stream(codec, 1280, 720, 8)).output, Output::kHardwareZeroCopy);
    }
}

TEST(HwTrialTest, WorkedIsDueOncePerVideo) {
    HwTrial t;
    int due = 0;
    for (int i = 1; i < HwTrial::kWorkedFrames; i++) due += t.hardwareFrame();
    EXPECT_EQ(due, 0);   // a block that dies after a few frames never gets there
    EXPECT_TRUE(t.hardwareFrame());
    for (int i = 0; i < 3 * HwTrial::kWorkedFrames; i++) due += t.hardwareFrame();
    EXPECT_EQ(due, 0);
}

TEST(HwTrialTest, APacketSoftwareRefusesTooIsTheFiles) {
    // A recording with a lost slice header: FFmpeg refuses the packet either way.
    HwTrial t;
    t.failed(200000);
    EXPECT_FALSE(t.softwareFrame(120000));   // from before the packet
    EXPECT_FALSE(t.softwareFrame(160000));
    EXPECT_TRUE(t.softwareError());
    EXPECT_FALSE(t.softwareFrame(240000));
    EXPECT_FALSE(t.ended());
    EXPECT_FALSE(t.softwareError());         // the next damaged packet is an ordinary one
}

TEST(HwTrialTest, APacketSoftwareDecodesIsTheBlocks) {
    HwTrial t;
    t.failed(200000);
    EXPECT_FALSE(t.softwareFrame(200000));
    EXPECT_TRUE(t.softwareFrame(240000));
    EXPECT_FALSE(t.softwareFrame(280000));   // reported once
    EXPECT_FALSE(t.ended());
}

TEST(HwTrialTest, AVideoClosedBeforeTheAnswerCountsAgainstTheBlock) {
    // A poster takes one picture and closes: a block that fails at once must still be given up.
    HwTrial t;
    EXPECT_FALSE(t.ended());
    t.failed(0);
    EXPECT_TRUE(t.ended());
    EXPECT_FALSE(t.ended());
}
