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

// Hardware video decoding on Linux: which way each video is decoded (decision OA-64, A59;
// docs/linux/video-decode.md).
//
// The Linux media back end (OA-24) decodes with FFmpeg's libraries. For each video it asks
// HwDecodePolicy::choose() first:
//
// - kHardwareZeroCopy: FFmpeg's v4l2-request hwaccel decodes on the SoC's V4L2 stateless decoder
//   (Hantro on RK3566: H.264, MPEG-2, VP8; rkvdec's VDPU346 once the kernel has it: HEVC, H.264,
//   VP9), and each frame's dma-bufs are imported into GL as an external texture (PrimeFrame.h).
// - kHardwareCopy: the same decoding, but the frames are copied out (av_hwframe_transfer_data) into
//   Nano's YUV texture path, because an import failed earlier in this run.
// - kSoftware: FFmpeg's software decoders on the CPU, the fallback for everything else.
//
// Hardware is tried only when a probed decoder lists the codec's stateless format with the request
// API, the stream fits its frame sizes, its bit depth is one the block decodes, and
// persist.thimsy.video.hwdec is not "off". FFmpeg then picks the device itself (it walks the media
// devices through libudev and takes the first that can decode the stream); the probe only decides
// whether trying is worth it, and names the node Nano expects in the log.
//
// What failed is reported back (report()), and the policy falls back:
// - kOpen (the hwdevice or the hwaccel did not start, or the first frame came out in software):
//   this video reopens in software; after kMaxOpenFailures for one codec, that codec stays in
//   software for the rest of the run.
// - kDecode (decode errors on the hardware path): this video reopens in software from where it
//   was; after kMaxDecodeFailures for one codec, the same.
// - kImport (the GPU refused a frame's dma-bufs): every later hardware video uses kHardwareCopy.
//
// No FFmpeg, EGL or kernel header here: the host tests build this file alone
// (platform/linux/tests/hwdecode_test.cpp).
#pragma once

#include <stdint.h>

#include <mutex>
#include <string>
#include <vector>

namespace nanolinux {
namespace media {

// The persistent property that turns hardware decoding off ("off", "0", "false", "no"); anything
// else, unset included, means on.
constexpr const char* kHwdecKey = "persist.thimsy.video.hwdec";

enum class Codec { kH264, kHevc, kVp9, kVp8, kMpeg2, kAv1, kOther };
constexpr int kCodecCount = 7;

const char* codecName(Codec c);

// v4l2_fourcc(a, b, c, d), as videodev2.h defines it.
constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return (uint32_t)(uint8_t)a | ((uint32_t)(uint8_t)b << 8) | ((uint32_t)(uint8_t)c << 16) |
           ((uint32_t)(uint8_t)d << 24);
}

// The coded formats of V4L2 stateless decoders (videodev2.h's V4L2_PIX_FMT_*_SLICE and *_FRAME;
// V4l2Probe.cpp checks these against the kernel's header).
constexpr uint32_t kFmtH264Slice = fourcc('S', '2', '6', '4');
constexpr uint32_t kFmtHevcSlice = fourcc('S', '2', '6', '5');
constexpr uint32_t kFmtVp9Frame = fourcc('V', 'P', '9', 'F');
constexpr uint32_t kFmtVp8Frame = fourcc('V', 'P', '8', 'F');
constexpr uint32_t kFmtMpeg2Slice = fourcc('M', 'G', '2', 'S');
constexpr uint32_t kFmtAv1Frame = fourcc('A', 'V', '1', 'F');

// The stateless format a codec needs; 0 for kOther.
uint32_t statelessFormat(Codec c);

// One V4L2 memory-to-memory decoder the probe found.
struct Decoder {
    std::string node;               // "/dev/video1"
    std::string driver;             // VIDIOC_QUERYCAP driver: "hantro-vpu", "rkvdec"
    std::string card;               // VIDIOC_QUERYCAP card
    bool requests = false;          // its OUTPUT queue takes media requests
    struct Format {
        uint32_t fourcc = 0;        // a coded format of its OUTPUT queue
        int minWidth = 0, minHeight = 0;   // 0: not reported
        int maxWidth = 0, maxHeight = 0;   // 0: not reported
    };
    std::vector<Format> formats;
};

// The video about to be opened.
struct Stream {
    Codec codec = Codec::kOther;
    int width = 0;
    int height = 0;
    int bitDepth = 8;               // luma bits per sample; 0 when unknown (taken as 8)
};

enum class Output { kSoftware, kHardwareZeroCopy, kHardwareCopy };

const char* outputName(Output o);

struct Choice {
    Output output = Output::kSoftware;
    std::string node;               // the decoder Nano expects FFmpeg to use (hardware only)
    std::string reason;             // why, for the log
};

enum class Failure { kOpen, kDecode, kImport };

struct Settings {
    bool hardware = true;
};

// persist.thimsy.video.hwdec's text: false for "off", "0", "false" or "no" (any case).
bool hardwareAllowed(const std::string& text);

// The settings from the property store.
Settings readSettings();

class HwDecodePolicy {
 public:
    static constexpr int kMaxOpenFailures = 2;
    static constexpr int kMaxDecodeFailures = 3;

    HwDecodePolicy(std::vector<Decoder> decoders, Settings settings);

    Choice choose(const Stream& s) const;
    void report(Codec c, Failure f);

    const std::vector<Decoder>& decoders() const { return decoders_; }

 private:
    std::vector<Decoder> decoders_;
    Settings settings_;
    mutable std::mutex mu_;   // decoders open and fail on their own worker threads
    int openFailures_[kCodecCount] = {};
    int decodeFailures_[kCodecCount] = {};
    bool importBroken_ = false;
};

// Every V4L2 memory-to-memory decoder under root + /dev/video0 .. /dev/video63 that lists a
// stateless format (V4l2Probe.cpp; root is "" on the device). Opens each node once and closes it.
std::vector<Decoder> probeDecoders(const std::string& root);

// The process's policy: the probe of "" and readSettings(), made on first use and logged once.
HwDecodePolicy& policy();

}  // namespace media
}  // namespace nanolinux
