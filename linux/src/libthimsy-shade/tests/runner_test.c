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
 * - Bundle format 2 through the shared runner (nano/shade/gl, SHADE-CHAIN; slang-global-shaders.md
 *   12.4 on llvmpipe, with small presets written here: the corpus presets against RetroArch's own
 *   output wait for the build window): the 0..1 quad and MVP at rotations 0 and 90, straight in and
 *   through a target; the bind table (a param's value, FrameCount with mod, OutputSize of an
 *   original scale, a legacy pass's COLOR); an unbound uniform refused; history and feedback that
 *   advance only with new frames (a replay changes nothing); a float target and its RGBA8 fallback
 *   with the note; border wrap and its edge fallback; a bundle only ES 3.10 runs on ES 3.0
 *   (unsupported); an unknown bundle format (unsupported); format 2 read from a folder; the test
 *   overlay's 50% grey; a plane's SRC rectangle and a composition canvas (7.2).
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
#include <unistd.h> /* rmdir */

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

/* A picture in four colours, one per quarter, as they lie on the panel. The colours are bright enough that
 * Blur Fill takes none for a black bar, and that a built-in's darkest line leaves them recognisable. */
enum { BLACK = 0, RED = 1, GREEN = 2, BLUE = 4, WHITE = 7 };
static const int kQuads[4] = {RED, GREEN, BLUE, WHITE}; /* top left, top right, bottom left, bottom right */

/* Which channels of a pixel are lit: one of the names above, or a sum of them. */
static int lit(const unsigned char* p) { return (p[0] > 60 ? RED : 0) | (p[1] > 60 ? GREEN : 0) | (p[2] > 60 ? BLUE : 0); }

/* The four colours in the rectangle (rx, ry, rw, rh) of a black w x h texture. y_up: the texture's rows
 * run from the panel's bottom, as path S2's copy of framebuffer 0. */
static GLuint quads_source(int w, int h, int rx, int ry, int rw, int rh, int y_up) {
    unsigned char* px = (unsigned char*)calloc((size_t)w * (size_t)h, 4);
    GLuint tex;
    int x, y, k;
    CHECK(px != NULL, "no memory for a %dx%d picture", w, h);
    if (px == NULL) return 0;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned char* q = px + ((y_up ? h - 1 - y : y) * w + x) * 4;
            q[3] = 255;
            if (x < rx || x >= rx + rw || y < ry || y >= ry + rh) continue;
            k = kQuads[(x >= rx + rw / 2 ? 1 : 0) + (y >= ry + rh / 2 ? 2 : 0)];
            q[0] = k == WHITE ? 230 : (k & RED) ? 255 : 40;
            q[1] = k == WHITE ? 230 : (k & GREEN) ? 255 : 40;
            q[2] = k == WHITE ? 230 : (k & BLUE) ? 255 : 40;
        }
    tex = texture_rgba(w, h, px);
    free(px);
    return tex;
}

/* What the target shows at the middle of each quarter, in kQuads' order. y_up: the target was drawn with
 * its rows from the panel's bottom. */
static void quads_read(const fbo_target* t, int y_up, int out[4]) {
    int k;
    for (k = 0; k < 4; k++) {
        const int x = t->w / 4 + (k & 1) * (t->w / 2), y = t->h / 4 + (k >> 1) * (t->h / 2);
        unsigned char p[4] = {0};
        fbo_pixel(t, x, y_up ? t->h - 1 - y : y, p);
        out[k] = lit(p);
    }
}

#define CHECK_QUADS(got, want, what, ...)                                                                        \
    CHECK(memcmp(got, want, sizeof(int) * 4) == 0, what ": the quarters are %d %d %d %d, not %d %d %d %d", __VA_ARGS__, \
          (got)[0], (got)[1], (got)[2], (got)[3], (want)[0], (want)[1], (want)[2], (want)[3])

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

