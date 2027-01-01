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

// Where a video decoder's frames go on Linux (OA-24, OA-64 A59).
//
// On Android, AMediaCodec_configure takes an ANativeWindow: the Surface of a GLConsumer (NanoVideo's
// GL_TEXTURE_EXTERNAL_OES path) or an AImageReader's window (its YUV path), and
// AMediaCodec_releaseOutputBuffer(render = true) queues the frame there. The Linux back end keeps the
// same shape: each window Nano can get is registered here with the VideoSink behind it, by
// GlConsumerLinux.cpp (gui::Surface over BufferQueue::createBufferQueue's queue) and
// compat/src/imagereader_linux.cpp (AImageReader_getWindow); compat/src/ndk_media_ffmpeg.cpp looks
// the window up at configure and hands each rendered frame to the sink.
//
// The registry holds weak references: a sink lives as long as its consumer (and the codecs that
// took it at configure). A window is registered when it is made; an address registered again
// replaces the entry, so a window always finds its own sink.
//
// Built only with NANO_MEDIA_FFMPEG. Written, not compiled yet (decision OA-36).
#pragma once

#ifdef NANO_MEDIA_FFMPEG

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <memory>

struct ANativeWindow;
struct SwsContext;

namespace nanolinux {
namespace media {

class VideoSink {
 public:
    virtual ~VideoSink() = default;

    // On the decoder's thread (inside AMediaCodec_releaseOutputBuffer): the sink takes frame, a
    // reference it owns from now on (av_frame_free when done). Never blocks for long.
    virtual void queueFrame(AVFrame* frame) = 0;

    // Hardware frames are to be copied to memory from now on (the policy chose HwDecode.h's
    // kHardwareCopy for this video, or one of its frames could not be imported). The sink copies them
    // itself in queueFrame; a sink that always works in memory (the image reader) ignores this.
    virtual void useMemoryFrames() = 0;

    // True once after a hardware frame could not be copied to memory, so nothing showed it: the
    // decoder is then to go on in software. Any thread.
    virtual bool takeCopyFailure() { return false; }

    // From configure on: the pictures are to be shown turned by this much clockwise (0, 90, 180 or 270),
    // which the texture's transform tells, as a window's buffer transform does on Android. The image
    // reader ignores it: there too its images come as they are stored.
    virtual void setRotation(int degrees) = 0;

    // The decoder was flushed or stopped: drop a frame queued but not yet taken.
    virtual void discardPending() = 0;
};

void registerWindow(const ANativeWindow* window, const std::shared_ptr<VideoSink>& sink);
void unregisterWindow(const ANativeWindow* window);
// The sink of a registered window, or null (an unknown or stale window: frames are dropped).
std::shared_ptr<VideoSink> sinkForWindow(const ANativeWindow* window);

// A swscale context kept between frames of one sink (remade when the size or a format changes).
class SwsCache {
 public:
    SwsCache() = default;
    ~SwsCache();
    SwsCache(const SwsCache&) = delete;
    SwsCache& operator=(const SwsCache&) = delete;

    // in converted into out, whose format, width and height are set and whose buffers are
    // allocated; false on failure.
    bool convert(const AVFrame* in, AVFrame* out);

 private:
    SwsContext* ctx_ = nullptr;
    int width_ = 0, height_ = 0;
    int from_ = -1, to_ = -1;
    bool limitedGrey_ = false;   // the context was set for grey of limited range
};

// The frame in memory in one of the formats (count of them): a hardware frame is copied out
// (HwDecodeFfmpeg.h's copyToSoftware) and cropped, and any format not in the list is converted to
// fallback with swscale. A new reference the caller owns, or null on failure. Runs on the
// decoder's thread.
AVFrame* memoryFrame(const AVFrame* in, const enum AVPixelFormat* formats, int count, enum AVPixelFormat fallback,
                     SwsCache* sws);

}  // namespace media
}  // namespace nanolinux

#endif  // NANO_MEDIA_FFMPEG
