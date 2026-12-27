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

// The Linux buffer back end of NanoMenuDrm.cpp's render targets (NanoMenuDrmBuffers.h;
// docs/linux/IMPLEMENTATION.md B.5 and B.8). The Linux build links this file instead of
// NanoMenuDrmBuffers.cpp, so NanoMenuDrm.cpp's KMS and flip logic runs unchanged on GBM buffers:
//
// - drmAllocAhbTarget allocates a linear ABGR8888 gbm_bo (scanout and rendering) on the gbm_device
//   of the current sDrmFd, imports its dma-buf as an EGL image (EGL_EXT_image_dma_buf_import) bound
//   to a texture and a complete FBO, and adds it as a DRM framebuffer (ADDFB2). A card that refuses
//   ABGR8888 gets ARGB8888 buffers instead, from then on (ScanoutFormat.h, CU-FIRST-BOOT-2); GL draws
//   the same colours into both. Every step must work: Linux has no SurfaceFlinger and no CPU-blit
//   fallback for these targets, so it fails rather than return drmFbId == 0 (B.8, "Scanout").
// - `ahb` is this file's own AHardwareBuffer (a gbm_bo, its dma-buf fd and its layout), never null
//   on success: the flip path reads `ahb != nullptr` as "this slot exists".
// - drmGemHandle stays 0: the GEM handle belongs to the gbm_bo (gbm_bo_get_handle on sDrmFd; a
//   PRIME import would return the same handle), so NanoMenuDrm.cpp must not GEM_CLOSE it.
//   AHardwareBuffer_release destroys the gbm_bo, which closes it.
// - NanoMenuDrm.cpp frees a target inline (drmStop(), drmSetupZeroCopy()'s unwind loops) and reads
//   a buffer back through AHardwareBuffer_describe/_lock/_unlock: those four NDK functions are
//   defined here for this file's handles (link-time substitution). _lock maps a buffer for reading
//   only (gbm_bo_map, GBM_BO_TRANSFER_READ): Follow Screen's sampler (NanoMenuRgbFollow.cpp, W40-D12)
//   reads the presented target, as Android's locks its CPU_READ_OFTEN buffer. The rows read are
//   always R, G, B, A, as _describe says: an ARGB8888 buffer is read through a copy put in that order,
//   made only at a lock (Follow Screen's rate, on such a card). A write lock fails:
//   NanoMenuDrm.cpp's CPU blit is for a target with drmFbId == 0, which this file never makes.
// - drmReacquireForHome reopens /dev/dri/card0, so sDrmFd changes between allocations: the
//   gbm_device follows the current sDrmFd, and a device is destroyed with its last buffer.
//
// The EGL gate in front of all this (drmSetupZeroCopy's check for Android's EGL names) is met by
// EglWraps.cpp. tests/drmbuffers_test.cpp runs this file over a stand-in card, GBM and EGL. It needs
// <android/hardware_buffer.h> from the layer-2 stubs (G4), which declares the opaque AHardwareBuffer,
// AHardwareBuffer_Desc, the constants [core] and [drm] use and the four functions defined here, and
// must not define them. The usage bits this file reports that the stub does not declare are kUsage*
// below (the NDK's values; the stub budget only shrinks, G4-2).
//
// nanoRgbFollowSample() is NanoMenuRgbFollow.cpp's, which the Linux build compiles since W40-D12 (it
// was a no-op here until then; the host's DrmHost.cpp keeps its no-op).

#define LOG_TAG "ThimsyDrmGbm"

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <mutex>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <drm.h>
#include <drm_fourcc.h>
#include <drm_mode.h>
#include <gbm.h>

#include <android/hardware_buffer.h>
#include <log/log.h>

#include "NanoMenuDrmBuffers.h"
#include "platform/linux/display/DrmBuffersGbm.h"
#include "platform/linux/display/ScanoutFormat.h"

