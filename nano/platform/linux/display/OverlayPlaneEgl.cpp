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

// The overlay plane's Gpu on EGL and GLES 2 (DisplayOverlayPlane.h; OVERLAY-NANO, DECISIONS.md
// CU-OVERLAY-NANO-1 and -5). Nano's own context, on Mesa's surfaceless platform (the render node;
// EglWraps.cpp), with Nano's 16x16 pbuffer current:
//
// - the canvas: an RGBA texture at the layout size and its framebuffer, which Nano draws every
//   overlay frame into, as it would into a window surface (GL's y up);
// - the menu buffers: the hook's dumb buffers, or Nano's own AFBC buffers allocated with GBM on the
//   render node for VOP2's Cluster0 (`alloc`), imported as EGL images (EGL_EXT_image_dma_buf_import)
//   bound to textures and framebuffers;
// - finish(): one full-screen quad from the canvas into a menu buffer, turned upside down (a scanout
//   buffer's first row is the top of the screen), in the plane's alpha form: premultiplied as Nano
//   draws, straight (divided by alpha; H700), or opaque over path (d)'s frozen frame (2A.4 d). Every
//   piece of GL state it touches is put back, and the canvas is bound again;
// - fences: EGL_KHR_fence_sync, flushed on the render thread and waited for on the link thread.
//
// GitHub compiles and links it, and nothing there runs it (overlay_plane_test has a fake Gpu): check Z1 on
// a device (Nano's EGL on the render node drawing into dumb buffers made on the KMS fd, and the AFBC
// modifier) is its first run.

#define LOG_TAG "ThimsyOverlayGpu"

#include "DisplayOverlayPlane.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <drm_fourcc.h>
#include <gbm.h>

#include <log/log.h>

#ifndef DRM_FORMAT_MOD_INVALID
#define DRM_FORMAT_MOD_INVALID ((1ULL << 56) - 1)
#endif
#ifndef DRM_FORMAT_MOD_LINEAR
#define DRM_FORMAT_MOD_LINEAR 0ULL
#endif
// EGL_EXT_device_query and EGL_EXT_device_drm_render_node (Khronos' values), for headers older than them.
#ifndef EGL_DEVICE_EXT
#define EGL_DEVICE_EXT 0x322C
#endif
#ifndef EGL_DRM_RENDER_NODE_FILE_EXT
#define EGL_DRM_RENDER_NODE_FILE_EXT 0x3377
#endif

