/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-shade's GL runner tests (make check-gl): Mesa's llvmpipe in a surfaceless EGL context,
 * so no display and no GPU are needed. Every check encodes a rule, never a hash copied from output.
 *
 * - Every built-in bundle (THIMSY_SHADE_BUILTIN), loaded through bundle_io, compiles and links as
 *   GLSL ES 1.00 and as 3.00: nothing else compiles the shipped GLSL on a real driver before a
 *   device does.
 * - A test pattern with a white top-left marker through CRT Simple, LCD3x, LCD and Blur Fill at
 *   rotations 0, 90, 180 and 270 (path S1: a y-down framebuffer object the size of the panel): the
 *   marker stays where ts_logical_to_panel puts the picture's (0, 0), which at 90 is the panel's
 *   top-right, and the opposite corner stays dark. The marker cannot see CRT Simple's scan angle.
 * - CRT Simple's scanlines (every other panel line black on a uniform grey picture) at rotations 0
 *   and 90: they alternate along the panel's rows at 0 and along its columns at 90 (uScanAngleDeg),
 *   horizontal to the user both times.
 * - 4:3 Cropped's bundle (the fallback where the pixel grid's Pass C cannot be built, CU-GRID-3), a
 *   640x480 picture into 720x720: rows 0-59 and 660-719 black, the centre the source's colour there,
 *   and a 1-texel hard edge spread over at most 2 display pixels (plain bilinear at 1.25 display
 *   pixels per texel; the sharp bilinear kernel is retired). 8:7 Cropped with 256x224 into 720x720:
 *   the full height used. The grid's own Pass C is grid_gl_test's.
 * - Blur Fill on a letterboxed picture: the picture unchanged, the bars no longer black.
 * - A chain whose targets exceed the pixel budget is refused (TS_RUN_BUDGET, which the hook reports
 *   as passes:N).
 * - S2 at rotation 0: a y-up source and framebuffer 0, with the last pass drawn straight in or
 *   through its own target; the picture comes out the right way up.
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

/* ---- Helpers ---------------------------------------------------------------------------------- */

static GLuint texture_rgba(int w, int h, const unsigned char* pixels) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

/* A y-down target as the hook's scanout buffers are (row 0 is the panel's top). */
typedef struct {
    GLuint tex, fbo;
    int w, h;
} fbo_target;

static int fbo_make(fbo_target* t, int w, int h) {
    memset(t, 0, sizeof(*t));
    t->w = w;
    t->h = h;
    t->tex = texture_rgba(w, h, NULL);
    glGenFramebuffers(1, &t->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

static void fbo_free(fbo_target* t) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &t->fbo);
    glDeleteTextures(1, &t->tex);
}

/* The pixel at panel column x, row y (row 0 the top: an FBO's row 0). */
static void fbo_pixel(const fbo_target* t, int x, int y, unsigned char out[4]) {
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
}

static int max3(const unsigned char* p) {
    int m = p[0] > p[1] ? p[0] : p[1];
    return m > p[2] ? m : p[2];
}

static int same_rgb(const unsigned char* a, const unsigned char* b, int tol) {
    int i;
    for (i = 0; i < 3; i++)
        if (a[i] - b[i] > tol || b[i] - a[i] > tol) return 0;
    return 1;
}

static const char* builtin_dir(void) {
    const char* v = getenv("THIMSY_SHADE_BUILTIN");
    return v && *v ? v : "../thimsy-shaders/builtin";
}

static ts_bundle* load_builtin(const char* type) {
    char dir[1024];
    char err[512] = "";
    ts_bundle* b;
    snprintf(dir, sizeof(dir), "%s/%s", builtin_dir(), type);
    b = ts_bundle_load(dir, err, sizeof(err));
    CHECK(b != NULL, "%s loads: %s", type, err);
    return b;
}

