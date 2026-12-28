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

// Decoded pictures, in memory and as dma-bufs, on their way into NanoVideo's texture
// (media/GlConsumerLinux.cpp and media/YuvCopy.cpp), over a stand-in EGL and GLES that knows only which
// textures have storage and which one the external texture shows. What the shaders draw needs a GPU
// (docs/linux/TEST-PLAN.md).
//
// Built by mk.d/media.mk when pkg-config finds FFmpeg 6.1 or later, with NANO_MEDIA_FFMPEG defined; needs
// the EGL and GLES headers and no library of them.

#include <stdint.h>
#include <string.h>

#include <map>
#include <memory>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <gtest/gtest.h>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/pixfmt.h>
}

#include <gui/BufferQueue.h>
#include <gui/GLConsumer.h>
#include <gui/Surface.h>

#include "media/HwDecode.h"
#include "media/HwDecodeFfmpeg.h"
#include "media/MediaSink.h"

namespace media = nanolinux::media;

namespace {

struct Size {
    int w = 0, h = 0;
};

struct FakeGl {
    GLuint next = 10;                  // the next object's name
    std::map<GLuint, Size> storage;    // the textures that have some
    GLuint bound = 0;                  // GL_TEXTURE_2D's
    GLuint attached = 0;               // the framebuffer's
    GLenum error = GL_NO_ERROR;
    bool noMemory = false;             // for a texture that comes with its pixels: a plane of a picture
    Size image;                        // the live EGLImage's texture
    int liveImages = 0;
    Size shown;                        // what the external texture shows
    int binds = 0;                     // glEGLImageTargetTexture2DOES calls
    int draws = 0;
    int dmaBufs = 0;                   // dma-buf imports asked for
    bool refuseDmaBufs = false;
    int transfers = 0;                 // hardware frames copied to memory
} gGl;

std::unique_ptr<media::HwDecodePolicy> gPolicy;   // a new one for each test

// Always the same handle, as when Mesa's allocator gives the freed image's memory to the next one.
EGLImageKHR createImage(EGLDisplay, EGLContext, EGLenum target, EGLClientBuffer buffer, const EGLint* attrs) {
    if (target == EGL_LINUX_DMA_BUF_EXT) {
        gGl.dmaBufs++;
        if (gGl.refuseDmaBufs) return EGL_NO_IMAGE_KHR;
        gGl.image = Size();
        for (const EGLint* a = attrs; *a != EGL_NONE; a += 2) {
            if (a[0] == EGL_WIDTH) gGl.image.w = a[1];
            if (a[0] == EGL_HEIGHT) gGl.image.h = a[1];
        }
    } else {
        gGl.image = gGl.storage[static_cast<GLuint>(reinterpret_cast<uintptr_t>(buffer))];
    }
    gGl.liveImages++;
    return reinterpret_cast<EGLImageKHR>(uintptr_t{1});
}

EGLBoolean destroyImage(EGLDisplay, EGLImageKHR) {
    gGl.liveImages--;
    return EGL_TRUE;
}

void imageTarget(GLenum, GLeglImageOES) {
    gGl.shown = gGl.image;
    gGl.binds++;
}

void fail(GLenum error) {
    if (gGl.error == GL_NO_ERROR) gGl.error = error;
}

void names(GLsizei n, GLuint* out) {
    for (GLsizei i = 0; i < n; i++) out[i] = gGl.next++;
}

}  // namespace

// In V4l2Probe.cpp's place, which would find no decoder on the host.
namespace nanolinux {
namespace media {
HwDecodePolicy& policy() { return *gPolicy; }
}  // namespace media
}  // namespace nanolinux

// ------------------------------------------------------------------ EGL and GLES, as far as media/ calls them

