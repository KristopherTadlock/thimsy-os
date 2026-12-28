/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-shade's GL runner tests (make check-gl): Mesa's llvmpipe in a surfaceless EGL context,
 * so no display and no GPU are needed. Every check encodes a rule, never a hash copied from output.
 *
 * - Every built-in bundle (THIMSY_SHADE_BUILTIN), loaded through bundle_io, compiles and links as
 *   GLSL ES 1.00 and as 3.00: nothing else compiles the shipped GLSL on a real driver before a
 *   device does.
 * - The rotation, in both bundle formats: a pass that shows where it believes each pixel is and one
 *   that mirrors the picture for the user, at 0, 90, 180 and 270, with rows from the top or the bottom,
 *   against tables written down by hand. Nothing here is expected where the runner's own geometry says.
 * - A white corner marker through CRT Simple, LCD3x, LCD and Blur Fill at every rotation (path S1: a
 *   y-down framebuffer object the size of the panel): it stays in the picture's top-left corner, which at
 *   90 is the panel's top-right, and the other corners stay dark.
 * - The same four at their shipped defaults on an output of another size than the picture, also as GLSL ES
 *   1.00: the whole picture fills it. The context is ES 3 all the same; no GLES 2 driver runs here.
 * - CRT Simple's scanlines (every other panel line black on a uniform grey picture) at every rotation:
 *   they alternate along the panel's rows at 0 and 180 and along its columns at 90 and 270
 *   (uScanAngleDeg), horizontal to the user every time.
 * - 4:3 Cropped's bundle (the fallback where the pixel grid's Pass C cannot be built, CU-GRID-3), a
 *   640x480 picture into 720x720: rows 0-59 and 660-719 black, the centre the source's colour there,
 *   and a 1-texel hard edge in its place, spread over at most 2 display pixels (plain bilinear at 1.25
 *   display pixels per texel; the sharp bilinear kernel is retired); on a panel turned a quarter the black
 *   is at its sides. 8:7 Cropped with 256x224 into 720x720: the full height used, the sides cut. The
 *   grid's own Pass C is grid_gl_test's.
 * - CRT Simple at its shipped defaults, and half_res on the three built-ins that have it.
 * - Blur Fill with bars above and below or left and right: the picture unchanged, the bars the colour of
 *   the picture beside them, at every rotation.
 * - A chain one pixel over the budget is refused and draws nothing (TS_RUN_BUDGET, which the hook reports
 *   as passes:N); one at the budget runs.
 * - S2: a y-up source and framebuffer 0, with the last pass drawn straight in or through its own
 *   target; the picture comes out the right way up.
 * - Path S2's surroundings: blend, scissor, culling, depth, stencil, a closed colour mask, a vertex array
 *   and a buffer left set by the game; a chain made in a second context that shares this one's objects,
 *   with its bundle freed before it runs; and ts_chain_forget for a chain whose context is gone.
 * - Bundle format 2 through the shared runner (nano/shade/gl, SHADE-CHAIN; slang-global-shaders.md
 *   12.4 on llvmpipe, with small presets written here: the corpus presets against RetroArch's own
 *   output wait for the build window): every kind of the bind table, sizes that no two passes share, a
 *   legacy pass's COLOR, and an unbound uniform refused; the filters and wraps; every target format, the
 *   RGBA8 fallback with its note, and the edge fallback of border wrap; where the last pass draws
 *   (final-logical, fragcoord-last); history past its ring's length and feedback of any pass, which
 *   advance only with new frames (a replay changes nothing); the test overlay's 50% grey; a plane's SRC
 *   rectangle and a composition canvas (7.2).
 * - Format 1's values by name, on a panel turned to 90.
 * - What the runner answers when it cannot draw: a shader that does not compile or link, a missing source,
 *   a bundle for a newer GLES, an unknown bundle format, a GL error; and format 2 read from a folder.
 * - Every test must check something, leave no GL error and delete every GL object (run_test).
 *
 * GitHub runs it with every pull request into linux-next (host-tests.yml). By hand:
 *   nice -n 19 make -C linux/src/libthimsy-shade -j1 check-gl
 */
#define _POSIX_C_SOURCE 200809L

#include <dirent.h>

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

/* Format 1's vertex stage for a pass that samples by TexCoord: logical, (0, 0) the picture's top-left. */
#define F1_VERTEX                               \
    "#if defined(VERTEX)\n"                     \
    "TS_ATTR vec2 aPosition;\n"                 \
    "TS_ATTR vec2 TexCoord;\n"                  \
    "TS_VARY vec2 vTex;\n"                      \
    "void main() {\n"                           \
    "    vTex = TexCoord;\n"                    \
    "    gl_Position = vec4(aPosition, 0.0, 1.0);\n" \
    "}\n"                                       \
    "#elif defined(FRAGMENT)\n"                 \
    "TS_VARY vec2 vTex;\n"

static const char kF1Copy[] = F1_VERTEX "uniform sampler2D Source;\n"
                                        "void main() { TS_FRAG_COLOR = TS_TEX(Source, vTex); }\n#endif\n";
/* Where the pass believes each pixel is: red in the picture's right half, green in its lower half. */
static const char kF1Where[] = F1_VERTEX "void main() { TS_FRAG_COLOR = vec4(step(0.5, vTex), 0.0, 1.0); }\n#endif\n";
/* The picture mirrored left to right as the user sees it. */
static const char kF1Mirror[] = F1_VERTEX "uniform sampler2D Source;\n"
                                          "void main() { TS_FRAG_COLOR = TS_TEX(Source, vec2(1.0 - vTex.x, vTex.y)); }\n#endif\n";

static EGLDisplay s_dpy = EGL_NO_DISPLAY;
static EGLConfig s_cfg;
static EGLSurface s_surf = EGL_NO_SURFACE; /* the window's stand-in: framebuffer 0 */
static EGLContext s_ctx = EGL_NO_CONTEXT;  /* the context the tests run in */

static EGLContext make_context(EGLContext share) {
    static const EGLint kContext[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    return eglCreateContext(s_dpy, s_cfg, share, kContext);
}

static EGLSurface make_surface(void) {
    static const EGLint kPbuffer[] = {EGL_WIDTH, WIN_W, EGL_HEIGHT, WIN_H, EGL_NONE};
    return eglCreatePbufferSurface(s_dpy, s_cfg, kPbuffer);
}

static int egl_up(void) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLint n = 0;
    static const EGLint kConfig[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                                     EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                     EGL_NONE};
    if (get_platform_display) s_dpy = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    if (s_dpy == EGL_NO_DISPLAY) s_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (s_dpy == EGL_NO_DISPLAY || !eglInitialize(s_dpy, NULL, NULL)) return 0;
    if (!eglBindAPI(EGL_OPENGL_ES_API)) return 0;
    if (!eglChooseConfig(s_dpy, kConfig, &s_cfg, 1, &n) || n < 1) return 0;
    s_surf = make_surface();
    if (s_surf == EGL_NO_SURFACE) return 0;
    s_ctx = make_context(EGL_NO_CONTEXT);
    if (s_ctx == EGL_NO_CONTEXT) return 0;
    return eglMakeCurrent(s_dpy, s_surf, s_surf, s_ctx) ? 1 : 0;
}

/* A second context, made current: one that shares s_ctx's objects as the hook's compile thread's does,
 * or one of its own. second_down destroys it and goes back to s_ctx. */
typedef struct {
    EGLSurface surf;
    EGLContext ctx;
} second_context;

static void second_down(second_context* s) {
    eglMakeCurrent(s_dpy, s_surf, s_surf, s_ctx);
    if (s->ctx != EGL_NO_CONTEXT) eglDestroyContext(s_dpy, s->ctx);
    if (s->surf != EGL_NO_SURFACE) eglDestroySurface(s_dpy, s->surf);
    s->ctx = EGL_NO_CONTEXT;
    s->surf = EGL_NO_SURFACE;
}