#ifndef DRM_FORMAT_MOD_INVALID
#define DRM_FORMAT_MOD_INVALID ((1ULL << 56) - 1)
#endif
#ifndef DRM_FORMAT_MOD_LINEAR
#define DRM_FORMAT_MOD_LINEAR 0ULL
#endif

namespace {

// The NDK usage bits a render target has (<android/hardware_buffer.h>'s values), reported by
// AHardwareBuffer_describe.
constexpr uint64_t kUsageGpuSampledImage = 1ULL << 8;    // AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE
constexpr uint64_t kUsageGpuFramebuffer = 1ULL << 9;     // AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER
constexpr uint64_t kUsageComposerOverlay = 1ULL << 11;   // AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY
constexpr uint64_t kUsageCpuReadMask = 0xFULL;            // AHARDWAREBUFFER_USAGE_CPU_READ_MASK
constexpr uint64_t kUsageCpuWriteMask = 0xF0ULL;          // AHARDWAREBUFFER_USAGE_CPU_WRITE_MASK

// One gbm_device per DRM fd it was made on; destroyed with its last buffer.
struct GbmDevice {
    gbm_device* dev = nullptr;
    int fd = -1;
    int live = 0;        // buffers allocated on it and not yet released
};

std::mutex gMu;
std::vector<GbmDevice*> gDevices;   // at most one per open DRM fd; usually one
nanolinux::scanout::Memory gFormats;   // under gMu: what each card took

// The device for FD, made if needed. Called with gMu held.
GbmDevice* deviceFor(int fd) {
    for (GbmDevice* d : gDevices)
        if (d->fd == fd) return d;
    gbm_device* dev = gbm_create_device(fd);
    if (!dev) {
        ALOGE("gbm_create_device(fd %d) failed: %s", fd, strerror(errno));
        return nullptr;
    }
    GbmDevice* d = new GbmDevice;
    d->dev = dev;
    d->fd = fd;
    gDevices.push_back(d);
    ALOGI("gbm device on DRM fd %d (%s)", fd, gbm_device_get_backend_name(dev));
    return d;
}

// Drops one buffer of D; destroys D with its last one. Called with gMu held.
void dropDevice(GbmDevice* d) {
    if (--d->live > 0) return;
    for (size_t i = 0; i < gDevices.size(); i++) {
        if (gDevices[i] == d) {
            gDevices.erase(gDevices.begin() + (long)i);
            break;
        }
    }
    gbm_device_destroy(d->dev);
    delete d;
}

bool hasEglExtension(EGLDisplay dpy, const char* name) {
    const char* exts = eglQueryString(dpy, EGL_EXTENSIONS);
    if (!exts) return false;
    const size_t n = strlen(name);
    for (const char* p = exts; (p = strstr(p, name)) != nullptr; p += n)
        if ((p == exts || p[-1] == ' ') && (p[n] == '\0' || p[n] == ' ')) return true;
    return false;
}

}  // namespace

// This file's AHardwareBuffer: the NDK type is opaque to every other file.
struct AHardwareBuffer {
    gbm_bo* bo = nullptr;
    GbmDevice* device = nullptr;
    int dmabufFd = -1;
    uint32_t width = 0, height = 0;
    uint32_t stride = 0;      // bytes
    uint32_t offset = 0;
    uint64_t modifier = DRM_FORMAT_MOD_INVALID;
    uint64_t usage = 0;
    bool bgra = false;        // ARGB8888: B, G, R, A in memory
    std::vector<uint32_t> rgba;   // a BGRA buffer's rows as _lock hands them out
    void* mapData = nullptr;  // gbm_bo_map's handle while locked for reading
};

