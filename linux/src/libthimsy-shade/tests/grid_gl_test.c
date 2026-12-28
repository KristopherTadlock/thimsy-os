/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The pixel grid's GPU passes (src/gl/grid_gl.c) on Mesa's llvmpipe, against Android's C++ reference
 * (make check-gl; the GL half of test 12.9, TODO "Pixel grid, left from W37-shade"). The Makefile
 * builds tests/fixtures/pixel_grid/dump_reference.cpp with ThimsyPixelGrid.cpp taken from
 * the Thimsy patch series, patches/thimsy/series (nano-144's, with 3ba12d96's grids under 1.5 texels per pixel),
 * runs it in THIMSY_GRID_DUMPS, and this test reads the five cases it writes (case_bilinear,
 * case_nearest, case_fine, case_mixed, case_vonly): the frame, Pass A's profiles and raw lines, the
 * plan, Pass B's native image (from the tap tables in case_fine and case_mixed).
 *
 * - Pass A with the raw lines: every profile entry and raw line within F16's precision of the
 *   reference; without them, four rows and no lines.
 * - The plan: ts_grid_plan_make on the reference's locks gives every number of the reference's plan (the
 *   C planning held to Android's), so the checks of Pass C below may use it.
 * - Pass B: the native image within 8-bit rounding of the reference (tap tables or two taps), and the
 *   same image upright, as a custom preset gets it, from the frame on a turned panel in GL's rows.
 * - Pass C: every pixel is the reference's resampling of its own native image.
 * - One grid runs all the cases, as it does in a game whose picture changes: its textures and tap tables
 *   are the last case's until it makes them again.
 * - 4:3 and 8:7 Cropped, and a custom preset's output in the game's frame, on straight, turned and S2
 *   buffers: every pixel against the rule itself (black outside the picture, the crop's factors from
 *   fixtures/crop_scale_cases.txt), never against another draw of the same code. The GLES 2 variant and
 *   GLES 3 without float colour buffers draw the plain crops by the same rule, and detect nothing.
 * - Three of Pass A's readbacks in flight, of pictures of three sizes: each comes back as its own.
 * - The passes built at first use: a grid draws the plain crop before Pass A is built, then profiles
 *   (CU-GRID-3).
 * - An emulator's border ring (CU-BORDER59-6): the line pass is the picture's own texels for every plan the
 *   reader makes; the grid read from it rebuilds the emulator's own frame in Pass B, enlarges it in Pass C
 *   with nothing of the ring in it, and gives a custom preset the frame upright: common systems on a 720 x
 *   720, a 640 x 480, a turned 480 x 640 and a 1080p screen, S1's rows and S2's, 8 and 10 bits a channel,
 *   and a frame larger than its viewport. No grid from 16-bit or sRGB buffers or without a ring; the
 *   readbacks' order, their limit, their loss.
 * - A game in a locale with a decimal comma: the detection passes build as in any other.
 * - A driver without memory for a moment (the __wrap_ functions below refuse the call and raise the
 *   error): no picture from a texture of another size or from a tap table that was never filled, no
 *   error left behind, and the grid works again when the memory is back; detection goes off only
 *   when the refusals go on. A refused line pass is no refusal of Pass A's, nor the other way round.
 *
 * THIMSY_GRID_BENCH=1 (make bench-grid-gl) times the GPU passes instead, build 47's against today's,
 * per content type on llvmpipe (CU-GRID-6): Pass A's four rows against its twenty (the raw lines),
 * and Pass B's two taps per axis (build 47's, the recon axes forced from mode 3 to 2) against the
 * tap tables as planned. It prints the table and checks only that it could run.
 *
 * Every check encodes a rule; no hash is copied from output. GitHub runs it (host-tests.yml).
 */
#define _POSIX_C_SOURCE 200809L

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "thimsy/shade_grid.h"
#include "border_frame.h"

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

#define SIZE 720

/* How far a pixel drawn through the bilinear filter may be from the arithmetic: llvmpipe keeps 8 bits of
 * a position's fraction and rounds to 8 bits between its steps, and the native image is rounded too. */
#define FILTERED (4.0 / 255.0)

/* ---- A driver that refuses (the Makefile's GRID_GL_WRAP) --------------------------------------- */

static int s_refuse_textures, s_refuse_fences;
static GLenum s_raised = GL_NO_ERROR;

void __real_glTexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format,
                         GLenum type, const void* pixels);
void __wrap_glTexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format,
                         GLenum type, const void* pixels);
GLsync __real_glFenceSync(GLenum condition, GLbitfield flags);
GLsync __wrap_glFenceSync(GLenum condition, GLbitfield flags);
GLenum __real_glGetError(void);
GLenum __wrap_glGetError(void);

/* Refused, the texture keeps the image it had. */
void __wrap_glTexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format,
                         GLenum type, const void* pixels) {
    if (s_refuse_textures)
        s_raised = GL_OUT_OF_MEMORY;
    else
        __real_glTexImage2D(target, level, internal, w, h, border, format, type, pixels);
}

GLsync __wrap_glFenceSync(GLenum condition, GLbitfield flags) {
    if (!s_refuse_fences) return __real_glFenceSync(condition, flags);
    s_raised = GL_OUT_OF_MEMORY;
    return 0;
}

GLenum __wrap_glGetError(void) {
    const GLenum raised = s_raised;
    s_raised = GL_NO_ERROR;
    return raised != GL_NO_ERROR ? raised : __real_glGetError();
}

static int egl_up(void) {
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
    static const EGLint kPbuffer[] = {EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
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
    return eglMakeCurrent(dpy, surf, surf, ctx);
}

/* ---- The reference's files ------------------------------------------------------------------- */

static void* slurp(const char* dir, const char* cs, const char* name, size_t* len) {
    char path[512];
    FILE* f;
    long n;
    void* data;
    snprintf(path, sizeof(path), "%s/%s/%s", dir, cs, name);
    f = fopen(path, "rb");
    if (f == NULL) return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    data = malloc((size_t)n + 1);
    if (data && fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data);
        data = NULL;
    }
    fclose(f);
    if (data) ((char*)data)[n] = '\0';
    *len = (size_t)n;
    return data;
}

/* plan.json's numbers by key: "key":v or "key":[v,...]; true and false read as 1 and 0. Returns how
 * many it read (at most cap). */
static int json_numbers(const char* json, const char* key, double* out, int cap) {
    char pat[64];
    const char* p;
    int n = 0;
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    p = strstr(json, pat);
    if (p == NULL) return 0;
    p += strlen(pat);
    if (*p == '[') p++;
    while (n < cap) {
        char* end;
        double v;
        while (*p == ' ') p++;
        if (strncmp(p, "true", 4) == 0) {
            v = 1.0;
            end = (char*)p + 4;
        } else if (strncmp(p, "false", 5) == 0) {
            v = 0.0;
            end = (char*)p + 5;
        } else {
            v = strtod(p, &end);
            if (end == p) break;
        }
        out[n++] = v;
        p = end;
        if (*p != ',') break;
        p++;
    }
    return n;
}

/* The n numbers of a key, 0 and a failed check when plan.json does not have them all. */
static int numbers(const char* cs, const char* js, const char* key, double* out, int n) {
    int i, got;
    for (i = 0; i < n; i++) out[i] = 0.0;
    got = json_numbers(js, key, out, n);
    CHECK(got == n, "%s: plan.json has %d of %s's %d numbers", cs, got, key, n);
    return got == n;
}

static int number(const char* cs, const char* js, const char* key) {
    double v;
    numbers(cs, js, key, &v, 1);
    return (int)v;
}

/* ---- GL helpers ------------------------------------------------------------------------------- */

static GLuint texture_rgba(int w, int h, const unsigned char* px) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

/* Reads a texture's w x h RGBA8 pixels in GL's row order (row 0 first). NULL, and a failed check, when it
 * cannot be read: never the pixels of a texture that is not there. */
static unsigned char* read_texture(GLuint tex, int w, int h) {
    GLuint fbo = 0;
    int ok;
    unsigned char* px = (unsigned char*)malloc((size_t)w * h * 4);
    if (px == NULL) return NULL;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    ok = glGetError() == GL_NO_ERROR && ok;
    CHECK(ok, "a texture of %d x %d is read back", w, h);
    if (ok) return px;
    free(px);
    return NULL;
}

typedef struct {
    GLuint tex, fbo;
} target;

