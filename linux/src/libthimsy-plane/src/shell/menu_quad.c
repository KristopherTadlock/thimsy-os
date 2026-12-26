/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Path (c) (docs/linux/overlay.md 2A.4 c): for a game running with the pause gate off on a family
 * whose plane was refused (or S922X), the menu is one blended quad drawn into the game's last pass.
 *
 * At the game's eglSwapBuffers, in the game's own GLES context: the current menu buffer, imported
 * once as an EGLImage on the game's display, is drawn over framebuffer 0 with premultiplied
 * blending (ONE, ONE_MINUS_SRC_ALPHA; the `path c` line tells Nano to render premultiplied), and
 * every piece of GL state the draw touches is read before and put back after, as MangoHud does.
 * It runs after path S2's shader, so the menu stays unshaded (2A.7). While the flip shows a buffer of
 * the hook's own instead (S1's, or the turned copy's), the quad is drawn into that one, in the hook's
 * own context, after the last pass (tp_menu_quad_ring_locked): neither shaded nor turned with the game,
 * since Nano's buffer is the panel's way round already. Cost: one quad per game frame, only while shown.
 */
#define _GNU_SOURCE

#include <fcntl.h> /* O_CLOEXEC, which xf86drm.h's DRM_CLOEXEC names */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <drm_fourcc.h>

#include "shell/hook.h"

#define QUAD_CTX 2 /* the game's context and the hook's frame context */

typedef struct {
    EGLContext ctx;
    GLuint prog, vbo;
    GLint loc_tex, loc_flip;
    int es3;
    GLuint tex[TP_MENU_BUFS];
    uint32_t tex_gen[TP_MENU_BUFS]; /* the buffer generation the texture holds, +1; 0 for none */
} quad_ctx;

static quad_ctx s_ctx[QUAD_CTX];
static int s_ctx_next;
static int s_warned_api;
/* Whether the last flip under the menu showed a buffer of the hook's own (known: there was one since the
 * menu came up), and whether the quad is in the game's frame since its last swap. */
static int s_flip_known, s_flip_owns, s_in_frame;

static PFNEGLCREATEIMAGEKHRPROC p_create_image;
static PFNEGLDESTROYIMAGEKHRPROC p_destroy_image;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC p_image_target_tex;

static int entry_points(void) {
    if (p_create_image && p_destroy_image && p_image_target_tex) return 1;
    p_create_image = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    p_destroy_image = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    p_image_target_tex = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    return p_create_image && p_destroy_image && p_image_target_tex;
}

/* ---- The menu buffers as EGLImages ------------------------------------------------------------ */

void tp_menu_quad_drop_locked(int idx) {
    tp_menu_buf* b;
    if (idx < 0 || idx >= TP_MENU_BUFS) return;
    b = &tp_g.mk.bufs[idx];
    if (b->image != EGL_NO_IMAGE_KHR && p_destroy_image) p_destroy_image(b->image_dpy, b->image);
    b->image = EGL_NO_IMAGE_KHR;
}

void tp_menu_quad_forget_locked(void) {
    int i;
    for (i = 0; i < TP_MENU_BUFS; i++) tp_menu_quad_drop_locked(i);
    memset(s_ctx, 0, sizeof(s_ctx)); /* the GL names went with the contexts */
    s_ctx_next = 0;
    s_flip_known = s_flip_owns = s_in_frame = 0;
}

void tp_menu_quad_context_gone_locked(EGLContext ctx) {
    int i;
    for (i = 0; i < QUAD_CTX; i++)
        if (s_ctx[i].ctx == ctx) memset(&s_ctx[i], 0, sizeof(s_ctx[i]));
}

