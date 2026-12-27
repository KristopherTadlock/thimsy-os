/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The shared planner of a global-shader chain (docs/linux/slang-global-shaders.md 5.6): the rules a
 * GL runner follows for a parsed bundle (ShadeBundle.h), written once for both builds (OA-73), so
 * the runners only make GL calls. No GL, no I/O, no clock: the caller passes the context's
 * capabilities, the sizes and the present times in.
 *
 *   at load        the GLSL ES variant per pass (4.7), each pass's target format after the
 *                  capability fallbacks (4.5.3) with the notes they add to the status reason, the
 *                  filter and wrap each pass really gets, and whether the context can run the bundle
 *                  at all ("unsupported");
 *   per size       each pass's size for the four scale types, "original" included, and the bytes the
 *                  chain's targets take, against the device's budget (7.6),
 *                  and, for a preset on the whole screen, what Resolution Scale and Scanline Density
 *                  make of Original;
 *   per frame      FrameCount with frame_count_mod, the history ring's slots, OriginalFPS and
 *                  FrameTimeDelta from the present times, the vec4 sizes and the MVP of the 0..1 quad
 *                  (5.4), for the plain targets and for a final target turned to the panel;
 *   per target     on Linux, what the hook takes from a game's plane and what it commits (7.2): the
 *                  source rectangle, the canvas of a composition preset on a scaled plane, the
 *                  scanout buffer's size and the plane's new SRC and CRTC rectangles.
 *
 * C11 that also compiles as C++: header-only, static inline, no heap and no global state, as
 * ShadeBundle.h and GlobalShaderModel.h are. Licensed Apache-2.0 OR MIT, so the MIT programs may
 * include it (I5).
 */
#ifndef THIMSY_SHADE_CHAIN_PLAN_H
#define THIMSY_SHADE_CHAIN_PLAN_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "GlobalShaderModel.h"
#include "ShadeBundle.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- The context's capabilities -------------------------------------------------------------- */

/* What the GL context offers, as the runner read it (glGetString, glGetIntegerv). */
typedef struct {
    int gles_major, gles_minor;  /* 2 or 3, and the minor version */
    int half_float_targets;      /* RGBA16F, R16F and RG16F render: EXT_color_buffer_half_float or _float */
    int float_targets;           /* RGBA32F, R32F and RG32F render: EXT_color_buffer_float */
    int float_linear;            /* 32-bit float textures filter linearly: OES_texture_float_linear */
    int srgb_targets;            /* SRGB8_ALPHA8 renders (ES 3) */
    int border_clamp;            /* GL_CLAMP_TO_BORDER: ES 3.2, EXT_ or OES_texture_border_clamp */
    int max_texture_size;
} scp_caps;

/* ---- Small 2D affine maps ---------------------------------------------------------------------- */

/* x' = m[0]*x + m[1]*y + m[2];  y' = m[3]*x + m[4]*y + m[5]. The same layout as libthimsy-shade's
 * ts_affine, so a Linux caller may copy one into the other. */
typedef struct {
    float m[6];
} scp_affine;

static inline scp_affine scp_affine_identity(void) {
    scp_affine a = {{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f}};
    return a;
}

static inline scp_affine scp_affine_scale(float sx, float sy) {
    scp_affine a = {{sx, 0.0f, 0.0f, 0.0f, sy, 0.0f}};
    return a;
}

/* a after b: apply b, then a. */
static inline scp_affine scp_affine_mul(scp_affine a, scp_affine b) {
    scp_affine r;
    r.m[0] = a.m[0] * b.m[0] + a.m[1] * b.m[3];
    r.m[1] = a.m[0] * b.m[1] + a.m[1] * b.m[4];
    r.m[2] = a.m[0] * b.m[2] + a.m[1] * b.m[5] + a.m[2];
    r.m[3] = a.m[3] * b.m[0] + a.m[4] * b.m[3];
    r.m[4] = a.m[3] * b.m[1] + a.m[4] * b.m[4];
    r.m[5] = a.m[3] * b.m[2] + a.m[4] * b.m[5] + a.m[5];
    return r;
}