static ts_frame frame_for(GLuint src, int pw, int ph, int rotation, GLuint fbo, const float* values) {
    ts_frame f;
    memset(&f, 0, sizeof(f));
    f.source_tex = src;
    f.source_w = pw;
    f.source_h = ph;
    f.rotation = rotation;
    f.target_fbo = fbo;
    f.target_w = pw;
    f.target_h = ph;
    f.param_values = values;
    f.advance = 1;
    f.crop = -1;
    return f;
}

/* ---- Every built-in compiles as GLSL ES 1.00 and 3.00 ------------------------------------------ */

static const char* const kBuiltins[] = {"crt-simple", "lcd3x", "lcd-shader", "blur-fill", "4x3-cropped", "8x7-cropped"};
#define BUILTIN_COUNT 6

static void test_builtins_compile(const ts_gl_caps* caps) {
    int i, es;
    for (i = 0; i < BUILTIN_COUNT; i++) {
        ts_bundle* b = load_builtin(kBuiltins[i]);
        if (b == NULL) continue;
        for (es = 2; es <= 3; es++) {
            ts_gl_caps c = *caps;
            char err[1024] = "";
            ts_chain* chain;
            c.gles_major = es; /* 2 makes the runner write #version 100 */
            chain = ts_chain_create(b, &c, NULL, err, sizeof(err));
            CHECK(chain != NULL, "%s compiles and links as GLSL ES %s: %s", kBuiltins[i], es == 2 ? "1.00" : "3.00", err);
            if (chain) ts_chain_destroy(chain);
        }
        ts_bundle_free(b);
    }
}

/* ---- The marker through each composition built-in at each rotation ----------------------------- */

#define PIC_W 64 /* the logical picture */
#define PIC_H 48

/* The panel buffer of a PIC_W x PIC_H picture at this rotation: black, with the picture's top-left
 * texel white. */
static GLuint marker_source(int rotation, int* pw, int* ph) {
    unsigned char* px;
    ts_vec2 m;
    int w, h, x, y;
    GLuint tex;
    if (rotation == 90 || rotation == 270) {
        w = PIC_H;
        h = PIC_W;
    } else {
        w = PIC_W;
        h = PIC_H;
    }
    px = (unsigned char*)calloc((size_t)w * (size_t)h, 4);
    if (px == NULL) return 0;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) px[(y * w + x) * 4 + 3] = 255;
    m = ts_affine_apply(ts_logical_to_panel(rotation, PIC_W, PIC_H), 0.5f, 0.5f);
    x = (int)m.x;
    y = (int)m.y;
    px[(y * w + x) * 4 + 0] = px[(y * w + x) * 4 + 1] = px[(y * w + x) * 4 + 2] = 255;
    tex = texture_rgba(w, h, px);
    free(px);
    *pw = w;
    *ph = h;
    return tex;
}

