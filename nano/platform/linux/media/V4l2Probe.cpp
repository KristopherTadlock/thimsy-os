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

// probeDecoders and policy() of HwDecode.h: the V4L2 stateless decoders the kernel offers.
//
// The image has devtmpfs and no udev (common.fragment), so the nodes are simply /dev/video0 to
// /dev/video63; a missing one is skipped. For each node: VIDIOC_QUERYCAP must say memory-to-memory
// (multi-planar or not) and streaming; VIDIOC_ENUM_FMT on the OUTPUT queue (where coded data goes
// into a decoder) gives the coded formats, of which the stateless ones are kept; VIDIOC_ENUM_FRAMESIZES
// gives each one's sizes; VIDIOC_REQBUFS with count 0 (which allocates nothing) gives the queue's
// capabilities, among them V4L2_BUF_CAP_SUPPORTS_REQUESTS. Encoders list raw formats on their
// OUTPUT queue and drop out. On RK3566 the Hantro decoder answers (card "rockchip,rk3568-vpu-dec":
// hantro_drv.c names the node after its compatible); rkvdec too once the kernel has the VDPU346.
//
// Nano runs as root today; under the non-root Nano of OA-27 the nodes need the video group
// (docs/linux/video-decode.md). A node that cannot be opened is logged and skipped.
//
// Written, not compiled yet (decision OA-36). Needs the kernel's uapi headers (linux/videodev2.h,
// 6.12 in the toolchain), not FFmpeg; not built by the host tests (it opens real devices).

#define LOG_TAG "ThimsyHwDecode"

#include "HwDecode.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <linux/videodev2.h>

#include <log/log.h>

namespace nanolinux {
namespace media {

static_assert(kFmtH264Slice == V4L2_PIX_FMT_H264_SLICE, "H.264 slice fourcc");
static_assert(kFmtHevcSlice == V4L2_PIX_FMT_HEVC_SLICE, "HEVC slice fourcc");
static_assert(kFmtVp9Frame == V4L2_PIX_FMT_VP9_FRAME, "VP9 frame fourcc");
static_assert(kFmtVp8Frame == V4L2_PIX_FMT_VP8_FRAME, "VP8 frame fourcc");
static_assert(kFmtMpeg2Slice == V4L2_PIX_FMT_MPEG2_SLICE, "MPEG-2 slice fourcc");
static_assert(kFmtAv1Frame == V4L2_PIX_FMT_AV1_FRAME, "AV1 frame fourcc");

namespace {

constexpr int kMaxNodes = 64;

bool isStateless(uint32_t fmt) {
    for (uint32_t f : {kFmtH264Slice, kFmtHevcSlice, kFmtVp9Frame, kFmtVp8Frame, kFmtMpeg2Slice, kFmtAv1Frame})
        if (f == fmt) return true;
    return false;
}

int xioctl(int fd, unsigned long req, void* arg) {
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r < 0 && errno == EINTR);
    return r;
}

std::string text(const __u8* s, size_t n) {
    size_t len = strnlen(reinterpret_cast<const char*>(s), n);
    return std::string(reinterpret_cast<const char*>(s), len);
}

// The sizes of one coded format; leaves zeros when the driver does not say.
void readSizes(int fd, Decoder::Format* f) {
    struct v4l2_frmsizeenum fs;
    memset(&fs, 0, sizeof(fs));
    fs.index = 0;
    fs.pixel_format = f->fourcc;
    if (xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &fs) < 0) return;
    if (fs.type == V4L2_FRMSIZE_TYPE_DISCRETE) {
        // A list: the smallest and largest of its entries.
        int minW = (int)fs.discrete.width, minH = (int)fs.discrete.height;
        int maxW = minW, maxH = minH;
        for (fs.index = 1; xioctl(fd, VIDIOC_ENUM_FRAMESIZES, &fs) == 0; fs.index++) {
            minW = std::min(minW, (int)fs.discrete.width);
            minH = std::min(minH, (int)fs.discrete.height);
            maxW = std::max(maxW, (int)fs.discrete.width);
            maxH = std::max(maxH, (int)fs.discrete.height);
        }
        f->minWidth = minW;
        f->minHeight = minH;
        f->maxWidth = maxW;
        f->maxHeight = maxH;
    } else {
        // V4L2_FRMSIZE_TYPE_STEPWISE or _CONTINUOUS: one range.
        f->minWidth = (int)fs.stepwise.min_width;
        f->minHeight = (int)fs.stepwise.min_height;
        f->maxWidth = (int)fs.stepwise.max_width;
        f->maxHeight = (int)fs.stepwise.max_height;
    }
}

// One node; false when it is not a stateless decoder (or cannot be read).
bool probeNode(const std::string& path, Decoder* out) {
    int fd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        if (errno != ENOENT && errno != ENODEV && errno != ENXIO)
            ALOGW("hardware decode: cannot open %s: %s", path.c_str(), strerror(errno));
        return false;
    }
    bool ok = false;
    do {
        struct v4l2_capability cap;
        memset(&cap, 0, sizeof(cap));
        if (xioctl(fd, VIDIOC_QUERYCAP, &cap) < 0) break;
        const __u32 caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
        if (!(caps & V4L2_CAP_STREAMING)) break;
        __u32 outType;
        if (caps & V4L2_CAP_VIDEO_M2M_MPLANE) {
            outType = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
        } else if (caps & V4L2_CAP_VIDEO_M2M) {
            outType = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        } else {
            break;
        }
        Decoder d;
        d.node = path;
        d.driver = text(cap.driver, sizeof(cap.driver));
        d.card = text(cap.card, sizeof(cap.card));
        for (__u32 i = 0;; i++) {
            struct v4l2_fmtdesc desc;
            memset(&desc, 0, sizeof(desc));
            desc.index = i;
            desc.type = outType;
            if (xioctl(fd, VIDIOC_ENUM_FMT, &desc) < 0) break;
            if (!isStateless(desc.pixelformat)) continue;
            Decoder::Format f;
            f.fourcc = desc.pixelformat;
            readSizes(fd, &f);
            d.formats.push_back(f);
        }
        if (d.formats.empty()) break;
        struct v4l2_requestbuffers rb;
        memset(&rb, 0, sizeof(rb));
        rb.count = 0;
        rb.type = outType;
        rb.memory = V4L2_MEMORY_MMAP;
        if (xioctl(fd, VIDIOC_REQBUFS, &rb) == 0) d.requests = (rb.capabilities & V4L2_BUF_CAP_SUPPORTS_REQUESTS) != 0;
        *out = d;
        ok = true;
    } while (false);
    close(fd);
    return ok;
}

