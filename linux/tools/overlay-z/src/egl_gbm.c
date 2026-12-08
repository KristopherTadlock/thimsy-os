/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * GLES on GBM for the overlay test programs (egl_gbm.h).
 */
#define _GNU_SOURCE
#include "egl_gbm.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static EGLDisplay gbm_display(struct gbm_device* gbm) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC get =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (get) return get(EGL_PLATFORM_GBM_KHR, gbm, NULL);
    return eglGetDisplay((EGLNativeDisplayType)gbm);
}

static int has_ext(EGLDisplay dpy, const char* name) {
    const char* all = eglQueryString(dpy, EGL_EXTENSIONS);
    size_t n = strlen(name);
    const char* p = all;
    while (p && (p = strstr(p, name)) != NULL) {
        if ((p == all || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0)) return 1;
        p += n;
    }
    return 0;
}

/* A config whose native visual is FOURCC (GBM matches configs to formats that way); with
 * SURFACE_BIT 0, any ES 2 config. */
static int pick_config(EGLDisplay dpy, uint32_t fourcc, EGLint surface_bit, EGLConfig* out) {
    EGLint attrs[] = {EGL_SURFACE_TYPE, surface_bit, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                      EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                      EGL_ALPHA_SIZE, fourcc == GBM_FORMAT_ARGB8888 ? 8 : 0, EGL_NONE};
    EGLint n = 0, i;
    EGLConfig* configs;
    int found = 0;
    if (!eglChooseConfig(dpy, attrs, NULL, 0, &n) || n <= 0) return 0;
    configs = calloc((size_t)n, sizeof(EGLConfig));
    if (!configs) return 0;
    if (eglChooseConfig(dpy, attrs, configs, n, &n)) {
        for (i = 0; i < n && !found; i++) {
            EGLint id = 0;
            if (!surface_bit) {
                *out = configs[i];
                found = 1;
            } else if (eglGetConfigAttrib(dpy, configs[i], EGL_NATIVE_VISUAL_ID, &id) && (uint32_t)id == fourcc) {
                *out = configs[i];
                found = 1;
            }
        }
    }
    free(configs);
    return found;
}

static int make_context(ovz_egl* e, char* err, size_t err_len) {
    static const EGLint ctx_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLint major = 0, minor = 0;
    if (e->dpy == EGL_NO_DISPLAY || !eglInitialize(e->dpy, &major, &minor)) {
        snprintf(err, err_len, "eglInitialize failed (0x%x)", eglGetError());
        return -1;
    }
    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        snprintf(err, err_len, "eglBindAPI(GLES) failed (0x%x)", eglGetError());
        return -1;
    }
    e->ctx = eglCreateContext(e->dpy, e->cfg, EGL_NO_CONTEXT, ctx_attrs);
    if (e->ctx == EGL_NO_CONTEXT) {
        snprintf(err, err_len, "eglCreateContext failed (0x%x)", eglGetError());
        return -1;
    }
    return 0;
}