static void test_rotations(const ts_gl_caps* caps) {
    static const int kRot[] = {0, 90, 180, 270};
    int i, r;
    for (i = 0; i < 4; i++) { /* CRT Simple, LCD3x, LCD, Blur Fill */
        ts_bundle* b = load_builtin(kBuiltins[i]);
        char err[1024] = "";
        ts_chain* chain;
        float values[TS_MAX_PARAMS];
        ts_store st;
        if (b == NULL) continue;
        chain = ts_chain_create(b, caps, NULL, err, sizeof(err));
        CHECK(chain != NULL, "%s: %s", kBuiltins[i], err);
        if (chain == NULL) {
            ts_bundle_free(b);
            continue;
        }
        /* CRT Simple without the cosmetics that darken a corner (shader.fast: no curvature, edge or
         * vignette): the marker is in the corner. Every other built-in at its defaults. */
        ts_store_clear(&st);
        ts_store_set(&st, "persist.gammaos.shader.fast", "1");
        ts_param_values_from_store(ts_chain_manifest(chain), &st, values);
        for (r = 0; r < 4; r++) {
            int pw = 0, ph = 0;
            GLuint src = marker_source(kRot[r], &pw, &ph);
            fbo_target t;
            ts_frame f;
            ts_run_result rr;
            const ts_affine l2p = ts_logical_to_panel(kRot[r], PIC_W, PIC_H);
            const ts_vec2 m = ts_affine_apply(l2p, 0.5f, 0.5f);
            const ts_vec2 far = ts_affine_apply(l2p, PIC_W - 0.5f, PIC_H - 0.5f);
            unsigned char at[4] = {0}, opp[4] = {0};
            CHECK(fbo_make(&t, pw, ph), "a %dx%d target", pw, ph);
            f = frame_for(src, pw, ph, kRot[r], t.fbo, values);
            rr = ts_chain_run(chain, &f);
            CHECK(rr == TS_RUN_OK, "%s at %d: run gave %d", kBuiltins[i], kRot[r], (int)rr);
            fbo_pixel(&t, (int)m.x, (int)m.y, at);
            fbo_pixel(&t, (int)far.x, (int)far.y, opp);
            CHECK(max3(at) > 80, "%s at %d: the marker is not at panel (%d, %d): %d %d %d", kBuiltins[i], kRot[r],
                  (int)m.x, (int)m.y, at[0], at[1], at[2]);
            CHECK(max3(opp) < 40, "%s at %d: the far corner is lit: %d %d %d", kBuiltins[i], kRot[r], opp[0], opp[1],
                  opp[2]);
            if (kRot[r] == 90)
                CHECK((int)m.x == pw - 1 && (int)m.y == 0, "at 90 the picture's top-left is the panel's top-right");
            fbo_free(&t);
            glDeleteTextures(1, &src);
        }
        ts_chain_destroy(chain);
        ts_bundle_free(b);
    }
}

/* ---- CRT Simple's scanlines stay horizontal to the user -------------------------------------- */

/* The marker above cannot see uScanAngleDeg: at its defaults one scanline band covers the marker
 * pixel at every angle. Here every other panel line is black (scan_px 2, scan_strength 1, no
 * cosmetics, no blur) on a uniform grey picture, so the bands' direction is the only thing that
 * varies. At 0 the coordinate is the panel row (Android's defaultScanAngleDeg 0): the bands alternate
 * down the panel's rows. At 90 it is turned by (-sin, cos) to run along the panel's columns, which
 * are the user's rows on a panel turned a quarter. A runner that sent 0 at 90, or a port that
 * dropped the turn, puts the bands along the panel's rows at 90 and fails. */
