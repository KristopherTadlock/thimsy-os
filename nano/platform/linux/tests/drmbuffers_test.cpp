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

// Nano's scanout targets on GBM (display/DrmBuffersGbm.cpp) over a stand-in card, GBM and EGL: the
// formats a card is offered (CU-FIRST-BOOT-2), what is remembered, and that a target read back
// (AHardwareBuffer_lock) is R, G, B, A whatever the card took. The first image drew 16x16 pixels into
// nothing here: virtio-gpu's ADDFB2 refuses ABGR8888.

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <drm.h>
#include <drm_fourcc.h>
#include <drm_mode.h>
#include <gbm.h>
#include <gtest/gtest.h>

#include <android/hardware_buffer.h>

#include "NanoMenuDrm.h"
#include "platform/linux/display/DrmBuffersGbm.h"
#include "platform/linux/display/ScanoutFormat.h"

namespace android {
int sDrmFd = -1;
PFNEGLCREATEIMAGEKHRPROC sEglCreateImageKHR = nullptr;
PFNEGLDESTROYIMAGEKHRPROC sEglDestroyImageKHR = nullptr;
PFNGLEGLIMAGETARGETTEXTURE2DOESPROC sGlEGLImageTargetTexture2DOES = nullptr;
}  // namespace android

struct gbm_device {
    int fd;
};
struct gbm_bo {
    uint32_t width, height, format;
    std::vector<uint32_t> pixels;
};

namespace {

constexpr uint32_t kPad = 3;   // pixels at the end of a row

struct Card {
    std::set<uint32_t> addfb;        // what ADDFB2 takes
    std::vector<uint32_t> asked;     // the formats it was asked for, in order
    std::set<uint32_t> gbmRefuses;
};
std::map<int, Card> gCards;          // by descriptor
std::vector<uint32_t> gImported;     // the fourccs EGL imported
int gLiveBos = 0, gLiveImages = 0, gLiveTextures = 0, gLiveFbos = 0;
int gNextFb = 1;
bool gImportFails = false;
std::vector<GLenum> gGlErrors;       // what glGetError gives, oldest first
bool gImageTargetFails = false;

EGLImageKHR createImage(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint* attrs) {
    if (gImportFails) return EGL_NO_IMAGE_KHR;
    for (const EGLint* a = attrs; a[0] != EGL_NONE; a += 2)
        if (a[0] == EGL_LINUX_DRM_FOURCC_EXT) gImported.push_back(static_cast<uint32_t>(a[1]));
    gLiveImages++;
    return reinterpret_cast<EGLImageKHR>(uintptr_t{1});
}
EGLBoolean destroyImage(EGLDisplay, EGLImageKHR) {
    gLiveImages--;
    return EGL_TRUE;
}
void imageTarget(GLenum, GLeglImageOES) {
    if (gImageTargetFails) gGlErrors.push_back(GL_INVALID_OPERATION);
}

}  // namespace