/* 0 when a is singular (out untouched). */
static inline int scp_affine_invert(scp_affine a, scp_affine* out) {
    const float det = a.m[0] * a.m[4] - a.m[1] * a.m[3];
    scp_affine r;
    if (!(fabsf(det) > 1e-12f)) return 0;
    r.m[0] = a.m[4] / det;
    r.m[1] = -a.m[1] / det;
    r.m[3] = -a.m[3] / det;
    r.m[4] = a.m[0] / det;
    r.m[2] = -(r.m[0] * a.m[2] + r.m[1] * a.m[5]);
    r.m[5] = -(r.m[3] * a.m[2] + r.m[4] * a.m[5]);
    *out = r;
    return 1;
}

/* Column-major 3x3, as glUniformMatrix3fv takes it with transpose GL_FALSE. */
static inline void scp_affine_to_mat3(scp_affine a, float out[9]) {
    out[0] = a.m[0];
    out[1] = a.m[3];
    out[2] = 0.0f;
    out[3] = a.m[1];
    out[4] = a.m[4];
    out[5] = 0.0f;
    out[6] = a.m[2];
    out[7] = a.m[5];
    out[8] = 1.0f;
}

/* ---- At load: variants, formats, filters, wraps (4.5.3, 4.7) ---------------------------------- */

#define SCP_REASON_MAX 256

typedef struct {
    int version;        /* the GLSL ES version the pass is compiled at: 100, 300 or 310 */
    unsigned variant;   /* format 2: the SB_VARIANT_* file to load; format 1: 0 (its one file) */
    sb_format format;   /* the target format after the fallbacks */
    int filter_linear;  /* the pass samples its inputs linearly (unspec is linear), whatever it draws into;
                         * scp_input_linear says which inputs can be */
    sb_wrap wrap;       /* after the border fallback */
    int mipmap;         /* mipmap_input, kept when the context has glGenerateMipmap (ES 3) */
} scp_pass_load;

typedef struct {
    gs_status status;              /* GS_STATUS_OK, GS_STATUS_UNSUPPORTED or GS_STATUS_COMPILE_FAIL */
    char reason[SCP_REASON_MAX];   /* why not ok ("needs GLES 3.0") */
    char notes[SCP_REASON_MAX];    /* the fallbacks, for the status reason ("" when none) */
    int pass_count;
    scp_pass_load passes[SB_MAX_PASSES];
} scp_load;

/* Which family a format is in, for the capability rules. */
typedef enum { SCP_FAM_RGBA8 = 0, SCP_FAM_ES3, SCP_FAM_HALF, SCP_FAM_FLOAT32, SCP_FAM_INT } scp_family;

static inline scp_family scp_format_family(sb_format f) {
    switch (f) {
        case SB_FMT_RGBA8: return SCP_FAM_RGBA8;
        case SB_FMT_RGBA16F:
        case SB_FMT_R16F:
        case SB_FMT_RG16F: return SCP_FAM_HALF;
        case SB_FMT_RGBA32F:
        case SB_FMT_R32F:
        case SB_FMT_RG32F: return SCP_FAM_FLOAT32;
        case SB_FMT_SRGB8:
        case SB_FMT_RGB10A2:
        case SB_FMT_R8:
        case SB_FMT_RG8: return SCP_FAM_ES3;
        default: return (int)f >= 0 && f < SB_FMT_COUNT && sb_format_rows()[f].is_int ? SCP_FAM_INT : SCP_FAM_RGBA8;
    }
}

/* Whether a target of format f renders in this context. */
static inline int scp_format_renderable(sb_format f, const scp_caps* c) {
    switch (scp_format_family(f)) {
        case SCP_FAM_RGBA8: return 1;
        case SCP_FAM_HALF: return c->gles_major >= 3 && (c->half_float_targets || c->float_targets);
        case SCP_FAM_FLOAT32: return c->gles_major >= 3 && c->float_targets;
        case SCP_FAM_ES3:
            if (f == SB_FMT_SRGB8) return c->gles_major >= 3 && c->srgb_targets;
            return c->gles_major >= 3;
        case SCP_FAM_INT:
        default: return c->gles_major >= 3;
    }
}

