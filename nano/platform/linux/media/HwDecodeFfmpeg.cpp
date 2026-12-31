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

// See HwDecodeFfmpeg.h. Empty without NANO_MEDIA_FFMPEG. Written, not compiled yet (decision OA-36).
//
// FFmpeg facts this relies on (FFmpeg 9.0 with Karlman's v4l2-request series, thimsy-ffmpeg):
// - The series adds the hwdevice type "v4l2request" (AV_HWDEVICE_TYPE_V4L2REQUEST). It is looked
//   up by name, so this file also builds against an FFmpeg without the series (the lookup then
//   gives AV_HWDEVICE_TYPE_NONE and every video decodes in software).
// - Its hwaccels are device-based (HWACCEL_V4L2REQUEST: HW_CONFIG_HWACCEL(1, 0, 0, DRM_PRIME, ...)):
//   they need ctx->hw_device_ctx, and get_format must pick AV_PIX_FMT_DRM_PRIME.
// - av_hwdevice_ctx_create ignores the device string; the hwaccel finds a capable media device
//   through libudev when the codec opens.
// - When an hwaccel fails to start, libavcodec drops its format from the list and calls get_format
//   again, so a software format must be picked then.
// - Frames: data[0] is an AVDRMFrameDescriptor; transfer to memory gives NV12, NV16 or P010.

#ifdef NANO_MEDIA_FFMPEG

#define LOG_TAG "ThimsyHwDecode"

#include "HwDecodeFfmpeg.h"

#include <mutex>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/pixdesc.h>
}

#include <log/log.h>

