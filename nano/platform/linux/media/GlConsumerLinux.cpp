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

// libgui's BufferQueue, GLConsumer and Surface as NanoVideo uses them, on Linux (decisions OA-24,
// OA-64 A59; CU-MEDIA-CORE).
//
// NanoVideo's OES path (NanoVideo::openBegin) makes a BufferQueue, a GLConsumer over its consumer
// end bound to a GL_TEXTURE_EXTERNAL_OES texture, and a Surface over its producer end, which it
// passes to AMediaCodec_configure; each frame it calls updateTexImage() and draws the texture with
// getTransformMatrix(). Here:
// - createBufferQueue makes one GlQueue (a VideoSink, MediaSink.h) shared by both ends;
// - Surface registers itself as the window of that queue, so the codec finds it;
// - the codec's rendered frames land in the queue (the newest one waits; an older one not drawn
//   yet is dropped, as a renderer that latches once per display frame wants);
// - updateTexImage takes the newest frame: a hardware frame's dma-bufs become the texture's image
//   with no copy (PrimeImport.h); a frame in memory is drawn into an RGBA texture whose EGLImage
//   becomes the texture's image (YuvCopy.h). When the GPU refuses a dma-buf import, the policy
//   hears of it (Failure::kImport) and every later frame of every video arrives copied. A video
//   cropped at the left or top cannot be offered to it: the queue copies that one's frames, on the
//   decoder's thread, and the other videos are not copied.
// The texture's image rows run from the top in both paths, so the transform is Android's usual
// vertical flip, which NanoVideo's texture coordinates expect, and the turn a file asks for with it.
//
// The stub headers (compat/stubs/include/gui) declare these classes; compat/stubs/src/ndk_media.cpp
// defines them inertly when NANO_MEDIA_FFMPEG is not defined, and this file when it is. A
// GLConsumer's state lives in a table by its address (the stub class has no members of its own).
// GLConsumer is made, used and destroyed on the render thread, with Nano's context current.

#ifdef NANO_MEDIA_FFMPEG

#define LOG_TAG "ThimsyMedia"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

extern "C" {
#include <libavutil/frame.h>
}

#include <gui/BufferQueue.h>
#include <gui/GLConsumer.h>
#include <gui/IGraphicBufferConsumer.h>
#include <gui/IGraphicBufferProducer.h>
#include <gui/Surface.h>
#include <log/log.h>
#include <utils/Errors.h>

#include "HwDecode.h"
#include "HwDecodeFfmpeg.h"
#include "MediaSink.h"
#include "PrimeImport.h"
#include "YuvCopy.h"

namespace nanolinux {
namespace media {
namespace {

// The queue between a decoder (producer end) and NanoVideo's texture (consumer end).
class GlQueue : public VideoSink {
 public:
    ~GlQueue() override { av_frame_free(&pending_); }

    void queueFrame(AVFrame* frame) override {
        const bool hardware = ff::isHardwareFrame(frame);
        // The import has no offset for a left or top crop (primeFrameOf), so this video is copied from here on.
        if (hardware && (frame->crop_left != 0 || frame->crop_top != 0) && !memory_.exchange(true)) {
            ALOGI("video: frames with a left crop of %d and a top crop of %d are not imported: this video is copied",
                  (int)frame->crop_left, (int)frame->crop_top);
        }
        if ((hardware && memory_.load()) || (!hardware && layoutOf(frame->format) == YuvLayout::kNone)) {
            AVFrame* m;
            {
                std::lock_guard<std::mutex> c(convertMu_);
                m = memoryFrame(frame, kCopyFormats, kCopyFormatCount, AV_PIX_FMT_YUV420P, &sws_);
            }
            av_frame_free(&frame);
            if (!m) {
                if (hardware) copyFailed();
                return;
            }
            frame = m;
        }
        std::lock_guard<std::mutex> l(mu_);
        av_frame_free(&pending_);   // not drawn in time: the newer frame wins
        pending_ = frame;
    }