static int second_up(second_context* s, int share) {
    s->surf = make_surface();
    s->ctx = make_context(share ? s_ctx : EGL_NO_CONTEXT);
    if (s->surf != EGL_NO_SURFACE && s->ctx != EGL_NO_CONTEXT && eglMakeCurrent(s_dpy, s->surf, s->surf, s->ctx)) return 1;
    second_down(s);
    return 0;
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

/* The GL objects alive in this context, by asking for every name a run of these tests can reach. */
static int live_objects(void) {
    GLuint i;
    int n = 0;
    for (i = 1; i < 4096; i++) {
        if (glIsTexture(i)) n++;
        if (glIsFramebuffer(i)) n++;
        if (glIsRenderbuffer(i)) n++;
        if (glIsBuffer(i)) n++;
        if (glIsVertexArray(i)) n++;
        if (glIsProgram(i)) n++;
        if (glIsShader(i)) n++;
    }
    return n;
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

/* A w x h source of one colour. */
static GLuint flat_source(int w, int h, unsigned char r, unsigned char g, unsigned char bl) {
    unsigned char* px = (unsigned char*)malloc((size_t)w * (size_t)h * 4);
    GLuint tex;
    int i;
    CHECK(px != NULL, "no memory for a %dx%d picture", w, h);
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
#define BUILTIN_COUNT ((int)(sizeof(kBuiltins) / sizeof(kBuiltins[0])))

static void test_builtins_compile(const ts_gl_caps* caps) {
    int i, es;
    DIR* d = opendir(builtin_dir());
    const struct dirent* e;
    CHECK(d != NULL, "the built-ins' folder %s", builtin_dir());
    while (d != NULL && (e = readdir(d)) != NULL) { /* the image ships every folder there */
        int known = e->d_name[0] == '.';
        for (i = 0; i < BUILTIN_COUNT; i++) known |= strcmp(e->d_name, kBuiltins[i]) == 0;
        CHECK(known, "the built-in %s is not in this test's list", e->d_name);
    }
    if (d) closedir(d);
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

/* The panel's corner (kQuads' order) that shows the picture's top-left corner when the picture is turned
 * clockwise by 0, 90, 180 and 270. Written down, not calculated by the code under test. */
static const int kTopLeftAt[4] = {0, 1, 3, 2};

/* Corner k of a w x h panel. */
static void corner_at(int k, int w, int h, int* x, int* y) {
    *x = (k & 1) ? w - 1 : 0;
    *y = (k >> 1) ? h - 1 : 0;
}

/* The panel buffer of a PIC_W x PIC_H picture turned by r quarters: black, with the picture's top-left
 * texel white. */
static GLuint marker_source(int r, int* pw, int* ph) {
    const int w = (r & 1) ? PIC_H : PIC_W, h = (r & 1) ? PIC_W : PIC_H;
    unsigned char* px = (unsigned char*)calloc((size_t)w * (size_t)h, 4);
    int i, x, y;
    GLuint tex;
    *pw = w;
    *ph = h;
    CHECK(px != NULL, "no memory for the marker");
    if (px == NULL) return 0;
    for (i = 0; i < w * h; i++) px[i * 4 + 3] = 255;
    corner_at(kTopLeftAt[r], w, h, &x, &y);
    memset(px + (y * w + x) * 4, 255, 4);
    tex = texture_rgba(w, h, px);
    free(px);
    return tex;
}

/* The built-ins draw in the panel's own space, so a right one leaves the marker where it is at every
 * rotation: this sees a turn made twice or on one side only, not one that is missing on both. That is
 * test_orientation's. */
static void test_rotations(const ts_gl_caps* caps) {
    int i, r, k;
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
            GLuint src = marker_source(r, &pw, &ph);
            fbo_target t;
            ts_frame f;
            ts_run_result rr;
            CHECK(fbo_make(&t, pw, ph), "a %dx%d target", pw, ph);
            f = frame_for(src, pw, ph, r * 90, t.fbo, values);
            rr = ts_chain_run(chain, &f);
            CHECK(rr == TS_RUN_OK, "%s at %d: run gave %d", kBuiltins[i], r * 90, (int)rr);
            for (k = 0; k < 4; k++) {
                unsigned char p[4] = {0};
                int x, y;
                corner_at(k, pw, ph, &x, &y);
                fbo_pixel(&t, x, y, p);
                if (k == kTopLeftAt[r])
                    CHECK(max3(p) > 80, "%s at %d: the marker is not at panel (%d, %d): %d %d %d", kBuiltins[i],
                          r * 90, x, y, p[0], p[1], p[2]);
                else
                    CHECK(max3(p) < 40, "%s at %d: panel (%d, %d) is lit: %d %d %d", kBuiltins[i], r * 90, x, y, p[0],
                          p[1], p[2]);
            }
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
 * are the user's rows on a panel turned a quarter; so at 270 as well, and at 180 as at 0. A runner
 * that sent 0 at 90, or a port that dropped the turn, puts the bands along the panel's rows and fails. */
static void test_crt_scan_direction(const ts_gl_caps* caps) {
    static const int kRot[] = {0, 90, 180, 270};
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
    for (r = 0; r < 4; r++) {
        const int rot = kRot[r];
        const int quarter = rot == 90 || rot == 270;
        const int pw = quarter ? PIC_H : PIC_W; /* the panel buffer of a PIC_W x PIC_H picture */
        const int ph = quarter ? PIC_W : PIC_H;
        const int x = pw / 2, y = ph / 2;
        unsigned char* px = (unsigned char*)malloc((size_t)pw * (size_t)ph * 4);
        unsigned char at[4] = {0}, down[4] = {0}, right[4] = {0};
        unsigned char* across; /* the neighbour across the bands */
        unsigned char* along;  /* the neighbour along the same band */
        GLuint src;
        fbo_target t;
        ts_frame f;
        ts_run_result rr;
        CHECK(px != NULL, "no memory for the picture");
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
        across = quarter ? right : down;
        along = quarter ? down : right;
        CHECK((max3(at) < 40 && max3(across) > 150) || (max3(at) > 150 && max3(across) < 40),
              "crt-simple at %d: the bands do not alternate along the panel's %s (%d then %d)", rot,
              quarter ? "columns" : "rows", max3(at), max3(across));
        CHECK(same_rgb(at, along, 8), "crt-simple at %d: the band changes along the panel's %s (%d then %d): the "
              "scanlines are not horizontal to the user", rot, quarter ? "rows" : "columns", max3(at), max3(along));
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

/* ---- CRT Simple's shipped defaults, and half_res ---------------------------------------------- */

/* Runs a built-in on src at rotation 0 with these store keys on top of the defaults and reads two pixels. */
static void builtin_pixels(const ts_gl_caps* caps, const char* type, const char* const* keys, int key_count, GLuint src,
                           int w, int h, const int at[2][2], unsigned char out[2][4]) {
    ts_bundle* b = load_builtin(type);
    char err[1024] = "";
    ts_chain* chain = b ? ts_chain_create(b, caps, NULL, err, sizeof(err)) : NULL;
    float values[TS_MAX_PARAMS];
    ts_store st;
    fbo_target t;
    ts_frame f;
    int i;
    memset(out, 0, 8);
    CHECK(chain != NULL, "%s: %s", type, err);
    ts_bundle_free(b);
    if (chain == NULL) return;
    ts_store_clear(&st);
    for (i = 0; i < key_count; i++) ts_store_set(&st, keys[i], "1");
    ts_param_values_from_store(ts_chain_manifest(chain), &st, values);
    CHECK(fbo_make(&t, w, h), "a %dx%d target", w, h);
    f = frame_for(src, w, h, 0, t.fbo, values);
    CHECK(ts_chain_run(chain, &f) == TS_RUN_OK, "%s runs", type);
    for (i = 0; i < 2; i++) fbo_pixel(&t, at[i][0], at[i][1], out[i]);
    fbo_free(&t);
    ts_chain_destroy(chain);
}

/* What the marker tests switch off: the curved picture leaves the panel's corner black. */
static void test_crt_defaults(const ts_gl_caps* caps) {
    static const char* const kFast[1] = {"persist.gammaos.shader.fast"};
    static const int kAt[2][2] = {{0, 0}, {PIC_W / 2, PIC_H / 2}};
    GLuint src = flat_source(PIC_W, PIC_H, 200, 200, 200);
    int es;
    for (es = 2; es <= 3; es++) {
        ts_gl_caps c = *caps;
        unsigned char p[2][4];
        c.gles_major = es;
        builtin_pixels(&c, "crt-simple", NULL, 0, src, PIC_W, PIC_H, kAt, p);
        CHECK(max3(p[0]) < 20 && max3(p[1]) > 100, "crt-simple's defaults: corner %d, centre %d", max3(p[0]), max3(p[1]));
        builtin_pixels(&c, "crt-simple", kFast, 1, src, PIC_W, PIC_H, kAt, p);
        CHECK(max3(p[0]) > 100 && max3(p[1]) > 100, "crt-simple's fast mode: corner %d, centre %d", max3(p[0]), max3(p[1]));
    }
    glDeleteTextures(1, &src);
}

/* half_res reads one texel of every 2 x 2: the odd column and row of each, as Android's half-size copy. On a
 * picture whose odd columns are lit and even ones black it lights both. */
static void test_half_res(const ts_gl_caps* caps) {
    static const struct {
        const char* type;
        const char* keys[2];
    } kCases[3] = {{"crt-simple", {"persist.gammaos.shader.fast", "persist.gammaos.shader.crt-simple.half_res"}},
                   {"lcd3x", {"persist.gammaos.shader.fast", "persist.gammaos.shader.lcd3x.half_res"}},
                   {"lcd-shader", {"persist.gammaos.shader.fast", "persist.gammaos.shader.lcd.half_res"}}};
    static const int kAt[2][2] = {{10, 11}, {11, 11}}; /* an even column and the odd one beside it */
    unsigned char px[PIC_W * PIC_H * 4];
    GLuint src;
    int i, es;
    for (i = 0; i < PIC_W * PIC_H; i++) {
        px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = (i % PIC_W) % 2 ? 255 : 0;
        px[i * 4 + 3] = 255;
    }
    src = texture_rgba(PIC_W, PIC_H, px);
    for (i = 0; i < 3; i++) {
        for (es = 2; es <= 3; es++) {
            ts_gl_caps c = *caps;
            unsigned char p[2][4];
            c.gles_major = es;
            builtin_pixels(&c, kCases[i].type, kCases[i].keys, 1, src, PIC_W, PIC_H, kAt, p);
            CHECK(max3(p[0]) < 8 && max3(p[1]) > 80, "%s without half_res keeps the columns: %d, %d", kCases[i].type,
                  max3(p[0]), max3(p[1]));
            builtin_pixels(&c, kCases[i].type, kCases[i].keys, 2, src, PIC_W, PIC_H, kAt, p);
            CHECK(max3(p[0]) > 80 && max3(p[1]) > 80, "%s with half_res reads the odd column for both: %d, %d",
                  kCases[i].type, max3(p[0]), max3(p[1]));
        }
    }
    glDeleteTextures(1, &src);
}

/* ---- 4:3 Cropped and 8:7 Cropped -------------------------------------------------------------- */

/* Runs a crop bundle on src into a 720x720 target, which the caller frees. */
static int crop_720(const ts_gl_caps* caps, const char* type, ts_crop crop, GLuint src, int w, int h, int rotation,
                    fbo_target* t) {
    ts_bundle* b = load_builtin(type);
    char err[1024] = "";
    ts_chain* chain = b ? ts_chain_create(b, caps, NULL, err, sizeof(err)) : NULL;
    ts_frame f;
    CHECK(chain != NULL, "%s: %s", type, err);
    ts_bundle_free(b);
    if (chain == NULL) return 0;
    CHECK(fbo_make(t, 720, 720), "720x720");
    f = frame_onto(src, w, h, rotation, t, NULL);
    f.crop = crop;
    f.crop_size = TS_CROP_SIZE_ANDROID;
    CHECK(ts_chain_run(chain, &f) == TS_RUN_OK, "%s at %d runs", type, rotation);
    ts_chain_destroy(chain);
    return 1;
}

/* A w x h picture in columns: r, g and b per column. */
static GLuint columns_source(int w, int h, void (*column)(int x, unsigned char* rgb)) {
    unsigned char* px = (unsigned char*)malloc((size_t)w * (size_t)h * 4);
    GLuint tex;
    int x, y;
    CHECK(px != NULL, "no memory for a %dx%d picture", w, h);
    if (px == NULL) return 0;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            column(x, px + (y * w + x) * 4);
            px[(y * w + x) * 4 + 3] = 255;
        }
    tex = texture_rgba(w, h, px);
    free(px);
    return tex;
}

/* White left of texel column 200, green from it: a 1-texel hard edge. */
static void hard_edge(int x, unsigned char* rgb) {
    rgb[0] = rgb[2] = x < 200 ? 255 : 0;
    rgb[1] = 255;
}

/* Grey with one white column in the middle, and red in the outer ten on each side, which 8:7 Cropped cuts off. */
static void snes_columns(int x, unsigned char* rgb) {
    const int cut = x < 10 || x >= 246;
    rgb[0] = x == 128 || cut ? 255 : 100;
    rgb[1] = rgb[2] = x == 128 ? 255 : cut ? 0 : 100;
}

static void test_crops(const ts_gl_caps* caps) {
    static const int kBlackRows[] = {0, 59, 660, 719};
    GLuint src;
    fbo_target t;
    int x, k, soft = 0;
    unsigned char p[4], centre[4], green[4] = {0, 255, 0, 255};
    /* 640x480 is drawn 800x600 in the middle: 60 black rows at the top and bottom, 40 columns cut each side. */
    src = columns_source(640, 480, hard_edge);
    if (crop_720(caps, "4x3-cropped", TS_CROP_4X3, src, 640, 480, 0, &t)) {
        for (x = 0; x < 720; x += 179) {
            for (k = 0; k < 4; k++) {
                fbo_pixel(&t, x, kBlackRows[k], p);
                CHECK(max3(p) < 8, "4x3-cropped: row %d column %d is not black: %d %d %d", kBlackRows[k], x, p[0], p[1], p[2]);
            }
        }
        for (x = 0; x < 720; x += 719) {
            fbo_pixel(&t, x, 360, p);
            CHECK(p[1] > 245, "4x3-cropped: column %d is not the picture's: the full width is used", x);
        }
        for (k = 60; k < 720; k += 599) {
            fbo_pixel(&t, 360, k, p);
            CHECK(same_rgb(p, green, 4), "4x3-cropped: row %d is not the picture's: %d %d %d", k, p[0], p[1], p[2]);
        }
        fbo_pixel(&t, 360, 360, centre); /* texel (320.4, 240.4): green */
        CHECK(same_rgb(centre, green, 4), "4x3-cropped: the centre is %d %d %d, not the source's green", centre[0],
              centre[1], centre[2]);
        /* Texel column 200 is display x 210 (texel = 0.8 x + 32): plain bilinear blends the white-to-green
         * edge over the display pixels whose centres fall within half a texel of it, 1.25 pixels wide. */
        fbo_pixel(&t, 207, 360, p);
        CHECK(p[0] > 250, "4x3-cropped: the picture's edge is left of column 207 (%d)", p[0]);
        fbo_pixel(&t, 212, 360, p);
        CHECK(p[0] < 5, "4x3-cropped: the picture's edge is right of column 212 (%d)", p[0]);
        for (x = 180; x < 240; x++) {
            fbo_pixel(&t, x, 360, p);
            if (p[0] > 10 && p[0] < 245) soft++;
        }
        CHECK(soft <= 2, "4x3-cropped: the hard edge spreads over %d display pixels", soft);
        fbo_free(&t);
    }
    glDeleteTextures(1, &src);

    /* On a panel turned a quarter the black bars are the panel's left and right columns. */
    src = flat_source(480, 640, 200, 200, 200);
    if (crop_720(caps, "4x3-cropped", TS_CROP_4X3, src, 480, 640, 90, &t)) {
        static const int kAt[4][3] = {{30, 360, 0}, {690, 360, 0}, {360, 30, 1}, {360, 690, 1}};
        for (k = 0; k < 4; k++) {
            fbo_pixel(&t, kAt[k][0], kAt[k][1], p);
            CHECK(kAt[k][2] ? p[0] > 195 : p[0] < 8, "4x3-cropped at 90: panel (%d, %d) is %d", kAt[k][0], kAt[k][1], p[0]);
        }
        fbo_free(&t);
    }
    glDeleteTextures(1, &src);

    /* 8:7 Cropped: a raw 256x224 SNES frame is 8:7 itself, projected 800x720: every row is used, and 12.8
     * columns are cut from each side. */
    src = columns_source(256, 224, snes_columns);
    if (crop_720(caps, "8x7-cropped", TS_CROP_8X7, src, 256, 224, 0, &t)) {
        for (k = 0; k < 720; k += 719) {
            fbo_pixel(&t, 361, k, p); /* texel 128.5 of 256 */
            CHECK(p[0] > 240 && p[1] > 240, "8x7-cropped: row %d does not show the middle column (%d %d %d)", k, p[0],
                  p[1], p[2]);
            fbo_pixel(&t, k, 360, p);
            CHECK(p[0] < 110 && p[1] > 90, "8x7-cropped: column %d shows what the crop cuts off (%d %d %d)", k, p[0],
                  p[1], p[2]);
        }
        fbo_free(&t);
    }
    glDeleteTextures(1, &src);
}

/* ---- Blur Fill -------------------------------------------------------------------------------- */

static const unsigned char kUpper[4] = {180, 120, 60, 255}, kLower[4] = {60, 120, 180, 255};

/* A 4:3 picture with black bars an eighth of its height wide: above and below one colour (tall 0), or left
 * and right of two, kUpper over kLower (tall 1). */
static GLuint barred_source(int w, int h, int tall) {
    unsigned char* px = (unsigned char*)calloc((size_t)w * (size_t)h, 4);
    const int bar = h / 8;
    GLuint tex;
    int x, y;
    CHECK(px != NULL, "no memory for a %dx%d picture", w, h);
    if (px == NULL) return 0;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            const int inside = tall ? x >= bar && x < w - bar : y >= bar && y < h - bar;
            unsigned char* q = px + (y * w + x) * 4;
            if (inside) memcpy(q, tall && y >= h / 2 ? kLower : kUpper, 4);
            q[3] = 255;
        }
    tex = texture_rgba(w, h, px);
    free(px);
    return tex;
}

/* The defaults (bands of 160 pixels, a feather of 40, auto): the picture unchanged, and each black bar the
 * colour of the picture beside it. The blur reaches 72 pixels, so 160 in from the edge it sees one colour. The
 * bands and the bars are the panel's own, the same at every rotation; half-size pictures are a plane that
 * scales them. */
static void test_blur_fill(const ts_gl_caps* caps) {
    static const struct {
        int tall, x, y;
        const unsigned char* want;
        const char* what;
    } kAt[] = {{0, 320, 240, kUpper, "the picture"},      {0, 320, 100, kUpper, "a bright pixel inside the band"},
               {0, 320, 10, kUpper, "the top bar"},       {0, 320, 470, kUpper, "the bottom bar"},
               {1, 320, 100, kUpper, "the upper picture"}, {1, 320, 380, kLower, "the lower picture"},
               {1, 10, 100, kUpper, "the left bar above"}, {1, 629, 100, kUpper, "the right bar above"},
               {1, 10, 380, kLower, "the left bar below"}, {1, 629, 380, kLower, "the right bar below"}};
    ts_bundle* b = load_builtin("blur-fill");
    char err[1024] = "";
    ts_chain* chain = b ? ts_chain_create(b, caps, NULL, err, sizeof(err)) : NULL;
    int tall, half, rotation;
    size_t i;
    CHECK(chain != NULL, "blur-fill: %s", err);
    ts_bundle_free(b);
    if (chain == NULL) return;
    for (tall = 0; tall < 2; tall++)
        for (half = 0; half < 2; half++)
            for (rotation = 0; rotation < 360; rotation += 90) {
                const int w = half ? 320 : 640, h = half ? 240 : 480;
                GLuint src = barred_source(w, h, tall);
                fbo_target t;
                ts_frame f;
                CHECK(fbo_make(&t, 640, 480), "640x480");
                f = frame_onto(src, w, h, rotation, &t, NULL);
                CHECK(ts_chain_run(chain, &f) == TS_RUN_OK, "blur-fill at %d runs", rotation);
                for (i = 0; i < sizeof(kAt) / sizeof(kAt[0]); i++) {
                    unsigned char p[4];
                    if (kAt[i].tall != tall) continue;
                    fbo_pixel(&t, kAt[i].x, kAt[i].y, p);
                    CHECK(same_rgb(p, kAt[i].want, 3), "blur-fill at %d, a %dx%d picture: %s is %d %d %d, not %d %d %d",
                          rotation, w, h, kAt[i].what, p[0], p[1], p[2], kAt[i].want[0], kAt[i].want[1], kAt[i].want[2]);
                }
                fbo_free(&t);
                glDeleteTextures(1, &src);
            }
    ts_chain_destroy(chain);
}

/* ---- The budget ------------------------------------------------------------------------------- */

/* Blur Fill at 640x480: three buffers of 320x240 and the output, 537600 pixels. One pixel less is refused
 * before anything is drawn, and the chain still works after. (The hook writes the status as passes:N.) */
static void test_budget(const ts_gl_caps* caps) {
    const long need = 3L * 320 * 240 + 640L * 480;
    ts_bundle* b = load_builtin("blur-fill");
    char err[1024] = "";
    ts_chain* chain = b ? ts_chain_create(b, caps, NULL, err, sizeof(err)) : NULL;
    unsigned char p[4];
    fbo_target t;
    ts_frame f;
    GLuint src;
    CHECK(chain != NULL, "blur-fill: %s", err);
    ts_bundle_free(b);
    if (chain == NULL) return;
    CHECK(ts_chain_manifest(chain)->sb.pass_count == 4, "blur-fill has %d passes", ts_chain_manifest(chain)->sb.pass_count);
    src = flat_source(640, 480, 200, 100, 50);
    CHECK(fbo_make(&t, 640, 480), "640x480");
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    f = frame_for(src, 640, 480, 0, t.fbo, NULL);
    f.budget_px = need - 1;
    CHECK(ts_chain_run(chain, &f) == TS_RUN_BUDGET, "a chain one pixel over the budget is refused");
    fbo_pixel(&t, 320, 240, p);
    CHECK(p[0] == 0 && p[2] == 255, "a refused chain draws nothing (%d %d %d)", p[0], p[1], p[2]);
    f.budget_px = need;
    CHECK(ts_chain_run(chain, &f) == TS_RUN_OK, "a chain at the budget runs, after a refusal too");
    fbo_pixel(&t, 320, 240, p);
    CHECK(p[0] > 195 && p[2] < 55, "and draws the picture (%d %d %d)", p[0], p[1], p[2]);
    f.budget_px = 1;
    f.test_overlay = 1;
    CHECK(ts_chain_run(chain, &f) == TS_RUN_OK, "the test overlay runs no chain: no budget applies");
    fbo_free(&t);
    glDeleteTextures(1, &src);
    ts_chain_destroy(chain);
}

/* ---- S2: the window's own framebuffer ---------------------------------------------------------- */

/* A format-1 bundle in memory: its lines after "needs es100", and the source of its one pass. */
static ts_bundle* f1_bundle(const char* items, const char* source) {
    char text[1024];
    char err[256] = "";
    ts_bundle* b = (ts_bundle*)calloc(1, sizeof(*b));
    CHECK(b != NULL, "no memory for a bundle");
    if (b == NULL) return NULL;
    snprintf(text, sizeof(text), "needs es100\n%s", items);
    if (!ts_manifest_parse(text, strlen(text), &b->manifest, err, sizeof(err))) {
        CHECK(0, "format-1 manifest: %s", err);
        free(b);
        return NULL;
    }
    b->sources[0] = strdup(source); /* pass 0, slot 0: format 1's one file */
    return b;
}

/* A copy with this pass line, from a bottom-up source into framebuffer 0, whose rows run from the bottom:
 * the picture comes out the right way up and not mirrored, at 0 and 90. */
static void s2_window(const ts_gl_caps* caps, const char* pass_line) {
    char err[512] = "";
    ts_bundle* b = f1_bundle(pass_line, kF1Copy);
    ts_chain* c = b ? ts_chain_create(b, caps, NULL, err, sizeof(err)) : NULL;
    int rotation, k;
    CHECK(c != NULL, "'%s': chain: %s", pass_line, err);
    ts_bundle_free(b);
    if (c == NULL) return;
    for (rotation = 0; rotation <= 90; rotation += 90) {
        GLuint src = quads_source(2, 2, 0, 0, 2, 2, 1);
        ts_frame f = frame_for(src, 2, 2, rotation, 0, NULL);
        ts_run_result rr;
        int got[4];
        f.source_y_up = 1;
        f.target_w = WIN_W;
        f.target_h = WIN_H;
        f.target_y_up = 1;
        rr = ts_chain_run(c, &f);
        CHECK(rr == TS_RUN_OK, "'%s' at %d: run gave %d", pass_line, rotation, (int)rr);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        for (k = 0; k < 4; k++) {
            unsigned char p[4] = {0};
            int x, y;
            corner_at(k, WIN_W, WIN_H, &x, &y);
            glReadPixels(x, WIN_H - 1 - y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p); /* glReadPixels' row 0 is the bottom */
            got[k] = lit(p);
        }
        CHECK_QUADS(got, kQuads, "'%s' at %d in the window", pass_line, rotation);
        glDeleteTextures(1, &src);
    }
    ts_chain_destroy(c);
}

static void test_s2_window(const ts_gl_caps* caps) {
    s2_window(caps, "pass 0 p.glsl\n");                             /* viewport:1, drawn straight into framebuffer 0 */
    s2_window(caps, "pass 0 p.glsl scale=source:1\n");              /* its own target, then the turned copy */
    s2_window(caps, "pass 0 p.glsl scale=absolute:3,absolute:5\n"); /* the same, at a size unrelated to either */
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
/* Format 1's kF1Where and kF1Mirror. */
static const char kF2Where[] = F2_VERTEX "void main() { FragColor = vec4(step(0.5, vTex), 0.0, 1.0); }\n#endif\n";
static const char kF2Mirror[] = F2_VERTEX "uniform sampler2D Source;\n"
                                          "void main() { FragColor = texture(Source, vec2(1.0 - vTex.x, vTex.y)); }\n#endif\n";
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
static const char kF2Red[] = F2_VERTEX "void main() { FragColor = vec4(1.0, 0.0, 0.0, 1.0); }\n#endif\n";
/* A fifth of green per frame, so one frame's output is told from the next. */
static const char kF2Fifths[] = F2_VERTEX "uniform uint FrameCount;\n"
                                          "void main() { FragColor = vec4(0.0, float(FrameCount) * 0.2, 0.0, 1.0); }\n#endif\n";
/* Every value and texture a bind line can name, one per pixel column (kProbe says what each shows). A size
 * shows its width and height in red and green, and half of width x 1/width and height x 1/height in blue
 * and alpha: 128 when the reciprocals are right. */
static const char kF2Probe[] = F2_VERTEX
    "uniform vec4 SourceSize, OriginalSize, OutputSize, FinalViewportSize, PassOutputSize0, PassFeedbackSize1;\n"
    "uniform vec4 OriginalHistorySize1;\n"
    "uniform vec2 LutSize;\n"
    "uniform sampler2D Original, Source, PassOutput0, PassFeedback1, Lut, OriginalHistory1;\n"
    "uniform highp int FrameDirection;\n"
    "uniform highp uint Rotation, FrameTimeDelta;\n"
    "uniform float OriginalAspect, OriginalAspectRotated, OriginalFPS, Legacy;\n"
    "uniform bool Subframes;\n"
    "uniform vec4 Extra[2];\n"
    "vec4 size(vec4 s) { return vec4(s.xy / 255.0, 0.5 * s.x * s.z, 0.5 * s.y * s.w); }\n"
    "vec4 value(float v) { return vec4(v, 1.0, 0.0, 1.0); }\n"
    "vec4 tex(sampler2D s) { return textureLod(s, vec2(0.5), 0.0); }\n"
    "void main() {\n"
    "    int i = int(gl_FragCoord.x);\n"
    "    vec4 c = vec4(0.0);\n"
    "    if (i == 0) c = size(SourceSize);\n"
    "    if (i == 1) c = size(OriginalSize);\n"
    "    if (i == 2) c = size(OutputSize);\n"
    "    if (i == 3) c = size(FinalViewportSize);\n"
    "    if (i == 4) c = size(PassOutputSize0);\n"
    "    if (i == 5) c = size(PassFeedbackSize1);\n"
    "    if (i == 6) c = size(OriginalHistorySize1);\n"
    "    if (i == 7) c = vec4(LutSize / 255.0, 0.0, 1.0);\n"
    "    if (i == 8) c = tex(Original);\n"
    "    if (i == 9) c = tex(Source);\n"
    "    if (i == 10) c = tex(PassOutput0);\n"
    "    if (i == 11) c = tex(PassFeedback1);\n"
    "    if (i == 12) c = tex(Lut);\n"
    "    if (i == 13) c = tex(OriginalHistory1);\n"
    "    if (i == 14) c = value(0.5 * float(FrameDirection));\n"
    "    if (i == 15) c = value(float(Rotation));\n"
    "    if (i == 16) c = value(0.5 * OriginalAspect);\n"
    "    if (i == 17) c = value(0.5 * OriginalAspectRotated);\n"
    "    if (i == 18) c = value(Subframes ? 1.0 : 0.0);\n"
    "    if (i == 19) c = value(Legacy + Extra[0].x + Extra[1].x);\n"
    "    if (i == 20) c = value(OriginalFPS / 100.0);\n"
    "    if (i == 21) c = vec4(float(FrameTimeDelta) / 100000.0, float(FrameTimeDelta) / 1000000.0, 0.0, 1.0);\n"
    "    FragColor = c;\n"
    "}\n#endif\n";
/* A .slang pass's block as shaderc writes it: plain uniforms in a struct, one with no bind line. */
static const char kF2Member[] = F2_VERTEX "struct TPFBlock { highp float Level; highp float Unread; };\n"
                                          "uniform TPFBlock TPF;\n"
                                          "void main() { FragColor = vec4(TPF.Level, TPF.Unread, 0.0, 1.0); }\n#endif\n";
/* A uniform block, which thimsy-shaderc never writes and the bind table cannot name. */
static const char kF2Block[] = F2_VERTEX "layout(std140) uniform Settings { float Amount; };\n"
                                         "void main() { FragColor = vec4(Amount); }\n#endif\n";
static const char kF2Broken[] = F2_VERTEX "void main() { FragColor = NoSuchThing; }\n#endif\n";
/* Its fragment stage reads what its vertex stage never writes. */
static const char kF2Unlinked[] = F2_VERTEX "in vec4 vMissing;\nvoid main() { FragColor = vMissing; }\n#endif\n";
/* The pixel's own position in the target being drawn. */
static const char kF2FragCoord[] = F2_VERTEX "void main() { FragColor = vec4(gl_FragCoord.xy / 255.0, 0.0, 1.0); }\n#endif\n";
/* The sizes a pass is told and the ones it has: SourceSize, OriginalSize, Original's texture, OutputSize,
 * then (from column 4) Original itself. */
static const char kF2Original[] = F2_VERTEX
    "uniform vec4 SourceSize, OriginalSize, OutputSize;\n"
    "uniform highp sampler2D Original;\n"
    "void main() {\n"
    "    int i = int(gl_FragCoord.x);\n"
    "    vec2 v = i == 0 ? SourceSize.xy : i == 1 ? OriginalSize.xy : i == 2 ? vec2(textureSize(Original, 0)) : OutputSize.xy;\n"
    "    FragColor = i < 4 ? vec4(v / 255.0, 0.0, 1.0) : vec4(texture(Original, vTex).rgb, 1.0);\n"
    "}\n#endif\n";
/* Original and the two before it, a colour each. */
static const char kF2History2[] = F2_VERTEX
    "uniform sampler2D Original, OriginalHistory1, OriginalHistory2;\n"
    "void main() { FragColor = vec4(texture(Original, vTex).r, texture(OriginalHistory1, vTex).r, "
    "texture(OriginalHistory2, vTex).r, 1.0); }\n#endif\n";
/* 200, 100 and 50 of 255, and as whole numbers 100, 50 and 25. */
static const char kF2Levels[] = F2_VERTEX "void main() { FragColor = vec4(200.0, 100.0, 50.0, 255.0) / 255.0; }\n#endif\n";
static const char kF2Whole[] = "#if defined(VERTEX)\n"
                               "layout(location = 0) in vec4 Position;\n"
                               "uniform mat4 MVP;\n"
                               "void main() { gl_Position = MVP * Position; }\n"
                               "#elif defined(FRAGMENT)\n"
                               "precision highp float;\nprecision highp int;\n"
                               "out %svec4 FragColor;\n"
                               "void main() { FragColor = %svec4(100, 50, 25, 1); }\n#endif\n";
static const char kF2ReadWhole[] = F2_VERTEX "uniform highp %ssampler2D Source;\n"
                                             "void main() { FragColor = vec4(vec3(texture(Source, vTex).rgb) / 255.0, 1.0); }\n"
                                             "#endif\n";
/* The copy for a GLES 2 context, red and blue exchanged so that it shows which variant ran. */
static const char kF2Copy100[] = "#if defined(VERTEX)\n"
                                 "attribute vec4 Position;\nattribute vec2 TexCoord;\n"
                                 "uniform mat4 MVP;\nvarying vec2 vTex;\n"
                                 "void main() { vTex = TexCoord; gl_Position = MVP * Position; }\n"
                                 "#elif defined(FRAGMENT)\n"
                                 "precision mediump float;\nvarying vec2 vTex;\nuniform sampler2D Source;\n"
                                 "void main() { gl_FragColor = texture2D(Source, vTex).bgra; }\n#endif\n";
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
    CHECK(b != NULL, "no memory for a bundle");
    if (b == NULL) return NULL;
    CHECK(strlen(F2_HEADER) + strlen(items) < sizeof(text), "the manifest is too long for this helper");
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

/* What the panel shows, by quarters in kQuads' order, of a picture turned clockwise by 0, 90, 180 and 270.
 * Both tables are written down from that sentence alone. A picture that only passes through leaves the
 * panel as it came in at every rotation, so neither chain here does that: one shows where the chain
 * believes each pixel is, the other mirrors the picture as the user sees it, which on a panel turned a
 * quarter swaps top and bottom. */
static const int kWhereOnPanel[4][4] = {
    {0, RED, GREEN, RED | GREEN}, /* red: the picture's right half; green: its lower half */
    {GREEN, 0, RED | GREEN, RED},
    {RED | GREEN, GREEN, RED, 0},
    {RED, RED | GREEN, 0, GREEN}};
static const int kMirrorOnPanel[4][4] = {
    {GREEN, RED, WHITE, BLUE}, {BLUE, WHITE, RED, GREEN}, {GREEN, RED, WHITE, BLUE}, {BLUE, WHITE, RED, GREEN}};

/* Chain c at every rotation, with the source's and the target's rows from the top or the bottom, each on
 * its own; the picture and the output have different sizes and shapes. */
static void run_orientation(ts_chain* c, const char* what, const int want[4][4]) {
    int r, up;
    for (r = 0; r < 4; r++) {
        for (up = 0; up < 4; up++) {
            const int source_up = up & 1, target_up = up >> 1;
            GLuint src = quads_source(32, 24, 0, 0, 32, 24, source_up);
            fbo_target t;
            ts_frame f;
            int got[4];
            CHECK(fbo_make(&t, 48, 64), "a 48x64 target");
            f = frame_onto(src, 32, 24, r * 90, &t, NULL);
            f.source_y_up = source_up;
            f.target_y_up = target_up;
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "%s at %d runs", what, r * 90);
            quads_read(&t, target_up, got);
            CHECK_QUADS(got, want[r], "%s at %d, source rows from the %s, target rows from the %s", what, r * 90,
                        source_up ? "bottom" : "top", target_up ? "bottom" : "top");
            fbo_free(&t);
            glDeleteTextures(1, &src);
        }
    }
}

/* run_orientation of bundle b, which is freed before the chain runs, as the hook does. */
static void check_orientation(const ts_gl_caps* caps, ts_bundle* b, const char* what, const int want[4][4]) {
    char err[512] = "";
    ts_chain* c = b ? ts_chain_create(b, caps, NULL, err, sizeof(err)) : NULL;
    CHECK(c != NULL, "%s: %s", what, err);
    ts_bundle_free(b);
    if (c == NULL) return;
    run_orientation(c, what, want);
    ts_chain_destroy(c);
}

/* The runner turns the picture upright for the chain, and the chain's output back for the panel: both
 * bundle formats, drawn straight into the target (viewport:1) and through a target of its own (source:1). */
static void test_orientation(const ts_gl_caps* caps) {
    static const char kOwnF1[] = "pass 0 p.glsl scale=source:1 filter=nearest\n";
    static const char kBinds[] = "bind 0 MVP mvp\nbind 0 Source source\n";
    static const char kOwnF2[] =
        "pass 0 p0 scale=source:1,source:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
        "bind 0 MVP mvp\nbind 0 Source source\n";
    char straight[256];
    const char* where[1] = {kF2Where};
    const char* mirror[1] = {kF2Mirror};
    check_orientation(caps, f1_bundle("pass 0 p.glsl filter=nearest\n", kF1Where), "format 1, where", kWhereOnPanel);
    check_orientation(caps, f1_bundle(kOwnF1, kF1Where), "format 1, where, own target", kWhereOnPanel);
    check_orientation(caps, f1_bundle("pass 0 p.glsl filter=nearest\n", kF1Mirror), "format 1, mirror", kMirrorOnPanel);
    check_orientation(caps, f1_bundle(kOwnF1, kF1Mirror), "format 1, mirror, own target", kMirrorOnPanel);
    snprintf(straight, sizeof(straight), "%s%s", F2_PASS0, kBinds);
    check_orientation(caps, f2_bundle(straight, where, 1), "format 2, where", kWhereOnPanel);
    check_orientation(caps, f2_bundle(kOwnF2, where, 1), "format 2, where, own target", kWhereOnPanel);
    check_orientation(caps, f2_bundle(straight, mirror, 1), "format 2, mirror", kMirrorOnPanel);
    check_orientation(caps, f2_bundle(kOwnF2, mirror, 1), "format 2, mirror, own target", kMirrorOnPanel);
}

/* The mirror through a target of its own, in format 2. */
static ts_bundle* own_mirror(void) {
    const char* text[1] = {kF2Mirror};
    return f2_bundle("pass 0 p0 scale=source:1,source:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
                     "bind 0 MVP mvp\nbind 0 Source source\n",
                     text, 1);
}

/* Path S2 runs in the game's context, between two of its draws: whatever the game left set, the chain
 * draws the same picture. */
static void test_other_state(const ts_gl_caps* caps) {
    static const GLfloat kZeros[16] = {0};
    static const char* const kWhat[3] = {"format 1", "format 2", "a legacy pass's COLOR"};
    static const int kWhite[4] = {WHITE, WHITE, WHITE, WHITE};
    const char* color[1] = {kF2Color};
    ts_bundle* bundles[3];
    GLuint vao = 0, vbo = 0, depth = 0;
    int i;
    bundles[0] = f1_bundle("pass 0 p.glsl scale=source:1 filter=nearest\n", kF1Mirror);
    bundles[1] = own_mirror();
    bundles[2] = f2_bundle(F2_PASS0 "bind 0 MVP mvp\n", color, 1);
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glGenRenderbuffers(1, &depth);
    for (i = 0; i < 3; i++) {
        char err[512] = "";
        ts_chain* c = bundles[i] ? ts_chain_create(bundles[i], caps, NULL, err, sizeof(err)) : NULL;
        GLuint src;
        fbo_target t;
        ts_frame f;
        ts_run_result rr;
        int got[4];
        CHECK(c != NULL, "%s: %s", kWhat[i], err);
        ts_bundle_free(bundles[i]);
        if (c == NULL) continue;
        src = quads_source(32, 24, 0, 0, 32, 24, 0);
        CHECK(fbo_make(&t, 48, 64), "a 48x64 target");
        /* Depth and stencil for the game's tests to fail against. */
        glBindRenderbuffer(GL_RENDERBUFFER, depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 48, 64);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
        CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "the target with depth and stencil");
        f = frame_onto(src, 32, 24, 90, &t, NULL);

        glEnableVertexAttribArray(2); /* vertex array 0 has an array of the game's, all 0 */
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 0, kZeros);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(kZeros), kZeros, GL_STATIC_DRAW);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ZERO, GL_ONE);
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 1, 1);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT_AND_BACK);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_NEVER);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_NEVER, 0, 0xff);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
        glViewport(0, 0, 1, 1);
        glActiveTexture(GL_TEXTURE5);

        rr = ts_chain_run(c, &f);

        glDisable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ZERO);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glDisable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDisable(GL_STENCIL_TEST);
        glStencilFunc(GL_ALWAYS, 0, 0xff);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glDisableVertexAttribArray(2);
        glActiveTexture(GL_TEXTURE0);

        CHECK(rr == TS_RUN_OK, "%s in another program's GL state: run gave %d", kWhat[i], (int)rr);
        quads_read(&t, 0, got);
        CHECK_QUADS(got, i == 2 ? kWhite : kMirrorOnPanel[1], "%s in another program's GL state", kWhat[i]);
        fbo_free(&t);
        glDeleteTextures(1, &src);
        ts_chain_destroy(c);
    }
    glDeleteRenderbuffers(1, &depth);
    glDeleteBuffers(1, &vbo);
    glDeleteVertexArrays(1, &vao);
}

