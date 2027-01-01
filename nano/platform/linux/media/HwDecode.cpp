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

// See HwDecode.h. Written, not compiled yet (decision OA-36): the host tests build it at the next
// build window.

#define LOG_TAG "ThimsyHwDecode"

#include "HwDecode.h"

#include <ctype.h>

#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

namespace nanolinux {
namespace media {

namespace {

int codecIndex(Codec c) {
    return (int)c;
}

std::string lower(const std::string& s) {
    std::string out = s;
    for (char& ch : out) ch = (char)tolower((unsigned char)ch);
    return out;
}

std::string sizeText(int w, int h) {
    return std::to_string(w) + "x" + std::to_string(h);
}

// Bit depths each codec's stateless decoders take. Hantro's H.264, MPEG-2 and VP8 are 8-bit
// only; HEVC Main 10, VP9 profile 2 and AV1 have 10-bit, which rkvdec's blocks decode (the
// VDPU346 series: guess until it is merged). A deeper stream than this goes to software rather
// than to an hwaccel start that would fail.
int maxBitDepth(Codec c) {
    switch (c) {
        case Codec::kHevc:
        case Codec::kVp9:
        case Codec::kAv1:
            return 10;
        default:
            return 8;
    }
}

// Why no hardware decoder takes the stream's samples, whatever its size; "" when one may.
std::string badSamples(const Stream& s) {
    const int depth = s.bitDepth > 0 ? s.bitDepth : 8;
    if (depth > maxBitDepth(s.codec))
        return std::to_string(depth) + "-bit " + codecName(s.codec) + " has no hardware decoder";
    // Hantro refuses a 4:2:2 or 4:4:4 H.264 sequence (hantro_drv.c, hantro_try_ctrl), but FFmpeg
    // offers hardware for one all the same.
    if (!s.chroma420) return std::string(codecName(s.codec)) + " that is not 4:2:0 has no hardware decoder";
    return "";
}

// Why one decoder cannot take the stream; "" when it can.
std::string unfit(const Decoder& d, uint32_t fmt, const Stream& s) {
    if (!d.requests) return d.node + " takes no media requests";
    for (const Decoder::Format& f : d.formats) {
        if (f.fourcc != fmt) continue;
        // rkvdec gives 10-bit as NV15 only: the copy path has no NV15, and no device has shown its
        // import (TODO.md, CU-VP9). Software until one has.
        if (s.bitDepth > 8 && d.driver == "rkvdec") {
            return d.node + " gives " + std::to_string(s.bitDepth) + "-bit " + codecName(s.codec) +
                   " as NV15, which Nano cannot show yet";
        }
        // A size not known yet (a fed stream Nano opens before its first picture, CU-MEDIA-CORE)
        // does not rule the decoder out; FORMAT_CHANGED brings the real one.
        if (s.width <= 0 || s.height <= 0) return "";
        if ((f.maxWidth > 0 && s.width > f.maxWidth) || (f.maxHeight > 0 && s.height > f.maxHeight)) {
            return sizeText(s.width, s.height) + " is larger than " + d.node + "'s " +
                   sizeText(f.maxWidth, f.maxHeight);
        }
        if ((f.minWidth > 0 && s.width < f.minWidth) || (f.minHeight > 0 && s.height < f.minHeight)) {
            return sizeText(s.width, s.height) + " is smaller than " + d.node + "'s " +
                   sizeText(f.minWidth, f.minHeight);
        }
        return "";
    }
    return d.node + " has no " + codecName(s.codec);
}

}  // namespace

const char* codecName(Codec c) {
    switch (c) {
        case Codec::kH264: return "H.264";
        case Codec::kHevc: return "HEVC";
        case Codec::kVp9: return "VP9";
        case Codec::kVp8: return "VP8";
        case Codec::kMpeg2: return "MPEG-2";
        case Codec::kAv1: return "AV1";
        case Codec::kOther: break;
    }
    return "other";
}

uint32_t statelessFormat(Codec c) {
    switch (c) {
        case Codec::kH264: return kFmtH264Slice;
        case Codec::kHevc: return kFmtHevcSlice;
        case Codec::kVp9: return kFmtVp9Frame;
        case Codec::kVp8: return kFmtVp8Frame;
        case Codec::kMpeg2: return kFmtMpeg2Slice;
        case Codec::kAv1: return kFmtAv1Frame;
        case Codec::kOther: break;
    }
    return 0;
}

const char* outputName(Output o) {
    switch (o) {
        case Output::kSoftware: return "software";
        case Output::kHardwareZeroCopy: return "hardware (zero-copy)";
        case Output::kHardwareCopy: return "hardware (copied)";
    }
    return "software";
}

bool hardwareAllowed(const std::string& text) {
    std::string v = lower(text);
    return !(v == "off" || v == "0" || v == "false" || v == "no");
}

Settings readSettings() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(kHwdecKey, v, "");
    Settings s;
    s.hardware = hardwareAllowed(v);
    return s;
}

HwDecodePolicy::HwDecodePolicy(std::vector<Decoder> decoders, Settings settings)
    : decoders_(std::move(decoders)), settings_(settings) {}

Choice HwDecodePolicy::choose(const Stream& s) const {
    Choice c;
    if (!settings_.hardware) {
        c.reason = std::string(kHwdecKey) + " is off";
        return c;
    }
    const uint32_t fmt = statelessFormat(s.codec);
    if (fmt == 0) {
        c.reason = "no stateless decoder format for this codec";
        return c;
    }
    c.reason = badSamples(s);
    if (!c.reason.empty()) return c;
    bool broken;
    {
        std::lock_guard<std::mutex> l(mu_);
        const int i = codecIndex(s.codec);
        if (openFailures_[i] >= kMaxOpenFailures || decodeFailures_[i] >= kMaxDecodeFailures) {
            c.reason = std::string("hardware ") + codecName(s.codec) +
                       " failed earlier in this run (" + std::to_string(openFailures_[i]) + " starts, " +
                       std::to_string(decodeFailures_[i]) + " decodes)";
            return c;
        }
        broken = importBroken_;
    }
    // A decoder that has the codec but not this stream's size or depth is the reason worth logging.
    std::string why;
    for (const Decoder& d : decoders_) {
        std::string u = unfit(d, fmt, s);
        if (u.empty()) {
            c.output = broken ? Output::kHardwareCopy : Output::kHardwareZeroCopy;
            c.node = d.node;
            c.reason = d.node + " (" + d.card + ") decodes " + codecName(s.codec) +
                       (broken ? "; frames copied, the GPU refused an import earlier" : "");
            return c;
        }
        if (why.empty() && (u.find(" is larger than ") != std::string::npos ||
                            u.find(" is smaller than ") != std::string::npos ||
                            u.find(" as NV15") != std::string::npos)) {
            why = u;
        }
    }
    if (!why.empty()) {
        c.reason = why;
    } else if (decoders_.empty()) {
        c.reason = "no V4L2 stateless decoder";
    } else {
        c.reason = std::string("no V4L2 stateless decoder for ") + codecName(s.codec);
    }
    return c;
}

bool HwDecodePolicy::takes(const Stream& s) const {
    const uint32_t fmt = statelessFormat(s.codec);
    if (fmt == 0 || !badSamples(s).empty()) return false;
    for (const Decoder& d : decoders_)
        if (unfit(d, fmt, s).empty()) return true;
    return false;
}

void HwDecodePolicy::worked(Codec c) {
    std::lock_guard<std::mutex> l(mu_);
    const int i = codecIndex(c);
    openFailures_[i] = 0;
    decodeFailures_[i] = 0;
}

void HwDecodePolicy::report(Codec c, Failure f) {
    std::lock_guard<std::mutex> l(mu_);
    const int i = codecIndex(c);
    switch (f) {
        case Failure::kOpen:
            openFailures_[i]++;
            ALOGW("hardware %s did not start (%d of %d): this video decodes in software", codecName(c),
                  openFailures_[i], kMaxOpenFailures);
            break;
        case Failure::kDecode:
            decodeFailures_[i]++;
            ALOGW("hardware %s failed while decoding (%d of %d): that video goes on in software",
                  codecName(c), decodeFailures_[i], kMaxDecodeFailures);
            break;
        case Failure::kImport:
            if (!importBroken_) ALOGW("the GPU refused a decoded frame's dma-bufs: frames are copied from now on");
            importBroken_ = true;
            break;
    }
}

}  // namespace media
}  // namespace nanolinux