extern "C" {

// The platform tests link with the shell gate's --wrap list (linker-wraps.txt), which has these two.
const char* __wrap_eglQueryString(EGLDisplay, EGLint) {
    return "EGL_KHR_image_base EGL_KHR_gl_texture_2D_image EGL_EXT_image_dma_buf_import";
}
__eglMustCastToProperFunctionPointerType __wrap_eglGetProcAddress(const char* name) {
    using Function = __eglMustCastToProperFunctionPointerType;
    if (strcmp(name, "eglCreateImageKHR") == 0) return reinterpret_cast<Function>(createImage);
    if (strcmp(name, "eglDestroyImageKHR") == 0) return reinterpret_cast<Function>(destroyImage);
    if (strcmp(name, "glEGLImageTargetTexture2DOES") == 0) return reinterpret_cast<Function>(imageTarget);
    return nullptr;
}
EGLDisplay eglGetCurrentDisplay(void) { return reinterpret_cast<EGLDisplay>(uintptr_t{2}); }
EGLContext eglGetCurrentContext(void) { return reinterpret_cast<EGLContext>(uintptr_t{3}); }
EGLint eglGetError(void) { return EGL_SUCCESS; }

GLenum glGetError(void) {
    const GLenum e = gGl.error;
    gGl.error = GL_NO_ERROR;
    return e;
}
const GLubyte* glGetString(GLenum) { return reinterpret_cast<const GLubyte*>("GL_OES_EGL_image_external"); }

void glGenTextures(GLsizei n, GLuint* out) { names(n, out); }
void glDeleteTextures(GLsizei n, const GLuint* t) {
    for (GLsizei i = 0; i < n; i++) gGl.storage.erase(t[i]);
}
void glActiveTexture(GLenum) {}
void glBindTexture(GLenum target, GLuint t) {
    if (target == GL_TEXTURE_2D) gGl.bound = t;
}
void glTexParameteri(GLenum, GLenum, GLint) {}
void glPixelStorei(GLenum, GLint) {}
void glTexImage2D(GLenum, GLint, GLint, GLsizei w, GLsizei h, GLint, GLenum, GLenum, const void* pixels) {
    if (pixels && gGl.noMemory) {
        fail(GL_OUT_OF_MEMORY);
        return;
    }
    Size s;
    s.w = w;
    s.h = h;
    gGl.storage[gGl.bound] = s;
}
void glTexSubImage2D(GLenum, GLint, GLint, GLint, GLsizei w, GLsizei h, GLenum, GLenum, const void*) {
    const auto it = gGl.storage.find(gGl.bound);
    if (it == gGl.storage.end()) {
        fail(GL_INVALID_OPERATION);
    } else if (w > it->second.w || h > it->second.h) {
        fail(GL_INVALID_VALUE);
    }
}

void glGenFramebuffers(GLsizei n, GLuint* out) { names(n, out); }
void glDeleteFramebuffers(GLsizei, const GLuint*) {}
void glBindFramebuffer(GLenum, GLuint) {}
void glFramebufferTexture2D(GLenum, GLenum, GLenum, GLuint t, GLint) { gGl.attached = t; }
GLenum glCheckFramebufferStatus(GLenum) {
    return gGl.storage.count(gGl.attached) ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
}

GLuint glCreateShader(GLenum) { return gGl.next++; }
void glShaderSource(GLuint, GLsizei, const GLchar* const*, const GLint*) {}
void glCompileShader(GLuint) {}
void glGetShaderiv(GLuint, GLenum, GLint* v) { *v = GL_TRUE; }
void glGetShaderInfoLog(GLuint, GLsizei, GLsizei*, GLchar*) {}
void glDeleteShader(GLuint) {}
GLuint glCreateProgram(void) { return gGl.next++; }
void glAttachShader(GLuint, GLuint) {}
void glBindAttribLocation(GLuint, GLuint, const GLchar*) {}
void glLinkProgram(GLuint) {}
void glGetProgramiv(GLuint, GLenum, GLint* v) { *v = GL_TRUE; }
void glGetProgramInfoLog(GLuint, GLsizei, GLsizei*, GLchar*) {}
void glDeleteProgram(GLuint) {}
void glUseProgram(GLuint) {}
GLint glGetUniformLocation(GLuint, const GLchar*) { return 0; }
void glUniform1i(GLint, GLint) {}
void glUniform1f(GLint, GLfloat) {}
void glUniform3fv(GLint, GLsizei, const GLfloat*) {}
void glUniformMatrix3fv(GLint, GLsizei, GLboolean, const GLfloat*) {}

void glGenBuffers(GLsizei n, GLuint* out) { names(n, out); }
void glDeleteBuffers(GLsizei, const GLuint*) {}
void glBindBuffer(GLenum, GLuint) {}
void glBufferData(GLenum, GLsizeiptr, const void*, GLenum) {}
void glEnableVertexAttribArray(GLuint) {}
void glDisableVertexAttribArray(GLuint) {}
void glVertexAttribPointer(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*) {}
void glDrawArrays(GLenum, GLint, GLsizei) { gGl.draws++; }

// The state draw() saves: its own starting values stand.
void glGetIntegerv(GLenum, GLint*) {}
void glGetVertexAttribiv(GLuint, GLenum, GLint*) {}
void glGetVertexAttribPointerv(GLuint, GLenum, void**) {}
GLboolean glIsEnabled(GLenum) { return GL_FALSE; }
void glEnable(GLenum) {}
void glDisable(GLenum) {}
void glViewport(GLint, GLint, GLsizei, GLsizei) {}

// FFmpeg's copy of a hardware frame to memory, which needs the decoder's device: the whole picture as NV12,
// of the hardware frame's own size, as FFmpeg gives it. This definition comes before the library's.
int av_hwframe_transfer_data(AVFrame* dst, const AVFrame* src, int) {
    gGl.transfers++;
    dst->format = AV_PIX_FMT_NV12;
    dst->width = src->width;
    dst->height = src->height;
    return av_frame_get_buffer(dst, 0);
}

}  // extern "C"