/* The two contexts a chain meets on path S2: it is made on the hook's compile thread, in a context that
 * shares the game's objects, and runs in the game's; and when the game's context is gone, its memory is
 * freed with no GL call that could hit another context's objects. */
static void test_chain_life(const ts_gl_caps* caps) {
    second_context s;
    char err[512] = "";
    ts_bundle* b = own_mirror();
    ts_chain* c;
    if (b == NULL) return; /* counted by f2_bundle */
    CHECK(second_up(&s, 1), "a second context that shares this one's objects");
    c = ts_chain_create(b, caps, NULL, err, sizeof(err));
    second_down(&s);
    CHECK(c != NULL, "a chain made in a shared context: %s", err);
    if (c) {
        run_orientation(c, "made in a shared context", kMirrorOnPanel);
        ts_chain_destroy(c);
    }
    CHECK(second_up(&s, 0), "a second context of its own");
    c = ts_chain_create(b, caps, NULL, err, sizeof(err));
    CHECK(c != NULL, "a chain in a context of its own: %s", err);
    if (c) run_orientation(c, "in a context of its own", kMirrorOnPanel);
    second_down(&s);
    if (c) {
        /* This context's chain has the same object names as the lost one's: forgetting that leaves it whole. */
        ts_chain* here = ts_chain_create(b, caps, NULL, err, sizeof(err));
        CHECK(here != NULL, "a chain here: %s", err);
        ts_chain_forget(c);
        CHECK(glGetError() == GL_NO_ERROR, "forgetting a chain makes no GL call");
        if (here) {
            run_orientation(here, "after another context's chain was forgotten", kMirrorOnPanel);
            ts_chain_destroy(here);
        }
    }
    ts_bundle_free(b);
}