std::string fourccText(uint32_t f) {
    char s[5] = {(char)(f & 0xff), (char)((f >> 8) & 0xff), (char)((f >> 16) & 0xff), (char)((f >> 24) & 0xff), 0};
    return s;
}

}  // namespace

std::vector<Decoder> probeDecoders(const std::string& root) {
    std::vector<Decoder> out;
    for (int i = 0; i < kMaxNodes; i++) {
        Decoder d;
        if (probeNode(root + "/dev/video" + std::to_string(i), &d)) out.push_back(d);
    }
    return out;
}

HwDecodePolicy& policy() {
    static std::once_flag once;
    static HwDecodePolicy* p = nullptr;
    std::call_once(once, [] {
        Settings s = readSettings();
        std::vector<Decoder> ds = probeDecoders("");
        if (ds.empty()) ALOGI("hardware decode: no V4L2 stateless decoder; video decodes in software");
        for (const Decoder& d : ds) {
            std::string fmts;
            for (const Decoder::Format& f : d.formats) {
                if (!fmts.empty()) fmts += ", ";
                fmts += fourccText(f.fourcc) + " " + std::to_string(f.maxWidth) + "x" + std::to_string(f.maxHeight);
            }
            ALOGI("hardware decode: %s (%s, %s)%s: %s", d.node.c_str(), d.driver.c_str(), d.card.c_str(),
                  d.requests ? "" : " without media requests", fmts.c_str());
        }
        if (!s.hardware) ALOGI("hardware decode: off (%s)", kHwdecKey);
        p = new HwDecodePolicy(std::move(ds), s);   // lives for the process
    });
    return *p;
}

}  // namespace media
}  // namespace nanolinux