static EGLImageKHR image_of(EGLDisplay dpy, int idx) {
    tp_menu_buf* b = &tp_g.mk.bufs[idx];
    EGLint a[32];
    int n = 0, fd = -1;
    if (b->image != EGL_NO_IMAGE_KHR && b->image_dpy == dpy) return b->image;
    tp_menu_quad_drop_locked(idx); /* the hook's own display (hook.h's gl_dpy) and the game's are two */
    if (b->handle == 0 || tp_g.drm_fd < 0 || !entry_points()) return EGL_NO_IMAGE_KHR;
    if (drmPrimeHandleToFD(tp_g.drm_fd, b->handle, DRM_CLOEXEC, &fd) != 0) return EGL_NO_IMAGE_KHR;
    a[n++] = EGL_WIDTH;
    a[n++] = (EGLint)b->w;
    a[n++] = EGL_HEIGHT;
    a[n++] = (EGLint)b->h;
    a[n++] = EGL_LINUX_DRM_FOURCC_EXT;
    a[n++] = (EGLint)b->format;
    a[n++] = EGL_DMA_BUF_PLANE0_FD_EXT;
    a[n++] = fd;
    a[n++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT;
    a[n++] = 0;
    a[n++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;
    a[n++] = (EGLint)b->pitch;
    if (b->modifier != DRM_FORMAT_MOD_LINEAR) { /* Nano's AFBC set */
        a[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT;
        a[n++] = (EGLint)(b->modifier & 0xffffffffu);
        a[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT;
        a[n++] = (EGLint)(b->modifier >> 32);
    }
    a[n++] = EGL_NONE;
    b->image = p_create_image(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, (EGLClientBuffer)NULL, a);
    b->image_dpy = dpy;
    close(fd);
    return b->image;
}

/* ---- GL state, read and put back -------------------------------------------------------------- */

typedef struct {
    int es3;
    GLint program, array_buffer, active_texture, tex2d, fb, vao, sampler;
    GLint viewport[4];
    GLboolean blend, scissor, depth, stencil, cull, discard;
    GLint src_rgb, dst_rgb, src_a, dst_a, eq_rgb, eq_a;
    GLboolean color_mask[4];
    GLint a0_enabled, a0_size, a0_type, a0_norm, a0_stride, a0_buffer, a0_divisor, a0_integer;
    void* a0_ptr;
} quad_saved;

static void gl_save(quad_saved* s, int es3) {
    memset(s, 0, sizeof(*s));
    s->es3 = es3;
    glGetIntegerv(GL_CURRENT_PROGRAM, &s->program);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s->array_buffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &s->active_texture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &s->tex2d);
    if (es3) {
        glGetIntegerv(GL_SAMPLER_BINDING, &s->sampler);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s->fb);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s->vao);
        s->discard = glIsEnabled(GL_RASTERIZER_DISCARD);
        glBindVertexArray(0); /* the quad uses the default vertex array: its attribute 0 is read below */
    } else {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &s->fb);
    }
    glGetIntegerv(GL_VIEWPORT, s->viewport);
    s->blend = glIsEnabled(GL_BLEND);
    s->scissor = glIsEnabled(GL_SCISSOR_TEST);
    s->depth = glIsEnabled(GL_DEPTH_TEST);
    s->stencil = glIsEnabled(GL_STENCIL_TEST);
    s->cull = glIsEnabled(GL_CULL_FACE);
    glGetIntegerv(GL_BLEND_SRC_RGB, &s->src_rgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &s->dst_rgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &s->src_a);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &s->dst_a);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &s->eq_rgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &s->eq_a);
    glGetBooleanv(GL_COLOR_WRITEMASK, s->color_mask);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &s->a0_enabled);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &s->a0_size);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_TYPE, &s->a0_type);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &s->a0_norm);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &s->a0_stride);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &s->a0_buffer);
    if (es3) {
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &s->a0_divisor);
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &s->a0_integer);
    }
    glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &s->a0_ptr);
}

static void set_cap(GLenum cap, GLboolean on) {
    if (on)
        glEnable(cap);
    else
        glDisable(cap);
}