/* The bind table: a param's live value and its default, FrameCount with its pass's mod, OutputSize of
 * an original scale, a legacy pass's COLOR; a uniform the table does not name is refused, unless it is
 * a member of a .slang pass's block. */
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
    {
        /* The shader reads Unread, so that every driver reports it, as some report members no pass reads. */
        const char* text[1] = {kF2Member};
        ts_bundle* b = f2_bundle(F2_PASS0 "param Level file:Level 1 0 1 0.1\n"
                                          "bind 0 MVP mvp\nbind 0 TPF.Level param:Level\n",
                                 text, 1);
        ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "a block member with no bind line does not refuse the pass: %s", err);
        if (c) {
            CHECK(f2_run_pixel(c, src, 64, 48, NULL, 0, 5, 5, p) == TS_RUN_OK && p[0] > 250 && p[1] == 0,
                  "the member with a line is set, the other stays at 0 (%d %d)", p[0], p[1]);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    glDeleteTextures(1, &src);
}

/* Lays one colour into LUT i of a bundle in memory. */
static void flat_lut(ts_bundle* b, int i, unsigned char r, unsigned char g, unsigned char bl) {
    const int n = b->manifest.sb.luts[i].width * b->manifest.sb.luts[i].height;
    int k;
    b->luts[i] = (unsigned char*)malloc((size_t)n * 4);
    CHECK(b->luts[i] != NULL, "no memory for a LUT");
    for (k = 0; k < n && b->luts[i] != NULL; k++) {
        b->luts[i][k * 4] = r;
        b->luts[i][k * 4 + 1] = g;
        b->luts[i][k * 4 + 2] = bl;
        b->luts[i][k * 4 + 3] = 255;
    }
}