namespace {

// A frame as Hantro's come: linear NV12 in one dma-buf, 1920 bytes a row and 1088 rows, the size
// already without the right and bottom crop.
AVFrame* hardwareFrame(int width, int height, size_t cropLeft, size_t cropTop) {
    AVFrame* f = av_frame_alloc();
    if (!f) return nullptr;
    f->buf[0] = av_buffer_allocz(sizeof(AVDRMFrameDescriptor));
    if (!f->buf[0]) {
        av_frame_free(&f);
        return nullptr;
    }
    AVDRMFrameDescriptor* d = reinterpret_cast<AVDRMFrameDescriptor*>(f->buf[0]->data);
    d->nb_objects = 1;
    d->objects[0].fd = 0;   // never read
    d->objects[0].size = 1920 * 1088 * 3 / 2;
    d->nb_layers = 1;
    d->layers[0].format = media::kDrmNv12;
    d->layers[0].nb_planes = 2;
    d->layers[0].planes[0].pitch = 1920;
    d->layers[0].planes[1].offset = 1920 * 1088;
    d->layers[0].planes[1].pitch = 1920;
    f->data[0] = f->buf[0]->data;
    f->format = AV_PIX_FMT_DRM_PRIME;
    f->width = width;
    f->height = height;
    f->crop_left = cropLeft;
    f->crop_top = cropTop;
    return f;
}

class YuvCopyTest : public ::testing::Test {
 protected:
    void SetUp() override {
        gGl = FakeGl();
        media::Decoder d;
        d.node = "/dev/video1";
        d.requests = true;
        media::Decoder::Format h264;
        h264.fourcc = media::kFmtH264Slice;
        d.formats = {h264};
        gPolicy.reset(new media::HwDecodePolicy({d}, media::Settings()));
        openVideo();
    }
    void TearDown() override {
        texture_.clear();
        EXPECT_EQ(gGl.liveImages, 0);
    }

    // The queue, texture and window NanoVideo makes for each video.
    void openVideo() {
        texture_.clear();
        android::sp<android::IGraphicBufferConsumer> consumer;
        android::BufferQueue::createBufferQueue(&producer_, &consumer);
        texture_ = new android::GLConsumer(consumer, 5, GL_TEXTURE_EXTERNAL_OES, true, false);
        window_ = new android::Surface(producer_);
        sink_ = media::sinkForWindow(window_.get());
        ASSERT_TRUE(sink_ != nullptr);
    }

    // A picture from a software decoder, and the frame of Nano's that draws it.
    void show(int width, int height) {
        AVFrame* f = av_frame_alloc();
        ASSERT_TRUE(f != nullptr);
        f->format = AV_PIX_FMT_YUV420P;
        f->width = width;
        f->height = height;
        const int got = av_frame_get_buffer(f, 0);
        if (got < 0) av_frame_free(&f);
        ASSERT_GE(got, 0);
        sink_->queueFrame(f);
        EXPECT_EQ(texture_->updateTexImage(), android::OK);
    }

