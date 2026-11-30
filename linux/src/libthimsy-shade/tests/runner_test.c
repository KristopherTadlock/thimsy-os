/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-shade's GL runner tests (make check-gl): golden pixels from Mesa's llvmpipe in a
 * surfaceless EGL context, so no display and no GPU are needed. Each case runs a small chain into a
 * pbuffer's framebuffer 0 and reads pixels back.
 *
 * - S2 at rotation 0: the source is a y-up copy of a window's framebuffer 0 (source_y_up), the
 *   chain samples Source by TexCoord, and the target is framebuffer 0 (target_y_up). The picture
 *   must come out the right way up (the runner folds the flip into the logical copy of Original).
 * - The same with a last pass scaled source:1, which the runner must render into its own target
 *   and finish with the rotated copy rather than drawing straight into the screen.
 *
 * Written, not yet compiled (OA-36). Run it as
 *   nice -n 19 make -C linux/src/libthimsy-shade -j1 check-gl
 */
#define _POSIX_C_SOURCE 200809L

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "thimsy/shade_core.h"
#include "thimsy/shade_gl.h"
#include "io/bundle_internal.h"

static int s_tests, s_failed;

#define CHECK(cond, ...)                                         \
    do {                                                         \
        s_tests++;                                               \
        if (!(cond)) {                                           \
            s_failed++;                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                        \
            fputc('\n', stderr);                                 \
        }                                                        \
    } while (0)

#define WIN_W 4
#define WIN_H 4

/* One pass sampling Source by TexCoord: logical, (0, 0) the picture's top-left. */
static char kTexCoordPass[] =
    "#if defined(VERTEX)\n"
    "TS_ATTR vec2 aPosition;\n"
    "TS_ATTR vec2 TexCoord;\n"
    "TS_VARY vec2 vTex;\n"
    "void main() {\n"
    "    vTex = TexCoord;\n"
    "    gl_Position = vec4(aPosition, 0.0, 1.0);\n"
    "}\n"
    "#elif defined(FRAGMENT)\n"
    "uniform sampler2D Source;\n"
    "TS_VARY vec2 vTex;\n"
    "void main() {\n"
    "    TS_FRAG_COLOR = TS_TEX(Source, vTex);\n"
    "}\n"
    "#endif\n";

static int egl_up(EGLDisplay* dpy_out) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = EGL_NO_DISPLAY;
    EGLConfig cfg;
    EGLint n = 0;
    EGLSurface surf;
    EGLContext ctx;
    static const EGLint kConfig[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                                     EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                     EGL_NONE};
    static const EGLint kPbuffer[] = {EGL_WIDTH, WIN_W, EGL_HEIGHT, WIN_H, EGL_NONE};
    static const EGLint kContext[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    if (get_platform_display) dpy = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (dpy == EGL_NO_DISPLAY) dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, NULL, NULL)) return 0;
    if (!eglBindAPI(EGL_OPENGL_ES_API)) return 0;
    if (!eglChooseConfig(dpy, kConfig, &cfg, 1, &n) || n < 1) return 0;
    surf = eglCreatePbufferSurface(dpy, cfg, kPbuffer);
    if (surf == EGL_NO_SURFACE) return 0;
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, kContext);
    if (ctx == EGL_NO_CONTEXT) return 0;
    if (!eglMakeCurrent(dpy, surf, surf, ctx)) return 0;
    *dpy_out = dpy;
    return 1;
}

/* A 1x2 texture as S2's copy of framebuffer 0 holds it: row 0 (t = 0) is the picture's bottom (blue),
 * row 1 its top (red). */
static GLuint y_up_source(void) {
    static const unsigned char kRows[8] = {0, 0, 255, 255, /* row 0: bottom, blue */
                                           255, 0, 0, 255}; /* row 1: top, red */
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, kRows);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

static int is_red(const unsigned char* p) { return p[0] > 200 && p[1] < 50 && p[2] < 50; }
static int is_blue(const unsigned char* p) { return p[0] < 50 && p[1] < 50 && p[2] > 200; }

/* Runs a one-pass TexCoord chain with this pass line on S2's frame at rotation 0. */
static void s2_rotation0(const char* pass_line) {
    char manifest_text[256];
    char err[512] = "";
    ts_bundle b;
    ts_gl_caps caps;
    ts_chain* c;
    ts_frame f;
    ts_run_result rr;
    unsigned char top[4] = {0}, bottom[4] = {0};
    GLuint src;

    memset(&b, 0, sizeof(b));
    snprintf(manifest_text, sizeof(manifest_text), "needs es100\n%s\n", pass_line);
    CHECK(ts_manifest_parse(manifest_text, strlen(manifest_text), &b.manifest, err, sizeof(err)), "manifest: %s", err);
    b.sources[0] = kTexCoordPass;
    ts_gl_caps_query(&caps);
    c = ts_chain_create(&b, &caps, NULL, err, sizeof(err));
    CHECK(c != NULL, "'%s': chain: %s", pass_line, err);
    if (c == NULL) return;
    src = y_up_source();

    memset(&f, 0, sizeof(f));
    f.source_tex = src;
    f.source_w = 1;
    f.source_h = 2;
    f.source_y_up = 1;
    f.rotation = 0;
    f.target_fbo = 0;
    f.target_w = WIN_W;
    f.target_h = WIN_H;
    f.target_y_up = 1;
    f.advance = 1;
    f.crop = -1;
    rr = ts_chain_run(c, &f);
    CHECK(rr == TS_RUN_OK, "'%s': run gave %d", pass_line, (int)rr);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, WIN_H - 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, top); /* glReadPixels' row 0 is the bottom */
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, bottom);
    CHECK(is_red(top), "'%s': the window's top row is %d %d %d, not the picture's top (red)", pass_line, top[0],
          top[1], top[2]);
    CHECK(is_blue(bottom), "'%s': the window's bottom row is %d %d %d, not the picture's bottom (blue)", pass_line,
          bottom[0], bottom[1], bottom[2]);

    ts_chain_destroy(c);
    glDeleteTextures(1, &src);
}

int main(void) {
    EGLDisplay dpy = EGL_NO_DISPLAY;
    if (!egl_up(&dpy)) {
        fprintf(stderr, "runner_test: no EGL pbuffer context (run with LIBGL_ALWAYS_SOFTWARE=1 and Mesa installed)\n");
        return 1;
    }
    s2_rotation0("pass 0 p.glsl");                     /* viewport:1, drawn straight into framebuffer 0 */
    s2_rotation0("pass 0 p.glsl scale=source:1");      /* its own target, then the rotated copy */
    s2_rotation0("pass 0 p.glsl scale=absolute:3,absolute:5"); /* the same, at a size unrelated to either */
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(dpy);
    printf("runner_test: %d checks, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