static void gl_restore(const quad_saved* s) {
    /* Attribute 0 of the default vertex array, as it was. */
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)s->a0_buffer);
    if (s->a0_size > 0) {
        if (s->es3 && s->a0_integer)
            glVertexAttribIPointer(0, s->a0_size, (GLenum)s->a0_type, s->a0_stride, s->a0_ptr);
        else
            glVertexAttribPointer(0, s->a0_size, (GLenum)s->a0_type, (GLboolean)s->a0_norm, s->a0_stride, s->a0_ptr);
    }
    if (s->es3) glVertexAttribDivisor(0, (GLuint)s->a0_divisor);
    if (s->a0_enabled)
        glEnableVertexAttribArray(0);
    else
        glDisableVertexAttribArray(0);
    if (s->es3) {
        glBindVertexArray((GLuint)s->vao);
        glBindSampler(0, (GLuint)s->sampler);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)s->fb);
        set_cap(GL_RASTERIZER_DISCARD, s->discard);
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)s->fb);
    }
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)s->array_buffer);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)s->tex2d);
    glActiveTexture((GLenum)s->active_texture);
    glUseProgram((GLuint)s->program);
    glViewport(s->viewport[0], s->viewport[1], s->viewport[2], s->viewport[3]);
    set_cap(GL_BLEND, s->blend);
    set_cap(GL_SCISSOR_TEST, s->scissor);
    set_cap(GL_DEPTH_TEST, s->depth);
    set_cap(GL_STENCIL_TEST, s->stencil);
    set_cap(GL_CULL_FACE, s->cull);
    glBlendFuncSeparate((GLenum)s->src_rgb, (GLenum)s->dst_rgb, (GLenum)s->src_a, (GLenum)s->dst_a);
    glBlendEquationSeparate((GLenum)s->eq_rgb, (GLenum)s->eq_a);
    glColorMask(s->color_mask[0], s->color_mask[1], s->color_mask[2], s->color_mask[3]);
}

/* ---- The program, per context ----------------------------------------------------------------- */

static const char* const kVert =
    "attribute vec2 aPos;\n"
    "uniform float uFlip;\n"
    "varying vec2 vUv;\n"
    "void main() {\n"
    "    vUv = vec2(aPos.x * 0.5 + 0.5, mix(0.5 + aPos.y * 0.5, 0.5 - aPos.y * 0.5, uFlip));\n"
    "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "}\n";

/* The position is highp: a 16-bit one, all mediump promises, blurs a one-to-one copy through a LINEAR
 * texture (linux/tests/test_menu_copies.py). */
static const char* const kFrag =
    "precision mediump float;\n"
    "uniform sampler2D uTex;\n"
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "varying highp vec2 vUv;\n"
    "#else\n"
    "varying vec2 vUv;\n"
    "#endif\n"
    "void main() { gl_FragColor = texture2D(uTex, vUv); }\n";