/* Whether a texture of format f filters linearly (4.5.3): integer formats never, 32-bit floats only
 * with OES_texture_float_linear. */
static inline int scp_format_filterable(sb_format f, const scp_caps* c) {
    const scp_family fam = scp_format_family(f);
    if (fam == SCP_FAM_INT) return 0;
    if (fam == SCP_FAM_FLOAT32) return c->float_linear;
    return 1;
}

/* How a pass samples an input of format input: linear only when the pass asks for it and the input
 * filters (else nearest, as any GL driver does for an integer texture). */
static inline int scp_input_linear(const scp_pass_load* p, sb_format input, const scp_caps* c) {
    return p->filter_linear && scp_format_filterable(input, c);
}

/* Whether the runner calls glGenerateMipmap on an input of format input for pass p: mipmap_input,
 * ES 3, and a level 0 that both renders and filters (the GenerateMipmap rule, 4.5.3). */
static inline int scp_input_mipmap(const scp_pass_load* p, sb_format input, const scp_caps* c) {
    return p->mipmap && c->gles_major >= 3 && scp_format_filterable(input, c) && scp_format_renderable(input, c) &&
           scp_format_family(input) != SCP_FAM_INT;
}

/* Appends "<what>" to notes, "; " between notes, keeping the first ones when it is full. */
static inline void scp_note_(scp_load* l, const char* what) {
    size_t n = strlen(l->notes);
    if (n + 2 + strlen(what) + 1 > sizeof(l->notes)) return;
    snprintf(l->notes + n, sizeof(l->notes) - n, "%s%s", n ? "; " : "", what);
}

/* The highest GLSL ES variant this context runs among bits (4.7): 3.10 on ES 3.1 or later, else 3.00
 * on ES 3, else 1.00. 0 when none fits. */
static inline unsigned scp_pick_variant(unsigned bits, const scp_caps* c) {
    const int es31 = c->gles_major > 3 || (c->gles_major == 3 && c->gles_minor >= 1);
    if (es31 && (bits & SB_VARIANT_ES310)) return SB_VARIANT_ES310;
    if (c->gles_major >= 3 && (bits & SB_VARIANT_ES300)) return SB_VARIANT_ES300;
    if (bits & SB_VARIANT_ES100) return SB_VARIANT_ES100;
    return 0;
}

/* Plans m for the context c. Returns 1 when the chain can run (out->status GS_STATUS_OK, possibly
 * with notes), 0 with GS_STATUS_UNSUPPORTED (no variant for this context: "needs GLES 3.0" or "needs
 * GLES 3.1"; or a preset's texture larger than the context takes, which would read black with no word
 * of why) or GS_STATUS_COMPILE_FAIL (an integer target the context cannot render) and the reason. The
 * same notes and reasons on both builds. */