/* A target full of a see-through magenta, which no draw here makes: a pixel left out is seen. */
static int target_make(target* t, int w, int h) {
    int ok;
    t->tex = texture_rgba(w, h, NULL);
    glGenFramebuffers(1, &t->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
    ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glClearColor(1.0f, 0.0f, 1.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ok = glGetError() == GL_NO_ERROR && ok;
    CHECK(ok, "a target of %d x %d", w, h);
    return ok;
}

static void target_free(target* t) {
    glDeleteFramebuffers(1, &t->fbo);
    glDeleteTextures(1, &t->tex);
}

/* ---- The reference's resampling (verify_sksl.py's resample_reference) ------------------------- */

static void bilinear_f(const float* img, int w, int h, double u, double v, double out[3]) {
    const double cx = u - 0.5, cy = v - 0.5;
    const int x0 = (int)floor(cx), y0 = (int)floor(cy);
    const double fx = cx - x0, fy = cy - y0;
    int c, i;
    for (c = 0; c < 3; c++) out[c] = 0.0;
    for (i = 0; i < 4; i++) {
        const int x = x0 + (i & 1), y = y0 + (i >> 1);
        const int xc = x < 0 ? 0 : x >= w ? w - 1 : x, yc = y < 0 ? 0 : y >= h ? h - 1 : y;
        const double wgt = ((i & 1) ? fx : 1.0 - fx) * ((i >> 1) ? fy : 1.0 - fy);
        for (c = 0; c < 3; c++) out[c] += wgt * img[((size_t)yc * w + xc) * 4 + c];
    }
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static double sharp(double u, double k) {
    const double c = u - 0.5, i = floor(c);
    return i + 0.5 + clampd((c - i - 0.5) * k + 0.5, 0.0, 1.0);
}

static float* to_floats(const unsigned char* px, int n) {
    float* f = (float*)malloc(sizeof(float) * (size_t)n);
    int i;
    for (i = 0; f && i < n; i++) f[i] = px[i] / 255.f;
    return f;
}

/* 1 when pixel q is not the opaque colour want. */
static int off_colour(const unsigned char* q, const double want[3], double tol) {
    return fabs(q[0] / 255.0 - want[0]) > tol || fabs(q[1] / 255.0 - want[1]) > tol ||
           fabs(q[2] / 255.0 - want[2]) > tol || q[3] != 255;
}

/* ---- Pictures on a panel ----------------------------------------------------------------------- */

/* A picture of w x h as the player sees it, how the panel is turned under it, and whether its buffer
 * holds GL's rows, the bottom one first (path S2). */
typedef struct {
    int w, h;
    int rotation, y_up;
} view;

static int buffer_w(const view* v) { return v->rotation == 90 || v->rotation == 270 ? v->h : v->w; }
static int buffer_h(const view* v) { return v->rotation == 90 || v->rotation == 270 ? v->w : v->h; }

/* The buffer's pixel that shows the picture's pixel (x, y): turned 90, the picture's top edge is the
 * panel's right edge; turned 270, its left edge. */
static void buffer_pixel(const view* v, int x, int y, int* bx, int* by) {
    switch (v->rotation) {
        case 90:
            *bx = v->h - 1 - y;
            *by = x;
            break;
        case 180:
            *bx = v->w - 1 - x;
            *by = v->h - 1 - y;
            break;
        case 270:
            *bx = y;
            *by = v->w - 1 - x;
            break;
        default:
            *bx = x;
            *by = y;
            break;
    }
    if (v->y_up) *by = buffer_h(v) - 1 - *by;
}

/* The same as an offset into the buffer's RGBA8 pixels. */
static size_t at(const view* v, int x, int y) {
    int bx, by;
    buffer_pixel(v, x, y, &bx, &by);
    return ((size_t)by * (size_t)buffer_w(v) + (size_t)bx) * 4;
}

/* w x h opaque pixels, each of a colour of its own between 30 and 219: never the black around a picture,
 * and turned, mirrored or moved it is another picture. */
static unsigned char* noise(int w, int h, unsigned int seed) {
    unsigned char* px = (unsigned char*)malloc((size_t)w * h * 4);
    int i;
    for (i = 0; px && i < w * h * 4; i++) {
        seed = seed * 1103515245u + 12345u;
        px[i] = (i & 3) == 3 ? 255 : (unsigned char)(30u + ((seed >> 16) & 0xffu) * 189u / 255u);
    }
    return px;
}

static pg_axis_lock lock_of(pg_grid_type type, double s, double origin, int n) {
    pg_axis_lock l;
    pg_axis_lock_init(&l);
    l.locked = 1;
    l.grid.type = type;
    l.grid.s = s;
    l.grid.origin = origin;
    l.grid.n = n;
    return l;
}

/* ---- Pass A's profiles ------------------------------------------------------------------------ */

static pg_profile* profile_new(void) {
    pg_profile* p = (pg_profile*)calloc(1, sizeof(pg_profile));
    if (p == NULL) return NULL;
    p->lines = (float*)calloc(PG_LINES_LEN, sizeof(float));
    if (p->lines) return p;
    free(p);
    return NULL;
}

static void profile_free(pg_profile* p) {
    if (p) free(p->lines);
    free(p);
}

/* How many of a profile's values are outside F16's precision of want (E, F, the spread and the three
 * maxima, then its raw lines). */
static int off_profile(const pg_profile* got, const float* want[6], const float* want_lines) {
    const float* arrays[6];
    int i, j, bad = 0;
    arrays[0] = got->e;
    arrays[1] = got->f;
    arrays[2] = got->range;
    arrays[3] = got->max_r;
    arrays[4] = got->max_g;
    arrays[5] = got->max_b;
    for (i = 0; i < 6; i++)
        for (j = 0; j < got->n; j++)
            bad += fabs(arrays[i][j] - want[i][j]) > 2e-3 * fmax(fabs(want[i][j]), 1.0 / 255) + 1e-4;
    for (i = 0; i < got->line_count * 3 * got->n; i++) bad += fabs(got->lines[i] - want_lines[i]) > 2e-3;
    return bad;
}

/* ---- One case --------------------------------------------------------------------------------- */

/* dump_reference.cpp's cases on 720x720 with 8:7 Cropped (4/3 down) or 4:3 (10/9), and how Pass B
 * rebuilds each axis (pg_recon_axis's modes): a reference that no longer has them all tests less. */
typedef struct {
    const char* name;
    const char* label; /* the benchmark's */
    double crop_y;
    int mode_x, mode_y;
} ref_case;

static const ref_case kCases[] = {
    {"case_bilinear", "2D native, bilinear (256x224)", 4.0 / 3.0, 2, 2},
    {"case_nearest", "2D native, nearest (320x240)", 4.0 / 3.0, 1, 1},
    {"case_fine", "480i/PS2-GameCube (512x448)", 4.0 / 3.0, 3, 3},
    {"case_mixed", "fine along x only (512x224)", 4.0 / 3.0, 3, 2},
    {"case_vonly", "x unlockable (680x240)", 10.0 / 9.0, 0, 2},
};
#define CASES (sizeof(kCases) / sizeof(kCases[0]))

/* Sharpen Pixels on the crop of the case, the reference's locks from plan.json, and the plan on them. 0
 * when nothing is planned. */
static int case_plan(const ref_case* k, const char* js, pg_axis_lock locks[2], ts_grid_plan* plan) {
    ts_settings s;
    int axis;
    memset(plan, 0, sizeof(*plan));
    memset(&s, 0, sizeof(s));
    s.enabled = 1;
    s.crop_reconstruct = 1;
    s.type = k->crop_y > 1.2 ? GS_TYPE_8X7_CROPPED : GS_TYPE_4X3_CROPPED;
    for (axis = 0; axis < 2; axis++) {
        double a[7]; /* locked, type, s, origin, n, ramp, smooth */
        if (!numbers(k->name, js, axis == 0 ? "lockX" : "lockY", a, 7)) return 0;
        locks[axis] = lock_of((pg_grid_type)(int)a[1], a[2], a[3], (int)a[4]);
        locks[axis].locked = (int)a[0];
        locks[axis].grid.ramp = a[5];
        locks[axis].grid.smooth = (int)a[6];
    }
    return ts_grid_plan_make(TS_GRID_SHARPEN, &s, 0, SIZE, SIZE, &locks[0], &locks[1], plan);
}

static int near_rel(double a, double b, double tol) { return fabs(a - b) <= tol * (1.0 + fabs(b)); }

static void check_plan(const char* cs, const char* js, const ts_grid_plan* plan) {
    const pg_resample_plan* p = &plan->plan;
    double v[6];
    const double tol = 1e-6; /* the hook's crop factors are floats, the dump's doubles */
    numbers(cs, js, "displayToTexel", v, 6);
    CHECK(near_rel(p->display_to_texel.sx, v[0], tol) && near_rel(p->display_to_texel.kx, v[1], tol) &&
              near_rel(p->display_to_texel.tx, v[2], tol) && near_rel(p->display_to_texel.ky, v[3], tol) &&
              near_rel(p->display_to_texel.sy, v[4], tol) && near_rel(p->display_to_texel.ty, v[5], tol),
          "%s: displayToTexel differs", cs);
    numbers(cs, js, "dst", v, 4);
    CHECK(near_rel(p->dst.left, v[0], tol) && near_rel(p->dst.top, v[1], tol) && near_rel(p->dst.right, v[2], tol) &&
              near_rel(p->dst.bottom, v[3], tol),
          "%s: dst differs", cs);
    numbers(cs, js, "srcClamp", v, 4);
    CHECK(near_rel(p->src_clamp.left, v[0], tol) && near_rel(p->src_clamp.top, v[1], tol) &&
              near_rel(p->src_clamp.right, v[2], tol) && near_rel(p->src_clamp.bottom, v[3], tol),
          "%s: srcClamp differs", cs);
    numbers(cs, js, "span", v, 4);
    CHECK(near_rel(p->x.span0, v[0], tol) && near_rel(p->y.span0, v[1], tol) && near_rel(p->x.span1, v[2], tol) &&
              near_rel(p->y.span1, v[3], tol),
          "%s: span differs", cs);
    numbers(cs, js, "grid", v, 4);
    CHECK(near_rel(p->x.period, v[0], tol) && near_rel(p->y.period, v[1], tol) && near_rel(p->x.origin, v[2], tol) &&
              near_rel(p->y.origin, v[3], tol),
          "%s: grid differs", cs);
    numbers(cs, js, "sharpK", v, 2);
    CHECK(near_rel(p->x.sharp_k, v[0], tol) && near_rel(p->y.sharp_k, v[1], tol), "%s: sharpK differs", cs);
    numbers(cs, js, "reconOffset", v, 2);
    CHECK(near_rel(p->x.recon_offset, v[0], tol) && near_rel(p->y.recon_offset, v[1], tol), "%s: reconOffset differs",
          cs);
    numbers(cs, js, "reconClamp", v, 4);
    CHECK(near_rel(p->x.recon_lo, v[0], tol) && near_rel(p->y.recon_lo, v[1], tol) &&
              near_rel(p->x.recon_hi, v[2], tol) && near_rel(p->y.recon_hi, v[3], tol),
          "%s: reconClamp differs", cs);
    numbers(cs, js, "axisX", v, 3);
    CHECK(p->recon_x.mode == (int)v[0] && near_rel(p->recon_x.s, v[1], tol) && near_rel(p->recon_x.origin, v[2], tol),
          "%s: axisX differs (mode %d, want %g)", cs, p->recon_x.mode, v[0]);
    numbers(cs, js, "axisY", v, 3);
    CHECK(p->recon_y.mode == (int)v[0] && near_rel(p->recon_y.s, v[1], tol) && near_rel(p->recon_y.origin, v[2], tol),
          "%s: axisY differs (mode %d, want %g)", cs, p->recon_y.mode, v[0]);
    numbers(cs, js, "range", v, 4);
    CHECK(p->recon_x.lo == (int)v[0] && p->recon_y.lo == (int)v[1] && p->recon_x.hi == (int)v[2] &&
              p->recon_y.hi == (int)v[3],
          "%s: range differs", cs);
    CHECK(p->recon_x.size == number(cs, js, "reconW") && p->recon_y.size == number(cs, js, "reconH"),
          "%s: Pass B's size differs", cs);
    CHECK(((p->recon_x.mode == 3 || p->recon_y.mode == 3) ? 1 : 0) == number(cs, js, "tables"),
          "%s: the tap tables are used where the reference uses them, and only there", cs);
}

/* Pass C's target against the reference's resampling (verify_sksl.py's resample_reference), on the numbers
 * check_plan held to the reference's. */
static int off_resampled(const unsigned char* out, const pg_resample_plan* p, const float* frame, const float* recon) {
    int x, y, c, bad = 0;
    for (y = 0; y < SIZE; y++)
        for (x = 0; x < SIZE; x++) {
            const double dx = x + 0.5, dy = y + 0.5;
            double want[3], tx, ty;
            pg_affine_map(&p->display_to_texel, dx, dy, &tx, &ty);
            if (dx < p->dst.left || dy < p->dst.top || dx > p->dst.right || dy > p->dst.bottom) {
                for (c = 0; c < 3; c++) want[c] = 0.0;
            } else if (tx < p->x.span0 || ty < p->y.span0 || tx > p->x.span1 || ty > p->y.span1) {
                bilinear_f(frame, SIZE, SIZE, clampd(tx, p->src_clamp.left, p->src_clamp.right),
                           clampd(ty, p->src_clamp.top, p->src_clamp.bottom), want);
            } else {
                const double ux = sharp((tx - p->x.origin) / p->x.period, p->x.sharp_k) + p->x.recon_offset;
                const double uy = sharp((ty - p->y.origin) / p->y.period, p->y.sharp_k) + p->y.recon_offset;
                bilinear_f(recon, p->recon_x.size, p->recon_y.size, clampd(ux, p->x.recon_lo, p->x.recon_hi),
                           clampd(uy, p->y.recon_lo, p->y.recon_hi), want);
            }
            bad += off_colour(out + ((size_t)y * SIZE + x) * 4, want, FILTERED);
        }
    return bad;
}

/* How many of n pixels of Pass B's image are not the reference's, or not opaque. */
static int off_recon(const unsigned char* got, const float* recon, int n) {
    int i, bad = 0;
    for (i = 0; i < n; i++) {
        const double want[3] = {recon[i * 4], recon[i * 4 + 1], recon[i * 4 + 2]};
        bad += off_colour(got + i * 4, want, 1.5 / 255.0);
    }
    return bad;
}

/* The case's frame as a panel turned 270 holds it on path S2, where texel x runs down the picture and
 * texel y across it: Pass B upright (what a custom preset draws from) is the reference's image. */
static void check_upright(const ref_case* k, ts_grid* g, const unsigned char* frame, const pg_axis_lock locks[2],
                          const float* recon, int w, int h) {
    static const view kTurned = {SIZE, SIZE, 270, 1};
    unsigned char* turned = (unsigned char*)malloc((size_t)SIZE * SIZE * 4);
    unsigned char* got = NULL;
    ts_grid_plan plan;
    ts_settings s;
    GLuint tex, native;
    int x, y;
    CHECK(turned != NULL, "%s: memory", k->name);
    if (turned == NULL) return;
    for (y = 0; y < SIZE; y++)
        for (x = 0; x < SIZE; x++) memcpy(turned + at(&kTurned, x, y), frame + ((size_t)y * SIZE + x) * 4, 4);
    tex = texture_rgba(SIZE, SIZE, turned);
    free(turned);
    memset(&s, 0, sizeof(s));
    s.enabled = 1;
    s.type = GS_TYPE_CUSTOM_GL;
    if (ts_grid_plan_make_ex(TS_GRID_NATIVE, &s, 270, SIZE, SIZE, 1, &locks[1], &locks[0], &plan) &&
        plan.view.upright_w == w && plan.view.upright_h == h) {
        native = ts_grid_reconstruct(g, tex, &plan, 1);
        if (native) got = read_texture(native, w, h);
    }
    CHECK(got != NULL && off_recon(got, recon, w * h) == 0, "%s: Pass B upright, from a turned panel", k->name);
    free(got);
    glDeleteTextures(1, &tex);
}

static void run_case(const char* dir, const ref_case* k, ts_grid* g) {
    const char* cs = k->name;
    size_t n_frame = 0, n_prof = 0, n_lines = 0, n_recon = 0, n_js = 0;
    unsigned char* frame = (unsigned char*)slurp(dir, cs, "frame.bin", &n_frame);
    float* prof = (float*)slurp(dir, cs, "profiles.bin", &n_prof);
    float* lines = (float*)slurp(dir, cs, "lines.bin", &n_lines);
    float* recon_ref = (float*)slurp(dir, cs, "recon.bin", &n_recon);
    char* js = (char*)slurp(dir, cs, "plan.json", &n_js);
    pg_profile* px = profile_new();
    pg_profile* py = profile_new();
    float* frame_f = NULL;
    unsigned char* got = NULL;
    GLuint tex = 0, recon;
    uint64_t tag = 0;
    int axis, i, w, h, ok, bad = 0;
    pg_axis_lock locks[2];
    ts_grid_plan plan;
    target t;

    ok = frame && prof && lines && recon_ref && js && px && py;
    CHECK(ok, "%s: the reference's files", cs);
    if (!ok) goto done;
    ok = n_frame == (size_t)SIZE * SIZE * 4 && n_prof == sizeof(float) * 2 * 6 * SIZE &&
         n_lines == sizeof(float) * 2 * PG_EXACT_LINES * 3 * SIZE;
    CHECK(ok, "%s: the files' sizes", cs);
    if (!ok) goto done;
    tex = texture_rgba(SIZE, SIZE, frame);

    /* Pass A with the raw lines. */
    CHECK(ts_grid_profile(g, tex, SIZE, SIZE, 5, 7), "%s: Pass A queued", cs);
    glFinish();
    CHECK(ts_grid_collect(g, px, py, &tag) && tag == 7, "%s: Pass A collected", cs);
    CHECK(px->asked == 5 && py->asked == 5, "%s: what the raw lines were asked for comes with them", cs);
    ok = px->n == SIZE && py->n == SIZE && px->line_count == PG_EXACT_LINES && py->line_count == PG_EXACT_LINES;
    CHECK(ok, "%s: Pass A has %d and %d entries, %d and %d lines", cs, px->n, py->n, px->line_count, py->line_count);
    if (!ok) goto done;
    for (axis = 0; axis < 2; axis++) {
        const float* want[6];
        for (i = 0; i < 6; i++) want[i] = prof + ((size_t)axis * 6 + (size_t)i) * SIZE;
        bad += off_profile(axis == 0 ? px : py, want, lines + (size_t)axis * PG_EXACT_LINES * 3 * SIZE);
    }
    CHECK(bad == 0, "%s: Pass A: %d values outside F16's precision of the reference", cs, bad);
    /* Without the lines: the profiles alone. */
    CHECK(ts_grid_profile(g, tex, SIZE, SIZE, 0, 8), "%s: Pass A without lines queued", cs);
    glFinish();
    CHECK(ts_grid_collect(g, px, py, &tag) && tag == 8 && px->line_count == 0 && py->line_count == 0,
          "%s: no raw lines when they are not wanted", cs);

    /* The plan on the reference's locks. */
    ok = case_plan(k, js, locks, &plan);
    CHECK(ok, "%s: planned", cs);
    if (!ok) goto done;
    check_plan(cs, js, &plan);
    CHECK(plan.plan.recon_x.mode == k->mode_x && plan.plan.recon_y.mode == k->mode_y,
          "%s: the reference locks another grid than the case is for (modes %d and %d)", cs, plan.plan.recon_x.mode,
          plan.plan.recon_y.mode);

    /* Pass B against the reference's native image. */
    w = plan.plan.recon_x.size;
    h = plan.plan.recon_y.size;
    ok = n_recon == sizeof(float) * (size_t)w * (size_t)h * 4;
    CHECK(ok, "%s: recon.bin's size", cs);
    if (!ok) goto done;
    recon = ts_grid_reconstruct(g, tex, &plan, 0);
    if (recon) got = read_texture(recon, w, h);
    CHECK(got != NULL, "%s: Pass B drew", cs);
    if (got == NULL) goto done;
    bad = off_recon(got, recon_ref, w * h);
    CHECK(bad == 0, "%s: Pass B: %d pixels beyond 8-bit rounding of the reference", cs, bad);

    /* Pass C against the reference's resampling of its own native image. */
    frame_f = to_floats(frame, SIZE * SIZE * 4);
    if (target_make(&t, SIZE, SIZE)) {
        unsigned char* out;
        CHECK(ts_grid_resample(g, tex, recon, &plan, t.fbo), "%s: Pass C drew", cs);
        out = read_texture(t.tex, SIZE, SIZE);
        bad = out && frame_f ? off_resampled(out, &plan.plan, frame_f, recon_ref) : -1;
        CHECK(bad == 0, "%s: Pass C: %d pixels are not the reference's", cs, bad);
        free(out);
    }
    target_free(&t);

    check_upright(k, g, frame, locks, recon_ref, w, h);
done:
    if (tex) glDeleteTextures(1, &tex);
    free(got);
    free(frame);
    free(frame_f);
    free(prof);
    free(lines);
    free(recon_ref);
    free(js);
    profile_free(px);
    profile_free(py);
}

static void test_reference(const char* dir, const ts_gl_caps* caps) {
    char err[512] = "";
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    size_t i;
    CHECK(g != NULL && ts_grid_detects(g), "the reference's grid (%s)", err);
    if (g == NULL) return;
    for (i = 0; i < CASES; i++) run_case(dir, &kCases[i], g);
    /* The tap tables again, after the cases that changed them or drew without them. */
    run_case(dir, &kCases[2], g);
    ts_grid_destroy(g);
}

/* ---- The crops and a preset's output, on straight, turned and S2 buffers ------------------------ */

typedef struct {
    const char* name;
    gs_type type;
    view v;
    double sx, sy; /* the crop's factors for this size, from fixtures/crop_scale_cases.txt */
} crop_case;

static const crop_case kCrops[] = {
    {"4:3, 720x720", GS_TYPE_4X3_CROPPED, {720, 720, 0, 0}, 10.0 / 9.0, 10.0 / 9.0},
    {"4:3, 720x720, S2", GS_TYPE_4X3_CROPPED, {720, 720, 0, 1}, 10.0 / 9.0, 10.0 / 9.0},
    /* Narrower than the screen: black at both sides. */
    {"8:7, 640x480", GS_TYPE_8X7_CROPPED, {640, 480, 0, 0}, 5.0 / 6.0, 1.0},
    {"8:7, 640x480, turned 90", GS_TYPE_8X7_CROPPED, {640, 480, 90, 0}, 5.0 / 6.0, 1.0},
    {"8:7, 640x480, turned 270, S2", GS_TYPE_8X7_CROPPED, {640, 480, 270, 1}, 5.0 / 6.0, 1.0},
};
#define CROPS (sizeof(kCrops) / sizeof(kCrops[0]))

/* One crop drawn on g, every pixel against the rule: black outside the picture; inside, the frame enlarged
 * about the centre with plain bilinear, or (sharpen: a game drawn at twice its size with nearest) the
 * game's own pixels with sharp bilinear. */
static void check_crop(const crop_case* k, const char* what, ts_grid* g, int sharpen) {
    const view* v = &k->v;
    const int s = sharpen ? 2 : 1;
    const int nw = v->w / s, nh = v->h / s, bw = buffer_w(v), bh = buffer_h(v);
    const double left = fmax(0.0, v->w / 2.0 * (1.0 - k->sx)), top = fmax(0.0, v->h / 2.0 * (1.0 - k->sy));
    const double kx = sharpen ? fmax(1.0, s * k->sx) : 1.0, ky = sharpen ? fmax(1.0, s * k->sy) : 1.0;
    unsigned char* native = noise(nw, nh, 5);
    float* native_f = native ? to_floats(native, nw * nh * 4) : NULL;
    unsigned char* buffer = (unsigned char*)malloc((size_t)bw * (size_t)bh * 4);
    pg_axis_lock lx, ly;
    ts_settings set;
    ts_grid_plan plan;
    target t;
    int x, y, planned;
    CHECK(native && native_f && buffer, "%s, %s: memory", k->name, what);
    if (!(native && native_f && buffer)) goto done;
    for (y = 0; y < v->h; y++)
        for (x = 0; x < v->w; x++) memcpy(buffer + at(v, x, y), native + ((size_t)(y / s) * nw + x / s) * 4, 4);
    memset(&set, 0, sizeof(set));
    set.enabled = 1;
    set.crop_reconstruct = sharpen;
    set.type = k->type;
    pg_axis_lock_init(&lx);
    pg_axis_lock_init(&ly);
    if (sharpen) {
        lx = lock_of(PG_PLATEAU, s, 0.0, bw / s);
        ly = lock_of(PG_PLATEAU, s, 0.0, bh / s);
    }
    planned = ts_grid_plan_make_ex(sharpen ? TS_GRID_SHARPEN : TS_GRID_PLAIN, &set, v->rotation, bw, bh, v->y_up, &lx,
                                   &ly, &plan) &&
              plan.plan.reconstruct == sharpen;
    CHECK(planned, "%s, %s: planned", k->name, what);
    if (!planned) goto done;
    if (target_make(&t, bw, bh)) {
        const GLuint tex = texture_rgba(bw, bh, buffer);
        const GLuint recon = sharpen ? ts_grid_reconstruct(g, tex, &plan, 0) : 0;
        unsigned char* out;
        int bad = 0;
        CHECK(!sharpen || recon != 0, "%s, %s: Pass B drew", k->name, what);
        CHECK(ts_grid_resample(g, tex, recon, &plan, t.fbo), "%s, %s: Pass C drew", k->name, what);
        out = read_texture(t.tex, bw, bh);
        for (y = 0; out && y < v->h; y++)
            for (x = 0; x < v->w; x++) {
                const double px = x + 0.5, py = y + 0.5;
                double want[3] = {0.0, 0.0, 0.0};
                if (px > left && px < v->w - left && py > top && py < v->h - top) {
                    const double ux = (v->w / 2.0 + (px - v->w / 2.0) / k->sx) / s;
                    const double uy = (v->h / 2.0 + (py - v->h / 2.0) / k->sy) / s;
                    bilinear_f(native_f, nw, nh, sharp(ux, kx), sharp(uy, ky), want);
                }
                bad += off_colour(out + at(v, x, y), want, FILTERED);
            }
        CHECK(out != NULL && bad == 0, "%s, %s: %d pixels are not the rule's", k->name, what, bad);
        free(out);
        glDeleteTextures(1, &tex);
    }
    target_free(&t);
done:
    free(native);
    free(native_f);
    free(buffer);
}

/* A custom preset on a game of 160x144 shown three times its size, off the centre of a 640x480 picture
 * with a border around it (another picture): Pass B hands the preset the game's own pixels, upright, and
 * the preset's output is put exactly where the game was, opaque, with the border left around it. */
static void check_preset(const view* v, ts_grid* g) {
    enum { NW = 160, NH = 144, S = 3, LEFT = 70, TOP = 30, OUT_W = NW * S, OUT_H = NH * S };
    const int bw = buffer_w(v), bh = buffer_h(v);
    unsigned char* game = noise(NW, NH, 11);
    unsigned char* border = noise(v->w, v->h, 12);
    unsigned char* drawn = noise(OUT_W, OUT_H, 13);
    unsigned char* buffer = (unsigned char*)malloc((size_t)bw * (size_t)bh * 4);
    unsigned char *native = NULL, *out = NULL;
    GLuint tex = 0, native_tex, out_tex = 0, out_fbo;
    pg_axis_lock lx, ly;
    ts_settings set;
    ts_grid_plan plan;
    target t;
    int x, y, ax, ay, bx, by, i, bad = 0, ok;
    CHECK(game && border && drawn && buffer, "a preset: memory");
    if (!(game && border && drawn && buffer)) goto done;
    for (y = 0; y < v->h; y++)
        for (x = 0; x < v->w; x++) {
            const int gx = x - LEFT, gy = y - TOP;
            const int in = gx >= 0 && gy >= 0 && gx < OUT_W && gy < OUT_H;
            memcpy(buffer + at(v, x, y),
                   in ? game + ((size_t)(gy / S) * NW + gx / S) * 4 : border + ((size_t)y * v->w + x) * 4, 4);
        }
    /* The game's first and last pixel in the buffer: where its grid starts on each axis, and how long it is. */
    buffer_pixel(v, LEFT, TOP, &ax, &ay);
    buffer_pixel(v, LEFT + OUT_W - 1, TOP + OUT_H - 1, &bx, &by);
    lx = lock_of(PG_PLATEAU, S, ax < bx ? ax : bx, (abs(bx - ax) + 1) / S);
    ly = lock_of(PG_PLATEAU, S, ay < by ? ay : by, (abs(by - ay) + 1) / S);
    memset(&set, 0, sizeof(set));
    set.enabled = 1;
    set.type = GS_TYPE_CUSTOM_GL;
    ok = ts_grid_plan_make_ex(TS_GRID_NATIVE, &set, v->rotation, bw, bh, v->y_up, &lx, &ly, &plan) &&
         plan.view.upright_w == NW && plan.view.upright_h == NH && plan.view.out_w == OUT_W && plan.view.out_h == OUT_H;
    CHECK(ok, "a preset, turned %d, y_up %d: planned", v->rotation, v->y_up);
    if (!ok) goto done;
    tex = texture_rgba(bw, bh, buffer);
    native_tex = ts_grid_reconstruct(g, tex, &plan, 1);
    if (native_tex) native = read_texture(native_tex, NW, NH);
    for (i = 0; native && i < NW * NH * 4; i++) bad += abs(native[i] - game[i]) > 1;
    CHECK(native != NULL && bad == 0, "a preset, turned %d, y_up %d: %d values of its source are not the game's pixels",
          v->rotation, v->y_up, bad);

    out_fbo = ts_grid_output(g, OUT_W, OUT_H, &out_tex);
    CHECK(out_fbo != 0, "a preset's output");
    if (out_fbo == 0) goto done;
    for (i = 0; i < OUT_W * OUT_H; i++) drawn[i * 4 + 3] = 0; /* presets often leave alpha unwritten */
    glBindTexture(GL_TEXTURE_2D, out_tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, OUT_W, OUT_H, GL_RGBA, GL_UNSIGNED_BYTE, drawn);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (target_make(&t, bw, bh)) {
        CHECK(ts_grid_place(g, tex, out_tex, &plan, t.fbo), "a preset, turned %d, y_up %d: placed", v->rotation,
              v->y_up);
        out = read_texture(t.tex, bw, bh);
        for (bad = 0, y = 0; out && y < v->h; y++)
            for (x = 0; x < v->w; x++) {
                const int gx = x - LEFT, gy = y - TOP;
                const int in = gx >= 0 && gy >= 0 && gx < OUT_W && gy < OUT_H;
                const unsigned char* c =
                    in ? drawn + ((size_t)gy * OUT_W + gx) * 4 : border + ((size_t)y * v->w + x) * 4;
                const double want[3] = {c[0] / 255.0, c[1] / 255.0, c[2] / 255.0};
                bad += off_colour(out + at(v, x, y), want, FILTERED);
            }
        CHECK(out != NULL && bad == 0, "a preset, turned %d, y_up %d: %d pixels of the screen are wrong", v->rotation,
              v->y_up, bad);
    }
    target_free(&t);
done:
    if (tex) glDeleteTextures(1, &tex);
    free(game);
    free(border);
    free(drawn);
    free(buffer);
    free(native);
    free(out);
}

static void test_pictures(const ts_gl_caps* caps) {
    char err[512] = "";
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    size_t i;
    int turn;
    CHECK(g != NULL, "pictures: the grid (%s)", err);
    if (g == NULL) return;
    for (i = 0; i < CROPS; i++) {
        check_crop(&kCrops[i], "Sharpen Pixels off", g, 0);
        check_crop(&kCrops[i], "Sharpen Pixels on", g, 1);
    }
    for (turn = 0; turn < 8; turn++) {
        const view v = {640, 480, turn / 2 * 90, turn % 2};
        check_preset(&v, g);
    }
    ts_grid_destroy(g);
}

/* ---- GPUs that detect nothing ------------------------------------------------------------------ */

/* Sharpen Pixels' plan for a bilinear picture of nw x nh pixels over the whole frame. */
static int bilinear_plan(int nw, int nh, ts_grid_plan* plan) {
    const pg_axis_lock lx = lock_of(PG_BILINEAR, (double)SIZE / nw, 0.0, nw);
    const pg_axis_lock ly = lock_of(PG_BILINEAR, (double)SIZE / nh, 0.0, nh);
    ts_settings s;
    memset(&s, 0, sizeof(s));
    s.enabled = 1;
    s.crop_reconstruct = 1;
    s.type = GS_TYPE_4X3_CROPPED;
    return ts_grid_plan_make(TS_GRID_SHARPEN, &s, 0, SIZE, SIZE, &lx, &ly, plan) && plan->plan.reconstruct;
}

/* GLES 2, and GLES 3 without float colour buffers: the plain crops, and no detection. */
static void test_without_detection(const ts_gl_caps* caps) {
    int es2;
    for (es2 = 0; es2 < 2; es2++) {
        const char* what = es2 ? "GLES 2" : "no float colour buffers";
        ts_gl_caps lesser = *caps;
        ts_grid_plan plan;
        char err[512] = "";
        ts_grid* g;
        GLuint tex, out_tex = 0;
        size_t i;
        if (es2) {
            lesser.gles_major = 2;
            lesser.gles_minor = 0;
        }
        lesser.float_targets = 0;
        g = ts_grid_create(&lesser, err, sizeof(err));
        CHECK(g != NULL && !ts_grid_detects(g), "%s: a grid that detects nothing (%s)", what, err);
        if (g == NULL) continue;
        for (i = 0; i < CROPS; i++) check_crop(&kCrops[i], what, g, 0);
        tex = texture_rgba(SIZE, SIZE, NULL);
        CHECK(ts_grid_profile(g, tex, SIZE, SIZE, 0, 4) == 0, "%s: no Pass A", what);
        CHECK(bilinear_plan(320, 240, &plan), "%s: a plan with Pass B", what);
        if (es2)
            CHECK(ts_grid_reconstruct(g, tex, &plan, 0) == 0 && ts_grid_output(g, 640, 480, &out_tex) == 0,
                  "GLES 2 draws no Pass B and no preset");
        glDeleteTextures(1, &tex);
        ts_grid_destroy(g);
    }
}

/* ---- The passes built at first use (CU-GRID-3, CU-GRID-6) ------------------------------------- */

static void test_first_use(const ts_gl_caps* caps) {
    pg_profile* px = profile_new();
    pg_profile* py = profile_new();
    char err[512] = "";
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    GLuint tex;
    uint64_t tag = 0;
    CHECK(g != NULL && px && py, "first use: the grid (%s)", err);
    if (g != NULL && px && py) {
        /* Sharpen Pixels off draws before Pass A, Pass B or the place pass is built. */
        check_crop(&kCrops[0], "the first draw", g, 0);
        CHECK(ts_grid_detects(g), "first use: detection still on after the plain crop");
        /* Pass A is built at the first profile, after Pass C has drawn. */
        tex = texture_rgba(SIZE, SIZE, NULL);
        CHECK(ts_grid_profile(g, tex, SIZE, SIZE, 0, 3), "first use: Pass A built and queued after Pass C");
        glFinish();
        CHECK(ts_grid_collect(g, px, py, &tag) && tag == 3 && px->n == SIZE, "first use: Pass A collected");
        CHECK(ts_grid_error(g) != NULL, "first use: ts_grid_error is never NULL");
        glDeleteTextures(1, &tex);
    }
    if (g) ts_grid_destroy(g);
    profile_free(px);
    profile_free(py);
}

/* ---- Readbacks in flight ----------------------------------------------------------------------- */

/* Three pictures of three sizes profiled before any is collected, as a GPU that is behind has them: each
 * comes back once, the oldest first, with its own numbers (pg_compute_profiles, which pixel_grid_parity
 * holds to Android's). A fourth waits for a free place, and gets one. */
static void test_in_flight(const ts_gl_caps* caps) {
    static const struct {
        int w, h, lines;
    } kFrames[3] = {{720, 720, PG_EXACT_LINES}, {640, 480, 0}, {480, 640, PG_EXACT_LINES}};
    unsigned char* frames[3] = {NULL, NULL, NULL};
    GLuint tex[3] = {0, 0, 0};
    pg_profile* got[2];
    pg_profile* want[2];
    pg_tuning tuning;
    char err[512] = "";
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    uint64_t tag = 0;
    int i, axis, ok, bad;
    for (axis = 0; axis < 2; axis++) {
        got[axis] = profile_new();
        want[axis] = profile_new();
    }
    for (i = 0; i < 3; i++) frames[i] = noise(kFrames[i].w, kFrames[i].h, 20u + (unsigned int)i);
    ok = g && got[0] && got[1] && want[0] && want[1] && frames[0] && frames[1] && frames[2];
    CHECK(ok, "in flight: the grid (%s)", err);
    if (!ok) goto done;
    pg_tuning_default(&tuning);
    for (i = 0; i < 3; i++) {
        tex[i] = texture_rgba(kFrames[i].w, kFrames[i].h, frames[i]);
        CHECK(ts_grid_profile(g, tex[i], kFrames[i].w, kFrames[i].h, kFrames[i].lines > 0, (uint64_t)i + 1),
              "in flight: frame %d queued", i);
    }
    CHECK(ts_grid_profile(g, tex[0], 720, 720, 0, 4) == 0 && ts_grid_detects(g), "in flight: a fourth waits");
    glFinish();
    for (i = 0; i < 3; i++) {
        CHECK(ts_grid_collect(g, got[0], got[1], &tag) && tag == (uint64_t)i + 1, "in flight: frame %d collected", i);
        CHECK(pg_compute_profiles(frames[i], (size_t)kFrames[i].w * 4, 0, 0, kFrames[i].w, kFrames[i].h, &tuning,
                                  want[0], want[1], kFrames[i].lines),
              "in flight: frame %d's profiles", i);
        for (axis = 0, bad = 0; axis < 2; axis++) {
            const float* arrays[6];
            arrays[0] = want[axis]->e;
            arrays[1] = want[axis]->f;
            arrays[2] = want[axis]->range;
            arrays[3] = want[axis]->max_r;
            arrays[4] = want[axis]->max_g;
            arrays[5] = want[axis]->max_b;
            ok = got[axis]->n == want[axis]->n && got[axis]->line_count == want[axis]->line_count;
            bad += ok ? off_profile(got[axis], arrays, want[axis]->lines) : 1;
        }
        CHECK(bad == 0, "in flight: frame %d: %d values are not its own", i, bad);
    }
    CHECK(!ts_grid_collect(g, got[0], got[1], &tag), "in flight: each comes back once");
    CHECK(ts_grid_profile(g, tex[1], 640, 480, 0, 5), "in flight: a place is free again");
done:
    for (i = 0; i < 3; i++) {
        if (tex[i]) glDeleteTextures(1, &tex[i]);
        free(frames[i]);
    }
    for (axis = 0; axis < 2; axis++) {
        profile_free(got[axis]);
        profile_free(want[axis]);
    }
    if (g) ts_grid_destroy(g);
}

/* ---- A game in a locale with a decimal comma --------------------------------------------------- */

/* The hook's shaders are built inside the game's process: a Qt game with System Language on German
 * runs in de_DE. */
static void test_comma_locale(const ts_gl_caps* caps) {
    char err[512] = "";
    ts_grid* g;
    GLuint tex;
    if (setlocale(LC_NUMERIC, "de_DE.UTF-8") == NULL || strcmp(localeconv()->decimal_point, ",") != 0) {
        /* scripts/ci_host_libraries.sh makes German for GitHub's runners: there the case must run. */
        const char* ci = getenv("GITHUB_ACTIONS");
        setlocale(LC_NUMERIC, "C");
        CHECK(ci == NULL || strcmp(ci, "true") != 0, "no locale with a decimal comma on a CI runner");
        printf("grid_gl_test: de_DE.UTF-8 is not installed; the locale case was not run\n");
        return;
    }
    g = ts_grid_create(caps, err, sizeof(err));
    tex = texture_rgba(SIZE, SIZE, NULL);
    CHECK(g != NULL && ts_grid_profile(g, tex, SIZE, SIZE, 0, 5) && ts_grid_detects(g),
          "a comma locale: Pass A builds and is queued (%s)", g ? ts_grid_error(g) : err);
    setlocale(LC_NUMERIC, "C");
    glDeleteTextures(1, &tex);
    if (g) ts_grid_destroy(g);
}

/* ---- The grid from an emulator's border ring (the line pass; BorderGrid.h) --------------------- */

/* How a game's buffer stores the picture. */
typedef enum { AS_RGBA8, AS_RGB10, AS_RGB565, AS_SRGB8 } stored;

static GLuint texture_stored(int w, int h, const unsigned char* px, stored as) {
    GLuint tex;
    uint32_t* wide;
    int i;
    if (as == AS_RGBA8) return texture_rgba(w, h, px);
    wide = (uint32_t*)malloc((size_t)w * h * 4);
    if (wide == NULL) return 0;
    tex = texture_rgba(1, 1, NULL);
    glBindTexture(GL_TEXTURE_2D, tex);
    if (as == AS_RGB10) {
        for (i = 0; i < w * h; i++) {
            const uint32_t r = (px[i * 4] * 1023u + 127u) / 255u, g = (px[i * 4 + 1] * 1023u + 127u) / 255u;
            const uint32_t b = (px[i * 4 + 2] * 1023u + 127u) / 255u;
            wide[i] = r | g << 10 | b << 20 | 3u << 30;
        }
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB10_A2, w, h, 0, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, wide);
    } else if (as == AS_RGB565) {
        uint16_t* narrow = (uint16_t*)wide;
        for (i = 0; i < w * h; i++)
            narrow[i] = (uint16_t)((px[i * 4] >> 3) << 11 | (px[i * 4 + 1] >> 2) << 5 | px[i * 4 + 2] >> 3);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB565, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, narrow);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    free(wide);
    return tex;
}

/* Two frames of one game with the same ring, and what reads them. */
typedef struct {
    const char* what;
    bf_place at;
    int w, h, y_up;
    unsigned char* frame[2];   /* the emulator's, RGB */
    unsigned char* picture[2]; /* the buffer, RGBA, its rows as the texture has them */
    GLuint tex[2];
} ring_game;

static int ring_open(ring_game* r, const char* what, const bf_place* at, int w, int h, int y_up, stored as) {
    int i, ok = 1;
    memset(r, 0, sizeof(*r));
    r->what = what;
    r->at = *at;
    r->w = w;
    r->h = h;
    r->y_up = y_up;
    for (i = 0; i < 2; i++) {
        r->frame[i] = bf_art(at->fw, at->fh, 31u + (unsigned)i);
        r->picture[i] = (unsigned char*)malloc((size_t)w * h * 4);
        if (r->frame[i] == NULL || r->picture[i] == NULL) {
            ok = 0;
            continue;
        }
        bf_draw(r->picture[i], w, h, r->frame[i], at, y_up);
        r->tex[i] = texture_stored(w, h, r->picture[i], as);
    }
    return ok;
}

static void ring_close(ring_game* r) {
    int i;
    for (i = 0; i < 2; i++) {
        if (r->tex[i]) glDeleteTextures(1, &r->tex[i]);
        free(r->frame[i]);
        free(r->picture[i]);
    }
}

/* The hook's frames (shade_pass.c's grid_draw_locked) until the ring is held, at most limit: collect the
 * lines, hold each to the picture's own texels, decide, plan, read. The detector is not run: what it adds
 * is grid_border_test's and border_grid_test's. Returns the frames it took, or limit. */
static int ring_settle(ts_grid* g, bg_layer* l, const ring_game* r, uint32_t generation, int custom, int limit,
                       bg_frame_plan* f) {
    const int len = r->w > r->h ? r->w : r->h;
    unsigned char* got = (unsigned char*)malloc(TS_LINES_BYTES);
    unsigned char* want = (unsigned char*)malloc(TS_LINES_BYTES);
    ts_grid_lines_info info;
    tgb_pace pace;
    bg_buffer b;
    int i, bad = 0, passes = 0, held = limit;
    GLint bound = -1;
    memset(&pace, 0, sizeof(pace));
    memset(&b, 0, sizeof(b));
    b.generation = generation;
    b.image_w = b.region.right = r->w;
    b.image_h = b.region.bottom = r->h;
    b.turned = r->at.rotation & 1;
    memset(f, 0, sizeof(*f));
    for (i = 0; got && want && i < limit; i++) {
        glFinish();
        while (ts_grid_collect_lines(g, got, TS_LINES_BYTES, &info) == TS_LINES_GOT) {
            const uint32_t frame = (uint32_t)info.tag;
            const int lines = bf_lines(want, r->picture[frame & 1], r->w, r->h, &info.plan);
            CHECK((uint32_t)(info.tag >> 32) == generation && info.custom == custom && info.row_bytes == (size_t)len * 4,
                  "%s: the readback is its own", r->what);
            bad += memcmp(got, want, (size_t)lines * len * 4) != 0;
            passes++;
            bg_push_lines(l, &b, frame, info.custom, &info.plan, got, info.row_bytes);
        }
        bg_plan_frame(&l->view, &b, custom, 1, 1, ts_grid_lines_in_flight(g), 0, &pace, f);
        if (l->view.generation == generation && l->view.border.valid && held == limit) held = i;
        if (held < limit && i >= held + 8) break; /* a few checks of the ring too */
        if (f->lines && !ts_grid_lines(g, r->tex[i & 1], r->w, r->h, &f->plan, custom, (uint64_t)generation << 32 | (uint32_t)i)) {
            CHECK(0, "%s: a line pass that was due did not draw", r->what);
            tgb_not_issued(&pace);
        }
    }
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &bound);
    CHECK(bound == 0 && glGetError() == GL_NO_ERROR, "%s: no pack buffer left bound, no GL error", r->what);
    CHECK(passes > 0 && bad == 0, "%s: %d of %d line passes are not the picture's texels", r->what, bad, passes);
    glFinish();
    while (ts_grid_collect_lines(g, got, TS_LINES_BYTES, &info) != TS_LINES_NONE) {
    }
    free(got);
    free(want);
    return held;
}

/* The emulator's own pixels along the buffer's axes, as Pass B should make them, RGBA floats. */
static float* ring_native(const ring_game* r, int shown, const pg_resample_plan* p) {
    const int w = p->recon_x.size, h = p->recon_y.size;
    float* n = (float*)malloc(sizeof(float) * (size_t)w * h * 4);
    int k, l, c;
    for (l = 0; n && l < h; l++)
        for (k = 0; k < w; k++) {
            const double x = p->recon_x.origin + (k + 0.5) * p->recon_x.s, y = p->recon_y.origin + (l + 0.5) * p->recon_y.s;
            const unsigned char* q = bf_pixel(&r->at, r->frame[shown], x, r->y_up ? r->h - y : y);
            for (c = 0; c < 3; c++) n[((size_t)l * w + k) * 4 + c] = q[c] / 255.f;
            n[((size_t)l * w + k) * 4 + 3] = 1.f;
        }
    return n;
}

/* Pass C's picture against sharp bilinear from the image it stands for (native: a cell per native pixel;
 * else the buffer without its ring, a cell per texel). Values off by more than tol of 255, on every third
 * pixel; edge: native pixels at the picture's edge left out. */
static int ring_drawn_bad(const ring_game* r, const ts_grid_plan* plan, const unsigned char* out, const float* img, int iw,
                          int ih, int edge, double tol) {
    const pg_resample_plan* p = &plan->plan;
    int i, j, c, bad = 0;
    for (j = 0; j < r->h; j += 3)
        for (i = 0; i < r->w; i += 3) {
            const unsigned char* q = out + ((size_t)j * r->w + i) * 4;
            double dx, dy, tx, ty, ux, uy, want[3];
            pg_affine_map(&plan->panel_to_display, i + 0.5, j + 0.5, &dx, &dy);
            if (dx < p->dst.left + 1 || dy < p->dst.top + 1 || dx > p->dst.right - 1 || dy > p->dst.bottom - 1) continue;
            pg_affine_map(&p->display_to_texel, dx, dy, &tx, &ty);
            if (tx < p->x.span0 || ty < p->y.span0 || tx > p->x.span1 || ty > p->y.span1) {
                bad += q[0] > 2 || q[1] > 2 || q[2] > 2; /* the bars: black, and nothing of the ring */
                continue;
            }
            ux = (tx - p->x.origin) / p->x.period;
            uy = (ty - p->y.origin) / p->y.period;
            if (ux < edge || uy < edge || ux > iw - edge || uy > ih - edge) continue;
            bilinear_f(img, iw, ih, sharp(ux, p->x.sharp_k), sharp(uy, p->y.sharp_k), want);
            for (c = 0; c < 3; c++) bad += fabs(q[c] - want[c] * 255.0) > tol;
        }
    return bad;
}

/* The buffer's picture area with the ring's lines replaced by their neighbours'. */
static float* ring_screen(const ring_game* r, int shown, const pg_resample_plan* p, int* iw, int* ih) {
    const int x0 = (int)p->x.origin, y0 = (int)p->y.origin, w = p->recon_x.size, h = p->recon_y.size;
    float* n = (float*)malloc(sizeof(float) * (size_t)w * h * 4);
    int k, l, c;
    for (l = 0; n && l < h; l++)
        for (k = 0; k < w; k++) {
            const int x = x0 + (k < 1 ? 1 : k > w - 2 ? w - 2 : k), y = y0 + (l < 1 ? 1 : l > h - 2 ? h - 2 : l);
            for (c = 0; c < 4; c++)
                n[((size_t)l * w + k) * 4 + c] = r->picture[shown][((size_t)y * r->w + x) * 4 + c] / 255.f;
        }
    *iw = w;
    *ih = h;
    return n;
}

/* One system on one screen: from the ring to the drawn picture. rotation is the shader's; edge the native
 * pixels at the picture's edge that the ring hides part of (0 from 1.67 screen pixels to a native one). */
static void ring_case(const ts_gl_caps* caps, const char* what, const bf_place* at, int w, int h, int rotation, int y_up,
                      stored as, int edge) {
    char err[256] = "";
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    bg_layer* l = (bg_layer*)malloc(sizeof(bg_layer));
    const int direct = at->fw > at->w && at->fh > at->h;
    ring_game r;
    ts_settings s;
    ts_grid_plan plan;
    bg_frame_plan f;
    pg_axis_lock x, y;
    target t;
    int custom, frames, i, c, bad;
    const int opened = ring_open(&r, what, at, w, h, y_up, as);
    CHECK(g != NULL && l != NULL && opened, "%s: set up (%s)", what, err);
    if (g == NULL || l == NULL || !opened) goto done;
    memset(&s, 0, sizeof(s));
    s.enabled = 1;
    s.crop_reconstruct = 1;
    bg_layer_init(l, NULL);
    for (custom = 0; custom < 2; custom++) {
        const int shown = 1;
        GLuint recon = 0;
        frames = ring_settle(g, l, &r, (uint32_t)custom + 1, custom, 24, &f);
        CHECK(frames < 24, "%s: the ring is found (%d frames)", what, frames);
        if (frames >= 24) break;
        CHECK(l->view.border.frame_width == at->fw && l->view.border.frame_height == at->fh, "%s: a frame of %d x %d", what,
              l->view.border.frame_width, l->view.border.frame_height);
        /* What it draws with; a finer grid's from when the detector says so (Android's Detail). */
        x = f.x;
        y = f.y;
        if ((custom ? l->view.grids.custom : l->view.grids.crop) == BG_DETAIL) {
            CHECK(!x.locked && !y.locked, "%s: the detector decides when", what);
            x = l->view.grids.x;
            y = l->view.grids.y;
        }
        CHECK(x.locked && y.locked && ((at->rotation & 1) != 0 ? y : x).grid.n == (direct ? at->w : at->fw) &&
                  ((at->rotation & 1) != 0 ? x : y).grid.n == (direct ? at->h : at->fh),
              "%s: the grid is the frame's (%d x %d)", what, x.grid.n, y.grid.n);
        s.type = custom ? GS_TYPE_CUSTOM_GL : GS_TYPE_8X7_CROPPED;
        if (!ts_grid_plan_make_ex(custom ? TS_GRID_NATIVE : TS_GRID_SHARPEN, &s, rotation, w, h, y_up, &x, &y, &plan)) {
            CHECK(0, "%s: planned", what);
            break;
        }
        if (!custom) {
            CHECK(plan.plan.direct == direct && plan.plan.reconstruct == !direct, "%s: Pass B only where it is needed", what);
            if (!direct) {
                const int nw = plan.plan.recon_x.size, nh = plan.plan.recon_y.size;
                float* native = ring_native(&r, shown, &plan.plan);
                unsigned char* got;
                recon = ts_grid_reconstruct(g, r.tex[shown], &plan, 0);
                got = recon ? read_texture(recon, nw, nh) : NULL;
                for (bad = 0, i = 0; got && native && i < nw * nh; i++) {
                    const int k = i % nw, m = i / nw;
                    if (k < edge || m < edge || k >= nw - edge || m >= nh - edge) continue;
                    for (c = 0; c < 3; c++) bad += fabs(got[i * 4 + c] - native[i * 4 + c] * 255.0) > (edge ? 5.0 : 2.0);
                }
                CHECK(got != NULL && native != NULL && bad == 0, "%s: Pass B: %d values are not the emulator's pixels", what, bad);
                target_make(&t, w, h);
                CHECK(ts_grid_resample(g, r.tex[shown], recon, &plan, t.fbo), "%s: Pass C drew", what);
                free(got);
                got = read_texture(t.tex, w, h);
                bad = got && native ? ring_drawn_bad(&r, &plan, got, native, nw, nh, edge, edge ? 6.0 : 3.0) : -1;
                CHECK(bad == 0, "%s: Pass C: %d values are not the emulator's picture enlarged", what, bad);
                free(got);
                free(native);
                target_free(&t);
            } else {
                int iw, ih;
                float* screen = ring_screen(&r, shown, &plan.plan, &iw, &ih);
                unsigned char* got;
                target_make(&t, w, h);
                CHECK(ts_grid_resample(g, r.tex[shown], 0, &plan, t.fbo), "%s: Pass C drew from the buffer", what);
                got = read_texture(t.tex, w, h);
                bad = got && screen ? ring_drawn_bad(&r, &plan, got, screen, iw, ih, 0, 3.0) : -1;
                CHECK(bad == 0, "%s: Pass C: %d values are not the buffer's picture without its ring", what, bad);
                free(got);
                free(screen);
                target_free(&t);
            }
        } else {
            const int uw = plan.view.upright_w, uh = plan.view.upright_h;
            unsigned char* got;
            recon = ts_grid_reconstruct(g, r.tex[shown], &plan, 1);
            got = recon ? read_texture(recon, uw, uh) : NULL;
            CHECK(uw == (direct ? at->w : at->fw) && uh == (direct ? at->h : at->fh), "%s: the preset's source is %d x %d", what,
                  uw, uh);
            CHECK(plan.view.out_w == at->w && plan.view.out_h == at->h, "%s: drawn %d x %d large", what, plan.view.out_w,
                  plan.view.out_h);
            for (bad = 0, i = 0; !direct && got && uw == at->fw && uh == at->fh && i < uw * uh; i++) {
                const int k = i % uw, m = i / uw;
                if (k < edge || m < edge || k >= uw - edge || m >= uh - edge) continue;
                for (c = 0; c < 3; c++) bad += abs(got[i * 4 + c] - r.frame[shown][i * 3 + c]) > (edge ? 5 : 2);
            }
            /* The screen's own pixels: nothing as dark as the ring is among them. */
            for (i = 0; direct && got && i < uw * uh; i++) bad += got[i * 4 + 1] < 5;
            CHECK(got != NULL && bad == 0, "%s: %d values the preset sees are not the emulator's frame, upright", what, bad);
            free(got);
        }
        CHECK(glGetError() == GL_NO_ERROR, "%s: no GL error", what);
    }
done:
    ring_close(&r);
    if (g) ts_grid_destroy(g);
    free(l);
}

static void test_ring(const ts_gl_caps* caps) {
    static const struct {
        const char* what;
        bf_place at;
        int w, h;
        int rotation; /* the shader's */
        int y_up;
        stored as;
        int edge;
    } kRings[] = {
        /* The Cube's 720 x 720 */
        {"SNES", {256, 224, 0, 90, 720, 540, 0, 0}, 720, 720, 0, 0, AS_RGBA8, 0},
        {"GBA at 3x", {240, 160, 0, 120, 720, 480, 0, 0}, 720, 720, 0, 0, AS_RGBA8, 0},
        {"Game Boy at 4.5", {160, 144, 0, 36, 720, 648, 0, 0}, 720, 720, 0, 0, AS_RGBA8, 0},
        {"SNES, S2's rows", {256, 224, 0, 90, 720, 540, 0, 0}, 720, 720, 0, 1, AS_RGBA8, 0},
        {"SNES off the middle, S2's rows", {256, 224, 40, 20, 640, 480, 0, 0}, 720, 720, 0, 1, AS_RGBA8, 0},
        {"SNES in 10 bits", {256, 224, 0, 90, 720, 540, 0, 0}, 720, 720, 0, 0, AS_RGB10, 0},
        {"3D at 2x", {1280, 960, 0, 90, 720, 540, 0, 0}, 720, 720, 0, 0, AS_RGBA8, 0},
        {"3D at 2x, S2's rows", {1280, 960, 0, 90, 720, 540, 0, 0}, 720, 720, 0, 1, AS_RGBA8, 0},
        {"PS2 512 x 448", {512, 448, 0, 90, 720, 540, 0, 0}, 720, 720, 0, 0, AS_RGBA8, 5},
        /* An H700's 640 x 480 */
        {"NES on 640 x 480", {256, 240, 64, 0, 512, 480, 0, 0}, 640, 480, 0, 0, AS_RGBA8, 0},
        {"Mega Drive on 640 x 480", {320, 224, 0, 16, 640, 448, 0, 0}, 640, 480, 0, 0, AS_RGBA8, 0},
        {"SNES on 640 x 480, S2's rows", {256, 224, 0, 0, 640, 480, 0, 0}, 640, 480, 0, 1, AS_RGBA8, 0},
        /* A 480 x 640 panel worn sideways, a program that turns its own picture */
        {"SNES turned 90", {256, 224, 0, 0, 640, 480, 1, 0}, 480, 640, 90, 0, AS_RGBA8, 0},
        {"SNES turned 270", {256, 224, 0, 0, 640, 480, 3, 0}, 480, 640, 270, 0, AS_RGBA8, 0},
        {"SNES turned 180", {256, 224, 0, 0, 640, 480, 2, 0}, 640, 480, 180, 0, AS_RGBA8, 0},
        {"SNES turned 90, S2's rows", {256, 224, 0, 0, 640, 480, 1, 0}, 480, 640, 90, 1, AS_RGBA8, 0},
        {"SNES turned 270, S2's rows", {256, 224, 0, 0, 640, 480, 3, 0}, 480, 640, 270, 1, AS_RGBA8, 0},
        /* A monitor */
        {"PlayStation on 1080p", {320, 240, 240, 0, 1440, 1080, 0, 0}, 1920, 1080, 0, 0, AS_RGBA8, 0},
    };
    size_t i;
    for (i = 0; i < sizeof(kRings) / sizeof(kRings[0]); i++)
        ring_case(caps, kRings[i].what, &kRings[i].at, kRings[i].w, kRings[i].h, kRings[i].rotation, kRings[i].y_up,
                  kRings[i].as, kRings[i].edge);
}

/* What there is no grid from, and what the line pass refuses. */
static void test_ring_refusals(const ts_gl_caps* caps) {
    static const struct {
        const char* what;
        stored as;
        int no_ring;
    } kNone[] = {{"16 bits a pixel lose the ring", AS_RGB565, 0},
                 {"an sRGB buffer, read as light", AS_SRGB8, 0},
                 {"no ring drawn", AS_RGBA8, 1}};
    char err[256] = "";
    unsigned char* rgba = (unsigned char*)malloc(TS_LINES_BYTES);
    bg_layer* l = (bg_layer*)malloc(sizeof(bg_layer));
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    ts_gl_caps other = *caps;
    ts_grid* weak;
    ts_grid_lines_info info;
    ring_game r;
    bg_frame_plan f;
    tgb_plan plan;
    size_t k;
    int i;
    if (rgba == NULL || l == NULL || g == NULL) {
        CHECK(0, "set up: %s", err);
        free(rgba);
        free(l);
        if (g) ts_grid_destroy(g);
        return;
    }
    bg_layer_init(l, NULL);
    for (k = 0; k < sizeof(kNone) / sizeof(kNone[0]); k++) {
        bf_place at = {256, 224, 0, 90, 720, 540, 0, 0};
        at.no_ring = kNone[k].no_ring;
        if (ring_open(&r, kNone[k].what, &at, SIZE, SIZE, 0, kNone[k].as)) {
            /* Its lines are not the 8-bit picture's texels where the buffer stores others: only the answer counts. */
            int seen = 0;
            uint32_t frame;
            tgb_pace pace;
            bg_buffer b;
            memset(&pace, 0, sizeof(pace));
            memset(&b, 0, sizeof(b));
            b.generation = (uint32_t)k + 1;
            b.image_w = b.image_h = b.region.right = b.region.bottom = SIZE;
            for (frame = 1; frame <= 100; frame++) {
                glFinish();
                while (ts_grid_collect_lines(g, rgba, TS_LINES_BYTES, &info) == TS_LINES_GOT)
                    bg_push_lines(l, &b, (uint32_t)info.tag, 0, &info.plan, rgba, info.row_bytes);
                bg_plan_frame(&l->view, &b, 0, 1, 1, ts_grid_lines_in_flight(g), 0, &pace, &f);
                seen += l->view.border.valid || f.x.locked || f.y.locked || !f.detector;
                if (f.lines) ts_grid_lines(g, r.tex[frame & 1], SIZE, SIZE, &f.plan, 0, frame);
            }
            CHECK(seen == 0, "%s: no grid, and the detector goes on", kNone[k].what);
        }
        ring_close(&r);
    }
    glFinish();
    while (ts_grid_collect_lines(g, rgba, TS_LINES_BYTES, &info) != TS_LINES_NONE) {
    }

    /* Three in flight, collected in order; the fourth has to wait. */
    {
        const GLuint tex = texture_rgba(64, 64, NULL);
        tgb_first_plan(64, 64, &plan);
        for (i = 0; i < 3; i++) CHECK(ts_grid_lines(g, tex, 64, 64, &plan, i == 1, 100u + (unsigned)i), "line pass %d", i);
        CHECK(!ts_grid_lines(g, tex, 64, 64, &plan, 0, 103) && ts_grid_lines_in_flight(g) == 3, "no fourth in flight");
        glFinish();
        for (i = 0; i < 3; i++)
            CHECK(ts_grid_collect_lines(g, rgba, TS_LINES_BYTES, &info) == TS_LINES_GOT && info.tag == 100u + (unsigned)i &&
                      info.custom == (i == 1),
                  "readback %d in its order", i);
        CHECK(ts_grid_collect_lines(g, rgba, TS_LINES_BYTES, &info) == TS_LINES_NONE, "and no more");
        /* One that cannot be copied is lost, and says so; three in a row and the reader is off at that size. */
        for (i = 0; i < 3; i++) {
            CHECK(ts_grid_reads_lines(g, 64, 64) && ts_grid_lines(g, tex, 64, 64, &plan, 0, 200), "still read");
            glFinish();
            CHECK(ts_grid_collect_lines(g, rgba, 16, &info) == TS_LINES_LOST, "lost %d", i);
        }
        CHECK(!ts_grid_reads_lines(g, 64, 64) && ts_grid_reads_lines(g, SIZE, SIZE) && ts_grid_lines_error(g)[0] != '\0',
              "off at that size, on at another: %s", ts_grid_lines_error(g));
        CHECK(!ts_grid_lines(g, tex, 64, 64, &plan, 0, 201), "and not drawn there");
        glDeleteTextures(1, &tex);
    }
    CHECK(!ts_grid_reads_lines(g, TGB_MAX_SIDE + 1, 720), "a buffer over the reader's largest");
    ts_grid_destroy(g);
    other.float_targets = 0;
    weak = ts_grid_create(&other, err, sizeof(err));
    CHECK(weak != NULL && !ts_grid_reads_lines(weak, SIZE, SIZE), "no float colour buffers: nothing is detected, nothing read");
    if (weak) ts_grid_destroy(weak);
    other = *caps;
    other.gles_major = 2;
    other.gles_minor = 0;
    weak = ts_grid_create(&other, err, sizeof(err));
    CHECK(weak != NULL && !ts_grid_reads_lines(weak, SIZE, SIZE), "GLES 2: no reader");
    if (weak) ts_grid_destroy(weak);
    free(l);
    free(rgba);
}

/* ---- The GPU passes' cost, build 47's against today's (THIMSY_GRID_BENCH=1) -------------------- */

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}