int ovz_egl_window(ovz_egl* e, int drm_fd, uint32_t w, uint32_t h, uint32_t fourcc, const uint64_t* mods,
                   unsigned nmods, char* err, size_t err_len) {
    EGLint major = 0, minor = 0;
    memset(e, 0, sizeof(*e));
    e->dpy = EGL_NO_DISPLAY;
    e->ctx = EGL_NO_CONTEXT;
    e->es = EGL_NO_SURFACE;
    e->own_fd = -1;
    e->w = w;
    e->h = h;
    e->fourcc = fourcc;
    e->gbm = gbm_create_device(drm_fd);
    if (!e->gbm) {
        snprintf(err, err_len, "gbm_create_device failed");
        return -1;
    }
    e->dpy = gbm_display(e->gbm);
    if (e->dpy == EGL_NO_DISPLAY || !eglInitialize(e->dpy, &major, &minor)) {
        snprintf(err, err_len, "no EGL display on GBM (0x%x)", eglGetError());
        goto fail;
    }
    if (!pick_config(e->dpy, fourcc, EGL_WINDOW_BIT, &e->cfg)) {
        snprintf(err, err_len, "no EGL config for this format");
        goto fail;
    }
    if (make_context(e, err, err_len) != 0) goto fail;
    if (mods && nmods > 0) {
        e->surf = gbm_surface_create_with_modifiers(e->gbm, w, h, fourcc, mods, nmods);
    } else {
        e->surf = gbm_surface_create(e->gbm, w, h, fourcc, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    }
    if (!e->surf) {
        snprintf(err, err_len, "gbm_surface_create%s failed: %s", mods && nmods ? "_with_modifiers" : "",
                 strerror(errno));
        goto fail;
    }
    e->es = eglCreateWindowSurface(e->dpy, e->cfg, (EGLNativeWindowType)e->surf, NULL);
    if (e->es == EGL_NO_SURFACE) {
        snprintf(err, err_len, "eglCreateWindowSurface failed (0x%x)", eglGetError());
        goto fail;
    }
    if (!eglMakeCurrent(e->dpy, e->es, e->es, e->ctx)) {
        snprintf(err, err_len, "eglMakeCurrent failed (0x%x)", eglGetError());
        goto fail;
    }
    return 0;
fail:
    ovz_egl_close(e);
    return -1;
}

int ovz_egl_surfaceless(ovz_egl* e, const char* render_node, char* err, size_t err_len) {
    const char* path = render_node ? render_node : "/dev/dri/renderD128";
    memset(e, 0, sizeof(*e));
    e->dpy = EGL_NO_DISPLAY;
    e->ctx = EGL_NO_CONTEXT;
    e->es = EGL_NO_SURFACE;
    e->own_fd = open(path, O_RDWR | O_CLOEXEC);
    if (e->own_fd < 0) {
        snprintf(err, err_len, "%s: %s", path, strerror(errno));
        return -1;
    }
    e->gbm = gbm_create_device(e->own_fd);
    if (!e->gbm) {
        snprintf(err, err_len, "gbm_create_device(%s) failed", path);
        goto fail;
    }
    e->dpy = gbm_display(e->gbm);
    {
        EGLint major = 0, minor = 0;
        if (e->dpy == EGL_NO_DISPLAY || !eglInitialize(e->dpy, &major, &minor)) {
            snprintf(err, err_len, "no EGL display on %s (0x%x)", path, eglGetError());
            goto fail;
        }
    }
    if (!has_ext(e->dpy, "EGL_KHR_surfaceless_context") || !has_ext(e->dpy, "EGL_EXT_image_dma_buf_import")) {
        snprintf(err, err_len, "%s: EGL lacks EGL_KHR_surfaceless_context or EGL_EXT_image_dma_buf_import", path);
        goto fail;
    }
    if (!pick_config(e->dpy, GBM_FORMAT_ARGB8888, 0, &e->cfg)) {
        snprintf(err, err_len, "no EGL config on %s", path);
        goto fail;
    }
    if (make_context(e, err, err_len) != 0) goto fail;
    if (!eglMakeCurrent(e->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, e->ctx)) {
        snprintf(err, err_len, "eglMakeCurrent (surfaceless) failed (0x%x)", eglGetError());
        goto fail;
    }
    return 0;
fail:
    ovz_egl_close(e);
    return -1;
}

void ovz_egl_close(ovz_egl* e) {
    if (e->dpy != EGL_NO_DISPLAY) {
        eglMakeCurrent(e->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (e->es != EGL_NO_SURFACE) eglDestroySurface(e->dpy, e->es);
        if (e->ctx != EGL_NO_CONTEXT) eglDestroyContext(e->dpy, e->ctx);
        eglTerminate(e->dpy);
    }
    if (e->surf) gbm_surface_destroy(e->surf);
    if (e->gbm) gbm_device_destroy(e->gbm);
    if (e->own_fd >= 0) close(e->own_fd);
    memset(e, 0, sizeof(*e));
    e->dpy = EGL_NO_DISPLAY;
    e->ctx = EGL_NO_CONTEXT;
    e->es = EGL_NO_SURFACE;
    e->own_fd = -1;
}

static void clear_to(uint32_t argb) {
    glClearColor((GLfloat)((argb >> 16) & 0xff) / 255.0f, (GLfloat)((argb >> 8) & 0xff) / 255.0f,
                 (GLfloat)(argb & 0xff) / 255.0f, (GLfloat)(argb >> 24) / 255.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

void ovz_gl_paint(const ovz_rect* rects, int n, uint32_t w, uint32_t h, int flip_y, uint32_t clear_argb) {
    int i;
    glViewport(0, 0, (GLsizei)w, (GLsizei)h);
    glDisable(GL_SCISSOR_TEST);
    clear_to(clear_argb);
    glEnable(GL_SCISSOR_TEST);
    for (i = 0; i < n; i++) {
        int x = rects[i].x, y = rects[i].y, rw = rects[i].w, rh = rects[i].h;
        if (x < 0) {
            rw += x;
            x = 0;
        }
        if (y < 0) {
            rh += y;
            y = 0;
        }
        if (rw <= 0 || rh <= 0) continue;
        glScissor(x, flip_y ? (GLint)h - (y + rh) : y, rw, rh);
        clear_to(rects[i].argb);
    }
    glDisable(GL_SCISSOR_TEST);
}

typedef struct {
    int fd;
    uint32_t fb_id;
} bo_fb;

static void bo_fb_destroy(struct gbm_bo* bo, void* data) {
    bo_fb* b = (bo_fb*)data;
    (void)bo;
    if (b) {
        if (b->fb_id) drmModeRmFB(b->fd, b->fb_id);
        free(b);
    }
}

int ovz_egl_present(ovz_egl* e, int drm_fd, struct gbm_bo** bo_out, uint32_t* fb_id, uint64_t* modifier) {
    struct gbm_bo* bo;
    bo_fb* b;
    uint32_t handles[4] = {0}, strides[4] = {0}, offsets[4] = {0};
    uint64_t mods[4] = {0};
    uint64_t mod;
    int planes, i, rc;
    if (!eglSwapBuffers(e->dpy, e->es)) return -1;
    bo = gbm_surface_lock_front_buffer(e->surf);
    if (!bo) return -1;
    mod = gbm_bo_get_modifier(bo);
    if (modifier) *modifier = mod;
    b = (bo_fb*)gbm_bo_get_user_data(bo);
    if (!b) {
        planes = gbm_bo_get_plane_count(bo);
        if (planes < 1 || planes > 4) planes = 1;
        for (i = 0; i < planes; i++) {
            handles[i] = gbm_bo_get_handle_for_plane(bo, i).u32;
            strides[i] = gbm_bo_get_stride_for_plane(bo, i);
            offsets[i] = gbm_bo_get_offset(bo, i);
            mods[i] = mod;
        }
        b = (bo_fb*)calloc(1, sizeof(*b));
        if (!b) {
            gbm_surface_release_buffer(e->surf, bo);
            return -1;
        }
        b->fd = drm_fd;
        if (mod != DRM_FORMAT_MOD_INVALID) {
            rc = drmModeAddFB2WithModifiers(drm_fd, e->w, e->h, e->fourcc, handles, strides, offsets, mods,
                                            &b->fb_id, DRM_MODE_FB_MODIFIERS);
        } else {
            rc = drmModeAddFB2(drm_fd, e->w, e->h, e->fourcc, handles, strides, offsets, &b->fb_id, 0);
        }
        if (rc != 0) {
            free(b);
            gbm_surface_release_buffer(e->surf, bo);
            return -1;
        }
        gbm_bo_set_user_data(bo, b, bo_fb_destroy);
    }
    *bo_out = bo;
    *fb_id = b->fb_id;
    return 0;
}

int ovz_egl_paint_dmabuf(ovz_egl* e, int prime_fd, uint32_t w, uint32_t h, uint32_t pitch, uint32_t fourcc,
                         const ovz_rect* rects, int n, char* err, size_t err_len) {
    PFNEGLCREATEIMAGEKHRPROC create_image = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    PFNEGLDESTROYIMAGEKHRPROC destroy_image = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC target =
        (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    EGLint attrs[] = {EGL_WIDTH, (EGLint)w, EGL_HEIGHT, (EGLint)h, EGL_LINUX_DRM_FOURCC_EXT, (EGLint)fourcc,
                      EGL_DMA_BUF_PLANE0_FD_EXT, prime_fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
                      EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)pitch, EGL_NONE};
    EGLImageKHR img;
    GLuint tex = 0, fbo = 0;
    GLenum status;
    int rc = -1;
    if (!create_image || !destroy_image || !target) {
        snprintf(err, err_len, "no eglCreateImageKHR or glEGLImageTargetTexture2DOES");
        return -1;
    }
    img = create_image(e->dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, (EGLClientBuffer)NULL, attrs);
    if (img == EGL_NO_IMAGE_KHR) {
        snprintf(err, err_len, "the render node refuses the dumb buffer's dma-buf (0x%x)", eglGetError());
        return -1;
    }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    target(GL_TEXTURE_2D, (GLeglImageOES)img);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        snprintf(err, err_len, "the imported buffer is no render target (0x%x)", status);
    } else {
        ovz_gl_paint(rects, n, w, h, 0, 0x00000000u);
        glFinish();
        rc = glGetError() == GL_NO_ERROR ? 0 : -1;
        if (rc != 0) snprintf(err, err_len, "GL error while painting the imported buffer");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    destroy_image(e->dpy, img);
    return rc;
}