typedef struct {
    const char* what;
    unsigned char want[4];
} probe_row;

/* One row per probe column. (x, y) of column i is (x0 + i * dx, y0 + i * dy). */
static void check_probe(const fbo_target* t, const probe_row* rows, int count, int x0, int dx, int y0, int dy) {
    int i;
    for (i = 0; i < count; i++) {
        const unsigned char* w = rows[i].want;
        unsigned char p[4] = {0};
        fbo_pixel(t, x0 + i * dx, y0 + i * dy, p);
        CHECK(same_rgb(p, w, 2) && p[3] + 2 >= w[3] && p[3] <= w[3] + 2, "%s shows %d %d %d %d, not %d %d %d %d", rows[i].what, p[0], p[1],
              p[2], p[3], w[0], w[1], w[2], w[3]);
    }
}

/* Every kind of the bind table that has a value of its own, in one pass that reads six textures: a 64x48
 * picture, passes of 32x12, 16x6 and 40x20, and an 80x40 output, so no two sizes are alike. Frame 2 is
 * looked at, blue after a white frame 1. */
static void test_f2_bind_kinds(const ts_gl_caps* caps) {
    static const char kItems[] =
        "pass 0 p0 scale=original:0.5,original:0.25 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
        "pass 1 p1 scale=source:0.5,source:0.5 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
        "pass 2 p2 scale=absolute:40,absolute:20 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
        "lut Lut lut.rgba 8 4 nearest edge 0\nhistory 1\nfeedback 1\n"
        "bind 0 MVP mvp\nbind 1 MVP mvp\nbind 1 FrameCount frame-count\nbind 2 MVP mvp\n"
        "bind 2 SourceSize source-size\nbind 2 OriginalSize original-size\nbind 2 OutputSize output-size\n"
        "bind 2 FinalViewportSize final-viewport-size\nbind 2 PassOutputSize0 pass-output-size:0\n"
        "bind 2 PassFeedbackSize1 pass-feedback-size:1\nbind 2 OriginalHistorySize1 history-size:1\n"
        "bind 2 LutSize lut-size:Lut vec2\nbind 2 Original original\nbind 2 Source source\n"
        "bind 2 PassOutput0 pass-output:0\nbind 2 PassFeedback1 pass-feedback:1\nbind 2 Lut lut:Lut\n"
        "bind 2 OriginalHistory1 history:1\nbind 2 FrameDirection frame-direction\nbind 2 Rotation rotation\n"
        "bind 2 FrameTimeDelta frame-time-delta\nbind 2 OriginalAspect original-aspect\n"
        "bind 2 OriginalAspectRotated original-aspect-rotated\nbind 2 OriginalFPS original-fps\n"
        "bind 2 Legacy unset\nbind 2 Subframes subframes\nbind 2 Extra zero\n";
    static const probe_row kProbe[] = {{"SourceSize", {16, 6, 128, 128}},
                                       {"OriginalSize", {64, 48, 128, 128}},
                                       {"OutputSize", {40, 20, 128, 128}},
                                       {"FinalViewportSize", {80, 40, 128, 128}},
                                       {"PassOutputSize0", {32, 12, 128, 128}},
                                       {"PassFeedbackSize1", {16, 6, 128, 128}},
                                       {"OriginalHistorySize1", {64, 48, 128, 128}},
                                       {"LutSize, a vec2", {8, 4, 0, 255}},
                                       {"Original", {0, 0, 255, 255}},
                                       {"Source, pass 1 of this frame", {0, 102, 0, 255}},
                                       {"PassOutput0", {255, 0, 0, 255}},
                                       {"PassFeedback1, pass 1 of the last frame", {0, 51, 0, 255}},
                                       {"Lut", {255, 255, 0, 255}},
                                       {"OriginalHistory1", {255, 255, 255, 255}},
                                       {"FrameDirection, an int", {128, 255, 0, 255}},
                                       {"Rotation, a uint", {0, 255, 0, 255}},
                                       {"OriginalAspect", {170, 255, 0, 255}},
                                       {"OriginalAspectRotated", {170, 255, 0, 255}},
                                       {"Subframes, a bool", {255, 255, 0, 255}},
                                       {"zero in an array, and unset", {0, 255, 0, 255}},
                                       {"OriginalFPS before a second has passed", {153, 255, 0, 255}},
                                       {"FrameTimeDelta", {51, 5, 0, 255}}};
    /* A third frame 0.98 s later closes the first window of a second: two frames in it. */
    static const probe_row kLater[] = {{"OriginalFPS", {5, 255, 0, 255}}, {"FrameTimeDelta", {255, 250, 0, 255}}};
    const char* text[3] = {kF2Red, kF2Fifths, kF2Probe};
    char err[512] = "";
    gs_status st = GS_STATUS_OK;
    GLuint white = flat_source(64, 48, 255, 255, 255), blue = flat_source(64, 48, 0, 0, 255);
    ts_bundle* b = f2_bundle(kItems, text, 3);
    ts_chain* c;
    fbo_target t;
    ts_frame f;
    if (b) flat_lut(b, 0, 255, 255, 0);
    c = f2_chain(b, caps, &st, err, sizeof(err));
    CHECK(c != NULL, "the probe chain: %s", err);
    ts_bundle_free(b);
    CHECK(fbo_make(&t, 80, 40), "an 80x40 target");
    if (c) {
        f = frame_onto(white, 64, 48, 0, &t, NULL);
        f.frame_count = 1;
        f.present_ns = 1000000000LL;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "probe frame 1");
        f.source_tex = blue;
        f.frame_count = 2;
        f.present_ns = 1020000000LL;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "probe frame 2");
        check_probe(&t, kProbe, (int)(sizeof(kProbe) / sizeof(kProbe[0])), 0, 2, 20, 0);
        f.present_ns = 2000000000LL;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "probe frame 3");
        check_probe(&t, kLater, 2, 40, 2, 20, 0);
        f.advance = 0;
        f.present_ns = 5000000000LL;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "probe replay");
        check_probe(&t, kLater, 2, 40, 2, 20, 0); /* a replay is no frame: the times stay */
        ts_chain_destroy(c);
    }
    fbo_free(&t);
    glDeleteTextures(1, &white);
    glDeleteTextures(1, &blue);
}

/* Format 1's values by name, on a panel turned to 90: a 30x20 picture (20x30 on the panel), an output of
 * 96x48 (48x96), a pass of 15x10 and the probe of 24x12, so no two sizes are alike. */