static inline int scp_plan_load(const sb_manifest* m, const scp_caps* c, scp_load* out) {
    int i;
    char what[96];
    const int es31 = c->gles_major > 3 || (c->gles_major == 3 && c->gles_minor >= 1);
    memset(out, 0, sizeof(*out));
    out->status = GS_STATUS_OK;
    out->pass_count = m->pass_count;
    if (m->format < 2) {
        /* Format 1: one file per pass, compiled at the version the context runs it at. */
        if (m->needs > SB_NEEDS_ES100 && c->gles_major < 3) {
            out->status = GS_STATUS_UNSUPPORTED;
            snprintf(out->reason, sizeof(out->reason), "needs GLES 3.0");
            return 0;
        }
        if (m->needs == SB_NEEDS_ES310 && !es31) {
            out->status = GS_STATUS_UNSUPPORTED;
            snprintf(out->reason, sizeof(out->reason), "needs GLES 3.1");
            return 0;
        }
    }
    for (i = 0; i < m->lut_count; i++) {
        const sb_lut* l = &m->luts[i];
        if (c->max_texture_size > 0 && (l->width > c->max_texture_size || l->height > c->max_texture_size)) {
            out->status = GS_STATUS_UNSUPPORTED;
            snprintf(out->reason, sizeof(out->reason), "texture %s is %dx%d, this GPU takes %d", l->name, l->width,
                     l->height, c->max_texture_size);
            return 0;
        }
    }
    for (i = 0; i < m->pass_count; i++) {
        const sb_pass* p = &m->passes[i];
        scp_pass_load* pl = &out->passes[i];
        if (m->format < 2) {
            pl->variant = 0;
            pl->version = c->gles_major < 3 ? 100 : (m->needs == SB_NEEDS_ES310 ? 310 : 300);
        } else {
            pl->variant = scp_pick_variant(p->variants, c);
            if (pl->variant == 0) {
                out->status = GS_STATUS_UNSUPPORTED;
                snprintf(out->reason, sizeof(out->reason), "needs GLES %s",
                         (p->variants & (SB_VARIANT_ES100 | SB_VARIANT_ES300)) ? "3.0" : "3.1");
                return 0;
            }
            pl->version = sb_variant_version(pl->variant);
        }
        pl->format = p->format;
        if (!scp_format_renderable(p->format, c)) {
            if (scp_format_family(p->format) == SCP_FAM_INT) {
                out->status = GS_STATUS_COMPILE_FAIL;
                snprintf(out->reason, sizeof(out->reason), "pass %d: %s targets need GLES 3", i, sb_format_name(p->format));
                return 0;
            }
            snprintf(what, sizeof(what), "pass %d: %s does not render here, rgba8 used", i, sb_format_name(p->format));
            scp_note_(out, what);
            pl->format = SB_FMT_RGBA8;
        }
        pl->filter_linear = p->filter != SB_FILTER_NEAREST; /* unspec is linear (4.5.3) */
        pl->wrap = p->wrap;
        if (p->wrap == SB_WRAP_BORDER && !c->border_clamp) {
            snprintf(what, sizeof(what), "pass %d: no border clamp, edge used", i);
            scp_note_(out, what);
            pl->wrap = SB_WRAP_EDGE;
        }
        pl->mipmap = p->mipmap && c->gles_major >= 3;
    }
    return 1;
}

/* ---- Per size: the pass sizes and the budget (4.5.3, 7.6) ------------------------------------- */

typedef struct {
    int w, h;
} scp_size;

/* One axis: source, viewport, absolute or original, times the factor, rounded to the nearest pixel
 * and at least 1 (format 1's rule, kept). factor is the axis's factor, or a format-1 @param factor's
 * live value (scp_pass_sizes resolves it). */
static inline int scp_axis_size_(const sb_scale_axis* a, float factor, int source, int viewport, int original) {
    double v;
    switch (a->type) {
        case SB_SCALE_VIEWPORT: v = (double)viewport * factor; break;
        case SB_SCALE_ABSOLUTE: v = (double)factor; break;
        case SB_SCALE_ORIGINAL: v = (double)original * factor; break;
        case SB_SCALE_SOURCE:
        default: v = (double)source * factor; break;
    }
    if (!(v >= 1.0)) return 1;
    if (v > 1e7) return 10000000;
    return (int)floor(v + 0.5);
}

/* Each pass's target size, in logical orientation, for an Original of original size and a viewport
 * (the logical output) of viewport size. param_values holds the manifest params' live values, in
 * the manifest's order, for format 1's @param factors (NULL: their defaults). Sizes are clamped to
 * max_dim (0: no clamp). */
static inline void scp_pass_sizes(const sb_manifest* m, scp_size original, scp_size viewport, const float* param_values,
                                  int max_dim, scp_size* out) {
    scp_size source = original;
    int i;
    for (i = 0; i < m->pass_count; i++) {
        const sb_pass* p = &m->passes[i];
        float fx = p->sx.factor, fy = p->sy.factor;
        scp_size s;
        if (p->sx.param[0]) {
            const int k = sb_manifest_param(m, p->sx.param);
            if (k >= 0) fx = param_values ? param_values[k] : m->params[k].def;
        }
        if (p->sy.param[0]) {
            const int k = sb_manifest_param(m, p->sy.param);
            if (k >= 0) fy = param_values ? param_values[k] : m->params[k].def;
        }
        s.w = scp_axis_size_(&p->sx, fx, source.w, viewport.w, original.w);
        s.h = scp_axis_size_(&p->sy, fy, source.h, viewport.h, original.h);
        if (max_dim > 0) {
            if (s.w > max_dim) s.w = max_dim;
            if (s.h > max_dim) s.h = max_dim;
        }
        out[i] = s;
        source = s;
    }
}