    // A picture from the hardware decoder, and the frame of Nano's that draws it. The texture must hold
    // a picture of the size the codec tells Nano (visibleSizeOf), or it is drawn stretched. A cropped one is
    // copied by the queue, on the decoder's thread, and never while Nano draws.
    void showHardware(int width, int height, size_t cropLeft, size_t cropTop) {
        AVFrame* f = hardwareFrame(width, height, cropLeft, cropTop);
        ASSERT_TRUE(f != nullptr);
        const media::ff::FrameSize told = media::ff::visibleSizeOf(f);
        sink_->queueFrame(f);
        const int queued = gGl.transfers;
        EXPECT_EQ(texture_->updateTexImage(), android::OK);
        if (cropLeft != 0 || cropTop != 0) {
            EXPECT_EQ(gGl.transfers, queued);
        }
        EXPECT_EQ(gGl.shown.w, told.width);
        EXPECT_EQ(gGl.shown.h, told.height);
    }

    // How the next H.264 video would be decoded.
    static media::Output nextVideo() {
        media::Stream s;
        s.codec = media::Codec::kH264;
        s.width = 1920;
        s.height = 1080;
        return media::policy().choose(s).output;
    }

    android::sp<android::IGraphicBufferProducer> producer_;
    android::sp<android::GLConsumer> texture_;
    android::sp<android::Surface> window_;
    std::shared_ptr<media::VideoSink> sink_;
};

// A TV channel that goes from one resolution to another: the picture went on showing the last frame of the
// old size when the new image got the old one's handle.
TEST_F(YuvCopyTest, APictureOfANewSizeIsShownThoughTheImagesHandleIsTheSame) {
    show(128, 96);
    EXPECT_EQ(gGl.binds, 1);
    EXPECT_EQ(gGl.shown.w, 128);
    show(128, 96);
    EXPECT_EQ(gGl.binds, 1);   // the same image: nothing to bind
    show(64, 48);
    EXPECT_EQ(gGl.binds, 2);
    EXPECT_EQ(gGl.shown.w, 64);
    EXPECT_EQ(gGl.shown.h, 48);
    EXPECT_EQ(gGl.liveImages, 1);
    EXPECT_EQ(gGl.draws, 3);
}

// Where in the image the drawn picture's corner is taken from: x and y from its top left, 0 or 1.
struct Corner {
    float s, t;
};
Corner cornerOf(android::GLConsumer* texture, float u, float v) {
    float m[16];
    texture->getTransformMatrix(m);
    return {m[0] * u + m[4] * v + m[12], m[1] * u + m[5] * v + m[13]};
}

// NanoVideo draws the top left with (0, 1) and the top right with (1, 1). A phone's upright video is stored
// on its side: its top left is the image's bottom left.
TEST_F(YuvCopyTest, ATurnedVideoIsTakenFromItsOwnCorners) {
    struct Case {
        int degrees;
        Corner topLeft, topRight;
    };
    const Case cases[] = {{0, {0, 0}, {1, 0}}, {90, {0, 1}, {0, 0}}, {180, {1, 1}, {0, 1}}, {270, {1, 0}, {1, 1}}};
    for (const Case& c : cases) {
        sink_->setRotation(c.degrees);
        const Corner left = cornerOf(texture_.get(), 0, 1), right = cornerOf(texture_.get(), 1, 1);
        EXPECT_EQ(left.s, c.topLeft.s) << c.degrees;
        EXPECT_EQ(left.t, c.topLeft.t) << c.degrees;
        EXPECT_EQ(right.s, c.topRight.s) << c.degrees;
        EXPECT_EQ(right.t, c.topRight.t) << c.degrees;
    }
}

// One moment without memory for the planes costs the pictures of that moment, not the rest of the video.
TEST_F(YuvCopyTest, PicturesComeBackAfterAMomentWithoutMemory) {
    gGl.noMemory = true;
    show(128, 96);
    EXPECT_EQ(gGl.binds, 0);
    gGl.noMemory = false;
    show(128, 96);
    EXPECT_EQ(gGl.binds, 1);
    EXPECT_EQ(gGl.shown.w, 128);
}

// An ordinary 1080p video, 1088 rows less the 8 at the bottom.
TEST_F(YuvCopyTest, AnOrdinaryHardwarePictureIsShownWithoutACopy) {
    showHardware(1920, 1080, 0, 0);
    EXPECT_EQ(gGl.shown.w, 1920);
    EXPECT_EQ(gGl.shown.h, 1080);
    EXPECT_EQ(gGl.dmaBufs, 1);
    EXPECT_EQ(gGl.draws, 0);
    EXPECT_EQ(nextVideo(), media::Output::kHardwareZeroCopy);
}

// A film whose black bars were cut off without re-encoding: it was shown stretched, and every later video
// was copied frame by frame.
TEST_F(YuvCopyTest, AVideoCroppedAtTheTopOrLeftIsCopiedAloneAndKeepsItsShape) {
    struct Case {
        int width, height;
        size_t left, top;
        int shownWidth, shownHeight;
    };
    const Case cases[] = {{1920, 948, 0, 140, 1920, 808}, {1680, 1080, 240, 0, 1440, 1080}};
    for (const Case& c : cases) {
        openVideo();
        gGl.dmaBufs = 0;
        gGl.draws = 0;
        showHardware(c.width, c.height, c.left, c.top);
        showHardware(c.width, c.height, c.left, c.top);
        EXPECT_EQ(gGl.shown.w, c.shownWidth);
        EXPECT_EQ(gGl.shown.h, c.shownHeight);
        EXPECT_EQ(gGl.dmaBufs, 0);
        EXPECT_EQ(gGl.draws, 2);
        EXPECT_EQ(nextVideo(), media::Output::kHardwareZeroCopy);
        openVideo();
        showHardware(1920, 1080, 0, 0);
        EXPECT_EQ(gGl.dmaBufs, 1);
        EXPECT_EQ(gGl.draws, 2);
    }
}

TEST_F(YuvCopyTest, AnImportTheGpuRefusesCopiesEveryLaterVideo) {
    gGl.refuseDmaBufs = true;
    showHardware(1920, 1080, 0, 0);
    EXPECT_EQ(nextVideo(), media::Output::kHardwareCopy);
    showHardware(1920, 1080, 0, 0);
    EXPECT_EQ(gGl.dmaBufs, 1);   // not asked again
    EXPECT_EQ(gGl.draws, 2);
}

// The size Nano is told and shapes the picture by. h264_metadata=crop_top=140:crop_bottom=140 on 1088 rows
// leaves 808, and was told as 948.
TEST(VisibleSize, LeavesOutTheCropAHardwareFrameKeeps) {
    struct Case {
        int format, width, height;
        size_t left, top;
        int shownWidth, shownHeight;
    };
    const Case cases[] = {
        {AV_PIX_FMT_DRM_PRIME, 1920, 1080, 0, 0, 1920, 1080},
        {AV_PIX_FMT_DRM_PRIME, 1920, 948, 0, 140, 1920, 808},
        {AV_PIX_FMT_DRM_PRIME, 1680, 1080, 240, 0, 1440, 1080},
        {AV_PIX_FMT_DRM_PRIME, 1920, 1080, 16, 1080, 1920, 1080},   // nothing would be left: no crop at all
        {AV_PIX_FMT_YUV420P, 1920, 808, 0, 140, 1920, 808},         // a frame in memory comes cropped
    };
    for (const Case& c : cases) {
        AVFrame* f = hardwareFrame(c.width, c.height, c.left, c.top);
        ASSERT_TRUE(f != nullptr);
        f->format = c.format;
        const media::ff::FrameSize s = media::ff::visibleSizeOf(f);
        av_frame_free(&f);
        EXPECT_EQ(s.width, c.shownWidth) << c.width << "x" << c.height << " less " << c.left << "," << c.top;
        EXPECT_EQ(s.height, c.shownHeight) << c.width << "x" << c.height << " less " << c.left << "," << c.top;
    }
}

}  // namespace