namespace {

void destroyBuffer(AHardwareBuffer* b) {
    if (!b) return;
    if (b->mapData && b->bo) gbm_bo_unmap(b->bo, b->mapData);
    if (b->dmabufFd >= 0) close(b->dmabufFd);
    std::lock_guard<std::mutex> l(gMu);
    if (b->bo) gbm_bo_destroy(b->bo);
    if (b->device) dropDevice(b->device);
    delete b;
}

AHardwareBuffer* allocBuffer(int drmFd, uint32_t w, uint32_t h, const nanolinux::scanout::Format& format,
                             const char* label) {
    AHardwareBuffer* b = new AHardwareBuffer;
    {
        std::lock_guard<std::mutex> l(gMu);
        GbmDevice* d = deviceFor(drmFd);
        if (!d) {
            delete b;
            return nullptr;
        }
        b->bo = gbm_bo_create(d->dev, w, h, format.buffer,
                              GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
        if (!b->bo) {
            ALOGW("gbm_bo_create(%s, %ux%u %.4s linear scanout) failed: %s", label, w, h,
                  reinterpret_cast<const char*>(&format.buffer), strerror(errno));
            if (d->live == 0) {
                d->live = 1;   // dropDevice destroys a device nothing uses
                dropDevice(d);
            }
            delete b;
            return nullptr;
        }
        b->device = d;
        d->live++;
    }
    b->width = w;
    b->height = h;
    b->bgra = format.bgra;
    b->stride = gbm_bo_get_stride(b->bo);
    b->offset = gbm_bo_get_offset(b->bo, 0);
    b->modifier = gbm_bo_get_modifier(b->bo);
    b->usage = kUsageGpuFramebuffer | kUsageGpuSampledImage | kUsageComposerOverlay;
    b->dmabufFd = gbm_bo_get_fd(b->bo);
    if (b->dmabufFd < 0) {
        ALOGW("gbm_bo_get_fd(%s) failed: %s", label, strerror(errno));
        destroyBuffer(b);
        return nullptr;
    }
    return b;
}

// Refused: the card, or GBM on it, does not take this format.
enum class Made { Yes, Refused, No };

dev_t cardOf(int drmFd) {
    struct stat st = {};
    return fstat(drmFd, &st) == 0 ? st.st_rdev : 0;
}

using android::AhbRenderTarget;
using android::sEglCreateImageKHR;
using android::sEglDestroyImageKHR;
using android::sGlEGLImageTargetTexture2DOES;

Made makeTarget(int drmFd, EGLDisplay eglDpy, uint32_t w, uint32_t h, const nanolinux::scanout::Format& format,
                AhbRenderTarget* target, const char* label, bool dropHandle) {
    AHardwareBuffer* b = allocBuffer(drmFd, w, h, format, label);
    if (!b) return Made::Refused;

    // The dma-buf as an EGL image. The explicit modifier only when the driver says it knows one
    // and EGL can take it; a linear buffer imports the same without it.
    std::vector<EGLint> attrs = {
        EGL_WIDTH, (EGLint)w,
        EGL_HEIGHT, (EGLint)h,
        EGL_LINUX_DRM_FOURCC_EXT, (EGLint)format.buffer,
        EGL_DMA_BUF_PLANE0_FD_EXT, b->dmabufFd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT, (EGLint)b->offset,
        EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)b->stride,
    };
#ifdef EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT
    if (b->modifier != DRM_FORMAT_MOD_INVALID && b->modifier != DRM_FORMAT_MOD_LINEAR &&
        hasEglExtension(eglDpy, "EGL_EXT_image_dma_buf_import_modifiers")) {
        attrs.push_back(EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT);
        attrs.push_back((EGLint)(b->modifier & 0xffffffffu));
        attrs.push_back(EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT);
        attrs.push_back((EGLint)(b->modifier >> 32));
    }
#endif
    attrs.push_back(EGL_NONE);
    EGLImageKHR image = sEglCreateImageKHR(eglDpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT,
                                           (EGLClientBuffer) nullptr, attrs.data());
    if (image == EGL_NO_IMAGE_KHR) {
        ALOGW("DRM zero-copy (%s): eglCreateImageKHR(dma-buf) failed: 0x%x", label, eglGetError());
        destroyBuffer(b);
        return Made::No;
    }

    // Errors left by what was drawn before are not this target's. The targets are made again while the
    // home runs (a monitor plugged in, another resolution), and one refused leaves the home black.
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {}
    GLuint tex = 0, fbo = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    sGlEGLImageTargetTexture2DOES(GL_TEXTURE_2D, (GLeglImageOES)image);
    GLenum err = glGetError();
    GLenum status = GL_FRAMEBUFFER_UNSUPPORTED;
    if (err == GL_NO_ERROR) {
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    if (err != GL_NO_ERROR || status != GL_FRAMEBUFFER_COMPLETE) {
        ALOGW("DRM zero-copy (%s): texture from the dma-buf image failed (gl 0x%x, fbo 0x%x)", label, err, status);
        if (fbo) glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &tex);
        sEglDestroyImageKHR(eglDpy, image);
        destroyBuffer(b);
        return Made::No;
    }

    // The scanout framebuffer, on the gbm_bo's own GEM handle (it was made on drmFd).
    struct drm_mode_fb_cmd2 cmd = {};
    cmd.width = w;
    cmd.height = h;
    cmd.pixel_format = format.framebuffer;
    cmd.handles[0] = gbm_bo_get_handle(b->bo).u32;
    cmd.pitches[0] = b->stride;
    cmd.offsets[0] = b->offset;
    if (b->modifier != DRM_FORMAT_MOD_INVALID && b->modifier != DRM_FORMAT_MOD_LINEAR) {
        cmd.flags = DRM_MODE_FB_MODIFIERS;
        cmd.modifier[0] = b->modifier;
    }
    if (cmd.handles[0] == 0 || ioctl(drmFd, DRM_IOCTL_MODE_ADDFB2, &cmd) != 0 || cmd.fb_id == 0) {
        ALOGW("DRM zero-copy (%s): ADDFB2 of %.4s failed: %s", label,
              reinterpret_cast<const char*>(&format.framebuffer), strerror(errno));
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &tex);
        sEglDestroyImageKHR(eglDpy, image);
        destroyBuffer(b);
        return Made::Refused;
    }