/* The bytes the chain's targets take (7.6): each pass's target at its format's real bytes per pixel
 * (load's format, after the fallbacks; m's when load is NULL), twice for a pass whose feedback is
 * read; the history ring (history + 1 entries) and the logical copy of Original at RGBA8 and Original's
 * size. Every pass
 * counts, the last included, whether or not it draws straight into the screen. */
static inline long long scp_chain_bytes(const sb_manifest* m, const scp_load* load, const scp_size* sizes,
                                        scp_size original, const unsigned char* feedback_read, int original_copy) {
    long long total = 0;
    int i;
    for (i = 0; i < m->pass_count; i++) {
        const sb_format f = load ? load->passes[i].format : m->passes[i].format;
        const long long px = (long long)sizes[i].w * (long long)sizes[i].h;
        const int two = (feedback_read && feedback_read[i]) || m->feedback[i];
        total += px * (long long)sb_format_rows()[f].bytes * (two ? 2 : 1);
    }
    if (m->history > 0) total += (long long)(m->history + 1) * (long long)original.w * (long long)original.h * 4;
    if (original_copy) total += (long long)original.w * (long long)original.h * 4;
    return total;
}

/* The device's budget for a custom chain's targets (7.6): 32 MB of targets on a device with at most
 * 1.5 GiB of RAM, 128 MB above (guesses until SH-10). mem_total_kb is /proc/meminfo's MemTotal (both
 * builds read it there); 0 or less means unknown, which gets the larger budget. */
static inline long long scp_budget_bytes(long long mem_total_kb) {
    return (mem_total_kb > 0 && mem_total_kb <= 1572864LL) ? (32LL << 20) : (128LL << 20);
}

/* ---- Resolution Scale and Scanline Density (global-shaders.md 5.3) ---------------------------- */

/* Whether the preset at path draws the lines or the grid of a low-resolution screen: Android's own
 * list of words, found anywhere in the path in either case (GammaGLSLShaderChain.cpp, and the two that
 * GammaVulkanShaderChain.cpp adds). Once per chain, not per frame. */
static inline int scp_low_res_preset(const char* path) {
    static const char* const kWords[] = {"crt",      "scanline", "aperture",   "lottes",  "geom",     "easymode",
                                         "royale",   "ntsc",     "slotmask",   "dotmask", "trinitron", "hyllian",
                                         "zfast",    "phosphor", "handheld",   "lcd",     "dot-matrix", "gameboy",
                                         "dmg",      "gba",      "gbc",        "cyclon",  "consumer"};
    size_t w;
    const char* p;
    if (path == NULL) return 0;
    for (p = path; *p; p++) {
        for (w = 0; w < sizeof(kWords) / sizeof(kWords[0]); w++) {
            const char* word = kWords[w];
            size_t i = 0;
            while (word[i] && (p[i] >= 'A' && p[i] <= 'Z' ? p[i] - 'A' + 'a' : p[i]) == word[i]) i++;
            if (word[i] == '\0') return 1;
        }
    }
    return 0;
}

/* The rows of a picture h rows tall at Resolution Scale res_scale. Auto (*is_auto) leaves every preset
 * at the full size but a low-resolution one: half up to 480 rows, a quarter from 1080, between the two
 * in proportion, 384 at most. */
static inline int scp_base_height(const char* res_scale, int low_res, int h, int* is_auto) {
    float f = gs_res_scale_parse(res_scale, is_auto);
    int base;
    if (*is_auto && low_res) f = h <= 480 ? 0.5f : (h >= 1080 ? 0.25f : 0.5f - 0.25f * (float)(h - 480) / 600.0f);
    if (f >= 1.0f) return h;
    base = (int)((float)h * f + 0.5f);
    if (*is_auto && base > 384) base = 384;
    return base < 1 ? 1 : base;
}