/* Milliseconds per Pass A with its readback: draw, glFinish, collect (as the hook's next frame
 * would). want_lines 0 is build 47's four rows, 1 the twenty with the raw lines. -1 when it did not
 * run. */
static double time_profile(ts_grid* g, GLuint tex, int want_lines, int n, pg_profile* px, pg_profile* py) {
    uint64_t tag = 0;
    double t0;
    int i;
    if (!ts_grid_profile(g, tex, SIZE, SIZE, want_lines, 1)) return -1.0; /* warm: builds and allocates */
    glFinish();
    while (ts_grid_collect(g, px, py, &tag)) {
    }
    t0 = now_ms();
    for (i = 0; i < n; i++) {
        if (!ts_grid_profile(g, tex, SIZE, SIZE, want_lines, 1)) return -1.0;
        glFinish();
        while (ts_grid_collect(g, px, py, &tag)) {
        }
    }
    return (now_ms() - t0) / n;
}

/* Milliseconds per Pass B on plan. -1 when it did not draw. */
static double time_recon(ts_grid* g, GLuint tex, const ts_grid_plan* plan, int n) {
    double t0;
    int i;
    if (!plan->plan.reconstruct || ts_grid_reconstruct(g, tex, plan, 0) == 0) return -1.0; /* warm: tap tables */
    glFinish();
    t0 = now_ms();
    for (i = 0; i < n; i++) {
        if (ts_grid_reconstruct(g, tex, plan, 0) == 0) return -1.0;
        glFinish();
    }
    return (now_ms() - t0) / n;
}