    if (dropHandle) {
        // The GEM handle closed on drmFd (D1); the device stays until the buffer is released.
        std::lock_guard<std::mutex> l(gMu);
        gbm_bo_destroy(b->bo);
        b->bo = nullptr;
    }

    target->ahb = b;
    target->eglImage = image;
    target->glTexture = tex;   // left bound to GL_TEXTURE_2D, as the Android back end leaves it
    target->glFbo = fbo;
    target->w = w;
    target->h = h;
    target->drmFbId = cmd.fb_id;
    target->drmGemHandle = 0;  // the gbm_bo owns the handle; AHardwareBuffer_release closes it
    ALOGI("DRM zero-copy (%s): gbm %ux%u %.4s stride %u mod 0x%llx -> fb %u, fbo %u%s", label, w, h,
          reinterpret_cast<const char*>(&format.framebuffer), b->stride,
          (unsigned long long)b->modifier, cmd.fb_id, fbo, dropHandle ? " (no handle kept)" : "");
    return Made::Yes;
}

}  // namespace

namespace android {

bool drmAllocAhbTarget(EGLDisplay eglDpy, uint32_t w, uint32_t h, AhbRenderTarget* target, const char* label) {
    return drmAllocAhbTargetOn(sDrmFd, eglDpy, w, h, target, label);
}

bool drmAllocAhbTargetOn(int drmFd, EGLDisplay eglDpy, uint32_t w, uint32_t h, AhbRenderTarget* target,
                         const char* label, bool dropHandle) {
    if (drmFd < 0 || w == 0 || h == 0 || !sEglCreateImageKHR || !sEglDestroyImageKHR ||
        !sGlEGLImageTargetTexture2DOES) {
        ALOGW("DRM zero-copy (%s): no DRM fd or no EGL image functions", label);
        return false;
    }
    if (!hasEglExtension(eglDpy, "EGL_EXT_image_dma_buf_import")) {
        ALOGW("DRM zero-copy (%s): EGL_EXT_image_dma_buf_import missing", label);
        return false;
    }

    const dev_t card = cardOf(drmFd);
    nanolinux::scanout::Memory::Range formats;
    {
        std::lock_guard<std::mutex> l(gMu);
        formats = gFormats.range(card);
    }
    for (size_t i = formats.first; i < formats.last; i++) {
        const Made made = makeTarget(drmFd, eglDpy, w, h, nanolinux::scanout::kFormats[i], target, label, dropHandle);
        if (made == Made::Refused) continue;
        if (made == Made::No) return false;
        std::lock_guard<std::mutex> l(gMu);
        gFormats.took(card, i);
        return true;
    }
    return false;
}

}  // namespace android