    void useMemoryFrames() override { memory_.store(true); }

    void copyFailed() { copyFailed_.store(true); }
    bool takeCopyFailure() override { return copyFailed_.exchange(false); }

    void setRotation(int degrees) override { rotation_.store(degrees); }
    int rotation() const { return rotation_.load(); }

    void discardPending() override {
        std::lock_guard<std::mutex> l(mu_);
        av_frame_free(&pending_);
    }

    AVFrame* take() {
        std::lock_guard<std::mutex> l(mu_);
        AVFrame* f = pending_;
        pending_ = nullptr;
        return f;
    }

 private:
    std::atomic<bool> memory_{false};
    std::atomic<bool> copyFailed_{false};
    std::atomic<int> rotation_{0};
    std::mutex convertMu_;
    SwsCache sws_;
    std::mutex mu_;
    AVFrame* pending_ = nullptr;
};

class QueueProducer : public android::IGraphicBufferProducer {
 public:
    explicit QueueProducer(std::shared_ptr<GlQueue> q) : queue(std::move(q)) {}
    std::shared_ptr<GlQueue> queue;
};

class QueueConsumer : public android::IGraphicBufferConsumer {
 public:
    explicit QueueConsumer(std::shared_ptr<GlQueue> q) : queue(std::move(q)) {}
    std::shared_ptr<GlQueue> queue;
};

struct ConsumerState {
    android::sp<android::IGraphicBufferConsumer> consumer;   // keeps the queue's consumer end alive
    std::shared_ptr<GlQueue> queue;
    GLuint texture = 0;
    GLenum target = 0;
    std::unique_ptr<PrimeImporter> importer;
    std::unique_ptr<YuvCopy> copy;
    AVFrame* onScreen = nullptr;                 // the hardware frame whose dma-bufs the texture shows
    uint32_t copySerial = 0;                     // the copy path's image the texture shows (imageSerial); 0: none
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC targetTexture = nullptr;
};

std::mutex gStatesMu;
std::map<const android::GLConsumer*, std::unique_ptr<ConsumerState>> gStates;

ConsumerState* stateOf(const android::GLConsumer* c) {
    std::lock_guard<std::mutex> l(gStatesMu);
    auto it = gStates.find(c);
    return it == gStates.end() ? nullptr : it->second.get();
}

}  // namespace
}  // namespace media
}  // namespace nanolinux

namespace nl = nanolinux::media;