static void print_ms(double ms) {
    if (ms < 0.0)
        printf(" %12s", "-");
    else
        printf(" %12.3f", ms);
}

/* One row: Pass A's 4 and 20 rows; with a plan, Pass B with build 47's two taps (mode 3 forced to
 * 2) and as planned. */
static void bench_row(const char* label, ts_grid* g, GLuint tex, const ts_grid_plan* plan, int n) {
    pg_profile* px = (pg_profile*)calloc(1, sizeof(pg_profile));
    pg_profile* py = (pg_profile*)calloc(1, sizeof(pg_profile));
    float* lx = (float*)calloc(PG_LINES_LEN, sizeof(float));
    float* ly = (float*)calloc(PG_LINES_LEN, sizeof(float));
    double a4 = -1.0, a20 = -1.0, b47 = -1.0, bnow = -1.0;
    if (px && py && lx && ly) {
        px->lines = lx;
        py->lines = ly;
        a4 = time_profile(g, tex, 0, n, px, py);
        a20 = time_profile(g, tex, 1, n, px, py);
        if (plan != NULL) {
            ts_grid_plan old = *plan;
            if (old.plan.recon_x.mode == 3) old.plan.recon_x.mode = 2;
            if (old.plan.recon_y.mode == 3) old.plan.recon_y.mode = 2;
            b47 = time_recon(g, tex, &old, n);
            bnow = time_recon(g, tex, plan, n);
        }
    }
    printf("%-34s", label);
    print_ms(a4);
    print_ms(a20);
    print_ms(b47);
    print_ms(bnow);
    printf("\n");
    free(px);
    free(py);
    free(lx);
    free(ly);
}

