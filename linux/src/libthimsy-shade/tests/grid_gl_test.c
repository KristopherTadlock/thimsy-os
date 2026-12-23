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
 * - The plan: ts_grid_plan_make on the reference's locks gives the reference's Pass B and Pass C
 *   uniforms (the C planning held to Android's on the same locks).
 * - Pass B: the native image within 8-bit rounding of the reference (tap tables or two taps).
 * - Pass C: inside the picture the reference's resampling of its own native image, within 8-bit
 *   rounding; black outside the picture.
 * - Path S2's flip (y_up): the plain crop drawn in GL's rows is the same picture upside down.
 * - The GLES 2 variant: Pass C alone, the same plain crop, no detection and no Pass B.
 * - The passes built at first use: a grid draws the plain crop before Pass A is built, then
 *   profiles; on GLES 3 without float colour buffers it still draws the plain crop (CU-GRID-3).
 * - A game in a locale with a decimal comma: the detection passes build as in any other.
 * - A driver without memory for a moment (the __wrap_ functions below refuse the call and raise the
 *   error): no picture from a texture of another size or from a tap table that was never filled, no
 *   error left behind, and the grid works again when the memory is back; detection goes off only
 *   when the refusals go on.
 *
 * THIMSY_GRID_BENCH=1 (make bench-grid-gl) times the GPU passes instead, build 47's against today's,
 * per content type on llvmpipe (CU-GRID-6): Pass A's four rows against its twenty (the raw lines),
 * and Pass B's two taps per axis (build 47's, the recon axes forced from mode 3 to 2) against the
 * tap tables as planned. It prints the table and checks nothing.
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