static void test_f1_uniforms(const ts_gl_caps* caps) {
    static const char kSource[] = F1_VERTEX
        "uniform vec2 uLogicalSize, uTargetSize, uPanelSize;\n"
        "uniform vec4 OutputSize, FinalViewportSize, SourceSize, OriginalSize, FirstSize, PassOutputSize0;\n"
        "uniform float uFrameCount, uScanAngleDeg;\n"
        "uniform int FrameDirection;\n"
        "uniform sampler2D First, PassOutput0, Lut;\n"
        "vec4 size(vec4 s) { return vec4(s.xy / 255.0, 0.5 * s.x * s.z, 0.5 * s.y * s.w); }\n"
        "void main() {\n"
        "    int i = int(gl_FragCoord.x);\n"
        "    vec4 c = vec4(0.0);\n"
        "    if (i == 0) c = vec4(uLogicalSize / 255.0, 0.0, 1.0);\n"
        "    if (i == 1) c = vec4(uTargetSize / 255.0, 0.0, 1.0);\n"
        "    if (i == 2) c = vec4(uPanelSize / 255.0, 0.0, 1.0);\n"
        "    if (i == 3) c = size(OutputSize);\n"
        "    if (i == 4) c = size(FinalViewportSize);\n"
        "    if (i == 5) c = size(SourceSize);\n"
        "    if (i == 6) c = size(OriginalSize);\n"
        "    if (i == 7) c = size(FirstSize);\n"
        "    if (i == 8) c = size(PassOutputSize0);\n"
        "    if (i == 9) c = vec4(uFrameCount / 255.0, uScanAngleDeg / 255.0, 0.5 * float(FrameDirection), 1.0);\n"
        "    if (i == 10) c = TS_TEX(First, vec2(0.5));\n"
        "    if (i == 11) c = TS_TEX(PassOutput0, vec2(0.5));\n"
        "    if (i == 12) c = TS_TEX(Lut, vec2(0.5));\n"
        "    TS_FRAG_COLOR = c;\n"
        "}\n#endif\n";
    static const char kRed[] = F1_VERTEX "void main() { TS_FRAG_COLOR = vec4(1.0, 0.0, 0.0, 1.0); }\n#endif\n";
    static const probe_row kProbe[] = {{"uLogicalSize", {96, 48, 0, 255}},
                                       {"uTargetSize", {24, 12, 0, 255}},
                                       {"uPanelSize", {48, 96, 0, 255}},
                                       {"OutputSize", {24, 12, 128, 128}},
                                       {"FinalViewportSize", {96, 48, 128, 128}},
                                       {"SourceSize", {15, 10, 128, 128}},
                                       {"OriginalSize", {30, 20, 128, 128}},
                                       {"an alias's size", {15, 10, 128, 128}},
                                       {"PassOutputSize0", {15, 10, 128, 128}},
                                       {"uFrameCount, uScanAngleDeg, FrameDirection", {7, 90, 128, 255}},
                                       {"an alias", {255, 0, 0, 255}},
                                       {"PassOutput0", {255, 0, 0, 255}},
                                       {"a LUT", {255, 255, 0, 255}}};
    GLuint src = flat_source(20, 30, 0, 0, 255);
    ts_bundle* b = f1_bundle("pass 0 first.glsl scale=source:0.5 alias=First\n"
                             "pass 1 probe.glsl scale=absolute:24,absolute:12\n"
                             "lut Lut lut.rgba 8 4 nearest clamp 0\n", kRed);
    int es;
    if (b) {
        b->sources[1 * TS_SOURCE_SLOTS] = strdup(kSource);
        flat_lut(b, 0, 255, 255, 0);
    }
    for (es = 2; es <= 3 && b != NULL; es++) {
        ts_gl_caps k = *caps;
        char err[512] = "";
        ts_chain* c;
        k.gles_major = es;
        c = ts_chain_create(b, &k, NULL, err, sizeof(err));
        CHECK(c != NULL, "the format-1 probe chain, GLES %d: %s", es, err);
        if (c) {
            fbo_target t;
            ts_frame f;
            CHECK(fbo_make(&t, 48, 96), "a 48x96 target");
            f = frame_onto(src, 20, 30, 90, &t, NULL);
            f.frame_count = 7;
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "the format-1 probe runs");
            /* Column i of the probe covers the user's columns 4 i to 4 i + 3: panel rows, near its right side. */
            check_probe(&t, kProbe, (int)(sizeof(kProbe) / sizeof(kProbe[0])), 45, 0, 1, 4);
            fbo_free(&t);
            ts_chain_destroy(c);
        }
    }
    ts_bundle_free(b);
    glDeleteTextures(1, &src);
}

/* A pass's filter and wrap, on a 2x2 picture whose left column is black and right one white. */
static void test_f2_sampling(const ts_gl_caps* caps) {
    static const unsigned char kPx[16] = {0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255};
    static const struct {
        const char* filter;
        const char* wrap;
        const char* source;
        int size, x, lo, hi;
    } kCases[] = {
        /* 8 pixels across: column 3 is at texel 0.875, three eighths of the way from the black to the white. */
        {"nearest", "edge", kF2Copy, 8, 3, 0, 4},
        {"linear", "edge", kF2Copy, 8, 3, 90, 101},
        {"unspec", "edge", kF2Copy, 8, 3, 90, 101},
        /* 12 across a picture shown three times (kF2Outside): columns 0 and 2 are left of it, at -0.875 and
         * -0.375 of its width. */
        {"nearest", "edge", kF2Outside, 12, 0, 0, 4},
        {"nearest", "edge", kF2Outside, 12, 2, 0, 4},
        {"nearest", "repeat", kF2Outside, 12, 0, 0, 4},
        {"nearest", "repeat", kF2Outside, 12, 2, 251, 255},
        {"nearest", "mirror", kF2Outside, 12, 0, 251, 255},
        {"nearest", "mirror", kF2Outside, 12, 2, 0, 4}};
    GLuint src = texture_rgba(2, 2, kPx);
    size_t i;
    for (i = 0; i < sizeof(kCases) / sizeof(kCases[0]); i++) {
        char items[512], err[512] = "";
        const char* text[1];
        gs_status st = GS_STATUS_OK;
        ts_bundle* b;
        ts_chain* c;
        text[0] = kCases[i].source;
        snprintf(items, sizeof(items),
                 "pass 0 p0 scale=viewport:1,viewport:1 filter=%s wrap=%s mipmap=0 format=rgba8 variants=es300\n"
                 "bind 0 MVP mvp\nbind 0 Source source\n",
                 kCases[i].filter, kCases[i].wrap);
        b = f2_bundle(items, text, 1);
        c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "%s and %s: %s", kCases[i].filter, kCases[i].wrap, err);
        if (c) {
            fbo_target t;
            ts_frame f;
            unsigned char p[4];
            CHECK(fbo_make(&t, kCases[i].size, kCases[i].size), "a target");
            f = frame_onto(src, 2, 2, 0, &t, NULL);
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "%s and %s run", kCases[i].filter, kCases[i].wrap);
            fbo_pixel(&t, kCases[i].x, kCases[i].size / 2, p);
            CHECK(p[0] >= kCases[i].lo && p[0] <= kCases[i].hi, "%s and %s: column %d of %d is %d, not %d to %d",
                  kCases[i].filter, kCases[i].wrap, kCases[i].x, kCases[i].size, p[0], kCases[i].lo, kCases[i].hi);
            fbo_free(&t);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    glDeleteTextures(1, &src);
}

/* Every target format, written by one pass and read by the next: the channels it has come back, the others
 * as 0, and none falls back. */
static void test_f2_formats(const ts_gl_caps* caps) {
    GLuint src = flat_source(8, 8, 0, 0, 0);
    int i;
    for (i = 0; i < SB_FMT_COUNT; i++) {
        const sb_format_row* row = &sb_format_rows()[i];
        const char* name = row->name;
        const int channels = strncmp(name, "rgba", 4) == 0 || strncmp(name, "rgb10", 5) == 0 || strncmp(name, "srgb", 4) == 0
                                 ? 3
                                 : strncmp(name, "rg", 2) == 0 ? 2 : 1;
        const char* sign = strstr(name, "ui") != NULL ? "u" : "i";
        unsigned char want[4] = {200, 100, 50, 255}, p[4] = {0};
        char items[768], writer[1024], reader[1024], err[512] = "";
        const char* text[2];
        gs_status st = GS_STATUS_OK;
        ts_bundle* b;
        ts_chain* c;
        int k;
        if (row->is_int) {
            snprintf(writer, sizeof(writer), kF2Whole, sign, sign);
            snprintf(reader, sizeof(reader), kF2ReadWhole, sign);
        }
        for (k = 0; k < 3; k++) want[k] = (unsigned char)(k >= channels ? 0 : row->is_int ? want[k] / 2 : want[k]);
        text[0] = row->is_int ? writer : kF2Levels;
        text[1] = row->is_int ? reader : kF2Copy;
        snprintf(items, sizeof(items),
                 "pass 0 p0 scale=source:1,source:1 filter=nearest wrap=edge mipmap=0 format=%s variants=es300\n"
                 "pass 1 p1 scale=viewport:1,viewport:1 filter=linear wrap=edge mipmap=0 format=rgba8 variants=es300\n"
                 "bind 0 MVP mvp\nbind 1 MVP mvp\nbind 1 Source source\n",
                 name);
        b = f2_bundle(items, text, 2);
        c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "%s: %s", name, err);
        if (c) {
            CHECK(f2_run_pixel(c, src, 8, 8, NULL, 0, 4, 4, p) == TS_RUN_OK, "%s runs", name);
            CHECK(ts_chain_note(c)[0] == '\0', "%s fell back: %s", name, ts_chain_note(c));
            CHECK(same_rgb(p, want, 2), "%s comes back as %d %d %d, not %d %d %d", name, p[0], p[1], p[2], want[0],
                  want[1], want[2]);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    glDeleteTextures(1, &src);
}

/* Where the last pass draws: straight into the target for viewport:1; into a target of its own, upright, for
 * final-logical and fragcoord-last (a shader that reads gl_FragCoord), then turned. */
static void test_f2_last_pass(const ts_gl_caps* caps) {
    static const struct {
        const char* option;
        const char* line;
        int x, y;
    } kCases[] = {{"", "", 42, 20}, /* the panel's own pixel */
                  {" final-logical", "", 20, 5},
                  {"", "fragcoord-last\n", 20, 5},
                  {"", "feedback 0\n", 20, 5}};
    const char* text[1] = {kF2FragCoord};
    GLuint src = flat_source(48, 64, 0, 0, 0);
    size_t i;
    for (i = 0; i < sizeof(kCases) / sizeof(kCases[0]); i++) {
        char items[512], err[512] = "";
        gs_status st = GS_STATUS_OK;
        ts_bundle* b;
        ts_chain* c;
        snprintf(items, sizeof(items),
                 "pass 0 p0 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300%s\n"
                 "%sbind 0 MVP mvp\n",
                 kCases[i].option, kCases[i].line);
        b = f2_bundle(items, text, 1);
        c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "last pass%s %s: %s", kCases[i].option, kCases[i].line, err);
        if (c) {
            /* Panel (42, 20) of 48x64 turned to 90 is the user's (20, 5). */
            fbo_target t;
            ts_frame f;
            unsigned char p[4];
            CHECK(fbo_make(&t, 48, 64), "a 48x64 target");
            f = frame_for(src, 48, 64, 90, t.fbo, NULL);
            CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "last pass%s %s runs", kCases[i].option, kCases[i].line);
            fbo_pixel(&t, 42, 20, p); /* its centre, so half a pixel more, rounded either way */
            CHECK((p[0] == kCases[i].x || p[0] == kCases[i].x + 1) && (p[1] == kCases[i].y || p[1] == kCases[i].y + 1),
                  "last pass%s %s: gl_FragCoord is %d, %d, not %d, %d", kCases[i].option, kCases[i].line, p[0], p[1],
                  kCases[i].x, kCases[i].y);
            fbo_free(&t);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    glDeleteTextures(1, &src);
}

/* What the runner says when it cannot draw, and which variant it takes. */
static void test_results(const ts_gl_caps* caps) {
    static const char kBinds[] = "bind 0 MVP mvp\nbind 0 Source source\n";
    static const struct {
        const char* source;
        const char* why;
    } kBad[] = {{kF2Broken, "pass 0 fragment:"}, {kF2Unlinked, "pass 0 link:"}, {kF2Block, "pass 0: uniform block member"}};
    char items[256], err[1024] = "";
    const char* text[1] = {kF2Copy};
    gs_status st = GS_STATUS_OK;
    GLuint src = flat_source(16, 16, 200, 100, 50);
    ts_gl_caps es2 = *caps;
    unsigned char p[4];
    ts_bundle* b;
    ts_chain* c;
    size_t i;
    es2.gles_major = 2;
    es2.gles_minor = 0;
    snprintf(items, sizeof(items), "%s%s", F2_PASS0, kBinds);
    for (i = 0; i < sizeof(kBad) / sizeof(kBad[0]); i++) {
        const char* bad[1];
        bad[0] = kBad[i].source;
        b = f2_bundle(items, bad, 1);
        c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c == NULL && st == GS_STATUS_COMPILE_FAIL && strstr(err, kBad[i].why) != NULL,
              "a broken shader is compile_fail, \"%s\" (%s)", kBad[i].why, err);
        if (c) ts_chain_destroy(c);
        ts_bundle_free(b);
    }
    b = f2_bundle(items, text, 0); /* the manifest names a variant whose source is not there */
    c = f2_chain(b, caps, &st, err, sizeof(err));
    CHECK(c == NULL && strcmp(err, "pass 0: no source for GLSL ES 300") == 0, "a missing source is refused (%s)", err);
    if (c) ts_chain_destroy(c);
    ts_bundle_free(b);
    b = f1_bundle("pass 0 p.glsl\n", kF1Copy);
    if (b) b->manifest.sb.needs = SB_NEEDS_ES300;
    c = f2_chain(b, &es2, &st, err, sizeof(err));
    CHECK(c == NULL && st == GS_STATUS_UNSUPPORTED && strcmp(err, "needs GLES 3.0") == 0,
          "a format-1 bundle for ES 3.00 is unsupported on GLES 2 (%s)", err);
    if (c) ts_chain_destroy(c);
    ts_bundle_free(b);

    /* A pass with both variants: 3.00 on GLES 3, 1.00 (which exchanges red and blue) on GLES 2. */
    snprintf(items, sizeof(items),
             "pass 0 p0 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es100,es300\n%s",
             kBinds);
    b = f2_bundle(items, text, 1);
    if (b) b->sources[0] = strdup(kF2Copy100);
    for (i = 2; i <= 3; i++) {
        c = f2_chain(b, i == 2 ? &es2 : caps, &st, err, sizeof(err));
        CHECK(c != NULL, "a pass with two variants on GLES %d: %s", (int)i, err);
        if (c == NULL) continue;
        CHECK(f2_run_pixel(c, src, 16, 16, NULL, 0, 8, 8, p) == TS_RUN_OK, "a pass with two variants runs");
        CHECK(i == 2 ? p[0] < 55 && p[2] > 195 : p[0] > 195 && p[2] < 55, "GLES %d ran the other variant (%d %d %d)",
              (int)i, p[0], p[1], p[2]);
        ts_chain_destroy(c);
    }

    c = f2_chain(b, caps, &st, err, sizeof(err));
    CHECK(c != NULL, "copy chain: %s", err);
    ts_bundle_free(b);
    if (c) {
        fbo_target t;
        ts_frame f;
        CHECK(fbo_make(&t, 16, 16), "16x16");
        f = frame_for(src, 16, 16, 0, t.fbo, NULL);
        f.src_x = 8;
        f.src_w = 16;
        f.src_h = 16;
        CHECK(ts_chain_run(c, &f) == TS_RUN_NOTHING, "a SRC rectangle that leaves the picture draws nothing");
        f.src_x = 0;
        glEnable(0xFFFF); /* no such switch: an error is pending when the chain runs */
        CHECK(ts_chain_run(c, &f) == TS_RUN_GL_ERROR, "a GL error is reported");
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "and does not convict the next frame");
        fbo_free(&t);
        ts_chain_destroy(c);
    }
    glDeleteTextures(1, &src);
}