/* A native picture of nw x nh random blocks scaled to SIZE x SIZE: sharp 1 with sharp bilinear (the
 * owner's setting where an emulator offers it), 0 with a smooth low-frequency picture instead (3D
 * rendered at the output size: nothing locks). */
static unsigned char* generated_frame(int sharp_bilinear, int nw, int nh) {
    unsigned char* out = (unsigned char*)malloc((size_t)SIZE * SIZE * 4);
    float* native = NULL;
    unsigned int seed = 12345u;
    int x, y, c;
    if (out == NULL) return NULL;
    if (sharp_bilinear) {
        native = (float*)malloc(sizeof(float) * (size_t)nw * nh * 4);
        if (native == NULL) {
            free(out);
            return NULL;
        }
        for (x = 0; x < nw * nh * 4; x++) {
            seed = seed * 1103515245u + 12345u;
            native[x] = (float)((seed >> 16) & 0xff) / 255.f;
        }
    }
    for (y = 0; y < SIZE; y++)
        for (x = 0; x < SIZE; x++) {
            unsigned char* q = out + ((size_t)y * SIZE + x) * 4;
            if (sharp_bilinear) {
                const double kx = (double)SIZE / nw, ky = (double)SIZE / nh;
                double v[3];
                bilinear_f(native, nw, nh, sharp((x + 0.5) / kx, kx), sharp((y + 0.5) / ky, ky), v);
                for (c = 0; c < 3; c++) q[c] = (unsigned char)(clampd(v[c], 0.0, 1.0) * 255.0 + 0.5);
            } else {
                q[0] = (unsigned char)(127.5 + 120.0 * sin(x * 0.011) * cos(y * 0.007));
                q[1] = (unsigned char)(127.5 + 120.0 * sin((x + y) * 0.005));
                q[2] = (unsigned char)(127.5 + 120.0 * cos(y * 0.013));
            }
            q[3] = 255;
        }
    free(native);
    return out;
}

