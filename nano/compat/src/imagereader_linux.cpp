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

// AImageReader and AImage (media/NdkImageReader.h, media/NdkImage.h) on the Linux media back end
// (decision OA-24; CU-MEDIA-CORE): the YUV_420_888 reader NanoVideo's YUV path decodes into
// (nanoVideoUseYuvPath; on Linux only with persist.gammaos.nano.vid.yuv=1, as on any SoC but
// Unisoc's on Android). The reader's window is registered with its sink (platform/linux/media/
// MediaSink.h), so AMediaCodec_configure with it sends each rendered frame here; the frame is
// copied to memory if it is a hardware one, and converted to 8-bit 4:2:0 if it is not NV12 or
// I420. NV12 shows as Android's semi-planar YUV_420_888 (Cb and Cr planes interleaved, pixel stride
// 2), I420 as planar (pixel stride 1).
//
// As compat/src/ndk_media_ffmpeg.cpp: replaces the inert stubs of compat/stubs/src/ndk_media.cpp
// with NANO_MEDIA_FFMPEG, is built into nano_platform_linux, and is empty without the define.
// Written, not compiled yet (decision OA-36).

#ifdef NANO_MEDIA_FFMPEG

#define LOG_TAG "ThimsyMedia"

#include <deque>
#include <memory>
#include <mutex>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <log/log.h>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaError.h>
#include <system/window.h>

#include "media/MediaSink.h"

namespace nm = nanolinux::media;

namespace {

const enum AVPixelFormat kReaderFormats[] = {AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUVJ420P};

class ReaderSink : public nm::VideoSink {
 public:
    explicit ReaderSink(int maxImages) : maxImages_(maxImages) {}

    ~ReaderSink() override {
        for (AVFrame*& f : pending_) av_frame_free(&f);
    }

    void queueFrame(AVFrame* frame) override {
        AVFrame* m;
        {
            std::lock_guard<std::mutex> c(convertMu_);
            m = nm::memoryFrame(frame, kReaderFormats, 3, AV_PIX_FMT_YUV420P, &sws_);
        }
        av_frame_free(&frame);
        if (!m) return;
        std::lock_guard<std::mutex> l(mu_);
        if (closed_) {
            av_frame_free(&m);
            return;
        }
        pending_.push_back(m);
        // At most maxImages frames exist at once; the oldest unread ones make room (a client holding
        // every image gets no new one, as a full Android reader drops what it cannot take).
        while (!pending_.empty() && (int)pending_.size() + acquired_ > maxImages_) {
            av_frame_free(&pending_.front());
            pending_.pop_front();
        }
    }

    void useMemoryFrames() override {}   // frames always reach the image reader in memory
    void setRotation(int /*degrees*/) override {}

    void discardPending() override {
        std::lock_guard<std::mutex> l(mu_);
        for (AVFrame*& f : pending_) av_frame_free(&f);
        pending_.clear();
    }

    // The newest frame, the older unread ones dropped; null when there is none or the client holds
    // maxImages already.
    AVFrame* acquireLatest() {
        std::lock_guard<std::mutex> l(mu_);
        if (pending_.empty() || acquired_ >= maxImages_) return nullptr;
        AVFrame* f = pending_.back();
        pending_.pop_back();
        for (AVFrame*& old : pending_) av_frame_free(&old);
        pending_.clear();
        acquired_++;
        return f;
    }

    void released() {
        std::lock_guard<std::mutex> l(mu_);
        if (acquired_ > 0) acquired_--;
    }

    void close() {
        std::lock_guard<std::mutex> l(mu_);
        closed_ = true;
        for (AVFrame*& f : pending_) av_frame_free(&f);
        pending_.clear();
    }

 private:
    std::mutex convertMu_;
    nm::SwsCache sws_;
    std::mutex mu_;
    std::deque<AVFrame*> pending_;
    int acquired_ = 0;
    const int maxImages_;
    bool closed_ = false;
};

struct ReaderWindow : ANativeWindow {};

}  // namespace

struct AImageReader {
    int32_t width = 0;
    int32_t height = 0;
    int32_t format = 0;
    std::shared_ptr<ReaderSink> sink;
    ReaderWindow window;
};

struct AImage {
    AVFrame* frame = nullptr;
    std::shared_ptr<ReaderSink> sink;   // the reader's count of images out
};