static GLuint compile(GLenum type, const char* src) {
    GLuint sh = glCreateShader(type);
    GLint ok = 0;
    if (sh == 0) return 0;
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

/* The cache entry for the current context, its program and quad made at first use. The caller
 * has saved the GL state: this binds an array buffer. */
static quad_ctx* ctx_entry(EGLContext ctx, int es3) {
    static const GLfloat kQuad[8] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
    quad_ctx* q = NULL;
    GLuint vs, fs;
    GLint linked = 0;
    int i;
    for (i = 0; i < QUAD_CTX; i++)
        if (s_ctx[i].ctx == ctx) return &s_ctx[i];
    for (i = 0; i < QUAD_CTX && q == NULL; i++)
        if (s_ctx[i].ctx == EGL_NO_CONTEXT) q = &s_ctx[i];
    if (q == NULL) { /* a third context: the oldest entry's names stay in its context, unused */
        q = &s_ctx[s_ctx_next];
        s_ctx_next = (s_ctx_next + 1) % QUAD_CTX;
    }
    memset(q, 0, sizeof(*q));
    vs = compile(GL_VERTEX_SHADER, kVert);
    fs = compile(GL_FRAGMENT_SHADER, kFrag);
    if (vs == 0 || fs == 0) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return NULL;
    }
    q->prog = glCreateProgram();
    glAttachShader(q->prog, vs);
    glAttachShader(q->prog, fs);
    glBindAttribLocation(q->prog, 0, "aPos");
    glLinkProgram(q->prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(q->prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        glDeleteProgram(q->prog);
        memset(q, 0, sizeof(*q));
        return NULL;
    }
    q->loc_tex = glGetUniformLocation(q->prog, "uTex");
    q->loc_flip = glGetUniformLocation(q->prog, "uFlip");
    glGenBuffers(1, &q->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, q->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
    q->es3 = es3;
    q->ctx = ctx;
    return q;
}

/* The menu buffer's texture in this context, re-targeted when the buffer was made again. It keeps the
 * buffer without the image, which is asked for only then. */
static GLuint texture_of(quad_ctx* q, EGLDisplay dpy, int idx) {
    const tp_menu_buf* b = &tp_g.mk.bufs[idx];
    if (q->tex_gen[idx] != b->gen + 1) {
        const EGLImageKHR img = image_of(dpy, idx);
        if (img == EGL_NO_IMAGE_KHR) return 0;
        if (q->tex[idx] == 0) glGenTextures(1, &q->tex[idx]);
        glBindTexture(GL_TEXTURE_2D, q->tex[idx]);
        p_image_target_tex(GL_TEXTURE_2D, (GLeglImageOES)img);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        q->tex_gen[idx] = b->gen + 1;
    }
    return q->tex[idx];
}

/* Draws buffer idx over the bound target fbo of w x h in the current context. flip: 1 for a
 * window's framebuffer 0 (its rows run bottom up), 0 for a scanout buffer's renderbuffer. */
static int draw(EGLDisplay dpy, EGLContext ctx, int es3, GLuint fbo, int w, int h, int idx, int flip) {
    quad_saved saved;
    quad_ctx* q;
    GLuint tex;
    int ok = 0;
    /* The game's pending GL errors are its own: nothing here reads or clears them. */
    gl_save(&saved, es3);
    q = ctx_entry(ctx, es3);
    if (q != NULL && (tex = texture_of(q, dpy, idx)) != 0) {
        glBindFramebuffer(es3 ? GL_DRAW_FRAMEBUFFER : GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, w, h);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        if (es3) {
            glDisable(GL_RASTERIZER_DISCARD);
            glBindSampler(0, 0);
        }
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glUseProgram(q->prog);
        glUniform1i(q->loc_tex, 0);
        glUniform1f(q->loc_flip, flip ? 1.0f : 0.0f);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex);
        glBindBuffer(GL_ARRAY_BUFFER, q->vbo);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (const void*)0);
        if (es3) glVertexAttribDivisor(0, 0);
        glEnableVertexAttribArray(0);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        ok = 1;
    }
    gl_restore(&saved);
    return ok;
}

/* ---- The two places it runs ------------------------------------------------------------------- */

/* Whether the swap leaves the quad to the flip: as the last flip went. S1 and the turned copy can fail on
 * every frame (a preset over the budget, no buffer the plane takes), and only the flip knows; before the
 * menu's first one, what is expected of it. A change of the shader or the turn costs one frame at most. */
static int leaves_to_flip(void) {
    if (s_flip_known) return s_flip_owns;
    return tp_turn_active() ||
           (tp_shade_on_fast() && tp_g.shade.path == TP_PATH_S1 && !tp_g.shade.owned_by_sdl && tp_g.chain != NULL);
}

/* The menu is down: its next first frame starts from what is expected again. */
static void quad_down(void) {
    s_flip_known = 0;
    tp_menu_quad_drawn(&tp_g.menu, -1);
    tp_menu_drain_locked();
}