typedef struct {
    scp_size picture; /* the size Original is drawn at: smaller than the picture means a copy */
    scp_size told;    /* the size the passes are told it has: Original's, pass 0's Source's, the history's */
} scp_original;

/* w for a height of to in place of from. */
static inline int scp_width_for_(int w, int from, int to) {
    const int v = from > 0 ? (int)((double)w * (double)to / (double)from + 0.5) : w;
    return v < 1 ? 1 : v;
}

/* What a preset on the whole screen gets for a picture of size whole, shown on view_h rows. Resolution
 * Scale makes the picture itself smaller. Scanline Density tells a low-resolution preset fewer rows than
 * that, so its lines are wide enough to see; Off tells the picture's own. The passes keep the sizes of
 * the whole picture, as Android's do.
 *
 * copied: Original is a copy anyway (a turned panel, a scaled plane, history). Auto shrinks that copy,
 * which costs less than the full one. Where the preset reads the game's own frame Auto makes no copy
 * for it: it is what a player has who never opened the menu, and they pay for no pass of theirs. The
 * lines are the same there, as they come from the size told; the picture between them is sampled from
 * the full frame. */
static inline scp_original scp_original_plan(const char* res_scale, const char* density, int low_res, scp_size whole,
                                             int view_h, int copied) {
    scp_original o;
    int is_auto = 0;
    const int lines = low_res ? gs_effect_height(density, view_h) : 0;
    const int base = scp_base_height(res_scale, low_res, whole.h, &is_auto);
    o.told.h = base;
    o.told.w = base == whole.h ? whole.w : scp_width_for_(whole.w, whole.h, base);
    o.picture = is_auto && !copied ? whole : o.told;
    if (lines > 0) {
        o.told.h = lines;
        o.told.w = scp_width_for_(whole.w, whole.h, lines);
    }
    return o;
}

/* ---- Per frame -------------------------------------------------------------------------------- */

/* FrameCount as pass p sees it: the count modulo the pass's frame_count_mod when it has one. */
static inline uint32_t scp_pass_frame_count(const sb_pass* p, uint32_t frame_count) {
    return p->frame_count_mod > 0 ? frame_count % (uint32_t)p->frame_count_mod : frame_count;
}

/* A size as slang's vec4: (w, h, 1/w, 1/h); 0 for the reciprocal of 0. */
static inline void scp_size4(int w, int h, float out[4]) {
    out[0] = (float)w;
    out[1] = (float)h;
    out[2] = w > 0 ? 1.0f / (float)w : 0.0f;
    out[3] = h > 0 ? 1.0f / (float)h : 0.0f;
}

/* The MVP of geometry quad01 (5.4) for a target of target_w x target_h whose pixels (gl_FragCoord,
 * GL's rows) are unit_to_target applied to the quad's 0..1 position: column-major, as
 * glUniformMatrix4fv takes it with transpose GL_FALSE. For a plain target, unit_to_target is the
 * scale by its size and the MVP is the orthographic map of 0..1 to -1..1. */
static inline void scp_mvp(scp_affine unit_to_target, int target_w, int target_h, float out[16]) {
    const float sx = target_w > 0 ? 2.0f / (float)target_w : 0.0f;
    const float sy = target_h > 0 ? 2.0f / (float)target_h : 0.0f;
    const scp_affine a = unit_to_target;
    memset(out, 0, 16 * sizeof(float));
    out[0] = sx * a.m[0];
    out[1] = sy * a.m[3];
    out[4] = sx * a.m[1];
    out[5] = sy * a.m[4];
    out[10] = 1.0f;
    out[12] = sx * a.m[2] - 1.0f;
    out[13] = sy * a.m[5] - 1.0f;
    out[15] = 1.0f;
}

/* The ring of Originals (OriginalHistory#, 4.5.2): history + 1 slots, the newest (head) holding the
 * current frame's Original, written before the passes run. So OriginalHistory<k> is k frames back
 * of the frame being drawn, the same on a replay (which writes nothing, 7.5). filled counts the slots
 * that hold a frame. */