namespace nanolinux {
namespace overlayplane {

namespace {

constexpr const char* kFallbackRenderNode = "/dev/dri/renderD128";

bool hasExtension(const char* list, const char* name) {
    if (list == nullptr || name == nullptr) return false;
    const size_t n = strlen(name);
    for (const char* p = list; (p = strstr(p, name)) != nullptr; p += n)
        if ((p == list || p[-1] == ' ') && (p[n] == '\0' || p[n] == ' ')) return true;
    return false;
}

const char* const kVertexShader =
    "attribute vec2 aPos;\n"
    "varying vec2 vCanvas;\n"
    "varying vec2 vTarget;\n"
    "void main() {\n"
    "    vTarget = aPos * 0.5 + 0.5;\n"
    "    vCanvas = vec2(vTarget.x, 1.0 - vTarget.y);\n"
    "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "}\n";

// uMode: 0 premultiplied (as drawn), 1 straight, 2 opaque over the frozen frame (black without one).
// The positions are highp: the textures are LINEAR and the copy is one texel to one pixel, and a 16-bit
// position (all mediump promises) can lie an eighth of a texel off at 640 wide and almost half a texel at
// 1920, which mixes neighbouring pixels (linux/tests/test_menu_copies.py). The colours stay mediump.
const char* const kFragmentShader =
    "precision mediump float;\n"
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "varying highp vec2 vCanvas;\n"
    "varying highp vec2 vTarget;\n"
    "#else\n"
    "varying vec2 vCanvas;\n"
    "varying vec2 vTarget;\n"
    "#endif\n"
    "uniform sampler2D uCanvas;\n"
    "uniform sampler2D uFrozen;\n"
    "uniform float uMode;\n"
    "uniform float uHasFrozen;\n"
    "void main() {\n"
    "    vec4 c = texture2D(uCanvas, vCanvas);\n"
    "    if (uMode > 1.5) {\n"
    "        vec3 under = uHasFrozen > 0.5 ? texture2D(uFrozen, vTarget).rgb : vec3(0.0);\n"
    "        gl_FragColor = vec4(c.rgb + under * (1.0 - c.a), 1.0);\n"
    "    } else if (uMode > 0.5) {\n"
    "        gl_FragColor = c.a > 0.0 ? vec4(clamp(c.rgb / c.a, 0.0, 1.0), c.a) : vec4(0.0);\n"
    "    } else {\n"
    "        gl_FragColor = c;\n"
    "    }\n"
    "}\n";

GLuint compile(GLenum type, const char* src) {
    const GLuint s = glCreateShader(type);
    if (s == 0) return 0;
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = GL_FALSE;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE) {
        char log[512] = {};
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        ALOGE("overlay: finish shader: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

// What finish() changes, put back afterwards.
struct Saved {
    GLint viewport[4] = {0, 0, 0, 0};
    GLint program = 0, activeTexture = GL_TEXTURE0, tex0 = 0, tex1 = 0, arrayBuffer = 0;
    GLboolean blend = GL_FALSE, scissor = GL_FALSE, depth = GL_FALSE, stencil = GL_FALSE, cull = GL_FALSE;
    GLboolean mask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLint attEnabled = 0, attSize = 4, attType = GL_FLOAT, attNormalized = 0, attStride = 0, attBuffer = 0;
    void* attPointer = nullptr;
};

void save(Saved* s) {
    glGetIntegerv(GL_VIEWPORT, s->viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &s->program);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &s->activeTexture);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &s->tex1);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &s->tex0);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s->arrayBuffer);
    s->blend = glIsEnabled(GL_BLEND);
    s->scissor = glIsEnabled(GL_SCISSOR_TEST);
    s->depth = glIsEnabled(GL_DEPTH_TEST);
    s->stencil = glIsEnabled(GL_STENCIL_TEST);
    s->cull = glIsEnabled(GL_CULL_FACE);
    glGetBooleanv(GL_COLOR_WRITEMASK, s->mask);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &s->attEnabled);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &s->attSize);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_TYPE, &s->attType);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &s->attNormalized);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &s->attStride);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &s->attBuffer);
    glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &s->attPointer);
}

void setEnabled(GLenum cap, GLboolean on) {
    if (on) glEnable(cap);
    else glDisable(cap);
}

void restore(const Saved& s) {
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(s.attBuffer));
    glVertexAttribPointer(0, s.attSize, static_cast<GLenum>(s.attType), s.attNormalized ? GL_TRUE : GL_FALSE,
                          s.attStride, s.attPointer);
    if (!s.attEnabled) glDisableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(s.arrayBuffer));
    glColorMask(s.mask[0], s.mask[1], s.mask[2], s.mask[3]);
    setEnabled(GL_BLEND, s.blend);
    setEnabled(GL_SCISSOR_TEST, s.scissor);
    setEnabled(GL_DEPTH_TEST, s.depth);
    setEnabled(GL_STENCIL_TEST, s.stencil);
    setEnabled(GL_CULL_FACE, s.cull);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(s.tex1));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(s.tex0));
    glActiveTexture(static_cast<GLenum>(s.activeTexture));
    glUseProgram(static_cast<GLuint>(s.program));
    glViewport(s.viewport[0], s.viewport[1], s.viewport[2], s.viewport[3]);
}

typedef EGLBoolean(EGLAPIENTRYP QueryDisplayAttribFn)(EGLDisplay dpy, EGLint attribute, intptr_t* value);
typedef const char*(EGLAPIENTRYP QueryDeviceStringFn)(void* device, EGLint name);