/* A src_w x src_h source onto t, whatever t's size. */
static ts_frame frame_onto(GLuint src, int src_w, int src_h, int rotation, const fbo_target* t, const float* values) {
    ts_frame f = frame_for(src, src_w, src_h, rotation, t->fbo, values);
    f.target_w = t->w;
    f.target_h = t->h;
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

/* ---- A built-in on an output of another size than the picture --------------------------------- */

/* The hook draws a picture that the game's plane scales at the size the plane shows it: a built-in chosen
 * while such a game is paused gets that output. At the shipped defaults, as GLSL ES 1.00 (the paths a
 * GLES 2 context takes) and 3.00, at every rotation: the whole picture fills the output. */
static void test_builtins_scaled(const ts_gl_caps* caps) {
    int i, es, r;
    for (i = 0; i < 4; i++) { /* CRT Simple, LCD3x, LCD, Blur Fill */
        ts_bundle* b = load_builtin(kBuiltins[i]);
        if (b == NULL) continue;
        for (es = 2; es <= 3; es++) {
            char err[1024] = "";
            ts_gl_caps c = *caps;
            ts_chain* chain;
            c.gles_major = es;
            chain = ts_chain_create(b, &c, NULL, err, sizeof(err));
            CHECK(chain != NULL, "%s: %s", kBuiltins[i], err);
            for (r = 0; r < 360 && chain != NULL; r += 90) {
                GLuint src = quads_source(32, 24, 0, 0, 32, 24, 0);
                fbo_target t;
                ts_frame f;
                int got[4];
                CHECK(fbo_make(&t, 96, 64), "a 96x64 target");
                f = frame_onto(src, 32, 24, r, &t, NULL);
                CHECK(ts_chain_run(chain, &f) == TS_RUN_OK, "%s at %d runs", kBuiltins[i], r);
                quads_read(&t, 0, got);
                CHECK_QUADS(got, kQuads, "%s at %d, GLSL ES %d.00, 32x24 onto 96x64", kBuiltins[i], r, es == 2 ? 1 : 3);
                fbo_free(&t);
                glDeleteTextures(1, &src);
            }
            if (chain) ts_chain_destroy(chain);
        }
        ts_bundle_free(b);
    }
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
    gs_status_format(GS_STATUS_PASSES, ts_chain_manifest(chain)->sb.pass_count, 0, status, sizeof(status));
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
    static ts_bundle b; /* large (the manifest's tables): not on the stack */
    ts_gl_caps caps;
    ts_chain* c;
    ts_frame f;
    ts_run_result rr;
    unsigned char top[4] = {0}, bottom[4] = {0};
    GLuint src;

    memset(&b, 0, sizeof(b));
    snprintf(manifest_text, sizeof(manifest_text), "needs es100\n%s\n", pass_line);
    CHECK(ts_manifest_parse(manifest_text, strlen(manifest_text), &b.manifest, err, sizeof(err)), "manifest: %s", err);
    b.sources[0] = kTexCoordPass; /* pass 0, slot 0: format 1's one file */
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

/* ---- Bundle format 2 (SHADE-CHAIN, slang-global-shaders.md 12.4) ------------------------------- */

#define F2_HEADER                                                                                      \
    "thimsy-bundle 2\ntarget surface\ntarget-from default\nneeds es300\ngeometry quad01\npreamble bare\n"

/* The slang vertex contract (5.4): MVP * Position, TexCoord passed on. */
#define F2_VERTEX                                                                                      \
    "#if defined(VERTEX)\n"                                                                            \
    "layout(location = 0) in vec4 Position;\n"                                                         \
    "layout(location = 1) in vec2 TexCoord;\n"                                                         \
    "uniform mat4 MVP;\n"                                                                              \
    "out vec2 vTex;\n"                                                                                 \
    "void main() { vTex = TexCoord; gl_Position = MVP * Position; }\n"                                 \
    "#elif defined(FRAGMENT)\n"                                                                        \
    "precision highp float;\n"                                                                         \
    "in vec2 vTex;\n"                                                                                  \
    "out vec4 FragColor;\n"

static const char kF2Copy[] = F2_VERTEX "uniform sampler2D Source;\n"
                                        "void main() { FragColor = texture(Source, vTex); }\n#endif\n";
static const char kF2Param[] = F2_VERTEX "uniform float Brightness;\n"
                                         "void main() { FragColor = vec4(Brightness, 0.0, 0.0, 1.0); }\n#endif\n";
static const char kF2Mystery[] = F2_VERTEX "uniform float Mystery;\n"
                                           "void main() { FragColor = vec4(Mystery); }\n#endif\n";
static const char kF2History[] = F2_VERTEX "uniform sampler2D OriginalHistory1;\n"
                                           "void main() { FragColor = texture(OriginalHistory1, vTex); }\n#endif\n";
/* Half the previous output plus half the new picture. */
static const char kF2Feedback[] = F2_VERTEX "uniform sampler2D Source;\nuniform sampler2D PassFeedback0;\n"
                                            "void main() { FragColor = 0.5 * texture(PassFeedback0, vTex) + "
                                            "0.5 * texture(Source, vTex); }\n#endif\n";
static const char kF2FeedbackOf1[] = F2_VERTEX "uniform sampler2D Source;\nuniform sampler2D PassFeedback1;\n"
                                               "void main() { FragColor = 0.5 * texture(PassFeedback1, vTex) + "
                                               "0.5 * texture(Source, vTex); }\n#endif\n";
static const char kF2OutputSize[] = F2_VERTEX "uniform vec4 OutputSize;\n"
                                              "void main() { FragColor = vec4(OutputSize.x / 255.0, "
                                              "OutputSize.y / 255.0, 0.0, 1.0); }\n#endif\n";
static const char kF2FrameCount[] = F2_VERTEX "uniform uint FrameCount;\n"
                                              "void main() { FragColor = vec4(float(FrameCount) / 255.0, 0.0, "
                                              "0.0, 1.0); }\n#endif\n";
static const char kF2Double[] = F2_VERTEX "uniform sampler2D Source;\n"
                                          "void main() { FragColor = 2.0 * texture(Source, vTex); }\n#endif\n";
static const char kF2Half[] = F2_VERTEX "uniform sampler2D Source;\n"
                                        "void main() { FragColor = 0.5 * texture(Source, vTex); }\n#endif\n";
/* Samples outside 0..1 near the edges: the wrap mode decides what comes back. */
static const char kF2Outside[] = F2_VERTEX "uniform sampler2D Source;\n"
                                           "void main() { FragColor = texture(Source, vTex * 3.0 - 1.0); }\n#endif\n";
/* The previous pass's smallest level, through both of its names: one picture, mipmaps made once. */
static const char kF2Smallest[] = F2_VERTEX "uniform sampler2D Source;\nuniform sampler2D PassOutput0;\n"
                                            "void main() { FragColor = 0.5 * textureLod(Source, vTex, 4.0) + "
                                            "0.5 * textureLod(PassOutput0, vTex, 4.0); }\n#endif\n";
/* A .glslp pass's vertex colour: RetroArch passes a constant white (CU-SHADERC-13). */
static const char kF2Color[] = "#if defined(VERTEX)\n"
                               "layout(location = 0) in vec4 Position;\n"
                               "in vec4 COLOR;\n"
                               "uniform mat4 MVP;\n"
                               "out vec4 vColor;\n"
                               "void main() { vColor = COLOR; gl_Position = MVP * Position; }\n"
                               "#elif defined(FRAGMENT)\n"
                               "precision highp float;\n"
                               "in vec4 vColor;\n"
                               "out vec4 FragColor;\n"
                               "void main() { FragColor = vColor; }\n#endif\n";

#define F2_PASS0 "pass 0 p0 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"

/* A bundle in memory: format 2's items (after F2_HEADER) and each pass's ES 3.00 source. */
static ts_bundle* f2_bundle(const char* items, const char* const* sources, int n) {
    char text[4096];
    char err[256] = "";
    ts_bundle* b = (ts_bundle*)calloc(1, sizeof(*b));
    int i;
    if (b == NULL) return NULL;
    snprintf(text, sizeof(text), F2_HEADER "%s", items);
    if (!ts_manifest_parse(text, strlen(text), &b->manifest, err, sizeof(err))) {
        CHECK(0, "format-2 manifest: %s", err);
        free(b);
        return NULL;
    }
    for (i = 0; i < n; i++) b->sources[i * TS_SOURCE_SLOTS + 1] = strdup(sources[i]); /* the es300 slot */
    return b;
}

static ts_chain* f2_chain(ts_bundle* b, const ts_gl_caps* caps, gs_status* status, char* err, size_t err_len) {
    if (b == NULL) return NULL;
    return ts_chain_create_ex(b, caps, NULL, status, err, err_len);
}

/* A w x h source of one colour. */
static GLuint flat_source(int w, int h, unsigned char r, unsigned char g, unsigned char bl) {
    unsigned char* px = (unsigned char*)malloc((size_t)w * (size_t)h * 4);
    GLuint tex;
    int i;
    if (px == NULL) return 0;
    for (i = 0; i < w * h; i++) {
        px[i * 4 + 0] = r;
        px[i * 4 + 1] = g;
        px[i * 4 + 2] = bl;
        px[i * 4 + 3] = 255;
    }
    tex = texture_rgba(w, h, px);
    free(px);
    return tex;
}

/* Runs c once on src (w x h) into a fresh w x h target at rotation 0 and reads the pixel at (x, y). */
static ts_run_result f2_run_pixel(ts_chain* c, GLuint src, int w, int h, const float* values, uint32_t frame, int x,
                                  int y, unsigned char out[4]) {
    fbo_target t;
    ts_frame f;
    ts_run_result rr;
    CHECK(fbo_make(&t, w, h), "a %dx%d target", w, h);
    f = frame_for(src, w, h, 0, t.fbo, values);
    f.frame_count = frame;
    rr = ts_chain_run(c, &f);
    fbo_pixel(&t, x, y, out);
    fbo_free(&t);
    return rr;
}

/* The quad and MVP: the picture's top-left stays where ts_logical_to_panel puts it, at 0 and 90,
 * drawn straight into the target (viewport:1) and through a target of its own (source:1). */
static void test_f2_orientation(const ts_gl_caps* caps) {
    static const char* const kItems[2] = {
        F2_PASS0 "bind 0 MVP mvp\nbind 0 Source source\n",
        "pass 0 p0 scale=source:1,source:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
        "bind 0 MVP mvp\nbind 0 Source source\n"};
    static const int kRot[2] = {0, 90};
    const char* src_text[1] = {kF2Copy};
    int k, r;
    for (k = 0; k < 2; k++) {
        char err[512] = "";
        gs_status st = GS_STATUS_OK;
        ts_bundle* b = f2_bundle(kItems[k], src_text, 1);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL && st == GS_STATUS_OK, "format-2 copy (%s): %s", k ? "own target" : "straight in", err);
        if (c == NULL) {
            ts_bundle_free(b);
            continue;
        }
        for (r = 0; r < 2; r++) {
            int pw = 0, ph = 0;
            GLuint src = marker_source(kRot[r], &pw, &ph);
            const ts_affine l2p = ts_logical_to_panel(kRot[r], PIC_W, PIC_H);
            const ts_vec2 m = ts_affine_apply(l2p, 0.5f, 0.5f);
            const ts_vec2 far = ts_affine_apply(l2p, PIC_W - 0.5f, PIC_H - 0.5f);
            unsigned char at[4] = {0}, opp[4] = {0};
            fbo_target t;
            ts_frame f;
            CHECK(fbo_make(&t, pw, ph), "a %dx%d target", pw, ph);
            f = frame_for(src, pw, ph, kRot[r], t.fbo, NULL);
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "format-2 copy at %d runs", kRot[r]);
            fbo_pixel(&t, (int)m.x, (int)m.y, at);
            fbo_pixel(&t, (int)far.x, (int)far.y, opp);
            CHECK(max3(at) > 200, "format 2 at %d (%s): the marker is not at panel (%d, %d)", kRot[r],
                  k ? "own target" : "straight in", (int)m.x, (int)m.y);
            CHECK(max3(opp) < 40, "format 2 at %d: the far corner is lit", kRot[r]);
            fbo_free(&t);
            glDeleteTextures(1, &src);
        }
        ts_chain_destroy(c);
        ts_bundle_free(b);
    }
}