typedef struct {
    int depth, head, filled;
} scp_history;

static inline void scp_history_init(scp_history* h, int history) {
    const int d = history < 0 ? 0 : (history > SB_MAX_HISTORY ? SB_MAX_HISTORY : history);
    h->depth = d > 0 ? d + 1 : 0;
    h->head = 0;
    h->filled = 0;
}

/* The slot holding OriginalHistory<index> (1 is the previous frame), or -1 when the runner binds
 * Original itself: index 0, no history, or a frame not seen yet (the first frames). */
static inline int scp_history_slot(const scp_history* h, int index) {
    if (index <= 0 || h->depth == 0 || index >= h->filled) return -1;
    return ((h->head - index) % h->depth + h->depth) % h->depth;
}

/* The slot a new frame's Original goes into, before its passes. -1 with no history. */
static inline int scp_history_next(const scp_history* h) {
    return h->depth == 0 ? -1 : (h->head + 1) % h->depth;
}

/* The new frame's Original is in slot (scp_history_next's). */
static inline void scp_history_push(scp_history* h, int slot) {
    if (h->depth == 0 || slot < 0) return;
    h->head = slot;
    if (h->filled < h->depth) h->filled++;
}

/* OriginalFPS and FrameTimeDelta (4.5.2): the game's present rate as an average over windows of at
 * least a second (60 until the first window closes), and the microseconds between its last two
 * presents (0 before the second). Fed once per new game frame, never per re-run of the chain. A gap of a
 * second or more is the game standing still (the Quick Menu, sleep), not its rate: the window starts over
 * after it and the rate stays. */
typedef struct {
    int64_t last_ns;
    int64_t window_start_ns;
    int window_frames;
    float fps;
    uint32_t delta_us;
} scp_timing;

static inline void scp_timing_init(scp_timing* t) {
    memset(t, 0, sizeof(*t));
    t->fps = 60.0f;
}

static inline void scp_timing_present(scp_timing* t, int64_t now_ns) {
    int paused;
    if (t->last_ns > 0 && now_ns > t->last_ns) {
        const int64_t d = (now_ns - t->last_ns) / 1000;
        t->delta_us = d > 0xffffffffLL ? 0xffffffffu : (uint32_t)d;
    }
    paused = t->last_ns > 0 && now_ns - t->last_ns >= 1000000000LL;
    t->last_ns = now_ns;
    if (t->window_start_ns == 0 || now_ns < t->window_start_ns || paused) {
        t->window_start_ns = now_ns;
        t->window_frames = 0;
        return;
    }
    t->window_frames++;
    if (now_ns - t->window_start_ns >= 1000000000LL) {
        t->fps = (float)((double)t->window_frames * 1e9 / (double)(now_ns - t->window_start_ns));
        t->window_start_ns = now_ns;
        t->window_frames = 0;
    }
}

/* ---- Per target: a game's plane on Linux (7.2) ------------------------------------------------- */

typedef struct {
    int x, y, w, h;
} scp_rect;

static inline int scp_rect_eq(const scp_rect* a, const scp_rect* b) {
    return a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h;
}

typedef struct {
    gs_target_choice target;   /* surface or composition (the effective target) */
    scp_rect src;              /* the plane's source rectangle in the game's buffer (SRC_*, whole pixels) */
    scp_rect dst;              /* where the plane shows it on the display (CRTC_*) */
    int buffer_w, buffer_h;
    int mode_w, mode_h;        /* the display mode */
    int plane_scales;          /* the plane scales: src and dst differ in size */
    int whole;                 /* the plane shows the whole buffer over the whole mode, unscaled */
    scp_rect input;            /* the part of the buffer the chain's Original comes from */
    int place;                 /* Original is a canvas: input scaled (linear) into canvas_dst, black around */
    int canvas_w, canvas_h;    /* place: the canvas (the mode) */
    scp_rect canvas_dst;       /* place: where input goes on the canvas (dst) */
    int out_w, out_h;          /* the scanout buffer the chain draws into, and the viewport */
    scp_rect commit_src;       /* the plane's SRC for the scanout buffer (the whole buffer) */
    scp_rect commit_dst;       /* the plane's CRTC for it */
    int rewrite;               /* commit_src or commit_dst differ from the game's: the hook rewrites them */
} scp_geometry;