extern "C" {

const char* __wrap_eglQueryString(EGLDisplay, EGLint) { return "EGL_KHR_image_base EGL_EXT_image_dma_buf_import"; }
EGLint eglGetError(void) { return EGL_SUCCESS; }

void glGenTextures(GLsizei, GLuint* t) { *t = 7, gLiveTextures++; }
void glDeleteTextures(GLsizei, const GLuint*) { gLiveTextures--; }
void glBindTexture(GLenum, GLuint) {}
void glTexParameteri(GLenum, GLenum, GLint) {}
GLenum glGetError(void) {
    if (gGlErrors.empty()) return GL_NO_ERROR;
    const GLenum e = gGlErrors.front();
    gGlErrors.erase(gGlErrors.begin());
    return e;
}
void glGenFramebuffers(GLsizei, GLuint* f) { *f = 9, gLiveFbos++; }
void glDeleteFramebuffers(GLsizei, const GLuint*) { gLiveFbos--; }
void glBindFramebuffer(GLenum, GLuint) {}
void glFramebufferTexture2D(GLenum, GLenum, GLenum, GLuint, GLint) {}
GLenum glCheckFramebufferStatus(GLenum) { return GL_FRAMEBUFFER_COMPLETE; }

struct gbm_device* gbm_create_device(int fd) { return new gbm_device{fd}; }
void gbm_device_destroy(struct gbm_device* d) { delete d; }
const char* gbm_device_get_backend_name(struct gbm_device*) { return "fake"; }
struct gbm_bo* gbm_bo_create(struct gbm_device* d, uint32_t w, uint32_t h, uint32_t format, uint32_t) {
    if (gCards[d->fd].gbmRefuses.count(format)) {
        errno = EINVAL;
        return nullptr;
    }
    gLiveBos++;
    return new gbm_bo{w, h, format, std::vector<uint32_t>(static_cast<size_t>(w + kPad) * h)};
}
void gbm_bo_destroy(struct gbm_bo* b) {
    gLiveBos--;
    delete b;
}
uint32_t gbm_bo_get_stride(struct gbm_bo* b) { return (b->width + kPad) * 4; }
uint32_t gbm_bo_get_offset(struct gbm_bo*, int) { return 0; }
uint64_t gbm_bo_get_modifier(struct gbm_bo*) { return DRM_FORMAT_MOD_LINEAR; }
int gbm_bo_get_fd(struct gbm_bo*) { return open("/dev/null", O_RDONLY | O_CLOEXEC); }
union gbm_bo_handle gbm_bo_get_handle(struct gbm_bo*) {
    union gbm_bo_handle h = {};
    h.u32 = 5;
    return h;
}
void* gbm_bo_map(struct gbm_bo* b, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t* stride, void** data) {
    *stride = gbm_bo_get_stride(b);
    *data = b;
    return b->pixels.data();
}
void gbm_bo_unmap(struct gbm_bo*, void*) {}

int __real_ioctl(int fd, unsigned long request, ...);
int __wrap_ioctl(int fd, unsigned long request, ...) {
    va_list ap;
    va_start(ap, request);
    void* arg = va_arg(ap, void*);
    va_end(ap);
    if (request != DRM_IOCTL_MODE_ADDFB2) return __real_ioctl(fd, request, arg);
    auto* cmd = static_cast<struct drm_mode_fb_cmd2*>(arg);
    Card& card = gCards[fd];
    card.asked.push_back(cmd->pixel_format);
    if (!card.addfb.count(cmd->pixel_format)) {
        errno = ENOENT;   // virtio_gpu_user_framebuffer_create
        return -1;
    }
    cmd->fb_id = static_cast<uint32_t>(gNextFb++);
    return 0;
}

}  // extern "C"