/* The history ring past its length, before it is full, after a reset and over a change of the picture's
 * size: frame k is grey 20 k. A frame that is not there yet reads as the one being drawn. */
static void test_f2_history_ring(const ts_gl_caps* caps) {
    static const struct {
        int reset, size, one, two; /* which frames OriginalHistory1 and 2 are */
    } kFrames[] = {{0, 16, 1, 1}, {0, 16, 1, 2}, {0, 16, 2, 1}, {0, 16, 3, 2}, {0, 16, 4, 3},
                   {0, 8, 5, 4},  {0, 8, 6, 5},  {0, 8, 7, 6},  {1, 8, 9, 9},  {0, 8, 9, 10}};
    const char* text[1] = {kF2History2};
    char err[512] = "";
    gs_status st = GS_STATUS_OK;
    ts_bundle* b = f2_bundle(F2_PASS0 "history 2\nbind 0 MVP mvp\nbind 0 Original original\n"
                                      "bind 0 OriginalHistory1 history:1\nbind 0 OriginalHistory2 history:2\n",
                             text, 1);
    ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
    fbo_target t;
    int i;
    CHECK(c != NULL, "history 2 chain: %s", err);
    ts_bundle_free(b);
    if (c == NULL) return;
    CHECK(fbo_make(&t, 16, 16), "16x16");
    for (i = 0; i < (int)(sizeof(kFrames) / sizeof(kFrames[0])); i++) {
        const unsigned char grey = (unsigned char)(20 * (i + 1));
        const unsigned char want[4] = {grey, (unsigned char)(20 * kFrames[i].one), (unsigned char)(20 * kFrames[i].two), 255};
        GLuint src = flat_source(kFrames[i].size, kFrames[i].size, grey, grey, grey);
        ts_frame f = frame_onto(src, kFrames[i].size, kFrames[i].size, 0, &t, NULL);
        unsigned char p[4];
        if (kFrames[i].reset) ts_chain_reset(c);
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "history frame %d", i + 1);
        fbo_pixel(&t, 8, 8, p);
        CHECK(same_rgb(p, want, 1), "history frame %d: now, 1 and 2 back are %d %d %d, not %d %d %d", i + 1, p[0], p[1],
              p[2], want[0], want[1], want[2]);
        glDeleteTextures(1, &src);
    }
    fbo_free(&t);
    ts_chain_destroy(c);
}