/* What a shader on target draws for a game plane showing src of a buffer_w x buffer_h buffer at dst
 * of a mode_w x mode_h display (7.2). src NULL is the whole buffer; dst NULL is src's size at the
 * origin; a mode of 0 is dst's extent.
 *   - The plane shows the whole buffer, unscaled, over the whole mode (every game that draws its own
 *     picture and bars: RetroArch's drm_ctx, SDL2's KMSDRM): both targets take the whole buffer, the
 *     output is the buffer's size and nothing is rewritten. Surface and composition differ there only
 *     by the native pixels (7.3), which the caller decides.
 *   - surface: Original is the src rectangle; the output is dst's size, committed at dst with SRC the
 *     whole output, so the shader does the plane's scaling.
 *   - composition: Original is the picture as the display shows it, a mode-sized canvas with src
 *     scaled into dst (the plane's linear filter) and black around; the output is the mode, committed
 *     full screen (SRC and CRTC the whole mode).
 * Returns 0 for nothing to draw (an empty rectangle or a src outside the buffer). */
static inline int scp_geometry_plan(gs_target_choice target, int buffer_w, int buffer_h, const scp_rect* src,
                                    const scp_rect* dst, int mode_w, int mode_h, scp_geometry* out) {
    scp_rect s, d, full;
    memset(out, 0, sizeof(*out));
    if (buffer_w <= 0 || buffer_h <= 0) return 0;
    if (src) s = *src;
    else {
        s.x = s.y = 0;
        s.w = buffer_w;
        s.h = buffer_h;
    }
    if (s.w <= 0 || s.h <= 0 || s.x < 0 || s.y < 0 || s.x + s.w > buffer_w || s.y + s.h > buffer_h) return 0;
    if (dst) d = *dst;
    else {
        d.x = d.y = 0;
        d.w = s.w;
        d.h = s.h;
    }
    if (d.w <= 0 || d.h <= 0) return 0;
    if (mode_w <= 0 || mode_h <= 0) {
        mode_w = d.x + d.w;
        mode_h = d.y + d.h;
    }
    out->target = target == GS_TARGET_COMPOSITION ? GS_TARGET_COMPOSITION : GS_TARGET_SURFACE;
    out->src = s;
    out->dst = d;
    out->buffer_w = buffer_w;
    out->buffer_h = buffer_h;
    out->mode_w = mode_w;
    out->mode_h = mode_h;
    out->plane_scales = s.w != d.w || s.h != d.h;
    full.x = full.y = 0;
    full.w = buffer_w;
    full.h = buffer_h;
    out->whole = !out->plane_scales && scp_rect_eq(&s, &full) && d.x == 0 && d.y == 0 && d.w == mode_w && d.h == mode_h;
    if (out->whole) {
        out->input = s;
        out->out_w = buffer_w;
        out->out_h = buffer_h;
        out->commit_src = s;
        out->commit_dst = d;
        return 1;
    }
    if (out->target == GS_TARGET_SURFACE) {
        out->input = s;
        out->out_w = d.w;
        out->out_h = d.h;
        out->commit_dst = d;
    } else {
        out->input = s;
        out->place = 1;
        out->canvas_w = mode_w;
        out->canvas_h = mode_h;
        out->canvas_dst = d;
        out->out_w = mode_w;
        out->out_h = mode_h;
        out->commit_dst.x = out->commit_dst.y = 0;
        out->commit_dst.w = mode_w;
        out->commit_dst.h = mode_h;
    }
    out->commit_src.x = out->commit_src.y = 0;
    out->commit_src.w = out->out_w;
    out->commit_src.h = out->out_h;
    out->rewrite = !scp_rect_eq(&out->commit_src, &s) || !scp_rect_eq(&out->commit_dst, &d);
    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_SHADE_CHAIN_PLAN_H */
