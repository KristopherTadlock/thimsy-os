/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * GLES on GBM for the overlay test programs: a window surface on the KMS device (the game's GL
 * path, and AFBC buffers that Panfrost renders, Z1), and a surfaceless context on the render node
 * that draws into dumb buffers made on the KMS fd (Z1's last item: Nano's EGL on the render node).
 * Pictures are painted as rectangles (glScissor and glClear), so no shader is compiled.
 */
#ifndef THIMSY_OVZ_EGL_GBM_H
#define THIMSY_OVZ_EGL_GBM_H

#include <stddef.h>
#include <stdint.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <gbm.h>

#include "ovz_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    struct gbm_device* gbm;
    struct gbm_surface* surf; /* NULL for the surfaceless context */
    EGLDisplay dpy;
    EGLConfig cfg;
    EGLContext ctx;
    EGLSurface es;
    uint32_t w, h, fourcc;
    int own_fd;               /* the render node this opened (surfaceless), else -1 */
} ovz_egl;

/* A GLES 2 window surface of W x H, FOURCC (GBM_FORMAT_XRGB8888 or _ARGB8888), on DRM_FD's GBM
 * device. With MODS (NMODS > 0) the surface is made with those modifiers (AFBC); else for scanout
 * with the driver's choice. Returns 0, or -1 with ERR. */
int ovz_egl_window(ovz_egl* e, int drm_fd, uint32_t w, uint32_t h, uint32_t fourcc, const uint64_t* mods,
                   unsigned nmods, char* err, size_t err_len);
/* A surfaceless GLES 2 context on RENDER_NODE (NULL: /dev/dri/renderD128). */
int ovz_egl_surfaceless(ovz_egl* e, const char* render_node, char* err, size_t err_len);
void ovz_egl_close(ovz_egl* e);

/* Paints RECTS, in order, after clearing to CLEAR_ARGB. The rectangles' y runs down from the
 * picture's top; FLIP_Y says GL's y runs up in this target (a window surface: yes; an FBO on an
 * imported buffer: no, its row 0 is GL's y 0). Colours go into the buffer as given (already
 * premultiplied or not). */
void ovz_gl_paint(const ovz_rect* rects, int n, uint32_t w, uint32_t h, int flip_y, uint32_t clear_argb);

/* Swaps, locks the front buffer and gives its framebuffer on DRM_FD (made once per buffer and kept
 * with it). MODIFIER gets the buffer's modifier. Release the BO with gbm_surface_release_buffer
 * once the display no longer shows it. Returns 0, or -1. */
int ovz_egl_present(ovz_egl* e, int drm_fd, struct gbm_bo** bo, uint32_t* fb_id, uint64_t* modifier);

/* Draws RECTS into a dumb buffer's dma-buf (PRIME_FD, W x H, PITCH, FOURCC) through the
 * surfaceless context: imported as an EGLImage, bound to an FBO, painted, glFinish. Returns 0, or
 * -1 with ERR. */
int ovz_egl_paint_dmabuf(ovz_egl* e, int prime_fd, uint32_t w, uint32_t h, uint32_t pitch, uint32_t fourcc,
                         const ovz_rect* rects, int n, char* err, size_t err_len);

#ifdef __cplusplus
}
#endif

#endif