static double json_number(const char* json, const char* key) {
    double v = 0.0;
    json_numbers(json, key, &v, 1);
    return v;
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

/* Reads a texture's w x h RGBA8 pixels in GL's row order (row 0 first). */
static unsigned char* read_texture(GLuint tex, int w, int h) {
    GLuint fbo = 0;
    unsigned char* px = (unsigned char*)malloc((size_t)w * h * 4);
    if (px == NULL) return NULL;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    return px;
}

typedef struct {
    GLuint tex, fbo;
} target;

static int target_make(target* t, int w, int h) {
    t->tex = texture_rgba(w, h, NULL);
    glGenFramebuffers(1, &t->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return t->tex != 0;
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

/* ---- One case --------------------------------------------------------------------------------- */

/* Sharpen Pixels on the crop of the case (crop_y over 1.2: 8:7 Cropped, else 4:3), the reference's
 * locks from plan.json, and the plan on them. 0 when nothing is planned. */
static int case_plan(const char* js, double crop_y, ts_settings* s, pg_axis_lock locks[2], ts_grid_plan* plan) {
    int axis;
    memset(s, 0, sizeof(*s));
    s->enabled = 1;
    s->crop_reconstruct = 1;
    s->type = crop_y > 1.2 ? GS_TYPE_8X7_CROPPED : GS_TYPE_4X3_CROPPED;
    for (axis = 0; axis < 2; axis++) {
        double a[3];
        json_numbers(js, axis == 0 ? "axisX" : "axisY", a, 3);
        pg_axis_lock_init(&locks[axis]);
        locks[axis].locked = (int)json_number(js, axis == 0 ? "lockedX" : "lockedY");
        locks[axis].grid.s = a[1];
        locks[axis].grid.origin = a[2];
        locks[axis].grid.n = (int)json_number(js, axis == 0 ? "reconW" : "reconH");
        locks[axis].grid.type = (int)a[0] == 1 ? PG_PLATEAU : PG_BILINEAR;
    }
    return ts_grid_plan_make(TS_GRID_SHARPEN, s, 0, SIZE, SIZE, &locks[0], &locks[1], plan);
}

static int near_rel(double a, double b, double tol) { return fabs(a - b) <= tol * (1.0 + fabs(b)); }

static void check_plan(const char* cs, const char* js, const ts_grid_plan* plan) {
    const pg_resample_plan* p = &plan->plan;
    double v[6];
    const double tol = 1e-6; /* the hook's crop factors are floats, the dump's doubles */
    json_numbers(js, "displayToTexel", v, 6);
    CHECK(near_rel(p->display_to_texel.sx, v[0], tol) && near_rel(p->display_to_texel.kx, v[1], tol) &&
              near_rel(p->display_to_texel.tx, v[2], tol) && near_rel(p->display_to_texel.ky, v[3], tol) &&
              near_rel(p->display_to_texel.sy, v[4], tol) && near_rel(p->display_to_texel.ty, v[5], tol),
          "%s: displayToTexel differs", cs);
    json_numbers(js, "span", v, 4);
    CHECK(near_rel(p->x.span0, v[0], tol) && near_rel(p->y.span0, v[1], tol) && near_rel(p->x.span1, v[2], tol) &&
              near_rel(p->y.span1, v[3], tol),
          "%s: span differs", cs);
    json_numbers(js, "grid", v, 4);
    CHECK(near_rel(p->x.period, v[0], tol) && near_rel(p->y.period, v[1], tol) && near_rel(p->x.origin, v[2], tol) &&
              near_rel(p->y.origin, v[3], tol),
          "%s: grid differs", cs);
    json_numbers(js, "sharpK", v, 2);
    CHECK(near_rel(p->x.sharp_k, v[0], tol) && near_rel(p->y.sharp_k, v[1], tol), "%s: sharpK differs", cs);
    json_numbers(js, "reconClamp", v, 4);
    CHECK(near_rel(p->x.recon_lo, v[0], tol) && near_rel(p->y.recon_lo, v[1], tol) &&
              near_rel(p->x.recon_hi, v[2], tol) && near_rel(p->y.recon_hi, v[3], tol),
          "%s: reconClamp differs", cs);
    json_numbers(js, "axisX", v, 3);
    CHECK(p->recon_x.mode == (int)v[0] && near_rel(p->recon_x.s, v[1], tol) && near_rel(p->recon_x.origin, v[2], tol),
          "%s: axisX differs (mode %d, want %g)", cs, p->recon_x.mode, v[0]);
    json_numbers(js, "axisY", v, 3);
    CHECK(p->recon_y.mode == (int)v[0] && near_rel(p->recon_y.s, v[1], tol) && near_rel(p->recon_y.origin, v[2], tol),
          "%s: axisY differs (mode %d, want %g)", cs, p->recon_y.mode, v[0]);
    CHECK(p->recon_x.size == (int)json_number(js, "reconW") && p->recon_y.size == (int)json_number(js, "reconH"),
          "%s: Pass B's size differs", cs);
    CHECK(((p->recon_x.mode == 3 || p->recon_y.mode == 3) ? 1 : 0) == (int)json_number(js, "tables"),
          "%s: the tap tables are used where the reference uses them, and only there", cs);
}

static void run_case(const char* dir, const char* cs, double crop_y, const ts_gl_caps* caps) {
    size_t n_frame = 0, n_prof = 0, n_lines = 0, n_recon = 0, n_js = 0;
    unsigned char* frame = (unsigned char*)slurp(dir, cs, "frame.bin", &n_frame);
    float* prof = (float*)slurp(dir, cs, "profiles.bin", &n_prof);
    float* lines = (float*)slurp(dir, cs, "lines.bin", &n_lines);
    float* recon_ref = (float*)slurp(dir, cs, "recon.bin", &n_recon);
    char* js = (char*)slurp(dir, cs, "plan.json", &n_js);
    pg_profile* px = (pg_profile*)calloc(1, sizeof(pg_profile));
    pg_profile* py = (pg_profile*)calloc(1, sizeof(pg_profile));
    float* lx = (float*)calloc(PG_LINES_LEN, sizeof(float));
    float* ly = (float*)calloc(PG_LINES_LEN, sizeof(float));
    char err[512] = "";
    ts_grid* g = NULL;
    GLuint tex = 0;
    uint32_t tag = 0;
    int axis, i, l, c, j, bad;
    ts_settings s;
    pg_axis_lock locks[2];
    ts_grid_plan plan;
    float* frame_f = NULL;

    CHECK(frame && prof && lines && recon_ref && js && px && py && lx && ly, "%s: the reference's files", cs);
    if (!(frame && prof && lines && recon_ref && js && px && py && lx && ly)) goto done;
    CHECK(n_frame == (size_t)SIZE * SIZE * 4 && n_prof == sizeof(float) * 2 * 6 * SIZE &&
              n_lines == sizeof(float) * 2 * PG_EXACT_LINES * 3 * SIZE,
          "%s: the files' sizes", cs);
    px->lines = lx;
    py->lines = ly;
    g = ts_grid_create(caps, err, sizeof(err));
    CHECK(g != NULL && ts_grid_detects(g), "%s: the grid (%s)", cs, err);
    if (g == NULL || !ts_grid_detects(g)) goto done;
    tex = texture_rgba(SIZE, SIZE, frame);

    /* Pass A with the raw lines. */
    CHECK(ts_grid_profile(g, tex, SIZE, SIZE, 1, 7), "%s: Pass A queued", cs);
    glFinish();
    CHECK(ts_grid_collect(g, px, py, &tag) && tag == 7, "%s: Pass A collected", cs);
    for (axis = 0, bad = 0; axis < 2; axis++) {
        const pg_profile* p = axis == 0 ? px : py;
        const float* arrays[6];
        arrays[0] = p->e;
        arrays[1] = p->f;
        arrays[2] = p->range;
        arrays[3] = p->max_r;
        arrays[4] = p->max_g;
        arrays[5] = p->max_b;
        CHECK(p->n == SIZE && p->line_count == PG_EXACT_LINES, "%s: axis %d has %d entries, %d lines", cs, axis, p->n,
              p->line_count);
        for (i = 0; i < 6; i++)
            for (j = 0; j < SIZE; j++) {
                const double want = prof[((size_t)axis * 6 + i) * SIZE + j];
                const double tol = 2e-3 * fmax(fabs(want), 1.0 / 255) + 1e-4;
                bad += fabs(arrays[i][j] - want) > tol;
            }
        for (l = 0; l < PG_EXACT_LINES; l++)
            for (c = 0; c < 3; c++)
                for (j = 0; j < SIZE; j++) {
                    const size_t k = ((size_t)l * 3 + (size_t)c) * SIZE + (size_t)j;
                    bad += fabs(p->lines[k] - lines[(size_t)axis * PG_EXACT_LINES * 3 * SIZE + k]) > 2e-3;
                }
    }
    CHECK(bad == 0, "%s: Pass A: %d values outside F16's precision of the reference", cs, bad);
    /* Without the lines: the profiles alone. */
    CHECK(ts_grid_profile(g, tex, SIZE, SIZE, 0, 8), "%s: Pass A without lines queued", cs);
    glFinish();
    CHECK(ts_grid_collect(g, px, py, &tag) && tag == 8 && px->line_count == 0 && py->line_count == 0,
          "%s: no raw lines when they are not wanted", cs);

    /* The plan on the reference's locks. */
    CHECK(case_plan(js, crop_y, &s, locks, &plan), "%s: planned", cs);
    check_plan(cs, js, &plan);

    /* Pass B against the reference's native image. */
    {
        const int w = plan.plan.recon_x.size, h = plan.plan.recon_y.size;
        const GLuint recon = ts_grid_reconstruct(g, tex, &plan, 0);
        unsigned char* got = recon ? read_texture(recon, w, h) : NULL;
        CHECK(n_recon == sizeof(float) * (size_t)w * h * 4, "%s: recon.bin's size", cs);
        CHECK(got != NULL, "%s: Pass B drew", cs);
        for (i = 0, bad = 0; got && n_recon == sizeof(float) * (size_t)w * h * 4 && i < w * h; i++)
            for (c = 0; c < 3; c++) bad += fabs(got[i * 4 + c] / 255.0 - recon_ref[i * 4 + c]) > 1.5 / 255.0;
        CHECK(bad == 0, "%s: Pass B: %d values beyond 8-bit rounding of the reference", cs, bad);
        free(got);

        /* Pass C against the reference's resampling of its own native image. */
        if (n_recon == sizeof(float) * (size_t)w * h * 4) {
            target t;
            unsigned char* out;
            const pg_resample_plan* p = &plan.plan;
            frame_f = (float*)malloc(sizeof(float) * SIZE * SIZE * 4);
            for (i = 0; frame_f && i < SIZE * SIZE * 4; i++) frame_f[i] = frame[i] / 255.f;
            target_make(&t, SIZE, SIZE);
            CHECK(ts_grid_resample(g, tex, recon, &plan, t.fbo), "%s: Pass C drew", cs);
            out = read_texture(t.tex, SIZE, SIZE);
            for (bad = 0, j = 0; out && frame_f && j < SIZE; j += 3)
                for (i = 0; i < SIZE; i += 3) {
                    const double dx = i + 0.5, dy = j + 0.5;
                    const unsigned char* q = out + ((size_t)j * SIZE + i) * 4;
                    double want[3];
                    double tx, ty;
                    /* The pixel's centre inside the picture by a margin, or outside it. */
                    if (dx < p->dst.left - 1 || dy < p->dst.top - 1 || dx > p->dst.right + 1 || dy > p->dst.bottom + 1) {
                        bad += q[0] > 2 || q[1] > 2 || q[2] > 2;
                        continue;
                    }
                    if (dx < p->dst.left + 1 || dy < p->dst.top + 1 || dx > p->dst.right - 1 || dy > p->dst.bottom - 1)
                        continue;
                    pg_affine_map(&p->display_to_texel, dx, dy, &tx, &ty);
                    if (tx < p->x.span0 || ty < p->y.span0 || tx > p->x.span1 || ty > p->y.span1) {
                        bilinear_f(frame_f, SIZE, SIZE, clampd(tx, p->src_clamp.left, p->src_clamp.right),
                                   clampd(ty, p->src_clamp.top, p->src_clamp.bottom), want);
                    } else {
                        const double ux = sharp((tx - p->x.origin) / p->x.period, p->x.sharp_k) + p->x.recon_offset;
                        const double uy = sharp((ty - p->y.origin) / p->y.period, p->y.sharp_k) + p->y.recon_offset;
                        bilinear_f(recon_ref, w, h, clampd(ux, p->x.recon_lo, p->x.recon_hi),
                                   clampd(uy, p->y.recon_lo, p->y.recon_hi), want);
                    }
                    for (c = 0; c < 3; c++) bad += fabs(q[c] / 255.0 - want[c]) > 3.0 / 255.0;
                }
            CHECK(out != NULL && bad == 0, "%s: Pass C: %d values beyond 8-bit rounding of the reference", cs, bad);
            free(out);
            target_free(&t);
        }
    }
done:
    if (g) ts_grid_destroy(g);
    if (tex) glDeleteTextures(1, &tex);
    free(frame);
    free(frame_f);
    free(prof);
    free(lines);
    free(recon_ref);
    free(js);
    free(px);
    free(py);
    free(lx);
    free(ly);
}

/* ---- Path S2's flip and the GLES 2 variant ---------------------------------------------------- */

/* The plain crop (Sharpen Pixels off) of a test picture into a 720x720 target: y_up draws from the
 * picture stored upside down (GL's rows, as S2's copy holds it) into GL's rows. Returns the
 * target's pixels in GL's row order, or NULL. */
static unsigned char* plain_crop(ts_grid* g, const unsigned char* picture, int y_up) {
    unsigned char* flipped = (unsigned char*)malloc((size_t)SIZE * SIZE * 4);
    unsigned char* out = NULL;
    ts_settings s;
    pg_axis_lock none;
    ts_grid_plan plan;
    target t;
    GLuint tex;
    int y;
    if (flipped == NULL) return NULL;
    for (y = 0; y < SIZE; y++)
        memcpy(flipped + (size_t)y * SIZE * 4, picture + (size_t)(y_up ? SIZE - 1 - y : y) * SIZE * 4, (size_t)SIZE * 4);
    tex = texture_rgba(SIZE, SIZE, flipped);
    free(flipped);
    memset(&s, 0, sizeof(s));
    s.enabled = 1;
    s.type = GS_TYPE_4X3_CROPPED;
    pg_axis_lock_init(&none);
    if (ts_grid_plan_make_ex(TS_GRID_PLAIN, &s, 0, SIZE, SIZE, y_up, &none, &none, &plan)) {
        target_make(&t, SIZE, SIZE);
        if (ts_grid_resample(g, tex, 0, &plan, t.fbo)) out = read_texture(t.tex, SIZE, SIZE);
        target_free(&t);
    }
    glDeleteTextures(1, &tex);
    return out;
}

static void test_flip_and_es2(const ts_gl_caps* caps) {
    unsigned char* picture = (unsigned char*)malloc((size_t)SIZE * SIZE * 4);
    unsigned char *down = NULL, *up = NULL, *es2 = NULL;
    ts_gl_caps caps2 = *caps;
    char err[512] = "";
    ts_grid* g3 = ts_grid_create(caps, err, sizeof(err));
    ts_grid* g2;
    int x, y, c, bad;
    caps2.gles_major = 2;
    caps2.gles_minor = 0;
    g2 = ts_grid_create(&caps2, err, sizeof(err));
    CHECK(g3 != NULL && g2 != NULL, "grids: %s", err);
    CHECK(g2 == NULL || !ts_grid_detects(g2), "GLES 2: nothing is detected");
    if (picture == NULL || g3 == NULL || g2 == NULL) goto done;
    /* A picture with a different colour in each corner and a diagonal ramp. */
    for (y = 0; y < SIZE; y++)
        for (x = 0; x < SIZE; x++) {
            unsigned char* q = picture + ((size_t)y * SIZE + x) * 4;
            q[0] = (unsigned char)(x * 255 / (SIZE - 1));
            q[1] = (unsigned char)(y * 255 / (SIZE - 1));
            q[2] = (unsigned char)(((x / 16 + y / 16) & 1) ? 200 : 40);
            q[3] = 255;
        }
    down = plain_crop(g3, picture, 0);
    up = plain_crop(g3, picture, 1);
    es2 = plain_crop(g2, picture, 0);
    CHECK(down && up && es2, "the plain crops drew");
    for (bad = 0, y = 0; down && up && y < SIZE; y++)
        for (x = 0; x < SIZE; x++)
            for (c = 0; c < 3; c++)
                bad += abs(down[((size_t)y * SIZE + x) * 4 + c] - up[((size_t)(SIZE - 1 - y) * SIZE + x) * 4 + c]) > 1;
    CHECK(bad == 0, "S2's flip: %d values differ from the same crop on S1 turned upside down", bad);
    for (bad = 0, y = 0; down && es2 && y < SIZE; y++)
        for (x = 0; x < SIZE; x++)
            for (c = 0; c < 3; c++)
                bad += abs(down[((size_t)y * SIZE + x) * 4 + c] - es2[((size_t)y * SIZE + x) * 4 + c]) > 1;
    CHECK(bad == 0, "GLES 2: %d values differ from GLES 3's plain crop", bad);
    {
        /* No Pass B on GLES 2. */
        ts_grid_plan plan;
        ts_settings s;
        pg_axis_lock lx;
        memset(&s, 0, sizeof(s));
        s.enabled = 1;
        s.type = GS_TYPE_4X3_CROPPED;
        pg_axis_lock_init(&lx);
        lx.locked = 1;
        lx.grid.s = 2.25;
        lx.grid.origin = 0.0;
        lx.grid.n = 320;
        lx.grid.type = PG_BILINEAR;
        if (ts_grid_plan_make(TS_GRID_SHARPEN, &s, 0, SIZE, SIZE, &lx, &lx, &plan))
            CHECK(ts_grid_reconstruct(g2, 1, &plan, 0) == 0, "GLES 2 draws no Pass B");
    }
done:
    free(picture);
    free(down);
    free(up);
    free(es2);
    if (g3) ts_grid_destroy(g3);
    if (g2) ts_grid_destroy(g2);
}

/* ---- The passes built at first use (CU-GRID-3, CU-GRID-6) ------------------------------------- */

static void test_first_use(const ts_gl_caps* caps) {
    unsigned char* picture = (unsigned char*)malloc((size_t)SIZE * SIZE * 4);
    unsigned char *plain = NULL, *no_float = NULL;
    pg_profile* px = (pg_profile*)calloc(1, sizeof(pg_profile));
    pg_profile* py = (pg_profile*)calloc(1, sizeof(pg_profile));
    ts_gl_caps caps_nf = *caps;
    char err[512] = "";
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    ts_grid* gnf;
    GLuint tex = 0;
    uint32_t tag = 0;
    int i;
    caps_nf.float_targets = 0;
    gnf = ts_grid_create(&caps_nf, err, sizeof(err));
    CHECK(g != NULL && gnf != NULL, "first use: grids (%s)", err);
    if (picture == NULL || px == NULL || py == NULL || g == NULL || gnf == NULL) goto done;
    for (i = 0; i < SIZE * SIZE; i++) {
        picture[i * 4 + 0] = (unsigned char)((i % SIZE) * 255 / (SIZE - 1));
        picture[i * 4 + 1] = (unsigned char)((i / SIZE) * 255 / (SIZE - 1));
        picture[i * 4 + 2] = (unsigned char)(((i % SIZE / 8 + i / SIZE / 8) & 1) ? 220 : 30);
        picture[i * 4 + 3] = 255;
    }
    /* Sharpen Pixels off draws before Pass A, Pass B or the place pass is built. */
    plain = plain_crop(g, picture, 0);
    CHECK(plain != NULL && ts_grid_detects(g), "first use: the plain crop draws from Pass C alone, detection still on");
    /* Pass A is built at the first profile, after Pass C has drawn. */
    tex = texture_rgba(SIZE, SIZE, picture);
    CHECK(ts_grid_profile(g, tex, SIZE, SIZE, 0, 3), "first use: Pass A built and queued after Pass C");
    glFinish();
    CHECK(ts_grid_collect(g, px, py, &tag) && tag == 3 && px->n == SIZE, "first use: Pass A collected");
    CHECK(ts_grid_error(g) != NULL, "first use: ts_grid_error is never NULL");
    /* GLES 3 without float colour buffers: no detection, the same plain crop (SHARPEN's texel
     * baseline draws through it too). */
    CHECK(!ts_grid_detects(gnf), "no float colour buffers: nothing is detected");
    CHECK(ts_grid_profile(gnf, tex, SIZE, SIZE, 0, 4) == 0, "no float colour buffers: no Pass A");
    no_float = plain_crop(gnf, picture, 0);
    CHECK(no_float != NULL && plain != NULL && memcmp(no_float, plain, (size_t)SIZE * SIZE * 4) == 0,
          "no float colour buffers: the plain crop is the same picture");
done:
    if (tex) glDeleteTextures(1, &tex);
    if (g) ts_grid_destroy(g);
    if (gnf) ts_grid_destroy(gnf);
    free(picture);
    free(plain);
    free(no_float);
    free(px);
    free(py);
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
    uint32_t tag = 0;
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
    static const struct {
        const char* name;
        const char* label;
        double crop_y;
    } kCases[] = {
        {"case_bilinear", "2D native, bilinear (256x224)", 4.0 / 3.0},
        {"case_nearest", "2D native, nearest (320x240)", 4.0 / 3.0},
        {"case_fine", "480i/PS2-GameCube (512x448)", 4.0 / 3.0},
        {"case_mixed", "fine along x only (512x224)", 4.0 / 3.0},
        {"case_vonly", "x unlockable (680x240)", 10.0 / 9.0},
    };
    const char* n_env = getenv("THIMSY_GRID_BENCH_N");
    const int n = n_env && atoi(n_env) > 0 ? atoi(n_env) : 200;
    char err[512] = "";
    ts_grid* g = ts_grid_create(caps, err, sizeof(err));
    size_t i;
    if (g == NULL || !ts_grid_detects(g)) {
        fprintf(stderr, "grid_gl_test: bench: no detecting grid (%s)\n", err);
        if (g) ts_grid_destroy(g);
        return;
    }
    printf("grid_gl_test bench: %dx%d frames, %d iterations, ms per pass (llvmpipe)\n", SIZE, SIZE, n);
    printf("%-34s %12s %12s %12s %12s\n", "content", "A 4 rows", "A 20 rows", "B two taps", "B planned");
    printf("%-34s %12s %12s %12s %12s\n", "", "(build 47)", "(lines)", "(build 47)", "(today)");
    for (i = 0; i < sizeof(kCases) / sizeof(kCases[0]); i++) {
        size_t n_frame = 0, n_js = 0;
        unsigned char* frame = (unsigned char*)slurp(dir, kCases[i].name, "frame.bin", &n_frame);
        char* js = (char*)slurp(dir, kCases[i].name, "plan.json", &n_js);
        ts_settings s;
        pg_axis_lock locks[2];
        ts_grid_plan plan;
        if (frame && js && n_frame == (size_t)SIZE * SIZE * 4) {
            const GLuint tex = texture_rgba(SIZE, SIZE, frame);
            const int planned = case_plan(js, kCases[i].crop_y, &s, locks, &plan);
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

/* Sharpen Pixels' plan for a bilinear picture of nw x nh pixels over the whole frame. */
static int bilinear_plan(int nw, int nh, ts_grid_plan* plan) {
    ts_settings s;
    pg_axis_lock lx, ly;
    memset(&s, 0, sizeof(s));
    s.enabled = 1;
    s.crop_reconstruct = 1;
    s.type = GS_TYPE_4X3_CROPPED;
    pg_axis_lock_init(&lx);
    pg_axis_lock_init(&ly);
    lx.locked = ly.locked = 1;
    lx.grid.type = ly.grid.type = PG_BILINEAR;
    lx.grid.origin = ly.grid.origin = 0.0;
    lx.grid.s = (double)SIZE / nw;
    lx.grid.n = nw;
    ly.grid.s = (double)SIZE / nh;
    ly.grid.n = nh;
    return ts_grid_plan_make(TS_GRID_SHARPEN, &s, 0, SIZE, SIZE, &lx, &ly, plan) && plan->plan.reconstruct;
}

#define SOON 60 /* frames within which the grid must have tried again */

static void test_refusals(const ts_gl_caps* caps) {
    static ts_grid_plan coarse, other, fine;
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
    s_refuse_fences = 0;
    for (i = 0; i < SOON && !ts_grid_profile(g, tex, SIZE, SIZE, 0, 2); i++) {
    }
    CHECK(i < SOON, "a refused readback is tried again");
    s_refuse_fences = 1;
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
    static const struct {
        const char* name;
        double crop_y;
    } kCases[] = {
        /* dump_reference.cpp's cases: 4/3 down is 8:7 Cropped's factor on 720x720, 10/9 4:3's. */
        {"case_bilinear", 4.0 / 3.0}, {"case_nearest", 4.0 / 3.0}, {"case_fine", 4.0 / 3.0},
        {"case_mixed", 4.0 / 3.0},    {"case_vonly", 10.0 / 9.0},
    };
    const char* dir = getenv("THIMSY_GRID_DUMPS");
    ts_gl_caps caps;
    size_t i;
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
            return 0;
        }
    }
    for (i = 0; i < sizeof(kCases) / sizeof(kCases[0]); i++) run_case(dir, kCases[i].name, kCases[i].crop_y, &caps);
    test_flip_and_es2(&caps);
    test_first_use(&caps);
    test_comma_locale(&caps);
    test_refusals(&caps);
    printf("grid_gl_test: %d checks, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