static void test_crt_scan_direction(const ts_gl_caps* caps) {
    static const int kRot[] = {0, 90};
    ts_bundle* b = load_builtin("crt-simple");
    char err[1024] = "";
    ts_chain* chain;
    float values[TS_MAX_PARAMS];
    ts_store st;
    int r;
    if (b == NULL) return;
    chain = ts_chain_create(b, caps, NULL, err, sizeof(err));
    CHECK(chain != NULL, "crt-simple: %s", err);
    if (chain == NULL) {
        ts_bundle_free(b);
        return;
    }
    ts_store_clear(&st);
    ts_store_set(&st, "persist.gammaos.shader.fast", "1");
    ts_store_set(&st, "persist.gammaos.shader.crt-simple.scan_px", "2");
    ts_store_set(&st, "persist.gammaos.shader.crt-simple.scan_strength", "1");
    ts_store_set(&st, "persist.gammaos.shader.crt-simple.blur_intensity", "0");
    ts_param_values_from_store(ts_chain_manifest(chain), &st, values);
    for (r = 0; r < 2; r++) {
        const int rot = kRot[r];
        const int pw = rot == 90 ? PIC_H : PIC_W; /* the panel buffer of a PIC_W x PIC_H picture */
        const int ph = rot == 90 ? PIC_W : PIC_H;
        const int x = pw / 2, y = ph / 2;
        unsigned char* px = (unsigned char*)malloc((size_t)pw * (size_t)ph * 4);
        unsigned char at[4] = {0}, down[4] = {0}, right[4] = {0};
        unsigned char* across; /* the neighbour across the bands */
        unsigned char* along;  /* the neighbour along the same band */
        GLuint src;
        fbo_target t;
        ts_frame f;
        ts_run_result rr;
        if (px == NULL) break;
        memset(px, 200, (size_t)pw * (size_t)ph * 4);
        src = texture_rgba(pw, ph, px);
        free(px);
        CHECK(fbo_make(&t, pw, ph), "a %dx%d target", pw, ph);
        f = frame_for(src, pw, ph, rot, t.fbo, values);
        rr = ts_chain_run(chain, &f);
        CHECK(rr == TS_RUN_OK, "crt-simple scanlines at %d: run gave %d", rot, (int)rr);
        fbo_pixel(&t, x, y, at);
        fbo_pixel(&t, x, y + 1, down);  /* one panel row down */
        fbo_pixel(&t, x + 1, y, right); /* one panel column right */
        across = rot == 90 ? right : down;
        along = rot == 90 ? down : right;
        CHECK((max3(at) < 40 && max3(across) > 150) || (max3(at) > 150 && max3(across) < 40),
              "crt-simple at %d: the bands do not alternate along the panel's %s (%d then %d)", rot,
              rot == 90 ? "columns" : "rows", max3(at), max3(across));
        CHECK(same_rgb(at, along, 8), "crt-simple at %d: the band changes along the panel's %s (%d then %d): the "
              "scanlines are not horizontal to the user", rot, rot == 90 ? "rows" : "columns", max3(at), max3(along));
        fbo_free(&t);
        glDeleteTextures(1, &src);
    }
    ts_chain_destroy(chain);
    ts_bundle_free(b);
}

/* ---- 4:3 Cropped and 8:7 Cropped -------------------------------------------------------------- */