/* The hook's scanout buffer that fb_id names, with its size, or NULL: S1's, or the turned copy's. */
static const tp_scanout* own_scanout(uint32_t fb_id, int* w, int* h) {
    int i;
    if (fb_id == 0) return NULL;
    for (i = 0; i < tp_g.ring_count; i++) {
        if (tp_g.ring[i].fb_id != fb_id) continue;
        *w = (int)tp_g.ring_w;
        *h = (int)tp_g.ring_h;
        return &tp_g.ring[i];
    }
    for (i = 0; i < tp_g.turn_ring_count; i++) {
        if (tp_g.turn_ring[i].fb_id != fb_id) continue;
        *w = (int)tp_g.turn_w;
        *h = (int)tp_g.turn_h;
        return &tp_g.turn_ring[i];
    }
    return NULL;
}

void tp_menu_quad_swap_locked(EGLDisplay dpy, EGLSurface surface) {
    const int idx = tp_menu_quad_idx(&tp_g.menu);
    EGLContext ctx = eglGetCurrentContext();
    EGLint type = 0, version = 0, w = 0, h = 0;
    s_in_frame = 0;
    if (idx < 0) {
        quad_down();
        return;
    }
    if (leaves_to_flip()) return;
    /* Only a GLES 2 or 3 context drawing into the surface being swapped. */
    if (ctx == EGL_NO_CONTEXT || eglGetCurrentSurface(EGL_DRAW) != surface ||
        !eglQueryContext(dpy, ctx, EGL_CONTEXT_CLIENT_TYPE, &type) || type != EGL_OPENGL_ES_API ||
        !eglQueryContext(dpy, ctx, EGL_CONTEXT_CLIENT_VERSION, &version) || version < 2 ||
        !eglQuerySurface(dpy, surface, EGL_WIDTH, &w) || !eglQuerySurface(dpy, surface, EGL_HEIGHT, &h)) {
        if (!s_warned_api) {
            s_warned_api = 1;
            tp_log("path (c): the game's context is not GLES 2 or 3 on its surface; the menu is not drawn");
        }
        return;
    }
    s_in_frame = draw(dpy, ctx, version >= 3, 0, w, h, idx, 1);
    if (s_in_frame) tp_menu_quad_drawn(&tp_g.menu, idx);
    tp_menu_drain_locked();
}

void tp_menu_quad_ring_locked(uint32_t out_fb) {
    EGLDisplay sv_dpy;
    EGLContext sv_ctx;
    EGLSurface sv_draw, sv_read;
    EGLenum sv_api;
    int idx, w = 0, h = 0, ok = 0;
    const tp_scanout* out;
    if (tp_g.menu.path != TP_MP_C) return;
    idx = tp_menu_quad_idx(&tp_g.menu);
    if (idx < 0) {
        quad_down();
        return;
    }
    out = own_scanout(out_fb, &w, &h);
    if (out != NULL && (out->fbo == 0 || tp_g.ctx == EGL_NO_CONTEXT)) out = NULL;
    s_flip_known = 1;
    s_flip_owns = out != NULL; /* else the next swap draws it */
    if (out == NULL || s_in_frame) return;
    sv_api = eglQueryAPI();
    sv_dpy = eglGetCurrentDisplay();
    sv_ctx = eglGetCurrentContext();
    sv_draw = eglGetCurrentSurface(EGL_DRAW);
    sv_read = eglGetCurrentSurface(EGL_READ);
    eglBindAPI(EGL_OPENGL_ES_API);
    if (eglMakeCurrent(tp_g.gl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, tp_g.ctx)) {
        ok = draw(tp_g.gl_dpy, tp_g.ctx, tp_g.caps.gles_major >= 3, out->fbo, w, h, idx, 0);
        glFlush();
        if (sv_ctx != EGL_NO_CONTEXT)
            eglMakeCurrent(sv_dpy, sv_draw, sv_read, sv_ctx);
        else
            eglMakeCurrent(tp_g.gl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
    eglBindAPI(sv_api);
    if (ok) tp_menu_quad_drawn(&tp_g.menu, idx);
    tp_menu_drain_locked();
}