namespace {

struct PlaneView {
    const uint8_t* data = nullptr;
    int rowStride = 0;
    int pixelStride = 0;
    int length = 0;
};

bool planeOf(const AImage* img, int idx, PlaneView* v) {
    if (!img || !img->frame || idx < 0 || idx > 2) return false;
    const AVFrame* f = img->frame;
    const int chromaRows = (f->height + 1) / 2;
    if (f->format == AV_PIX_FMT_NV12) {
        if (idx == 0) {
            v->data = f->data[0];
            v->rowStride = f->linesize[0];
            v->pixelStride = 1;
            v->length = f->linesize[0] * f->height;
        } else {
            // Cb at the interleaved plane's even bytes, Cr at its odd ones.
            v->data = f->data[1] + (idx == 2 ? 1 : 0);
            v->rowStride = f->linesize[1];
            v->pixelStride = 2;
            v->length = f->linesize[1] * chromaRows - (idx == 2 ? 1 : 0);
        }
    } else {
        v->data = f->data[idx];
        v->rowStride = f->linesize[idx];
        v->pixelStride = 1;
        v->length = f->linesize[idx] * (idx == 0 ? f->height : chromaRows);
    }
    return v->data != nullptr && v->rowStride > 0;
}

}  // namespace

extern "C" {

media_status_t AImageReader_new(int32_t width, int32_t height, int32_t format, int32_t maxImages,
                                AImageReader** reader) {
    if (!reader) return AMEDIA_ERROR_UNKNOWN;
    *reader = nullptr;
    if (width <= 0 || height <= 0 || maxImages < 1 || format != AIMAGE_FORMAT_YUV_420_888) {
        ALOGW("image reader: %dx%d format 0x%x x%d is not supported (YUV_420_888 only)", width, height, format,
              maxImages);
        return AMEDIA_ERROR_UNKNOWN;
    }
    AImageReader* r = new AImageReader();
    r->width = width;
    r->height = height;
    r->format = format;
    r->sink = std::make_shared<ReaderSink>(maxImages);
    nm::registerWindow(&r->window, r->sink);
    *reader = r;
    return AMEDIA_OK;
}

void AImageReader_delete(AImageReader* reader) {
    if (!reader) return;
    nm::unregisterWindow(&reader->window);
    reader->sink->close();   // a codec still holding the sink drops its frames from now on
    delete reader;
}

media_status_t AImageReader_getWindow(AImageReader* reader, ANativeWindow** window) {
    if (!reader || !window) return AMEDIA_ERROR_UNKNOWN;
    *window = &reader->window;
    return AMEDIA_OK;
}

media_status_t AImageReader_acquireLatestImage(AImageReader* reader, AImage** image) {
    if (!image) return AMEDIA_ERROR_UNKNOWN;
    *image = nullptr;
    if (!reader) return AMEDIA_ERROR_UNKNOWN;
    AVFrame* f = reader->sink->acquireLatest();
    if (!f) return AMEDIA_ERROR_UNKNOWN;   // Android's AMEDIA_IMGREADER_NO_BUFFER_AVAILABLE
    AImage* img = new AImage();
    img->frame = f;
    img->sink = reader->sink;
    *image = img;
    return AMEDIA_OK;
}

void AImage_delete(AImage* image) {
    if (!image) return;
    av_frame_free(&image->frame);
    if (image->sink) image->sink->released();
    delete image;
}

media_status_t AImage_getWidth(const AImage* image, int32_t* width) {
    if (!image || !image->frame || !width) return AMEDIA_ERROR_UNKNOWN;
    *width = image->frame->width;
    return AMEDIA_OK;
}

media_status_t AImage_getHeight(const AImage* image, int32_t* height) {
    if (!image || !image->frame || !height) return AMEDIA_ERROR_UNKNOWN;
    *height = image->frame->height;
    return AMEDIA_OK;
}

media_status_t AImage_getCropRect(const AImage* image, AImageCropRect* rect) {
    if (!image || !image->frame || !rect) return AMEDIA_ERROR_UNKNOWN;
    // The frame is cropped already (FFmpeg's decoders apply the stream's crop).
    rect->left = 0;
    rect->top = 0;
    rect->right = image->frame->width;
    rect->bottom = image->frame->height;
    return AMEDIA_OK;
}

media_status_t AImage_getPlanePixelStride(const AImage* image, int planeIdx, int32_t* pixelStride) {
    PlaneView v;
    if (!pixelStride || !planeOf(image, planeIdx, &v)) return AMEDIA_ERROR_UNKNOWN;
    *pixelStride = v.pixelStride;
    return AMEDIA_OK;
}

media_status_t AImage_getPlaneRowStride(const AImage* image, int planeIdx, int32_t* rowStride) {
    PlaneView v;
    if (!rowStride || !planeOf(image, planeIdx, &v)) return AMEDIA_ERROR_UNKNOWN;
    *rowStride = v.rowStride;
    return AMEDIA_OK;
}

media_status_t AImage_getPlaneData(const AImage* image, int planeIdx, uint8_t** data, int* dataLength) {
    if (data) *data = nullptr;
    if (dataLength) *dataLength = 0;
    PlaneView v;
    if (!data || !planeOf(image, planeIdx, &v)) return AMEDIA_ERROR_UNKNOWN;
    *data = const_cast<uint8_t*>(v.data);
    if (dataLength) *dataLength = v.length;
    return AMEDIA_OK;
}

}  // extern "C"

#endif  // NANO_MEDIA_FFMPEG