static void test_crops(const ts_gl_caps* caps) {
    static const int kBlackRows[] = {0, 59, 660, 719};
    ts_bundle* b = load_builtin("4x3-cropped");
    char err[1024] = "";
    ts_chain* chain;
    unsigned char* px;
    GLuint src;
    fbo_target t;
    ts_frame f;
    int x, y, k, soft = 0;
    unsigned char p[4], centre[4], green[4] = {0, 255, 0, 255};
    if (b == NULL) return;
    chain = ts_chain_create(b, caps, NULL, err, sizeof(err));
    CHECK(chain != NULL, "4x3-cropped: %s", err);
    /* 640x480: white left of texel column 200, green from it (a 1-texel hard edge). */
    px = (unsigned char*)malloc(640 * 480 * 4);
    if (chain == NULL || px == NULL) {
        free(px);
        if (chain) ts_chain_destroy(chain);
        ts_bundle_free(b);
        return;
    }
    for (y = 0; y < 480; y++)
        for (x = 0; x < 640; x++) {
            unsigned char* q = px + (y * 640 + x) * 4;
            q[0] = q[2] = x < 200 ? 255 : 0;
            q[1] = 255;
            q[3] = 255;
        }
    src = texture_rgba(640, 480, px);
    free(px);
    CHECK(fbo_make(&t, 720, 720), "720x720");
    f = frame_for(src, 640, 480, 0, t.fbo, NULL);
    f.target_w = f.target_h = 720;
    f.crop = TS_CROP_4X3;
    f.crop_size = TS_CROP_SIZE_ANDROID;
    CHECK(ts_chain_run(chain, &f) == TS_RUN_OK, "4x3-cropped runs");
    for (x = 0; x < 720; x += 179) {
        for (k = 0; k < 4; k++) {
            fbo_pixel(&t, x, kBlackRows[k], p);
            CHECK(max3(p) < 8, "4x3-cropped: row %d column %d is not black: %d %d %d", kBlackRows[k], x, p[0], p[1], p[2]);
        }
    }
    fbo_pixel(&t, 360, 360, centre); /* texel (320.4, 240.4): green */
    CHECK(same_rgb(centre, green, 4), "4x3-cropped: the centre is %d %d %d, not the source's green", centre[0],
          centre[1], centre[2]);
    /* Texel column 200 is display x 210 (texel = 0.8 x + 32): plain bilinear blends the white-to-green
     * edge over the display pixels whose centres fall within half a texel of it, 1.25 pixels wide. */
    for (x = 180; x < 240; x++) {
        fbo_pixel(&t, x, 360, p);
        if (p[0] > 10 && p[0] < 245) soft++;
    }
    CHECK(soft <= 2, "4x3-cropped: the hard edge spreads over %d display pixels", soft);
    fbo_free(&t);
    glDeleteTextures(1, &src);
    ts_chain_destroy(chain);
    ts_bundle_free(b);

    /* 8:7 Cropped: a raw 256x224 SNES frame is 8:7 itself, projected 800x720: every row is used. */
    b = load_builtin("8x7-cropped");
    if (b == NULL) return;
    chain = ts_chain_create(b, caps, NULL, err, sizeof(err));
    CHECK(chain != NULL, "8x7-cropped: %s", err);
    px = (unsigned char*)malloc(256 * 224 * 4);
    if (chain == NULL || px == NULL) {
        free(px);
        if (chain) ts_chain_destroy(chain);
        ts_bundle_free(b);
        return;
    }
    memset(px, 200, 256 * 224 * 4);
    src = texture_rgba(256, 224, px);
    free(px);
    CHECK(fbo_make(&t, 720, 720), "720x720");
    f = frame_for(src, 256, 224, 0, t.fbo, NULL);
    f.target_w = f.target_h = 720;
    f.crop = TS_CROP_8X7;
    f.crop_size = TS_CROP_SIZE_ANDROID;
    CHECK(ts_chain_run(chain, &f) == TS_RUN_OK, "8x7-cropped runs");
    fbo_pixel(&t, 360, 0, p);
    CHECK(max3(p) > 150, "8x7-cropped: the top row is black: the full height is not used");
    fbo_pixel(&t, 360, 719, p);
    CHECK(max3(p) > 150, "8x7-cropped: the bottom row is black: the full height is not used");
    fbo_free(&t);
    glDeleteTextures(1, &src);
    ts_chain_destroy(chain);
    ts_bundle_free(b);
}

/* ---- Blur Fill on a letterboxed picture ------------------------------------------------------- */

static void test_blur_fill_letterbox(const ts_gl_caps* caps) {
    ts_bundle* b = load_builtin("blur-fill");
    char err[1024] = "";
    ts_chain* chain;
    unsigned char* px;
    unsigned char p[4], want[4] = {128, 128, 128, 255};
    GLuint src;
    fbo_target t;
    ts_frame f;
    int x, y;
    if (b == NULL) return;
    chain = ts_chain_create(b, caps, NULL, err, sizeof(err));
    CHECK(chain != NULL, "blur-fill: %s", err);
    px = (unsigned char*)malloc(640 * 480 * 4);
    if (chain == NULL || px == NULL) {
        free(px);
        if (chain) ts_chain_destroy(chain);
        ts_bundle_free(b);
        return;
    }
    /* 640x480 with 60 black rows above and below a mid-grey picture. */
    for (y = 0; y < 480; y++)
        for (x = 0; x < 640; x++) {
            unsigned char* q = px + (y * 640 + x) * 4;
            q[0] = q[1] = q[2] = (y >= 60 && y < 420) ? 128 : 0;
            q[3] = 255;
        }
    src = texture_rgba(640, 480, px);
    free(px);
    CHECK(fbo_make(&t, 640, 480), "640x480");
    f = frame_for(src, 640, 480, 0, t.fbo, NULL); /* defaults: edge 160, feather 40, auto */
    CHECK(ts_chain_run(chain, &f) == TS_RUN_OK, "blur-fill runs");
    fbo_pixel(&t, 320, 240, p);
    CHECK(same_rgb(p, want, 2), "blur-fill: the picture changed: %d %d %d", p[0], p[1], p[2]);
    fbo_pixel(&t, 320, 100, p);
    CHECK(same_rgb(p, want, 2), "blur-fill: a bright pixel inside the band changed: %d %d %d", p[0], p[1], p[2]);
    fbo_pixel(&t, 320, 10, p);
    CHECK(max3(p) > 40, "blur-fill: the top bar is still black: %d %d %d", p[0], p[1], p[2]);
    fbo_pixel(&t, 320, 470, p);
    CHECK(max3(p) > 40, "blur-fill: the bottom bar is still black: %d %d %d", p[0], p[1], p[2]);
    fbo_free(&t);
    glDeleteTextures(1, &src);
    ts_chain_destroy(chain);
    ts_bundle_free(b);
}