/* A chain keeps no object of an old size or an old start: the same number is alive after either. */
static void test_f2_objects(const ts_gl_caps* caps) {
    const char* text[1] = {kF2Feedback};
    char err[512] = "";
    gs_status st = GS_STATUS_OK;
    ts_bundle* b = f2_bundle(F2_PASS0 "history 1\nfeedback 0\nbind 0 MVP mvp\nbind 0 Source source\n"
                                      "bind 0 PassFeedback0 pass-feedback:0\n",
                             text, 1);
    ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
    GLuint src = flat_source(16, 16, 200, 100, 50);
    int i, k, alive = 0;
    CHECK(c != NULL, "feedback and history chain: %s", err);
    ts_bundle_free(b);
    for (i = 0; i < 6 && c != NULL; i++) {
        fbo_target t;
        ts_frame f;
        CHECK(fbo_make(&t, 16 + 8 * (i % 3), 16), "a target");
        f = frame_onto(src, 16, 16, 0, &t, NULL);
        if (i >= 3) ts_chain_reset(c);
        for (k = 0; k < 3; k++) CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "size %d, frame %d", i, k);
        fbo_free(&t);
        if (i == 0) alive = live_objects();
        CHECK(live_objects() == alive, "%d GL objects are alive after change %d, not %d", live_objects(), i, alive);
    }
    if (c) ts_chain_destroy(c);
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
        if (c) {
            CHECK(fbo_make(&t, 16, 16), "16x16");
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
        if (c) {
            CHECK(fbo_make(&t, 16, 16), "16x16");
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
        if (c) {
            CHECK(fbo_make(&t, 16, 16), "16x16");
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
        c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL && ts_chain_note(c)[0] == '\0', "rgba16f renders here: no note (%s)", c ? ts_chain_note(c) : err);
        if (c) {
            CHECK(f2_run_pixel(c, grey, 16, 16, NULL, 0, 8, 8, p) == TS_RUN_OK && p[0] > 195 && p[0] < 205,
                  "the float target keeps 400/255 (%d)", p[0]);
            ts_chain_destroy(c);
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
        c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "border chain: %s", err);
        if (c) {
            CHECK(f2_run_pixel(c, grey, 16, 16, NULL, 0, 0, 0, p) == TS_RUN_OK && max3(p) < 8,
                  "border wrap reads black outside (%d %d %d)", p[0], p[1], p[2]);
            ts_chain_destroy(c);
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

static int write_bytes(const char* dir, const char* name, const void* bytes, size_t n) {
    char path[1024];
    FILE* fp;
    size_t wrote;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    fp = fopen(path, "wb");
    if (fp == NULL) return 0;
    wrote = fwrite(bytes, 1, n, fp);
    return fclose(fp) == 0 && wrote == n;
}

static int write_text(const char* dir, const char* name, const char* text) {
    return write_bytes(dir, name, text, strlen(text));
}

/* Format 2 read from a folder (each variant its pass line lists, and only those; its LUTs, at their size),
 * the sources a chain writes there when asked (persist.gammaos.shader.debug), and a format this build does
 * not know reported as unsupported, "bundle format 3" (5.2). */
static void test_f2_folder(const ts_gl_caps* caps) {
    static const char kItems[] =
        "pass 0 p0 scale=source:1,source:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es100,es300\n"
        "pass 1 p1 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
        "lut Lut lut.rgba 2 2 nearest edge 0\n"
        "bind 0 MVP mvp\nbind 0 Source source\nbind 1 MVP mvp\nbind 1 Source source\n";
    static const char* const kFiles[] = {"manifest", "p0.es100.glsl", "p0.es300.glsl", "p1.es300.glsl", "lut.rgba",
                                         "pass0.vert.glsl", "pass0.frag.glsl", "pass1.vert.glsl", "pass1.frag.glsl"};
    static const unsigned char kLut[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    char dir[] = "/tmp/thimsy-runner-test-XXXXXX";
    char path[1100];
    char text[2048];
    char err[1200] = "";
    gs_status st = GS_STATUS_OK;
    ts_bundle* b;
    ts_chain* c;
    size_t i;
    if (mkdtemp(dir) == NULL) {
        CHECK(0, "mkdtemp");
        return;
    }
    snprintf(text, sizeof(text), "%s%s", F2_HEADER, kItems);
    CHECK(write_text(dir, "manifest", text) && write_text(dir, "p0.es100.glsl", kF2Copy100) &&
              write_text(dir, "p0.es300.glsl", kF2Copy) && write_text(dir, "p1.es300.glsl", kF2Half) &&
              write_bytes(dir, "lut.rgba", kLut, sizeof(kLut)),
          "the bundle's files");
    b = ts_bundle_load_ex(dir, &st, err, sizeof(err));
    CHECK(b != NULL && st == GS_STATUS_OK, "a format-2 folder loads (%s)", err);
    if (b) {
        CHECK(b->sources[0] && !strcmp(b->sources[0], kF2Copy100) && b->sources[1] && !strcmp(b->sources[1], kF2Copy) &&
                  b->sources[2] == NULL && b->sources[TS_SOURCE_SLOTS] == NULL && b->sources[TS_SOURCE_SLOTS + 1] &&
                  !strcmp(b->sources[TS_SOURCE_SLOTS + 1], kF2Half) && b->sources[TS_SOURCE_SLOTS + 2] == NULL,
              "each pass has the variants its line lists, and only those");
        CHECK(b->luts[0] && memcmp(b->luts[0], kLut, sizeof(kLut)) == 0, "the LUT's bytes");
        CHECK(strcmp(ts_bundle_loaded_dir(b), dir) == 0 && ts_bundle_manifest(b)->sb.pass_count == 2, "the bundle's own folder");
        c = ts_chain_create(b, caps, dir, err, sizeof(err));
        CHECK(c != NULL, "a chain that writes its sources: %s", err);
        if (c) {
            char* dump;
            snprintf(path, sizeof(path), "%s/pass1.frag.glsl", dir);
            dump = ts_read_file(path, 65536, NULL);
            CHECK(dump && !strncmp(dump, "#version 300 es\n#define FRAGMENT 1\n", 35) && strstr(dump, kF2Half) != NULL,
                  "pass 1's fragment stage as the driver got it");
            free(dump);
            ts_chain_destroy(c);
        }
        ts_bundle_free(b);
    }
    CHECK(write_bytes(dir, "lut.rgba", kLut, 12), "a short LUT");
    b = ts_bundle_load_ex(dir, &st, err, sizeof(err));
    CHECK(b == NULL && st == GS_STATUS_PARSE_FAIL && strcmp(err, "lut Lut: lut.rgba is not 2x2 RGBA8") == 0,
          "a LUT of another size is refused (%s)", err);
    ts_bundle_free(b);
    CHECK(write_text(dir, "manifest", "thimsy-bundle 3\nwhatever comes next\n"), "a format-3 manifest");
    b = ts_bundle_load_ex(dir, &st, err, sizeof(err));
    CHECK(b == NULL && st == GS_STATUS_UNSUPPORTED && strcmp(err, "bundle format 3") == 0,
          "an unknown format is unsupported, not parse_fail (%s)", err);
    ts_bundle_free(b);
    for (i = 0; i < sizeof(kFiles) / sizeof(kFiles[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, kFiles[i]);
        remove(path);
    }
    CHECK(rmdir(dir) == 0, "the bundle's folder holds a file this test does not know");
}

/* The test overlay (Android's debug multiply), a plane's SRC rectangle and a composition canvas, on a panel
 * at 0 and turned to 90. The chain is a copy, so the panel shows the panel's own picture both times. */
static void test_f2_frame_shapes(const ts_gl_caps* caps) {
    /* The canvas's rectangle is (8, 20, 40, 16) of 64x48: just inside and outside its corners and sides,
     * and the four colours in it. */
    static const int kCanvas[][3] = {{8, 20, RED},    {7, 20, BLACK},  {8, 19, BLACK},   {47, 35, WHITE}, {48, 35, BLACK},
                                     {47, 36, BLACK}, {8, 36, BLACK},  {48, 20, BLACK},  {2, 2, BLACK},   {18, 24, RED},
                                     {38, 24, GREEN}, {18, 32, BLUE},  {38, 32, WHITE}};
    char err[512] = "";
    gs_status st = GS_STATUS_OK;
    const char* text[1] = {kF2Copy};
    ts_bundle* b = f2_bundle(F2_PASS0 "bind 0 MVP mvp\nbind 0 Source source\n", text, 1);
    ts_chain* c = f2_chain(b, caps, &st, err, sizeof(err));
    GLuint quads = quads_source(32, 24, 0, 0, 32, 24, 0);
    GLuint part = quads_source(64, 48, 32, 24, 32, 24, 0); /* black but for its lower right quarter */
    int rotation;
    size_t i;
    CHECK(c != NULL, "copy chain: %s", err);
    ts_bundle_free(b);
    for (rotation = 0; rotation <= 90 && c != NULL; rotation += 90) {
        fbo_target t;
        ts_frame f;
        unsigned char p[4];
        int got[4];
        /* The test overlay: the picture times 128/255, whatever the chain, over the whole output. */
        CHECK(fbo_make(&t, 64, 48), "64x48");
        f = frame_onto(quads, 32, 24, rotation, &t, NULL);
        f.test_overlay = 1;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "the test overlay runs");
        quads_read(&t, 0, got);
        CHECK_QUADS(got, kQuads, "the test overlay at %d", rotation);
        fbo_pixel(&t, 48, 36, p); /* 230 */
        CHECK(p[0] >= 114 && p[0] <= 117 && p[3] == 255, "the test overlay at %d is 50%% grey times the picture, opaque (%d, %d)",
              rotation, p[0], p[3]);
        fbo_free(&t);
        /* Surface on a plane that shows a quarter of the picture: Original is that quarter. */
        CHECK(fbo_make(&t, 64, 96), "64x96");
        f = frame_onto(part, 64, 48, rotation, &t, NULL);
        f.src_x = 32;
        f.src_y = 24;
        f.src_w = 32;
        f.src_h = 24;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "a SRC rectangle runs");
        quads_read(&t, 0, got);
        CHECK_QUADS(got, kQuads, "a SRC rectangle at %d", rotation);
        fbo_pixel(&t, 0, 0, p);
        CHECK(lit(p) == RED && p[3] == 255, "a SRC rectangle at %d fills the output's corner (%d %d %d %d)", rotation, p[0],
              p[1], p[2], p[3]);
        fbo_free(&t);
        /* Composition on a scaled plane: the picture into its rectangle of the mode. */
        CHECK(fbo_make(&t, 64, 48), "64x48");
        f = frame_onto(quads, 32, 24, rotation, &t, NULL);
        f.canvas_w = 64;
        f.canvas_h = 48;
        f.canvas_x = 8;
        f.canvas_y = 20;
        f.canvas_dst_w = 40;
        f.canvas_dst_h = 16;
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "a composition canvas runs");
        for (i = 0; i < sizeof(kCanvas) / sizeof(kCanvas[0]); i++) {
            fbo_pixel(&t, kCanvas[i][0], kCanvas[i][1], p);
            CHECK(lit(p) == kCanvas[i][2] && (kCanvas[i][2] != BLACK || max3(p) < 8) && p[3] == 255,
                  "a canvas at %d: panel (%d, %d) is %d %d %d %d", rotation, kCanvas[i][0], kCanvas[i][1], p[0], p[1], p[2], p[3]);
        }
        fbo_free(&t);
    }
    glDeleteTextures(1, &quads);
    glDeleteTextures(1, &part);
    if (c) ts_chain_destroy(c);
}

/* Resolution Scale and Scanline Density on the whole screen: Original's texture and the size the passes
 * are told, on an upright panel and on one turned by 90. A pass scaled by its source keeps the whole
 * picture's size, as on Android. */
static void test_f2_original_sizes(const ts_gl_caps* caps) {
    static const char kItems[] =
        "source %s\npass 0 p0 scale=source:1,source:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
        "pass 1 p1 scale=viewport:1,viewport:1 filter=nearest wrap=edge mipmap=0 format=rgba8 variants=es300\n"
        "bind 0 MVP mvp\nbind 0 SourceSize source-size\nbind 0 OriginalSize original-size\n"
        "bind 0 OutputSize output-size\nbind 0 Original original\nbind 1 MVP mvp\nbind 1 Source source\n";
    static const struct {
        int low_res, rotation;
        const char *res, *density;
        int told_w, told_h, tex_w, tex_h;
    } kRows[] = {{1, 0, NULL, NULL, 128, 96, 128, 96}, /* Just Games */
                 {1, 0, "", "", 85, 64, 128, 96},      /* Auto: the game's frame itself, no copy */
                 {1, 0, "", "off", 64, 48, 128, 96},
                 {1, 0, "1/2", "", 85, 64, 64, 48},
                 {1, 0, "1/2", "off", 64, 48, 64, 48},
                 {1, 0, "full", "off", 128, 96, 128, 96},
                 {0, 0, "", "", 128, 96, 128, 96},
                 {0, 0, "1/2", "", 64, 48, 64, 48},
                 {1, 90, NULL, NULL, 128, 96, 128, 96},
                 {1, 90, "", "", 85, 64, 64, 48}, /* the copy a turned panel needs, smaller */
                 {0, 90, "", "", 128, 96, 128, 96}};
    static unsigned char pixels[128 * 96 * 4];
    const char* text[2] = {kF2Original, kF2Copy};
    size_t i;
    int k;
    /* Rows (columns on the turned panel) black and white by turns: half the size is an even grey. */
    for (i = 0; i < sizeof(kRows) / sizeof(kRows[0]); i++) {
        const int turned = kRows[i].rotation == 90, w = turned ? 96 : 128, h = turned ? 128 : 96;
        char items[1024], err[512] = "";
        gs_status st = GS_STATUS_OK;
        ts_bundle* b;
        ts_chain* c;
        fbo_target t;
        ts_frame f;
        GLuint src;
        int objects, x;
        for (k = 0; k < w * h; k++) {
            const int row = turned ? k % w : k / w;
            memset(pixels + 4 * k, (row & 1) ? 255 : 0, 3);
            pixels[4 * k + 3] = 255;
        }
        snprintf(items, sizeof(items), kItems, kRows[i].low_res ? "/g/CRT/a.slangp" : "/g/sharp.slangp");
        b = f2_bundle(items, text, 2);
        c = f2_chain(b, caps, &st, err, sizeof(err));
        CHECK(c != NULL, "row %d: %s", (int)i, err);
        ts_bundle_free(b);
        if (c == NULL) continue;
        src = texture_rgba(w, h, pixels);
        CHECK(fbo_make(&t, w, h), "a %dx%d target", w, h);
        f = frame_for(src, w, h, kRows[i].rotation, t.fbo, NULL);
        f.res_scale = kRows[i].res;
        f.scanline_density = kRows[i].density;
        objects = live_objects();
        CHECK(ts_chain_run(c, &f) == TS_RUN_OK, "row %d runs", (int)i);
        /* Pass 0's target, and the copy where one is made: a texture and a framebuffer each. */
        k = live_objects() - objects;
        CHECK(k == (turned || kRows[i].tex_w != 128 ? 4 : 2), "row %d made %d objects", (int)i, k);
        for (x = 0; x < 5; x++) {
            const int want[4][2] = {{kRows[i].told_w, kRows[i].told_h},
                                    {kRows[i].told_w, kRows[i].told_h},
                                    {kRows[i].tex_w, kRows[i].tex_h},
                                    {128, 96}};
            unsigned char p[4];
            /* The picture's column x in its first row: a panel turned by 90 has it in its last column. */
            fbo_pixel(&t, turned ? w - 1 : x, turned ? x : 0, p);
            if (x < 4)
                CHECK(p[0] == want[x][0] && p[1] == want[x][1], "row %d, size %d: %dx%d, not %dx%d", (int)i, x, p[0], p[1],
                      want[x][0], want[x][1]);
            else if (kRows[i].tex_w == 64)
                CHECK(p[0] >= 126 && p[0] <= 129, "row %d: a copy half the size averages two rows (%d)", (int)i, p[0]);
            else
                CHECK(p[0] == (turned ? 255 : 0), "row %d: the picture's own first row (%d)", (int)i, p[0]);
        }
        fbo_free(&t);
        glDeleteTextures(1, &src);
        ts_chain_destroy(c);
    }
}

/* What this context must offer: Mesa's llvmpipe has all of it, and a test that did without would pass on
 * the fallbacks alone. */
static void test_caps(const ts_gl_caps* caps) {
    const char* version = (const char*)glGetString(GL_VERSION);
    const char* renderer = (const char*)glGetString(GL_RENDERER);
    const char* driver = getenv("GALLIUM_DRIVER"); /* make check-gl asks for llvmpipe */
    printf("runner_test: %s, %s\n", version ? version : "?", renderer ? renderer : "?");
    CHECK(caps->gles_major >= 3, "a GLES 3 context (%d.%d)", caps->gles_major, caps->gles_minor);
    CHECK(caps->float_targets && caps->float32_targets, "float targets render here (%d, %d)", caps->float_targets,
          caps->float32_targets);
    CHECK(caps->border_clamp, "border clamp works here");
    if (driver != NULL && strcmp(driver, "llvmpipe") == 0)
        CHECK(renderer != NULL && strstr(renderer, "llvmpipe") != NULL, "%s drew, not the llvmpipe that was asked for",
              renderer ? renderer : "?");
}

/* One test. It must have checked something, left no GL error and deleted every object it or a chain made:
 * the hook makes and destroys a chain with every change of shader, for as long as a game runs. */
static void run_test(const char* name, void (*test)(const ts_gl_caps*), const ts_gl_caps* caps) {
    const int tests = s_tests, failed = s_failed, objects = live_objects();
    GLenum e;
    int left;
    test(caps);
    if (s_tests == tests) CHECK(0, "%s checked nothing", name);
    e = glGetError();
    CHECK(e == GL_NO_ERROR, "%s left GL error 0x%04x", name, e);
    left = live_objects() - objects;
    CHECK(left == 0, "%s left %d GL objects", name, left);
    printf("  %s: %d checks, %d failed\n", name, s_tests - tests, s_failed - failed);
}

#define RUN(test) run_test(#test, test, &caps)

int main(void) {
    ts_gl_caps caps;
    if (!egl_up()) {
        fprintf(stderr, "runner_test: no EGL pbuffer context (run with LIBGL_ALWAYS_SOFTWARE=1 and Mesa installed)\n");
        return 1;
    }
    ts_gl_caps_query(&caps);
    RUN(test_caps);
    RUN(test_builtins_compile);
    RUN(test_rotations);
    RUN(test_crt_scan_direction);
    RUN(test_crt_defaults);
    RUN(test_half_res);
    RUN(test_builtins_scaled);
    RUN(test_crops);
    RUN(test_blur_fill);
    RUN(test_budget);
    RUN(test_s2_window);
    RUN(test_orientation);
    RUN(test_other_state);
    RUN(test_chain_life);
    RUN(test_f2_binds);
    RUN(test_f2_bind_kinds);
    RUN(test_f1_uniforms);
    RUN(test_f2_sampling);
    RUN(test_f2_formats);
    RUN(test_f2_last_pass);
    RUN(test_results);
    RUN(test_f2_history_ring);
    RUN(test_f2_objects);
    RUN(test_f2_state);
    RUN(test_f2_caps);
    RUN(test_f2_frame_shapes);
    RUN(test_f2_original_sizes);
    RUN(test_f2_folder);
    eglMakeCurrent(s_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(s_dpy, s_ctx);
    eglDestroySurface(s_dpy, s_surf);
    eglTerminate(s_dpy);
    printf("runner_test: %d checks, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