/* The bind table: a param's live value and its default, FrameCount with its pass's mod, OutputSize of
 * an original scale, a legacy pass's COLOR; and a uniform the table does not name is refused. */
static void test_f2_binds(const ts_gl_caps* caps) {
    unsigned char p[4];
    char err[512] = "";
    gs_status st = GS_STATUS_OK;
    GLuint src = flat_source(64, 48, 0, 0, 0);
    {
        const char* text[1] = {kF2Param};
        ts_bundle* b = f2_bundle(F2_PASS0 "param Brightness file:Brightness 0.25 0 1 0.05\n"
                                          "bind 0 MVP mvp\nbind 0 Brightness param:Brightness\n",
                                 text, 1);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        float values[1] = {0.75f};
        CHECK(c != NULL, "param chain: %s", err);
        if (c) {
            CHECK(f2_run_pixel(c, src, 64, 48, NULL, 0, 10, 10, p) == TS_RUN_OK && p[0] > 58 && p[0] < 70,
                  "a param with no live value is its default 0.25 (%d)", p[0]);
            CHECK(f2_run_pixel(c, src, 64, 48, values, 0, 10, 10, p) == TS_RUN_OK && p[0] > 185 && p[0] < 197,
                  "a param's live value 0.75 (%d)", p[0]);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    {
        const char* text[1] = {kF2FrameCount};
        ts_bundle* b = f2_bundle("pass 0 p0 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 format=rgba8 "
                                 "mod=4 variants=es300\nbind 0 MVP mvp\nbind 0 FrameCount frame-count\n",
                                 text, 1);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "frame count chain: %s", err);
        if (c) {
            CHECK(f2_run_pixel(c, src, 64, 48, NULL, 10, 1, 1, p) == TS_RUN_OK && p[0] == 2,
                  "FrameCount 10 with mod 4 is 2 (%d)", p[0]);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    {
        const char* text[2] = {kF2OutputSize, kF2Copy};
        ts_bundle* b = f2_bundle(
            "pass 0 p0 scale=original:0.5,original:0.25 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
            "pass 1 p1 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
            "bind 0 MVP mvp\nbind 0 OutputSize output-size\nbind 1 MVP mvp\nbind 1 Source source\n",
            text, 2);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "original scale chain: %s", err);
        if (c) {
            CHECK(f2_run_pixel(c, src, 64, 48, NULL, 0, 30, 20, p) == TS_RUN_OK && p[0] == 32 && p[1] == 12,
                  "the original scale: 0.5 x 64 and 0.25 x 48 (%d, %d)", p[0], p[1]);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    {
        const char* text[1] = {kF2Color};
        ts_bundle* b = f2_bundle(F2_PASS0 "bind 0 MVP mvp\n", text, 1);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "COLOR chain: %s", err);
        if (c) {
            CHECK(f2_run_pixel(c, src, 64, 48, NULL, 0, 5, 5, p) == TS_RUN_OK && p[0] > 250 && p[1] > 250 && p[2] > 250,
                  "a legacy pass's COLOR is white (%d %d %d)", p[0], p[1], p[2]);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    {
        const char* text[1] = {kF2Mystery};
        ts_bundle* b = f2_bundle(F2_PASS0 "bind 0 MVP mvp\n", text, 1);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c == NULL && st == GS_STATUS_COMPILE_FAIL && strstr(err, "unbound uniform Mystery") != NULL,
              "a uniform the bind table does not name is compile_fail (%s)", err);
        if (c) ts_chain_destroy(c);
        ts_bundle_free(b);
    }
    glDeleteTextures(1, &src);
}

/* History and feedback advance only with new frames (7.5): a replay (advance 0) changes nothing; a
 * reset (a target change, 9.7) starts them over. */
static void test_f2_state(const ts_gl_caps* caps) {
    char err[512] = "";
    gs_status st = GS_STATUS_OK;
    unsigned char p[4];
    GLuint red = flat_source(16, 16, 255, 0, 0), blue = flat_source(16, 16, 0, 0, 255);
    fbo_target t;
    ts_frame f;
    {
        const char* text[1] = {kF2History};
        ts_bundle* b = f2_bundle(F2_PASS0 "history 1\nbind 0 MVP mvp\nbind 0 OriginalHistory1 history:1\n", text, 1);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "history chain: %s", err);
        if (c && fbo_make(&t, 16, 16)) {
            f = frame_for(red, 16, 16, 0, t.fbo, NULL);
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "history frame 1");
            f.source_tex = blue;
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "history frame 2");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[0] > 200 && p[2] < 50, "OriginalHistory1 is the previous frame (red): %d %d %d", p[0], p[1], p[2]);
            f.advance = 0; /* a replay of the blue frame */
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "history replay");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[0] > 200 && p[2] < 50, "a replay does not advance the history: %d %d %d", p[0], p[1], p[2]);
            f.advance = 1;
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "history frame 3");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[2] > 200 && p[0] < 50, "after a new frame OriginalHistory1 is blue: %d %d %d", p[0], p[1], p[2]);
            fbo_free(&t);
        }
        if (c) ts_chain_destroy(c);
        ts_bundle_free(b);
    }
    {
        const char* text[1] = {kF2Feedback};
        ts_bundle* b = f2_bundle(F2_PASS0 "feedback 0\nbind 0 MVP mvp\nbind 0 Source source\n"
                                          "bind 0 PassFeedback0 pass-feedback:0\n",
                                 text, 1);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "feedback chain: %s", err);
        if (c && fbo_make(&t, 16, 16)) {
            int i;
            f = frame_for(red, 16, 16, 0, t.fbo, NULL);
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "feedback frame 1");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[0] > 118 && p[0] < 138, "the first frame's feedback is cleared to 0: half red (%d)", p[0]);
            f.advance = 0;
            for (i = 0; i < 3; i++) CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "feedback replay");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[0] > 118 && p[0] < 138, "replays do not feed back: still half red (%d)", p[0]);
            f.advance = 1;
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "feedback frame 2");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[0] > 182 && p[0] < 200, "a new frame feeds back: three quarters red (%d)", p[0]);
            ts_chain_reset(c);
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "feedback after a reset");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[0] > 118 && p[0] < 138, "a reset clears the feedback (%d)", p[0]);
            fbo_free(&t);
        }
        if (c) ts_chain_destroy(c);
        ts_bundle_free(b);
    }
    {
        /* Pass 0 reads back pass 1, which runs after it: still the last frame's output, not the one before
         * that, and cleared to 0 on the first frame. */
        const char* text[2] = {kF2FeedbackOf1, kF2Copy};
        ts_bundle* b = f2_bundle(
            "pass 0 p0 scale=source:1,source:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
            "pass 1 p1 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
            "feedback 1\nbind 0 MVP mvp\nbind 0 Source source\nbind 0 PassFeedback1 pass-feedback:1\n"
            "bind 1 MVP mvp\nbind 1 Source source\n",
            text, 2);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "later feedback chain: %s", err);
        if (c) {
            static const int kWant[3] = {128, 191, 223}; /* a half, three quarters, seven eighths */
            int i;
            CHECK(fbo_make(&t, 16, 16), "16x16");
            f = frame_for(red, 16, 16, 0, t.fbo, NULL);
            for (i = 0; i < 3; i++) {
                CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "later feedback frame %d", i + 1);
                fbo_pixel(&t, 8, 8, p);
                CHECK(p[0] > kWant[i] - 4 && p[0] < kWant[i] + 4, "frame %d reads back a later pass's last output: %d, not %d",
                      i + 1, p[0], kWant[i]);
            }
            f.advance = 0;
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "later feedback replay");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[0] > kWant[2] - 4 && p[0] < kWant[2] + 4, "a replay reads the same frame back (%d)", p[0]);
            fbo_free(&t);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    {
        /* mipmap_input: the smaller levels are made again for every new picture (level 4 of 16 x 16). */
        const char* text[2] = {kF2Copy, kF2Smallest};
        ts_bundle* b = f2_bundle(
            "pass 0 p0 scale=source:1,source:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
            "pass 1 p1 scale=viewport:1,viewport:1 filter=linear wrap=edge mipmap=1 format=rgba8 variants=es300\n"
            "bind 0 MVP mvp\nbind 0 Source source\nbind 1 MVP mvp\nbind 1 Source source\n"
            "bind 1 PassOutput0 pass-output:0\n",
            text, 2);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "mipmap chain: %s", err);
        if (c && fbo_make(&t, 16, 16)) {
            f = frame_for(red, 16, 16, 0, t.fbo, NULL);
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "mipmap frame 1");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[0] > 250 && p[2] < 5, "the smallest level is red: %d %d %d", p[0], p[1], p[2]);
            f.source_tex = blue;
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "mipmap frame 2");
            fbo_pixel(&t, 8, 8, p);
            CHECK(p[2] > 250 && p[0] < 5, "the next picture's smallest level is blue: %d %d %d", p[0], p[1], p[2]);
            fbo_free(&t);
        }
        if (c) ts_chain_destroy(c);
        ts_bundle_free(b);
    }
    glDeleteTextures(1, &red);
    glDeleteTextures(1, &blue);
}