static void bench(const char* dir, const ts_gl_caps* caps) {
    const char* n_env = getenv("THIMSY_GRID_BENCH_N");
    const int n = n_env && atoi(n_env) > 0 ? atoi(n_env) : 200;
    char err[512] = "";
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    size_t i;
    CHECK(g != NULL && ts_grid_detects(g), "bench: no detecting grid (%s)", err);
    if (g == NULL || !ts_grid_detects(g)) {
        if (g) ts_grid_destroy(g);
        return;
    }
    printf("grid_gl_test bench: %dx%d frames, %d iterations, ms per pass (llvmpipe)\n", SIZE, SIZE, n);
    printf("%-34s %12s %12s %12s %12s\n", "content", "A 4 rows", "A 20 rows", "B two taps", "B planned");
    printf("%-34s %12s %12s %12s %12s\n", "", "(build 47)", "(lines)", "(build 47)", "(today)");
    for (i = 0; i < CASES; i++) {
        size_t n_frame = 0, n_js = 0;
        unsigned char* frame = (unsigned char*)slurp(dir, kCases[i].name, "frame.bin", &n_frame);
        char* js = (char*)slurp(dir, kCases[i].name, "plan.json", &n_js);
        pg_axis_lock locks[2];
        ts_grid_plan plan;
        if (frame && js && n_frame == (size_t)SIZE * SIZE * 4) {
            const GLuint tex = texture_rgba(SIZE, SIZE, frame);
            const int planned = case_plan(&kCases[i], js, locks, &plan);
            bench_row(kCases[i].label, g, tex, planned ? &plan : NULL, n);
            glDeleteTextures(1, &tex);
        } else {
            printf("%-34s (no reference files)\n", kCases[i].label);
        }
        free(frame);
        free(js);
    }
    {
        /* 3D upscaled: nothing locks, so Pass A alone runs. Sharp bilinear: the planned axes are two
         * taps (over 1.5 texels per pixel), so both Pass B columns are the same pass. */
        unsigned char* smooth = generated_frame(0, 0, 0);
        unsigned char* sharpb = generated_frame(1, 256, 224);
        if (smooth) {
            const GLuint tex = texture_rgba(SIZE, SIZE, smooth);
            bench_row("3D upscaled (smooth)", g, tex, NULL, n);
            glDeleteTextures(1, &tex);
        }
        if (sharpb) {
            ts_settings s;
            pg_axis_lock lx, ly;
            ts_grid_plan plan;
            const GLuint tex = texture_rgba(SIZE, SIZE, sharpb);
            memset(&s, 0, sizeof(s));
            s.enabled = 1;
            s.crop_reconstruct = 1;
            s.type = GS_TYPE_8X7_CROPPED;
            pg_axis_lock_init(&lx);
            pg_axis_lock_init(&ly);
            lx.locked = ly.locked = 1;
            lx.grid.s = (double)SIZE / 256;
            lx.grid.n = 256;
            ly.grid.s = (double)SIZE / 224;
            ly.grid.n = 224;
            lx.grid.origin = ly.grid.origin = 0.0;
            lx.grid.type = ly.grid.type = PG_BILINEAR;
            bench_row("sharp bilinear (256x224)", g, tex,
                      ts_grid_plan_make(TS_GRID_SHARPEN, &s, 0, SIZE, SIZE, &lx, &ly, &plan) ? &plan : NULL, n);
            glDeleteTextures(1, &tex);
        }
        free(smooth);
        free(sharpb);
    }
    printf("Pass criterion (CU-GRID-6): \"A 4 rows\" and \"B two taps\" are what build 47 draws on every\n"
           "frame; today draws the same passes on those frames, plus \"A 20 rows\" only while the tracker\n"
           "wants the raw lines and \"B planned\" only on a grid under 1.5 texels per pixel, which build 47\n"
           "did not lock. The H700 numbers (SL-10) decide; this table is the host's old-against-new record.\n");
    ts_grid_destroy(g);
}