namespace nanolinux {
namespace media {
namespace ff {

namespace {

std::mutex gDeviceMu;
AVBufferRef* gDevice = nullptr;   // the process's v4l2request device, made once
bool gDeviceFailed = false;

// One new reference to the shared device, or null.
AVBufferRef* deviceRef() {
    std::lock_guard<std::mutex> l(gDeviceMu);
    if (!gDevice && !gDeviceFailed) {
        const enum AVHWDeviceType type = av_hwdevice_find_type_by_name("v4l2request");
        if (type == AV_HWDEVICE_TYPE_NONE) {
            ALOGW("hardware decode: this FFmpeg has no v4l2request device (built without the request-API series)");
            gDeviceFailed = true;
        } else {
            int r = av_hwdevice_ctx_create(&gDevice, type, nullptr, nullptr, 0);
            if (r < 0) {
                char err[AV_ERROR_MAX_STRING_SIZE] = {};
                av_strerror(r, err, sizeof(err));
                ALOGW("hardware decode: av_hwdevice_ctx_create(v4l2request) failed: %s", err);
                gDevice = nullptr;
                gDeviceFailed = true;
            }
        }
    }
    return gDevice ? av_buffer_ref(gDevice) : nullptr;
}

enum AVPixelFormat getFormat(AVCodecContext* ctx, const enum AVPixelFormat* fmts) {
    if (ctx->hw_device_ctx) {
        for (const enum AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; p++)
            if (*p == AV_PIX_FMT_DRM_PRIME) return *p;
    }
    // No hwaccel offered, or its start failed and libavcodec asks again without it.
    for (const enum AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; p++) {
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*p);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    }
    return AV_PIX_FMT_NONE;
}

YuvSpace spaceOf(enum AVColorSpace s) {
    switch (s) {
        case AVCOL_SPC_BT709: return YuvSpace::kBt709;
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M: return YuvSpace::kBt601;
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL: return YuvSpace::kBt2020;
        default: return YuvSpace::kUnknown;
    }
}

YuvRange rangeOf(enum AVColorRange r) {
    switch (r) {
        case AVCOL_RANGE_JPEG: return YuvRange::kFull;
        case AVCOL_RANGE_MPEG: return YuvRange::kNarrow;
        default: return YuvRange::kUnknown;
    }
}

ChromaSiting sitingOf(enum AVChromaLocation c) {
    switch (c) {
        case AVCHROMA_LOC_LEFT: return ChromaSiting::kLeft;
        case AVCHROMA_LOC_CENTER: return ChromaSiting::kCenter;
        case AVCHROMA_LOC_TOPLEFT: return ChromaSiting::kTopLeft;
        default: return ChromaSiting::kUnknown;
    }
}

// Bit depth and chroma from a pixel format; false when it is not known.
bool samplesOf(int format, Stream* s) {
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((enum AVPixelFormat)format);
    if (!d || d->nb_components == 0) return false;
    s->bitDepth = d->comp[0].depth;
    s->chroma420 = d->nb_components < 3 || (d->log2_chroma_w == 1 && d->log2_chroma_h == 1);
    return true;
}

}  // namespace

Codec codecOf(enum AVCodecID id) {
    switch (id) {
        case AV_CODEC_ID_H264: return Codec::kH264;
        case AV_CODEC_ID_HEVC: return Codec::kHevc;
        case AV_CODEC_ID_VP9: return Codec::kVp9;
        case AV_CODEC_ID_VP8: return Codec::kVp8;
        case AV_CODEC_ID_MPEG2VIDEO: return Codec::kMpeg2;
        case AV_CODEC_ID_AV1: return Codec::kAv1;
        default: return Codec::kOther;
    }
}

Stream streamOf(const AVCodecParameters* par) {
    Stream s;
    s.codec = codecOf(par->codec_id);
    s.width = par->width;
    s.height = par->height;
    if (!samplesOf(par->format, &s) && par->bits_per_raw_sample > 0) s.bitDepth = par->bits_per_raw_sample;
    return s;
}

Stream streamOf(Codec c, const AVFrame* f) {
    Stream s;
    s.codec = c;
    s.width = f->width;
    s.height = f->height;
    samplesOf(f->format, &s);
    return s;
}

Stream decodedStreamOf(Codec c, const AVCodecContext* ctx) {
    Stream s;
    s.codec = c;
    samplesOf(ctx->sw_pix_fmt, &s);
    return s;
}

bool prepareHardware(AVCodecContext* ctx) {
    AVBufferRef* dev = deviceRef();
    if (!dev) return false;
    av_buffer_unref(&ctx->hw_device_ctx);
    ctx->hw_device_ctx = dev;
    ctx->get_format = getFormat;
    ctx->thread_count = 1;
    // Frames held outside the decoder: the media back end's two output buffers (the one Nano holds
    // while it waits for the frame's time, and one decoded ahead), the frame queued for the next
    // draw and the one on screen (GlConsumerLinux.cpp, PrimeImport.h). Kept small: testers saw the
    // request series stall above 32 CAPTURE buffers (CU-MEDIA-CORE-6; check on a device, Phase 0).
    ctx->extra_hw_frames = 4;
    return true;
}

void prepareSoftware(AVCodecContext* ctx) {
    av_buffer_unref(&ctx->hw_device_ctx);
    ctx->get_format = getFormat;
    ctx->thread_count = 0;   // one per CPU
    ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
}

bool isHardwareFrame(const AVFrame* f) {
    return f && f->format == AV_PIX_FMT_DRM_PRIME;
}

FrameSize visibleSizeOf(const AVFrame* f) {
    FrameSize s;
    s.width = f->width;
    s.height = f->height;
    // A crop that leaves nothing is not applied, on either axis (as av_frame_apply_cropping).
    if (isHardwareFrame(f) && f->width > 0 && f->height > 0 && f->crop_left < (size_t)f->width &&
        f->crop_top < (size_t)f->height) {
        s.width -= (int)f->crop_left;
        s.height -= (int)f->crop_top;
    }
    return s;
}

bool primeFrameOf(const AVFrame* f, PrimeFrame* out) {
    if (!isHardwareFrame(f) || !f->data[0]) return false;
    if (f->crop_left != 0 || f->crop_top != 0) return false;
    const AVDRMFrameDescriptor* d = reinterpret_cast<const AVDRMFrameDescriptor*>(f->data[0]);
    if (d->nb_layers != 1) return false;
    const AVDRMLayerDescriptor& layer = d->layers[0];
    if (layer.nb_planes < 1 || layer.nb_planes > 3) return false;
    PrimeFrame p;
    p.width = f->width;
    p.height = f->height;
    p.fourcc = layer.format;
    p.planeCount = layer.nb_planes;
    for (int i = 0; i < layer.nb_planes; i++) {
        const AVDRMPlaneDescriptor& pl = layer.planes[i];
        if (pl.object_index < 0 || pl.object_index >= d->nb_objects) return false;
        const AVDRMObjectDescriptor& o = d->objects[pl.object_index];
        p.planes[i].fd = o.fd;
        p.planes[i].offset = (uint32_t)pl.offset;
        p.planes[i].pitch = (uint32_t)pl.pitch;
        p.planes[i].modifier = o.format_modifier;
    }
    p.space = spaceOf(f->colorspace);
    p.range = rangeOf(f->color_range);
    p.siting = sitingOf(f->chroma_location);
    *out = p;
    return true;
}

int copyToSoftware(const AVFrame* hw, AVFrame* sw) {
    int r = av_hwframe_transfer_data(sw, hw, 0);
    if (r < 0) return r;
    return av_frame_copy_props(sw, hw);
}

}  // namespace ff
}  // namespace media
}  // namespace nanolinux

#endif  // NANO_MEDIA_FFMPEG