/* ---- The budget ------------------------------------------------------------------------------- */

static void test_budget(const ts_gl_caps* caps) {
    ts_bundle* b = load_builtin("blur-fill");
    char err[1024] = "";
    char status[32];
    ts_chain* chain;
    fbo_target t;
    ts_frame f;
    GLuint src;
    unsigned char grey[4 * 16];
    if (b == NULL) return;
    chain = ts_chain_create(b, caps, NULL, err, sizeof(err));
    CHECK(chain != NULL, "blur-fill: %s", err);
    if (chain == NULL) {
        ts_bundle_free(b);
        return;
    }
    memset(grey, 100, sizeof(grey));
    src = texture_rgba(4, 4, grey);
    CHECK(fbo_make(&t, 640, 480), "640x480");
    f = frame_for(src, 640, 480, 0, t.fbo, NULL);
    f.budget_px = 1000; /* far under the blur buffers' 320 x 240 each */
    CHECK(ts_chain_run(chain, &f) == TS_RUN_BUDGET, "a chain over the budget is refused");
    gs_status_format(GS_STATUS_PASSES, ts_chain_manifest(chain)->pass_count, 0, status, sizeof(status));
    CHECK(strcmp(status, "passes:4") == 0, "the refusal is reported as passes:N (%s)", status);
    fbo_free(&t);
    glDeleteTextures(1, &src);
    ts_chain_destroy(chain);
    ts_bundle_free(b);
}

/* ---- S2 at rotation 0 ------------------------------------------------------------------------- */

/* A 1x2 texture as S2's copy of framebuffer 0 holds it: row 0 (t = 0) is the picture's bottom (blue),
 * row 1 its top (red). */
static GLuint y_up_source(void) {
    static const unsigned char kRows[8] = {0, 0, 255, 255, /* row 0: bottom, blue */
                                           255, 0, 0, 255}; /* row 1: top, red */
    return texture_rgba(1, 2, kRows);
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
    ts_gl_caps caps;
    if (!egl_up(&dpy)) {
        fprintf(stderr, "runner_test: no EGL pbuffer context (run with LIBGL_ALWAYS_SOFTWARE=1 and Mesa installed)\n");
        return 1;
    }
    ts_gl_caps_query(&caps);
    test_builtins_compile(&caps);
    test_rotations(&caps);
    test_crt_scan_direction(&caps);
    test_crops(&caps);
    test_blur_fill_letterbox(&caps);
    test_budget(&caps);
    s2_rotation0("pass 0 p.glsl");                     /* viewport:1, drawn straight into framebuffer 0 */
    s2_rotation0("pass 0 p.glsl scale=source:1");      /* its own target, then the rotated copy */
    s2_rotation0("pass 0 p.glsl scale=absolute:3,absolute:5"); /* the same, at a size unrelated to either */
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(dpy);
    printf("runner_test: %d checks, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