/* The formats' fallbacks (4.5.3) and border wrap; and a bundle this context cannot run. */
static void test_f2_caps(const ts_gl_caps* caps) {
    char err[512] = "";
    gs_status st = GS_STATUS_OK;
    unsigned char p[4];
    GLuint grey = flat_source(16, 16, 200, 200, 200);
    {
        /* 2x then 0.5x through an rgba16f target: 200 survives in float, clamps at 255 in RGBA8. */
        const char* text[2] = {kF2Double, kF2Half};
        ts_bundle* b = f2_bundle(
            "pass 0 p0 scale=source:1,source:1 filter=nearest wrap=edge mipmap=0 format=rgba16f variants=es300\n"
            "pass 1 p1 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
            "bind 0 MVP mvp\nbind 0 Source source\nbind 1 MVP mvp\nbind 1 Source source\n",
            text, 2);
        ts_gl_caps no_float = *caps;
        ts_chain* c;
        if (caps->float_targets) {
            c = f2_chain(b, caps, &st, err, sizeof(err));
            CHECK(c != NULL && ts_chain_note(c)[0] == '\0', "rgba16f renders here: no note (%s)", c ? ts_chain_note(c) : err);
            if (c) {
                CHECK(f2_run_pixel(c, grey, 16, 16, NULL, 0, 8, 8, p) == TS_RUN_OK && p[0] > 195 && p[0] < 205,
                      "the float target keeps 400/255 (%d)", p[0]);
                ts_chain_destroy(c);
            }
        }
        no_float.float_targets = 0;
        no_float.float32_targets = 0;
        c = f2_chain(b, &no_float, &st, err, sizeof(err));
        CHECK(c != NULL && strstr(ts_chain_note(c), "rgba16f does not render here, rgba8 used") != NULL,
              "the RGBA8 fallback is noted (%s)", c ? ts_chain_note(c) : err);
        if (c) {
            CHECK(f2_run_pixel(c, grey, 16, 16, NULL, 0, 8, 8, p) == TS_RUN_OK && p[0] > 122 && p[0] < 133,
                  "RGBA8 clamps 2x to 1, then half (%d)", p[0]);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    {
        /* Border wrap: outside 0..1 is transparent black; without border clamp, the edge texel. */
        const char* text[1] = {kF2Outside};
        ts_bundle* b = f2_bundle("pass 0 p0 scale=viewport:1,viewport:1 filter=nearest wrap=border mipmap=0 format=rgba8 "
                                 "variants=es300\nbind 0 MVP mvp\nbind 0 Source source\n",
                                 text, 1);
        ts_gl_caps no_border = *caps;
        ts_chain* c;
        if (caps->border_clamp) {
            c = f2_chain(b, caps, &st, err, sizeof(err));
            CHECK(c != NULL, "border chain: %s", err);
            if (c) {
                CHECK(f2_run_pixel(c, grey, 16, 16, NULL, 0, 0, 0, p) == TS_RUN_OK && max3(p) < 8,
                      "border wrap reads black outside (%d %d %d)", p[0], p[1], p[2]);
                ts_chain_destroy(c);
            }
        }
        no_border.border_clamp = 0;
        c = f2_chain(b, &no_border, &st, err, sizeof(err));
        CHECK(c != NULL && strstr(ts_chain_note(c), "no border clamp, edge used") != NULL, "the edge fallback is noted");
        if (c) {
            CHECK(f2_run_pixel(c, grey, 16, 16, NULL, 0, 0, 0, p) == TS_RUN_OK && p[0] > 195,
                  "without border clamp the edge texel comes back (%d)", p[0]);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    {
        /* A pass with only an ES 3.10 variant on an ES 3.0 context: unsupported, "needs GLES 3.1". */
        static const char kText[] = "thimsy-bundle 2\ntarget surface\ntarget-from default\nneeds es310\n"
                                    "geometry quad01\npreamble bare\n"
                                    "pass 0 p0 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 "
                                    "format=rgba8 variants=es310\nbind 0 MVP mvp\nbind 0 Source source\n";
        ts_bundle* b = (ts_bundle*)calloc(1, sizeof(*b));
        ts_gl_caps es30 = *caps;
        ts_chain* c = NULL;
        CHECK(b && ts_manifest_parse(kText, strlen(kText), &b->manifest, err, sizeof(err)), "es310 manifest: %s", err);
        if (b) {
            b->sources[2] = strdup(kF2Copy); /* the es310 slot */
            es30.gles_major = 3;
            es30.gles_minor = 0;
            c = ts_chain_create_ex(b, &es30, NULL, &st, err, sizeof(err));
            CHECK(c == NULL && st == GS_STATUS_UNSUPPORTED && strcmp(err, "needs GLES 3.1") == 0,
                  "an ES 3.10-only bundle on ES 3.0 is unsupported (%s)", err);
        }
        if (c) ts_chain_destroy(c);
        ts_bundle_free(b);
    }
    glDeleteTextures(1, &grey);
}

static int write_text(const char* dir, const char* name, const char* text) {
    char path[1024];
    FILE* fp;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    fp = fopen(path, "w");
    if (fp == NULL) return 0;
    fputs(text, fp);
    fclose(fp);
    return 1;
}

/* Format 2 read from a folder (each variant its pass line lists, and only those), and a format this
 * build does not know reported as unsupported, "bundle format 3" (5.2). */
static void test_f2_folder(void) {
    char dir[] = "/tmp/thimsy-runner-test-XXXXXX";
    char path[1100];
    char err[256] = "";
    gs_status st = GS_STATUS_OK;
    ts_bundle* b;
    if (mkdtemp(dir) == NULL) {
        CHECK(0, "mkdtemp");
        return;
    }
    CHECK(write_text(dir, "manifest", F2_HEADER F2_PASS0 "bind 0 MVP mvp\nbind 0 Source source\n") &&
              write_text(dir, "p0.es300.glsl", kF2Copy),
          "the bundle's files");
    b = ts_bundle_load_ex(dir, &st, err, sizeof(err));
    CHECK(b != NULL && st == GS_STATUS_OK && b->sources[1] != NULL && b->sources[0] == NULL && b->sources[2] == NULL,
          "format 2 loads the variants its pass lists, and only those (%s)", err);
    ts_bundle_free(b);
    CHECK(write_text(dir, "manifest", "thimsy-bundle 3\nwhatever comes next\n"), "a format-3 manifest");
    b = ts_bundle_load_ex(dir, &st, err, sizeof(err));
    CHECK(b == NULL && st == GS_STATUS_UNSUPPORTED && strcmp(err, "bundle format 3") == 0,
          "an unknown format is unsupported, not parse_fail (%s)", err);
    ts_bundle_free(b);
    snprintf(path, sizeof(path), "%s/manifest", dir);
    remove(path);
    snprintf(path, sizeof(path), "%s/p0.es300.glsl", dir);
    remove(path);
    rmdir(dir);
}

/* A w x h picture whose left half is red and right half blue. */
static GLuint halves_source(int w, int h) {
    unsigned char* px = (unsigned char*)malloc((size_t)w * (size_t)h * 4);
    GLuint tex;
    int x, y;
    if (px == NULL) return 0;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned char* q = px + (y * w + x) * 4;
            q[0] = x < w / 2 ? 255 : 0;
            q[1] = 0;
            q[2] = x < w / 2 ? 0 : 255;
            q[3] = 255;
        }
    tex = texture_rgba(w, h, px);
    free(px);
    return tex;
}

/* The test overlay (Android's debug multiply), a plane's SRC rectangle and a composition canvas. */
static void test_f2_frame_shapes(const ts_gl_caps* caps) {
    char err[512] = "";
    gs_status st = GS_STATUS_OK;
    unsigned char p[4];
    const char* text[1] = {kF2Copy};
    ts_bundle* b = f2_bundle(F2_PASS0 "bind 0 MVP mvp\nbind 0 Source source\n", text, 1);
    ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
    fbo_target t;
    ts_frame f;
    GLuint grey = flat_source(32, 24, 200, 200, 200);
    GLuint halves = halves_source(64, 48);
    CHECK(c != NULL, "copy chain: %s", err);
    if (c == NULL) {
        ts_bundle_free(b);
        glDeleteTextures(1, &grey);
        glDeleteTextures(1, &halves);
        return;
    }
    /* The test overlay: 200 x 128/255, whatever the chain. */
    if (fbo_make(&t, 32, 24)) {
        f = frame_for(grey, 32, 24, 0, t.fbo, NULL);
        f.test_overlay = 1;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "the test overlay runs");
        fbo_pixel(&t, 10, 10, p);
        CHECK(p[0] >= 98 && p[0] <= 103, "the test overlay is the picture times 50%% grey (%d)", p[0]);
        fbo_free(&t);
    }
    /* Surface on a plane that shows the right half (SRC x 32, w 32) at 2x: Original is that half. */
    if (fbo_make(&t, 64, 96)) {
        f = frame_for(halves, 64, 48, 0, t.fbo, NULL);
        f.target_w = 64;
        f.target_h = 96;
        f.src_x = 32;
        f.src_y = 0;
        f.src_w = 32;
        f.src_h = 48;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "a SRC rectangle runs");
        fbo_pixel(&t, 2, 50, p);
        CHECK(p[2] > 200 && p[0] < 50, "the SRC rectangle's blue fills the CRTC-sized output (%d %d %d)", p[0], p[1], p[2]);
        fbo_free(&t);
    }
    /* Composition on a scaled plane: the 32x24 picture into (16, 12, 32, 24) of a 64x48 mode. */
    if (fbo_make(&t, 64, 48)) {
        f = frame_for(grey, 32, 24, 0, t.fbo, NULL);
        f.target_w = 64;
        f.target_h = 48;
        f.canvas_w = 64;
        f.canvas_h = 48;
        f.canvas_x = 16;
        f.canvas_y = 12;
        f.canvas_dst_w = 32;
        f.canvas_dst_h = 24;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "a composition canvas runs");
        fbo_pixel(&t, 2, 2, p);
        CHECK(max3(p) < 8, "the canvas is black outside the CRTC rectangle (%d %d %d)", p[0], p[1], p[2]);
        fbo_pixel(&t, 32, 24, p);
        CHECK(p[0] > 190, "the picture is inside it (%d)", p[0]);
        fbo_free(&t);
    }
    glDeleteTextures(1, &halves);
    glDeleteTextures(1, &grey);
    ts_chain_destroy(c);
    ts_bundle_free(b);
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
    test_builtins_scaled(&caps);
    test_crops(&caps);
    test_blur_fill_letterbox(&caps);
    test_budget(&caps);
    s2_rotation0("pass 0 p.glsl");                     /* viewport:1, drawn straight into framebuffer 0 */
    s2_rotation0("pass 0 p.glsl scale=source:1");      /* its own target, then the rotated copy */
    s2_rotation0("pass 0 p.glsl scale=absolute:3,absolute:5"); /* the same, at a size unrelated to either */
    if (caps.gles_major >= 3) {
        test_f2_orientation(&caps);
        test_f2_binds(&caps);
        test_f2_state(&caps);
        test_f2_caps(&caps);
        test_f2_frame_shapes(&caps);
    } else {
        CHECK(0, "llvmpipe should give GLES 3 for the format-2 tests");
    }
    test_f2_folder();
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(dpy);
    printf("runner_test: %d checks, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