/* ---- A driver without memory for a moment ------------------------------------------------------ */

#define SOON 60 /* frames within which the grid must have tried again */

static void test_refusals(const ts_gl_caps* caps) {
    static ts_grid_plan coarse, other, fine;
    tgb_plan ring;
    unsigned char* picture = generated_frame(0, 0, 0);
    char err[512] = "";
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    GLuint tex = 0, recon = 0;
    int i;
    CHECK(picture != NULL && g != NULL, "refusals: the grid (%s)", err);
    if (picture == NULL || g == NULL) goto done;
    CHECK(bilinear_plan(256, 224, &coarse) && coarse.plan.recon_x.mode == 2 && bilinear_plan(320, 240, &other) &&
              other.plan.recon_x.mode == 2 && bilinear_plan(512, 448, &fine) && fine.plan.recon_x.mode == 3,
          "refusals: the plans");
    tex = texture_rgba(SIZE, SIZE, picture);

    /* Pass B's target at a new size: the texture still has the old one, and is not used for it. */
    CHECK(ts_grid_reconstruct(g, tex, &coarse, 0) != 0, "refusals: Pass B draws");
    s_refuse_textures = 1;
    CHECK(ts_grid_reconstruct(g, tex, &other, 0) == 0, "a refused target is not drawn at the old size");
    CHECK(glGetError() == GL_NO_ERROR, "a refused target leaves no error for the shader pass");
    s_refuse_textures = 0;
    CHECK(ts_grid_reconstruct(g, tex, &coarse, 0) != 0, "Pass B draws again after a refused target");

    /* A tap table: not taken as made, and made once there is memory. */
    s_refuse_textures = 1;
    CHECK(ts_grid_reconstruct(g, tex, &fine, 0) == 0, "a refused tap table is not drawn from");
    CHECK(glGetError() == GL_NO_ERROR, "a refused tap table leaves no error for the shader pass");
    s_refuse_textures = 0;
    for (i = 0; recon == 0 && i < SOON; i++) recon = ts_grid_reconstruct(g, tex, &fine, 0);
    CHECK(recon != 0, "a refused tap table is made again");
    if (recon) {
        ts_grid* fresh = ts_grid_create(caps, err, sizeof(err));
        const GLuint want_tex = fresh ? ts_grid_reconstruct(fresh, tex, &fine, 0) : 0;
        unsigned char* got = read_texture(recon, 512, 448);
        unsigned char* want = want_tex ? read_texture(want_tex, 512, 448) : NULL;
        CHECK(got && want && memcmp(got, want, (size_t)512 * 448 * 4) == 0,
              "after a refused tap table Pass B's picture is a new grid's");
        free(got);
        free(want);
        if (fresh) ts_grid_destroy(fresh);
    }

    /* Pass A: one refusal is not the end of detection, refusals that go on are. */
    s_refuse_fences = 1;
    CHECK(ts_grid_profile(g, tex, SIZE, SIZE, 0, 1) == 0 && ts_grid_detects(g), "one refused readback: still detecting");
    CHECK(glGetError() == GL_NO_ERROR, "a refused readback leaves no error for the shader pass");
    /* The ring's reader has its own count: Pass A rests, and the lines are read. */
    tgb_first_plan(SIZE, SIZE, &ring);
    CHECK(!ts_grid_lines(g, tex, SIZE, SIZE, &ring, 0, 1) && ts_grid_lines_in_flight(g) == 0, "a refused line pass");
    CHECK(glGetError() == GL_NO_ERROR, "a refused line pass leaves no error for the shader pass");
    s_refuse_fences = 0;
    CHECK(ts_grid_lines(g, tex, SIZE, SIZE, &ring, 0, 2) && ts_grid_lines_in_flight(g) == 1,
          "the ring is read again at once, while Pass A rests");
    for (i = 0; i < SOON && !ts_grid_profile(g, tex, SIZE, SIZE, 0, 2); i++) {
    }
    CHECK(i < SOON, "a refused readback is tried again");
    s_refuse_fences = 1;
    for (i = 0; i < 10 && ts_grid_reads_lines(g, SIZE, SIZE); i++) ts_grid_lines(g, tex, SIZE, SIZE, &ring, 0, 3);
    CHECK(i < 10 && ts_grid_detects(g), "line passes refused in a row turn the ring's reader off, not detection");
    for (i = 0; i < 10 * SOON && ts_grid_detects(g); i++) ts_grid_profile(g, tex, SIZE, SIZE, 0, 3);
    CHECK(!ts_grid_detects(g) && strstr(ts_grid_error(g), "fence") != NULL, "a driver that never does it: off (%s)",
          ts_grid_error(g));
done:
    s_refuse_textures = s_refuse_fences = 0;
    if (tex) glDeleteTextures(1, &tex);
    if (g) ts_grid_destroy(g);
    free(picture);
}