// ------------------------------------------------- the NDK functions NanoMenuDrm.cpp calls on targets

extern "C" void AHardwareBuffer_release(AHardwareBuffer* buffer) {
    destroyBuffer(buffer);
}

extern "C" void AHardwareBuffer_describe(const AHardwareBuffer* buffer, AHardwareBuffer_Desc* outDesc) {
    if (!outDesc) return;
    memset(outDesc, 0, sizeof *outDesc);
    if (!buffer) return;
    outDesc->width = buffer->width;
    outDesc->height = buffer->height;
    outDesc->layers = 1;
    outDesc->format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    outDesc->usage = buffer->usage;
    outDesc->stride = buffer->stride / 4;   // in pixels, as Android reports it
}

// Reading only (W40-D12): the whole buffer is mapped with GBM_BO_TRANSFER_READ, and the lock fails
// unless the mapping's rows are the buffer's own (the stride _describe reports), so a driver that maps
// through a copy with other rows makes the sampler hold its colour instead of reading the wrong
// bytes. The targets are linear, so Mesa maps them in place; the memory is write-combined, which is
// why the sampler reads about 64 x 64 pixels a sample, a few times a second.
extern "C" int AHardwareBuffer_lock(AHardwareBuffer* buffer, uint64_t usage, int32_t fence, const ARect* rect,
                                    void** outVirtualAddress) {
    (void)rect;   // the whole buffer
    if (fence >= 0) close(fence);   // Android takes ownership of the fence
    if (outVirtualAddress) *outVirtualAddress = nullptr;
    if (!buffer || !buffer->bo || !outVirtualAddress) return -EINVAL;
    if ((usage & kUsageCpuReadMask) == 0 || (usage & kUsageCpuWriteMask) != 0) return -EINVAL;
    if (buffer->mapData) return -EBUSY;
    uint32_t stride = 0;
    void* data = nullptr;
    void* addr = gbm_bo_map(buffer->bo, 0, 0, buffer->width, buffer->height, GBM_BO_TRANSFER_READ, &stride, &data);
    if (!addr) return -EIO;
    if (stride != buffer->stride) {
        gbm_bo_unmap(buffer->bo, data);
        static bool sLogged = false;
        if (!sLogged) {
            sLogged = true;
            ALOGW("gbm_bo_map: rows of %u bytes, the buffer's are %u: the colour sampler holds its colour",
                  stride, buffer->stride);
        }
        return -EINVAL;
    }
    buffer->mapData = data;
    if (buffer->bgra) {
        const uint32_t row = stride / 4;
        buffer->rgba.resize(static_cast<size_t>(row) * buffer->height);
        for (uint32_t y = 0; y < buffer->height; y++)
            nanolinux::scanout::rowToRgba(&buffer->rgba[static_cast<size_t>(y) * row],
                                          reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(addr) +
                                                                            static_cast<size_t>(y) * stride),
                                          buffer->width);
        addr = buffer->rgba.data();
    }
    *outVirtualAddress = addr;
    return 0;
}

extern "C" int AHardwareBuffer_unlock(AHardwareBuffer* buffer, int32_t* fence) {
    if (fence) *fence = -1;
    if (!buffer || !buffer->bo || !buffer->mapData) return -EINVAL;
    gbm_bo_unmap(buffer->bo, buffer->mapData);
    buffer->mapData = nullptr;
    return 0;
}