namespace android {

void BufferQueue::createBufferQueue(sp<IGraphicBufferProducer>* outProducer, sp<IGraphicBufferConsumer>* outConsumer,
                                    bool /*consumerIsSurfaceFlinger*/) {
    std::shared_ptr<nl::GlQueue> q = std::make_shared<nl::GlQueue>();
    if (outProducer) *outProducer = new nl::QueueProducer(q);
    if (outConsumer) *outConsumer = new nl::QueueConsumer(q);
}

Surface::Surface(const sp<IGraphicBufferProducer>& producer, bool /*controlledByApp*/) {
    // The codec finds the queue through this window (MediaSink.h); a Surface over anything else
    // (SurfaceFlinger's, never on Linux) is no window of the back end's.
    if (nl::QueueProducer* p = dynamic_cast<nl::QueueProducer*>(producer.get())) nl::registerWindow(this, p->queue);
}

int Surface::setMaxDequeuedBufferCount(int /*count*/) {
    return NO_INIT;   // SurfaceFlinger's overlay window only; not on Linux
}

GLConsumer::GLConsumer(const sp<IGraphicBufferConsumer>& bq, uint32_t tex, uint32_t textureTarget,
                       bool /*useFenceSync*/, bool /*isControlledByApp*/) {
    std::unique_ptr<nl::ConsumerState> s(new nl::ConsumerState());
    s->consumer = bq;
    s->texture = tex;
    s->target = textureTarget;
    if (nl::QueueConsumer* c = dynamic_cast<nl::QueueConsumer*>(bq.get())) s->queue = c->queue;
    std::lock_guard<std::mutex> l(nl::gStatesMu);
    nl::gStates[this] = std::move(s);
}

GLConsumer::~GLConsumer() {
    std::unique_ptr<nl::ConsumerState> s;
    {
        std::lock_guard<std::mutex> l(nl::gStatesMu);
        auto it = nl::gStates.find(this);
        if (it != nl::gStates.end()) {
            s = std::move(it->second);
            nl::gStates.erase(it);
        }
    }
    if (!s) return;
    if (s->importer) s->importer->release();
    s->copy.reset();   // its GL objects and EGLImage, on this (the render) thread
    av_frame_free(&s->onScreen);
}

void GLConsumer::setName(const String8& /*name*/) {}

status_t GLConsumer::setDefaultBufferSize(uint32_t /*w*/, uint32_t /*h*/) {
    return OK;   // the decoder's frames have their own size
}

status_t GLConsumer::updateTexImage() {
    nl::ConsumerState* s = nl::stateOf(this);
    if (!s || !s->queue) return NO_INIT;
    AVFrame* f = s->queue->take();
    if (!f) return OK;   // as Android's: no new frame keeps the current one
    if (nl::ff::isHardwareFrame(f)) {
        if (!s->importer) s->importer.reset(new nl::PrimeImporter(eglGetCurrentDisplay()));
        nl::PrimeFrame pf;
        const bool offered = s->target == GL_TEXTURE_EXTERNAL_OES && nl::ff::primeFrameOf(f, &pf);
        if (offered && s->importer->bind(pf, s->texture)) {
            av_frame_free(&s->onScreen);   // the texture now shows f; the decoder may reuse the old one
            s->onScreen = f;
            s->copySerial = 0;
            return OK;
        }
        // The later frames of this video come copied; this one is copied here, once. The other videos
        // are copied too (HwDecode.h) only when the GPU was asked and refused.
        if (offered) {
            nl::policy().report(nl::Codec::kOther, nl::Failure::kImport);
        } else {
            ALOGI("video: the decoder's frames cannot be offered to the GPU: this video is copied");
        }
        s->queue->useMemoryFrames();
        nl::SwsCache once;
        AVFrame* m = nl::memoryFrame(f, nl::kCopyFormats, nl::kCopyFormatCount, AV_PIX_FMT_YUV420P, &once);
        av_frame_free(&f);
        if (!m) {
            s->queue->copyFailed();
            return OK;
        }
        f = m;
    }
    if (!s->copy) s->copy.reset(new nl::YuvCopy());
    const bool drawn = s->copy->draw(f);
    av_frame_free(&f);   // uploaded: GL keeps its own copy
    if (!drawn) return OK;
    if (s->copy->imageSerial() != s->copySerial) {
        if (!s->targetTexture) {
            s->targetTexture = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
                eglGetProcAddress("glEGLImageTargetTexture2DOES"));
        }
        if (!s->targetTexture) return OK;
        glBindTexture(s->target, s->texture);
        s->targetTexture(s->target, (GLeglImageOES)s->copy->image());
        s->copySerial = s->copy->imageSerial();
        if (s->importer) s->importer->release();   // the dma-buf image is no longer the texture's
        av_frame_free(&s->onScreen);
    }
    return OK;
}

void GLConsumer::getTransformMatrix(float mtx[16]) {
    // Column-major t' = 1 - t: the image's first row is at t = 0, NanoVideo samples bottom-up. The others
    // are the same for a picture shown turned clockwise: its top left is then the image's bottom left (90),
    // bottom right (180) or top right (270).
    static const float kFlip[4][16] = {
        {1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 0, 1, 0, 1},
        {0, -1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 1},
        {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1},
        {0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1},
    };
    const nl::ConsumerState* s = nl::stateOf(this);
    const int turns = s && s->queue ? s->queue->rotation() / 90 % 4 : 0;
    for (int i = 0; i < 16; i++) mtx[i] = kFlip[turns][i];
}

}  // namespace android

#endif  // NANO_MEDIA_FFMPEG
