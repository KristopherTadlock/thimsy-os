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

// The copy path of Linux video (decision OA-64, A59; docs/linux/video-decode.md): an in-memory YUV
// frame (software decoding, or a hardware frame copied out after the GPU refused its dma-bufs)
// drawn by a shader into an RGBA texture, whose EGLImage is bound to NanoVideo's
// GL_TEXTURE_EXTERNAL_OES texture, so NanoVideo draws it exactly as an imported frame.
//
// The shader takes the two-plane layouts (NV12, P010: the hwdevice's copies) and the three-plane
// ones (I420 and its 10-bit form: the software decoders'); YuvLayout.h says how each is uploaded
// and converted. The RGBA texture's rows are the image's from the top, as a dma-buf's are, so
// GLConsumer's one transform matrix fits both paths.
//
// One per video, on the render thread with Nano's context current; draw() restores the GL state it
// changes. Built only with NANO_MEDIA_FFMPEG; tests/yuvcopy_test.cpp runs it over a stand-in EGL and
// GLES, tests/yuvlayout_test.cpp covers YuvLayout. The shaders themselves need a device (TEST-PLAN.md).
#pragma once

#ifdef NANO_MEDIA_FFMPEG

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include "YuvLayout.h"

namespace nanolinux {
namespace media {

// The layout of an FFmpeg pixel format; kNone for a format the copy path does not draw (MediaSink.h's
// memoryFrame converts those to I420 first).
YuvLayout layoutOf(int avPixelFormat);

// The formats the copy path draws, for memoryFrame.
extern const enum AVPixelFormat kCopyFormats[];
extern const int kCopyFormatCount;

class YuvCopy {
 public:
    YuvCopy();
    ~YuvCopy();
    YuvCopy(const YuvCopy&) = delete;
    YuvCopy& operator=(const YuvCopy&) = delete;

    // f (one of kCopyFormats) into the RGBA texture, made or remade at f's size; false when the
    // frame or the GL calls fail (logged once).
    bool draw(const AVFrame* f);

    // The RGBA texture's EGLImage, and which one it is: 1, 2, ... for each one made. Bind the image again
    // when the number changes. The handle does not tell: Mesa's is an address, which the image of a new
    // size can get from the one just freed.
    EGLImageKHR image() const { return image_; }
    uint32_t imageSerial() const { return imageSerial_; }

 private:
    struct Program {
        GLuint id = 0;
        GLint y = -1, u = -1, v = -1;
        GLint scaleY = -1, scaleU = -1, scaleV = -1, sample = -1, matrix = -1, offset = -1;
    };

    bool ensureFunctions();
    bool ensureProgram(int index, bool twoPlane, bool deep);
    bool ensureTarget(int width, int height);
    void upload(int plane, const UploadPlan& plan, const uint8_t* data);
    void releaseTarget();
    void failOnce(const char* what);

    EGLDisplay dpy_ = EGL_NO_DISPLAY;
    PFNEGLCREATEIMAGEKHRPROC createImage_ = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC destroyImage_ = nullptr;
    bool functionsChecked_ = false;
    bool functionsOk_ = false;
    bool failed_ = false;

    Program programs_[4];          // (two planes or three) x (8 or 16 bits)
    GLuint planes_[3] = {0, 0, 0};
    int planeW_[3] = {0, 0, 0}, planeH_[3] = {0, 0, 0};
    uint32_t planeFormat_[3] = {0, 0, 0};
    GLuint vbo_ = 0;
    GLuint target_ = 0;            // the RGBA texture
    GLuint fbo_ = 0;
    int targetW_ = 0, targetH_ = 0;
    EGLImageKHR image_ = EGL_NO_IMAGE_KHR;
    uint32_t imageSerial_ = 0;
};

}  // namespace media
}  // namespace nanolinux

#endif  // NANO_MEDIA_FFMPEG