class EglGpu : public Gpu {
 public:
    EglGpu(EGLDisplay dpy, EGLContext ctx) : dpy_(dpy), ctx_(ctx) {
        createImage_ = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
        destroyImage_ = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
        imageTargetTexture_ = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
            eglGetProcAddress("glEGLImageTargetTexture2DOES"));
        createSync_ = reinterpret_cast<PFNEGLCREATESYNCKHRPROC>(eglGetProcAddress("eglCreateSyncKHR"));
        clientWait_ = reinterpret_cast<PFNEGLCLIENTWAITSYNCKHRPROC>(eglGetProcAddress("eglClientWaitSyncKHR"));
        destroySync_ = reinterpret_cast<PFNEGLDESTROYSYNCKHRPROC>(eglGetProcAddress("eglDestroySyncKHR"));
        const char* exts = eglQueryString(dpy_, EGL_EXTENSIONS);
        dmabuf_ = hasExtension(exts, "EGL_EXT_image_dma_buf_import");
        modifiers_ = hasExtension(exts, "EGL_EXT_image_dma_buf_import_modifiers");
        fences_ = hasExtension(exts, "EGL_KHR_fence_sync") && createSync_ && clientWait_ && destroySync_;
        if (!dmabuf_ || !createImage_ || !destroyImage_ || !imageTargetTexture_)
            ALOGE("overlay: EGL lacks dma-buf import (EGL_EXT_image_dma_buf_import, eglCreateImageKHR or "
                  "glEGLImageTargetTexture2DOES): no menu buffer can be drawn");
        if (!fences_) ALOGW("overlay: no EGL_KHR_fence_sync: each frame is finished before `frame` (glFinish)");
        (void)ctx_;
    }
    ~EglGpu() override { end(); }

    bool begin(int w, int h) override {
        if (canvas_.fbo != 0) return true;
        if (!buildProgram()) return false;
        GLint prevTex = 0, prevFbo = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        glGenTextures(1, &canvas_.tex);
        glBindTexture(GL_TEXTURE_2D, canvas_.tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glGenFramebuffers(1, &canvas_.fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, canvas_.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, canvas_.tex, 0);
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            ALOGE("overlay: the canvas framebuffer is incomplete (0x%x)", status);
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
            dropTex(&canvas_);
            return false;
        }
        canvas_.w = static_cast<uint32_t>(w);
        canvas_.h = static_cast<uint32_t>(h);
        glViewport(0, 0, w, h);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        return true;   // the canvas stays bound: Nano's frames go there
    }

    void bindCanvas() override {
        if (canvas_.fbo != 0) glBindFramebuffer(GL_FRAMEBUFFER, canvas_.fbo);
    }

    bool importTarget(int idx, int fd, const Layout& l) override {
        if (idx < 0 || idx >= kBufs) return false;
        dropTarget(idx);
        if (!importTex(fd, l, true, &targets_[idx])) return false;
        bindCanvas();
        return true;
    }

    void dropTarget(int idx) override {
        if (idx < 0 || idx >= kBufs) return;
        dropTex(&targets_[idx]);
        if (own_[idx] != nullptr) {
            gbm_bo_destroy(own_[idx]);
            own_[idx] = nullptr;
        }
    }

    bool allocTargets(int first, int n, uint32_t format, uint32_t w, uint32_t h, const std::vector<uint64_t>& mods,
                      std::vector<int>* fds, Layout* out) override {
        fds->clear();
        if (first < 0 || first + n > kBufs || mods.empty() || !openGbm()) return false;
        Layout common;
        bool ok = true;
        for (int i = 0; i < n && ok; i++) {
            const int idx = first + i;
            dropTarget(idx);
            gbm_bo* bo = gbm_bo_create_with_modifiers(gbm_, w, h, format, mods.data(), static_cast<unsigned int>(mods.size()));
            if (bo == nullptr) {
                ALOGE("overlay: gbm_bo_create_with_modifiers(%ux%u, %zu modifiers): %s", w, h, mods.size(), strerror(errno));
                ok = false;
                break;
            }
            own_[idx] = bo;
            Layout l;
            l.format = format;
            l.modifier = gbm_bo_get_modifier(bo);
            l.w = w;
            l.h = h;
            l.pitch = gbm_bo_get_stride_for_plane(bo, 0);
            l.offset = gbm_bo_get_offset(bo, 0);
            if (gbm_bo_get_plane_count(bo) != 1 || l.offset != 0 || (i > 0 && (l.modifier != common.modifier ||
                                                                              l.pitch != common.pitch))) {
                ALOGE("overlay: Nano's AFBC buffer %d has %d planes, offset %u, or another layout", idx,
                      gbm_bo_get_plane_count(bo), l.offset);
                ok = false;
                break;
            }
            common = l;
            const int fd = gbm_bo_get_fd(bo);
            if (fd < 0) {
                ok = false;
                break;
            }
            fds->push_back(fd);
            ok = importTex(fd, l, true, &targets_[idx]);
        }
        if (!ok) {
            for (int fd : *fds) close(fd);
            fds->clear();
            for (int i = 0; i < n; i++) dropTarget(first + i);
            bindCanvas();
            return false;
        }
        *out = common;
        bindCanvas();
        ALOGI("overlay: Nano's own buffers %d..%d, %ux%u, modifier 0x%llx, pitch %u", first, first + n - 1, w, h,
              static_cast<unsigned long long>(common.modifier), common.pitch);
        return true;
    }

    bool importFrozen(int fd, const Layout& l) override {
        dropFrozen();
        const bool ok = importTex(fd, l, false, &frozen_);
        bindCanvas();
        return ok;
    }

    void dropFrozen() override { dropTex(&frozen_); }

    bool finish(int idx, Alpha form) override {
        if (idx < 0 || idx >= kBufs || targets_[idx].fbo == 0 || canvas_.fbo == 0 || program_ == 0) return false;
        while (glGetError() != GL_NO_ERROR) {
        }
        Saved s;
        save(&s);
        glBindFramebuffer(GL_FRAMEBUFFER, targets_[idx].fbo);
        glViewport(0, 0, static_cast<GLsizei>(targets_[idx].w), static_cast<GLsizei>(targets_[idx].h));
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glUseProgram(program_);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, frozen_.tex != 0 ? frozen_.tex : canvas_.tex);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, canvas_.tex);
        glUniform1i(locCanvas_, 0);
        glUniform1i(locFrozen_, 1);
        glUniform1f(locMode_, form == Alpha::Opaque ? 2.0f : (form == Alpha::Straight ? 1.0f : 0.0f));
        glUniform1f(locHasFrozen_, frozen_.tex != 0 ? 1.0f : 0.0f);
        static const GLfloat kQuad[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kQuad);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        const GLenum err = glGetError();
        restore(s);
        glBindFramebuffer(GL_FRAMEBUFFER, canvas_.fbo);
        if (err != GL_NO_ERROR) {
            ALOGW("overlay: drawing menu buffer %d failed (gl 0x%x)", idx, err);
            return false;
        }
        return true;
    }

    void* fence() override {
        if (fences_) {
            const EGLSyncKHR sync = createSync_(dpy_, EGL_SYNC_FENCE_KHR, nullptr);
            glFlush();   // the link thread waits without flushing: the commands must be on their way
            if (sync != EGL_NO_SYNC_KHR) return sync;
        }
        glFinish();
        return nullptr;
    }

    int waitFence(void* f, int timeoutMs) override {
        if (f == nullptr || !fences_) return 1;
        const EGLint r = clientWait_(dpy_, static_cast<EGLSyncKHR>(f), 0,
                                     static_cast<EGLTimeKHR>(timeoutMs) * 1000000ULL);
        if (r == EGL_CONDITION_SATISFIED_KHR) return 1;
        if (r == EGL_TIMEOUT_EXPIRED_KHR) return 0;
        return -1;
    }

    void dropFence(void* f) override {
        if (f != nullptr && fences_) destroySync_(dpy_, static_cast<EGLSyncKHR>(f));
    }

    void end() override {
        for (int i = 0; i < kBufs; i++) dropTarget(i);
        dropFrozen();
        if (canvas_.fbo != 0) {
            GLint bound = 0;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
            if (static_cast<GLuint>(bound) == canvas_.fbo) glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
        dropTex(&canvas_);
        if (program_ != 0) glDeleteProgram(program_);
        program_ = 0;
        if (gbm_ != nullptr) gbm_device_destroy(gbm_);
        gbm_ = nullptr;
        if (renderFd_ >= 0) close(renderFd_);
        renderFd_ = -1;
    }

 private:
    struct Tex {
        EGLImageKHR image = EGL_NO_IMAGE_KHR;
        GLuint tex = 0;
        GLuint fbo = 0;
        uint32_t w = 0, h = 0;
    };

    bool buildProgram() {
        if (program_ != 0) return true;
        const GLuint vs = compile(GL_VERTEX_SHADER, kVertexShader);
        const GLuint fs = compile(GL_FRAGMENT_SHADER, kFragmentShader);
        if (vs == 0 || fs == 0) {
            if (vs) glDeleteShader(vs);
            if (fs) glDeleteShader(fs);
            return false;
        }
        const GLuint p = glCreateProgram();
        glAttachShader(p, vs);
        glAttachShader(p, fs);
        glBindAttribLocation(p, 0, "aPos");
        glLinkProgram(p);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok = GL_FALSE;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (ok != GL_TRUE) {
            ALOGE("overlay: the finish program does not link");
            glDeleteProgram(p);
            return false;
        }
        program_ = p;
        locCanvas_ = glGetUniformLocation(p, "uCanvas");
        locFrozen_ = glGetUniformLocation(p, "uFrozen");
        locMode_ = glGetUniformLocation(p, "uMode");
        locHasFrozen_ = glGetUniformLocation(p, "uHasFrozen");
        return true;
    }

    // A dma-buf as an EGL image bound to a texture, and a framebuffer on it when `fbo`.
    bool importTex(int fd, const Layout& l, bool fbo, Tex* t) {
        if (fd < 0 || !dmabuf_ || !createImage_ || !imageTargetTexture_) return false;
        std::vector<EGLint> attrs = {
            EGL_WIDTH, static_cast<EGLint>(l.w),
            EGL_HEIGHT, static_cast<EGLint>(l.h),
            EGL_LINUX_DRM_FOURCC_EXT, static_cast<EGLint>(l.format),
            EGL_DMA_BUF_PLANE0_FD_EXT, fd,
            EGL_DMA_BUF_PLANE0_OFFSET_EXT, static_cast<EGLint>(l.offset),
            EGL_DMA_BUF_PLANE0_PITCH_EXT, static_cast<EGLint>(l.pitch),
        };
#ifdef EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT
        if (l.modifier != DRM_FORMAT_MOD_INVALID && l.modifier != DRM_FORMAT_MOD_LINEAR) {
            if (!modifiers_) {
                ALOGE("overlay: a buffer with modifier 0x%llx, and EGL has no EGL_EXT_image_dma_buf_import_modifiers",
                      static_cast<unsigned long long>(l.modifier));
                return false;
            }
            attrs.push_back(EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT);
            attrs.push_back(static_cast<EGLint>(l.modifier & 0xffffffffu));
            attrs.push_back(EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT);
            attrs.push_back(static_cast<EGLint>(l.modifier >> 32));
        }
#endif
        attrs.push_back(EGL_NONE);
        const EGLImageKHR image =
            createImage_(dpy_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, static_cast<EGLClientBuffer>(nullptr), attrs.data());
        if (image == EGL_NO_IMAGE_KHR) {
            ALOGE("overlay: eglCreateImageKHR(dma-buf %ux%u 0x%08x) failed: 0x%x", l.w, l.h, l.format, eglGetError());
            return false;
        }
        GLint prevTex = 0, prevFbo = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        while (glGetError() != GL_NO_ERROR) {
        }
        GLuint tex = 0, fb = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        imageTargetTexture_(GL_TEXTURE_2D, static_cast<GLeglImageOES>(image));
        GLenum err = glGetError();
        GLenum status = GL_FRAMEBUFFER_COMPLETE;
        if (err == GL_NO_ERROR && fbo) {
            glGenFramebuffers(1, &fb);
            glBindFramebuffer(GL_FRAMEBUFFER, fb);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
            status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        }
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
        if (err != GL_NO_ERROR || status != GL_FRAMEBUFFER_COMPLETE) {
            ALOGE("overlay: a texture%s on the dma-buf failed (gl 0x%x, framebuffer 0x%x)", fbo ? " and framebuffer" : "",
                  err, status);
            if (fb != 0) glDeleteFramebuffers(1, &fb);
            glDeleteTextures(1, &tex);
            destroyImage_(dpy_, image);
            return false;
        }
        t->image = image;
        t->tex = tex;
        t->fbo = fb;
        t->w = l.w;
        t->h = l.h;
        return true;
    }

    void dropTex(Tex* t) {
        if (t->fbo != 0) glDeleteFramebuffers(1, &t->fbo);
        if (t->tex != 0) glDeleteTextures(1, &t->tex);
        if (t->image != EGL_NO_IMAGE_KHR && destroyImage_) destroyImage_(dpy_, t->image);
        *t = Tex();
    }

    // GBM on the render node EGL draws with (EGL_EXT_device_drm_render_node), for `alloc`: a render
    // node, never the card, which is the game's (overlay.md 2A.6).
    bool openGbm() {
        if (gbm_ != nullptr) return true;
        std::string node = kFallbackRenderNode;
        auto queryDisplay = reinterpret_cast<QueryDisplayAttribFn>(eglGetProcAddress("eglQueryDisplayAttribEXT"));
        auto queryDevice = reinterpret_cast<QueryDeviceStringFn>(eglGetProcAddress("eglQueryDeviceStringEXT"));
        intptr_t device = 0;
        if (queryDisplay != nullptr && queryDevice != nullptr && queryDisplay(dpy_, EGL_DEVICE_EXT, &device) == EGL_TRUE &&
            device != 0) {
            const char* file = queryDevice(reinterpret_cast<void*>(device), EGL_DRM_RENDER_NODE_FILE_EXT);
            if (file != nullptr && *file) node = file;
        }
        renderFd_ = open(node.c_str(), O_RDWR | O_CLOEXEC);
        if (renderFd_ < 0) {
            ALOGE("overlay: %s: %s", node.c_str(), strerror(errno));
            return false;
        }
        gbm_ = gbm_create_device(renderFd_);
        if (gbm_ == nullptr) {
            ALOGE("overlay: gbm_create_device(%s) failed", node.c_str());
            close(renderFd_);
            renderFd_ = -1;
            return false;
        }
        ALOGI("overlay: GBM on %s (%s) for Nano's own menu buffers", node.c_str(), gbm_device_get_backend_name(gbm_));
        return true;
    }

    EGLDisplay dpy_;
    EGLContext ctx_;
    PFNEGLCREATEIMAGEKHRPROC createImage_ = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC destroyImage_ = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC imageTargetTexture_ = nullptr;
    PFNEGLCREATESYNCKHRPROC createSync_ = nullptr;
    PFNEGLCLIENTWAITSYNCKHRPROC clientWait_ = nullptr;
    PFNEGLDESTROYSYNCKHRPROC destroySync_ = nullptr;
    bool dmabuf_ = false, modifiers_ = false, fences_ = false;

    Tex canvas_;
    Tex targets_[kBufs];
    Tex frozen_;
    gbm_bo* own_[kBufs] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    GLuint program_ = 0;
    GLint locCanvas_ = -1, locFrozen_ = -1, locMode_ = -1, locHasFrozen_ = -1;
    int renderFd_ = -1;
    gbm_device* gbm_ = nullptr;
};

}  // namespace

std::unique_ptr<Gpu> createEglGpu(void* eglDisplay, void* eglContext) {
    if (eglDisplay == nullptr) return nullptr;
    return std::unique_ptr<Gpu>(new EglGpu(static_cast<EGLDisplay>(eglDisplay), static_cast<EGLContext>(eglContext)));
}

}  // namespace overlayplane
}  // namespace nanolinux