int main(void) {
    const char* dir = getenv("THIMSY_GRID_DUMPS");
    ts_gl_caps caps;
    if (dir == NULL || *dir == '\0') {
        fprintf(stderr, "grid_gl_test: THIMSY_GRID_DUMPS is not set (make check-gl runs dump_reference first)\n");
        return 1;
    }
    if (!egl_up()) {
        fprintf(stderr, "grid_gl_test: no EGL pbuffer context (run with LIBGL_ALWAYS_SOFTWARE=1 and Mesa installed)\n");
        return 1;
    }
    ts_gl_caps_query(&caps);
    CHECK(caps.gles_major >= 3 && caps.float_targets, "llvmpipe offers GLES 3 with float colour buffers");
    {
        const char* b = getenv("THIMSY_GRID_BENCH");
        if (b != NULL && strcmp(b, "1") == 0) {
            bench(dir, &caps);
            return s_failed ? 1 : 0;
        }
    }
    test_reference(dir, &caps);
    test_pictures(&caps);
    test_without_detection(&caps);
    test_first_use(&caps);
    test_in_flight(&caps);
    test_comma_locale(&caps);
    test_ring(&caps);
    test_ring_refusals(&caps);
    test_refusals(&caps);
    printf("grid_gl_test: %d checks, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