namespace {

using android::AhbRenderTarget;
using Formats = std::vector<uint32_t>;

// A colour with every byte its own: R 0x11, G 0x22, B 0x33, A 0x44.
constexpr uint32_t kRgba = 0x44332211u, kBgra = 0x44112233u;

class DrmBuffers : public ::testing::Test {
protected:
    // Each case has a card of its own: the back end keeps what a device number took for the process's life.
    int openCard(const char* node, const std::set<uint32_t>& addfb) {
        const int fd = open(node, O_RDONLY | O_CLOEXEC);
        EXPECT_GE(fd, 0) << node;
        gCards[fd] = Card();
        gCards[fd].addfb = addfb;
        fds_.push_back(fd);
        return fd;
    }
    void SetUp() override {
        android::sEglCreateImageKHR = createImage;
        android::sEglDestroyImageKHR = destroyImage;
        android::sGlEGLImageTargetTexture2DOES = imageTarget;
        gImported.clear();
        gImportFails = false;
        gGlErrors.clear();
        gImageTargetFails = false;
    }
    void TearDown() override {
        for (const int fd : fds_) close(fd);
        EXPECT_EQ(gLiveBos, 0);
        EXPECT_EQ(gLiveImages, 0);
        EXPECT_EQ(gLiveTextures, 0);
        EXPECT_EQ(gLiveFbos, 0);
    }
    static void freeTarget(AhbRenderTarget* t) {
        glDeleteFramebuffers(1, &t->glFbo);
        glDeleteTextures(1, &t->glTexture);
        destroyImage(nullptr, t->eglImage);
        AHardwareBuffer_release(t->ahb);
    }
    // What GL drew, as the buffer's format lays it out, and what a reader of the target gets.
    static uint32_t readBack(const AhbRenderTarget& t, uint32_t drawn, uint32_t x, uint32_t y) {
        AHardwareBuffer_Desc d = {};
        AHardwareBuffer_describe(t.ahb, &d);
        EXPECT_EQ(d.format, static_cast<uint32_t>(AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM));
        EXPECT_EQ(d.stride, d.width + kPad);
        void *data = nullptr, *out = nullptr;
        uint32_t stride = 0;
        gbm_bo* bo = lastBo(t);
        static_cast<uint32_t*>(gbm_bo_map(bo, 0, 0, 0, 0, 0, &stride, &data))[y * d.stride + x] = drawn;
        EXPECT_EQ(AHardwareBuffer_lock(t.ahb, 3 /* CPU_READ_OFTEN */, -1, nullptr, &out), 0);
        const uint32_t p = out ? static_cast<const uint32_t*>(out)[y * d.stride + x] : 0;
        EXPECT_EQ(AHardwareBuffer_unlock(t.ahb, nullptr), 0);
        return p;
    }

private:
    static gbm_bo* lastBo(const AhbRenderTarget& t) {   // the first member of the back end's AHardwareBuffer
        return *reinterpret_cast<gbm_bo* const*>(t.ahb);
    }
    std::vector<int> fds_;
};

TEST_F(DrmBuffers, ACardThatTakesAbgrIsAskedForNothingElse) {
    const int fd = openCard("/dev/null", {DRM_FORMAT_ABGR8888, DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888});
    android::sDrmFd = fd;
    AhbRenderTarget t[2] = {};
    for (AhbRenderTarget& one : t) {
        ASSERT_TRUE(android::drmAllocAhbTarget(nullptr, 8, 4, &one, "test"));
        EXPECT_NE(one.drmFbId, 0u);
    }
    EXPECT_EQ(gCards[fd].asked, (Formats{DRM_FORMAT_ABGR8888, DRM_FORMAT_ABGR8888}));
    EXPECT_EQ(gImported, (Formats{DRM_FORMAT_ABGR8888, DRM_FORMAT_ABGR8888}));
    EXPECT_EQ(readBack(t[0], kRgba, 7, 3), kRgba);

    // One format for all of a ring: a later refusal (out of memory, say) is no reason for another.
    gCards[fd].addfb.erase(DRM_FORMAT_ABGR8888);
    AhbRenderTarget late = {};
    EXPECT_FALSE(android::drmAllocAhbTarget(nullptr, 8, 4, &late, "test"));
    EXPECT_EQ(gCards[fd].asked.back(), static_cast<uint32_t>(DRM_FORMAT_ABGR8888));
    for (AhbRenderTarget& one : t) freeTarget(&one);
}

TEST_F(DrmBuffers, VirtioGpuGetsWhatItsPrimaryPlaneShows) {
    // ADDFB2 takes ARGB8888 too, but the primary plane lists only XRGB8888.
    const int fd = openCard("/dev/zero", {DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888});
    android::sDrmFd = fd;
    AhbRenderTarget t[2] = {};
    for (AhbRenderTarget& one : t) ASSERT_TRUE(android::drmAllocAhbTarget(nullptr, 8, 4, &one, "test"));
    EXPECT_EQ(gCards[fd].asked, (Formats{DRM_FORMAT_ABGR8888, DRM_FORMAT_XRGB8888, DRM_FORMAT_XRGB8888}));
    EXPECT_EQ(gImported, (Formats{DRM_FORMAT_ABGR8888, DRM_FORMAT_ARGB8888, DRM_FORMAT_ARGB8888}));
    EXPECT_EQ(readBack(t[1], kBgra, 0, 0), kRgba);
    EXPECT_EQ(readBack(t[1], kBgra, 7, 3), kRgba);

    // The same card on another descriptor: a lease, or the card reopened. No handle is kept on a lease.
    const int again = openCard("/dev/zero", {DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888});
    AhbRenderTarget lease = {};
    ASSERT_TRUE(android::drmAllocAhbTargetOn(again, nullptr, 8, 4, &lease, "test", true));
    EXPECT_EQ(gCards[again].asked, (Formats{DRM_FORMAT_XRGB8888}));
    void* out = nullptr;
    EXPECT_EQ(AHardwareBuffer_lock(lease.ahb, 3, -1, nullptr, &out), -EINVAL);
    freeTarget(&lease);
    for (AhbRenderTarget& one : t) freeTarget(&one);
}

TEST_F(DrmBuffers, ArgbIsTheLastChoice) {
    const int fd = openCard("/dev/full", {DRM_FORMAT_ARGB8888});
    gCards[fd].gbmRefuses = {DRM_FORMAT_ABGR8888};   // GBM's refusal counts as the card's
    AhbRenderTarget t = {};
    ASSERT_TRUE(android::drmAllocAhbTargetOn(fd, nullptr, 8, 4, &t, "test"));
    EXPECT_EQ(gCards[fd].asked, (Formats{DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888}));
    EXPECT_EQ(readBack(t, kBgra, 2, 1), kRgba);
    freeTarget(&t);
}

TEST_F(DrmBuffers, NothingIsRememberedOrKeptOfAFailure) {
    const int fd = openCard("/dev/random", {});
    AhbRenderTarget t = {};
    EXPECT_FALSE(android::drmAllocAhbTargetOn(fd, nullptr, 8, 4, &t, "test"));
    EXPECT_EQ(gCards[fd].asked.size(), nanolinux::scanout::kFormatCount);
    EXPECT_EQ(t.ahb, nullptr);

    gCards[fd] = Card();
    gCards[fd].addfb = {DRM_FORMAT_ABGR8888};
    gImportFails = true;   // EGL's fault, not the format's: no other is tried
    EXPECT_FALSE(android::drmAllocAhbTargetOn(fd, nullptr, 8, 4, &t, "test"));
    EXPECT_TRUE(gCards[fd].asked.empty());
    gImportFails = false;
    ASSERT_TRUE(android::drmAllocAhbTargetOn(fd, nullptr, 8, 4, &t, "test"));
    EXPECT_EQ(gCards[fd].asked, (Formats{DRM_FORMAT_ABGR8888}));
    freeTarget(&t);
}

TEST_F(DrmBuffers, AnEarlierGlErrorIsNotTheTargets) {
    // The home draws, a monitor is plugged in, and the ring is made again on the same context.
    const int fd = openCard("/dev/urandom", {DRM_FORMAT_ABGR8888});
    AhbRenderTarget t = {};
    gGlErrors = {GL_OUT_OF_MEMORY, GL_INVALID_VALUE};
    ASSERT_TRUE(android::drmAllocAhbTargetOn(fd, nullptr, 8, 4, &t, "test"));
    EXPECT_NE(t.glFbo, 0u);
    freeTarget(&t);

    // Its own still counts: GL did not take the image, so there is nothing to draw into.
    gCards[fd].asked.clear();
    gImageTargetFails = true;
    AhbRenderTarget none = {};
    EXPECT_FALSE(android::drmAllocAhbTargetOn(fd, nullptr, 8, 4, &none, "test"));
    EXPECT_TRUE(gCards[fd].asked.empty());
    EXPECT_EQ(none.ahb, nullptr);
}

}  // namespace
