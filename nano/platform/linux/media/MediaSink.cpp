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

// See MediaSink.h. Empty without NANO_MEDIA_FFMPEG. Written, not compiled yet (decision OA-36).

#ifdef NANO_MEDIA_FFMPEG

#define LOG_TAG "ThimsyMedia"

#include "MediaSink.h"

#include <mutex>
#include <utility>
#include <vector>

extern "C" {
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <log/log.h>

#include "HwDecodeFfmpeg.h"

namespace nanolinux {
namespace media {

namespace {

std::mutex gWindowsMu;
std::vector<std::pair<const ANativeWindow*, std::weak_ptr<VideoSink>>> gWindows;

bool isFullRangeFormat(int f) {
    return f == AV_PIX_FMT_YUVJ420P || f == AV_PIX_FMT_YUVJ422P || f == AV_PIX_FMT_YUVJ444P ||
           f == AV_PIX_FMT_YUVJ440P || f == AV_PIX_FMT_YUVJ411P;
}

}  // namespace

void registerWindow(const ANativeWindow* window, const std::shared_ptr<VideoSink>& sink) {
    if (!window) return;
    std::lock_guard<std::mutex> l(gWindowsMu);
    for (size_t i = 0; i < gWindows.size();) {
        if (gWindows[i].first == window || gWindows[i].second.expired()) {
            gWindows.erase(gWindows.begin() + (long)i);
        } else {
            i++;
        }
    }
    if (sink) gWindows.emplace_back(window, sink);
}

void unregisterWindow(const ANativeWindow* window) {
    std::lock_guard<std::mutex> l(gWindowsMu);
    for (size_t i = 0; i < gWindows.size(); i++) {
        if (gWindows[i].first == window) {
            gWindows.erase(gWindows.begin() + (long)i);
            return;
        }
    }
}

std::shared_ptr<VideoSink> sinkForWindow(const ANativeWindow* window) {
    std::lock_guard<std::mutex> l(gWindowsMu);
    for (const auto& w : gWindows)
        if (w.first == window) return w.second.lock();
    return nullptr;
}

SwsCache::~SwsCache() {
    if (ctx_) sws_freeContext(ctx_);
}

bool SwsCache::convert(const AVFrame* in, AVFrame* out) {
    if (!in || !out || in->width <= 0 || in->height <= 0) return false;
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get((enum AVPixelFormat)in->format);
    const bool rgb = desc && (desc->flags & AV_PIX_FMT_FLAG_RGB);
    const bool grey = desc && desc->nb_components == 1;
    const bool limitedGrey = grey && in->color_range == AVCOL_RANGE_MPEG;
    if (!ctx_ || width_ != in->width || height_ != in->height || from_ != in->format || to_ != out->format ||
        limitedGrey_ != limitedGrey) {
        if (ctx_) sws_freeContext(ctx_);
        ctx_ = sws_getContext(in->width, in->height, (enum AVPixelFormat)in->format, in->width, in->height,
                              (enum AVPixelFormat)out->format, SWS_BILINEAR, nullptr, nullptr, nullptr);
        width_ = in->width;
        height_ = in->height;
        from_ = in->format;
        to_ = out->format;
        limitedGrey_ = limitedGrey;
        if (!ctx_) {
            ALOGW("video: no conversion from %s to %s", av_get_pix_fmt_name((enum AVPixelFormat)in->format),
                  av_get_pix_fmt_name((enum AVPixelFormat)out->format));
            return false;
        }
        // swscale takes grey as full range; a limited one's samples are to stay as they are.
        if (limitedGrey) {
            const int* c = sws_getCoefficients(SWS_CS_DEFAULT);
            sws_setColorspaceDetails(ctx_, c, 0, c, 0, 0, 1 << 16, 1 << 16);
        }
    }
    out->width = in->width;
    out->height = in->height;
    if (av_frame_get_buffer(out, 0) < 0) return false;
    sws_scale(ctx_, in->data, in->linesize, 0, in->height, out->data, out->linesize);
    av_frame_copy_props(out, in);
    // swscale takes the "J" formats (Motion JPEG's 4:2:2, say), grey and RGB as full range and writes
    // limited range, RGB with BT.601's matrix.
    if ((rgb || grey || isFullRangeFormat(in->format)) && !isFullRangeFormat(out->format)) {
        out->color_range = AVCOL_RANGE_MPEG;
        if (rgb) out->colorspace = AVCOL_SPC_SMPTE170M;
    }
    return true;
}

AVFrame* memoryFrame(const AVFrame* in, const enum AVPixelFormat* formats, int count, enum AVPixelFormat fallback,
                     SwsCache* sws) {
    if (!in) return nullptr;
    AVFrame* copied = nullptr;
    const AVFrame* src = in;
    if (ff::isHardwareFrame(in)) {
        copied = av_frame_alloc();
        if (!copied) return nullptr;
        if (ff::copyToSoftware(in, copied) < 0) {
            av_frame_free(&copied);
            return nullptr;
        }
        // A hardware frame keeps its left and top crop (the import has no offset for it).
        av_frame_apply_cropping(copied, AV_FRAME_CROP_UNALIGNED);
        src = copied;
    }
    for (int i = 0; i < count; i++) {
        if (src->format == formats[i]) return copied ? copied : av_frame_clone(src);
    }
    AVFrame* out = av_frame_alloc();
    bool ok = out != nullptr && sws != nullptr;
    if (ok) {
        out->format = fallback;
        ok = sws->convert(src, out);
    }
    av_frame_free(&copied);
    if (!ok) av_frame_free(&out);
    return out;
}

}  // namespace media
}  // namespace nanolinux

#endif  // NANO_MEDIA_FFMPEG
