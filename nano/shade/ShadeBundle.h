/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * A compiled global-shader bundle's manifest, read and written (docs/linux/slang-global-shaders.md
 * 5): format 1, the built-in bundles libthimsy-shade's manifest.c reads today, and format 2, what
 * thimsy-shaderc writes for a RetroArch preset. One copy for every reader and the writer (5.5,
 * OA-73): libthimsy-shade (the Linux hook and Nano's home), Android's bundle runner, Nano's info
 * row, and thimsy-shaderc, whose writer is sb_manifest_write below, so writer and parser cannot
 * drift. Also here: the bundle's deps file and its file list, the published
 * sys.thimsy.shader.bundle value (<target>:<key>), the cache key's SHA-256 and the 32-digit names
 * the cache index and Nano's per-preset override files use (4.9, 9.6).
 *
 * C11 that also compiles as C++: header-only, static inline, no heap and no global state, as
 * GlobalShaderModel.h is. Licensed Apache-2.0 OR MIT, so the MIT programs may include it (I5).
 *
 * sb_manifest is large (about 64 KB, the format-2 limits); allocate it, do not put it on a small
 * stack. Its parameter and bind tables are arrays the caller owns (sb_manifest_init), sized for
 * what the caller accepts: a format-1 reader may give 128 and 0, a format-2 reader SB_MAX_PARAMS and
 * SB_MAX_BINDS.
 *
 * The parser is strict within a format (5.2): an unknown item, a missing required item or a value
 * outside its set refuses the whole manifest, so a mistake in shaderc shows at once. A first line
 * "thimsy-bundle <n>" with an n this header does not know is reported apart (SB_PARSE_UNSUPPORTED),
 * so the runner can publish "unsupported", reason "bundle format <n>", not parse_fail.
 */
#ifndef THIMSY_SHADE_BUNDLE_H
#define THIMSY_SHADE_BUNDLE_H

#include <locale.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "GlobalShaderModel.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Limits ----------------------------------------------------------------------------------- */

/* The newest format this header reads and writes. */
#define SB_FORMAT_LATEST 2

/* Format 2's limits (4.6): RetroArch's GFX_MAX_SHADERS and GFX_MAX_TEXTURES, its parameter limit
 * since 1.9.7, and a history ring of 32. */
#define SB_MAX_PASSES 64
#define SB_MAX_LUTS 64
#define SB_MAX_PARAMS 1024
#define SB_MAX_HISTORY 32
/* What a runner reads of one bundle: its bind lines, the bytes of its manifest and of each shader
 * file, and the bytes of the whole bundle. shaderc refuses a preset that needs more, so it never
 * publishes a bundle the runner then refuses. Raise one here and both sides follow. */
#define SB_MAX_BINDS 2048
#define SB_MAX_SOURCE_BYTES (1u << 20)
#define SB_MAX_BUNDLE_BYTES (64u << 20)
/* Format 1's (shade_core.h's TS_MAX_*), kept for the built-in bundles. */
#define SB_F1_MAX_PASSES 32
#define SB_F1_MAX_PARAMS 128
#define SB_F1_MAX_LUTS 16
#define SB_F1_MAX_HISTORY 16

#define SB_NAME_MAX 128   /* a uniform, an alias, a LUT or parameter id, a driver-reported name */
#define SB_FILE_MAX 128   /* a file inside the bundle */
#define SB_KEY_MAX 256    /* a param line's key */
#define SB_PATH_MAX 1024  /* the source line and a deps line's path */
#define SB_TEXT_MAX 512   /* the compiler line */
#define SB_LINE_MAX 2048  /* one manifest line */
#define SB_LUT_MAX_SIDE 8192
#define SB_KEY_HEX 32     /* the cache key and the index and override names: 128 bits in hex */

/* ---- Enumerations and their names -------------------------------------------------------------- */

typedef enum { SB_SCALE_SOURCE = 0, SB_SCALE_VIEWPORT, SB_SCALE_ABSOLUTE, SB_SCALE_ORIGINAL } sb_scale_type;
/* unspec: the preset left filter_linear unset; the runner resolves it (to linear, 4.5.3). Format 2. */
typedef enum { SB_FILTER_LINEAR = 0, SB_FILTER_NEAREST, SB_FILTER_UNSPEC } sb_filter;
/* edge is format 1's clamp. */
typedef enum { SB_WRAP_EDGE = 0, SB_WRAP_REPEAT, SB_WRAP_MIRROR, SB_WRAP_BORDER } sb_wrap;
typedef enum { SB_NEEDS_ES100 = 100, SB_NEEDS_ES300 = 300, SB_NEEDS_ES310 = 310 } sb_needs;

/* A pass's target format (4.5.3). Format 1 has the first three only. */
typedef enum {
    SB_FMT_RGBA8 = 0,
    SB_FMT_RGBA16F,
    SB_FMT_SRGB8,
    SB_FMT_RGBA32F,
    SB_FMT_RGB10A2,
    SB_FMT_R8,
    SB_FMT_RG8,
    SB_FMT_R16F,
    SB_FMT_RG16F,
    SB_FMT_R32F,
    SB_FMT_RG32F,
    SB_FMT_R8UI,
    SB_FMT_R8I,
    SB_FMT_RG8UI,
    SB_FMT_RG8I,
    SB_FMT_RGBA8UI,
    SB_FMT_RGBA8I,
    SB_FMT_R16UI,
    SB_FMT_R16I,
    SB_FMT_RG16UI,
    SB_FMT_RG16I,
    SB_FMT_RGBA16UI,
    SB_FMT_RGBA16I,
    SB_FMT_R32UI,
    SB_FMT_R32I,
    SB_FMT_RG32UI,
    SB_FMT_RG32I,
    SB_FMT_RGBA32UI,
    SB_FMT_RGBA32I,
    SB_FMT_COUNT
} sb_format;

typedef struct {
    const char* name;      /* the manifest's spelling */
    unsigned char in_f1;   /* format 1 has it */
    unsigned char is_float;
    unsigned char is_int;  /* an integer format: never filterable, needs integer outputs */
    unsigned char bytes;   /* bytes per pixel, for the budget (7.6) */
} sb_format_row;

static inline const sb_format_row* sb_format_rows(void) {
    static const sb_format_row k[SB_FMT_COUNT] = {
        {"rgba8", 1, 0, 0, 4},     {"rgba16f", 1, 1, 0, 8},   {"srgb8", 1, 0, 0, 4},     {"rgba32f", 0, 1, 0, 16},
        {"rgb10a2", 0, 0, 0, 4},   {"r8", 0, 0, 0, 1},        {"rg8", 0, 0, 0, 2},       {"r16f", 0, 1, 0, 2},
        {"rg16f", 0, 1, 0, 4},     {"r32f", 0, 1, 0, 4},      {"rg32f", 0, 1, 0, 8},     {"r8ui", 0, 0, 1, 1},
        {"r8i", 0, 0, 1, 1},       {"rg8ui", 0, 0, 1, 2},     {"rg8i", 0, 0, 1, 2},      {"rgba8ui", 0, 0, 1, 4},
        {"rgba8i", 0, 0, 1, 4},    {"r16ui", 0, 0, 1, 2},     {"r16i", 0, 0, 1, 2},      {"rg16ui", 0, 0, 1, 4},
        {"rg16i", 0, 0, 1, 4},     {"rgba16ui", 0, 0, 1, 8},  {"rgba16i", 0, 0, 1, 8},   {"r32ui", 0, 0, 1, 4},
        {"r32i", 0, 0, 1, 4},      {"rg32ui", 0, 0, 1, 8},    {"rg32i", 0, 0, 1, 8},     {"rgba32ui", 0, 0, 1, 16},
        {"rgba32i", 0, 0, 1, 16},
    };
    return k;
}

static inline const char* sb_format_name(sb_format f) {
    if ((int)f < 0 || f >= SB_FMT_COUNT) return "";
    return sb_format_rows()[f].name;
}

/* The pass variants a format-2 bundle carries (4.7, 4.8): bits of sb_pass.variants. */
#define SB_VARIANT_ES100 1u
#define SB_VARIANT_ES300 2u
#define SB_VARIANT_ES310 4u
#define SB_VARIANT_SKSL 8u
#define SB_VARIANT_SPIRV 16u
#define SB_VARIANT_GLSL (SB_VARIANT_ES100 | SB_VARIANT_ES300 | SB_VARIANT_ES310)
#define SB_VARIANT_ALL (SB_VARIANT_GLSL | SB_VARIANT_SKSL | SB_VARIANT_SPIRV)

/* "es100", "es300", "es310", "sksl", "spirv" for one bit; "" otherwise. */
static inline const char* sb_variant_name(unsigned bit) {
    switch (bit) {
        case SB_VARIANT_ES100: return "es100";
        case SB_VARIANT_ES300: return "es300";
        case SB_VARIANT_ES310: return "es310";
        case SB_VARIANT_SKSL: return "sksl";
        case SB_VARIANT_SPIRV: return "spirv";
        default: return "";
    }
}

/* A pass variant's file in the bundle (5.1): <stem>.es300.glsl and the like, <stem>.sksl. SPIR-V
 * is two files, <stem>.vert.spv and <stem>.frag.spv (stage 0 and 1 here). Returns snprintf's value,
 * or -1 for a bit that is not one variant. */
static inline int sb_variant_file(const char* stem, unsigned bit, int stage, char* out, size_t out_len) {
    const char* suffix = NULL;
    switch (bit) {
        case SB_VARIANT_ES100: suffix = ".es100.glsl"; break;
        case SB_VARIANT_ES300: suffix = ".es300.glsl"; break;
        case SB_VARIANT_ES310: suffix = ".es310.glsl"; break;
        case SB_VARIANT_SKSL: suffix = ".sksl"; break;
        case SB_VARIANT_SPIRV: suffix = stage == 0 ? ".vert.spv" : ".frag.spv"; break;
        default: return -1;
    }
    return snprintf(out, out_len, "%s%s", stem, suffix);
}

/* The GLSL ES version a variant bit stands for (100, 300, 310), 0 for sksl and spirv. */
static inline int sb_variant_version(unsigned bit) {
    return bit == SB_VARIANT_ES100 ? 100 : (bit == SB_VARIANT_ES300 ? 300 : (bit == SB_VARIANT_ES310 ? 310 : 0));
}

/* The lowest GLSL ES version among a pass's variants, 0 when it has none. */
static inline int sb_pass_min_version(unsigned variants) {
    if (variants & SB_VARIANT_ES100) return 100;
    if (variants & SB_VARIANT_ES300) return 300;
    if (variants & SB_VARIANT_ES310) return 310;
    return 0;
}

/* ---- The bind table (5.3) --------------------------------------------------------------------- */

typedef enum {
    SB_BIND_MVP = 0,
    SB_BIND_OUTPUT_SIZE,
    SB_BIND_FINAL_VIEWPORT_SIZE,
    SB_BIND_FRAME_COUNT,
    SB_BIND_FRAME_DIRECTION,
    SB_BIND_ROTATION,
    SB_BIND_ORIGINAL_ASPECT,
    SB_BIND_ORIGINAL_ASPECT_ROTATED,
    SB_BIND_ORIGINAL_FPS,
    SB_BIND_FRAME_TIME_DELTA,
    SB_BIND_SUBFRAMES,
    SB_BIND_ORIGINAL,
    SB_BIND_ORIGINAL_SIZE,
    SB_BIND_SOURCE,
    SB_BIND_SOURCE_SIZE,
    SB_BIND_HISTORY,
    SB_BIND_HISTORY_SIZE,
    SB_BIND_PASS_OUTPUT,
    SB_BIND_PASS_OUTPUT_SIZE,
    SB_BIND_PASS_FEEDBACK,
    SB_BIND_PASS_FEEDBACK_SIZE,
    SB_BIND_LUT,
    SB_BIND_LUT_SIZE,
    SB_BIND_PARAM,
    SB_BIND_ZERO,
    SB_BIND_UNSET,
    SB_BIND_KIND_COUNT
} sb_bind_kind;

typedef enum { SB_ARG_NONE = 0, SB_ARG_INDEX, SB_ARG_NAME } sb_bind_arg;

typedef struct {
    const char* name;
    sb_bind_arg arg;
    unsigned char sampler; /* a texture the runner binds, not a uniform value */
} sb_bind_kind_row;

static inline const sb_bind_kind_row* sb_bind_kind_rows(void) {
    static const sb_bind_kind_row k[SB_BIND_KIND_COUNT] = {
        {"mvp", SB_ARG_NONE, 0},
        {"output-size", SB_ARG_NONE, 0},
        {"final-viewport-size", SB_ARG_NONE, 0},
        {"frame-count", SB_ARG_NONE, 0},
        {"frame-direction", SB_ARG_NONE, 0},
        {"rotation", SB_ARG_NONE, 0},
        {"original-aspect", SB_ARG_NONE, 0},
        {"original-aspect-rotated", SB_ARG_NONE, 0},
        {"original-fps", SB_ARG_NONE, 0},
        {"frame-time-delta", SB_ARG_NONE, 0},
        {"subframes", SB_ARG_NONE, 0},
        {"original", SB_ARG_NONE, 1},
        {"original-size", SB_ARG_NONE, 0},
        {"source", SB_ARG_NONE, 1},
        {"source-size", SB_ARG_NONE, 0},
        {"history", SB_ARG_INDEX, 1},
        {"history-size", SB_ARG_INDEX, 0},
        {"pass-output", SB_ARG_INDEX, 1},
        {"pass-output-size", SB_ARG_INDEX, 0},
        {"pass-feedback", SB_ARG_INDEX, 1},
        {"pass-feedback-size", SB_ARG_INDEX, 0},
        {"lut", SB_ARG_NAME, 1},
        {"lut-size", SB_ARG_NAME, 0},
        {"param", SB_ARG_NAME, 0},
        {"zero", SB_ARG_NONE, 0},
        {"unset", SB_ARG_NONE, 0},
    };
    return k;
}

static inline const char* sb_bind_kind_name(sb_bind_kind k) {
    if ((int)k < 0 || k >= SB_BIND_KIND_COUNT) return "";
    return sb_bind_kind_rows()[k].name;
}

/* ---- The manifest ----------------------------------------------------------------------------- */

typedef struct {
    sb_scale_type type;
    float factor;
    char param[SB_NAME_MAX]; /* format 1's @<param uniform> factor; "" for a number */
} sb_scale_axis;

typedef struct {
    char file[SB_FILE_MAX]; /* format 1: the pass's GLSL file; format 2: the stem of its variant files */
    sb_scale_axis sx, sy;
    int scale_given;        /* a scale= option was read (format 1 has defaults; format 2 requires one) */
    sb_filter filter;
    sb_wrap wrap;
    int mipmap;
    sb_format format;
    char alias[SB_NAME_MAX];
    int frame_count_mod;    /* 0: none */
    int final_logical;
    unsigned variants;      /* format 2: SB_VARIANT_* bits */
} sb_pass;

typedef struct {
    int pass;
    char name[SB_NAME_MAX]; /* as the driver reports it: TPF.SourceSize, Source */
    sb_bind_kind kind;
    int index;              /* history, pass-output, pass-feedback and their sizes */
    char ref[SB_NAME_MAX];  /* lut, lut-size, param */
    int vec2;               /* a .glslp legacy size: the runner sets two components */
} sb_bind;

typedef struct {
    char uniform[SB_NAME_MAX]; /* format 1: the uniform; format 2: the #pragma parameter id */
    char key[SB_KEY_MAX];      /* format 1: a store suffix, enum:..., file:<id>; format 2: file:<id> */
    float def, min, max, step; /* def: the preset's own value (5.2) */
} sb_param;

typedef struct {
    char name[SB_NAME_MAX];
    char file[SB_FILE_MAX];
    int width, height;
    int filter_linear;
    sb_wrap wrap;
    int mipmap;
} sb_lut;

typedef struct {
    int format;                    /* 1 or 2 */
    gs_target_choice target;       /* format 2: the preset's own target (never GS_TARGET_PRESET) */
    gs_target_origin target_from;  /* format 2: preset, pragma or default */
    sb_needs needs;
    int geometry_quad01;           /* format 2 */
    int preamble_bare;             /* format 2 */
    gs_type builtin;               /* GS_TYPE_OFF when no builtin line */
    sb_pass passes[SB_MAX_PASSES];
    int pass_count;
    sb_lut luts[SB_MAX_LUTS];
    int lut_count;
    int history;
    unsigned char feedback[SB_MAX_PASSES];
    int fragcoord_last;
    char source[SB_PATH_MAX];      /* format 2, may be "" */
    char compiler[SB_TEXT_MAX];    /* format 2, may be "" */
    sb_param* params;              /* the caller's arrays (sb_manifest_init) */
    int param_count, param_cap;
    sb_bind* binds;
    int bind_count, bind_cap;
} sb_manifest;

/* Clears m and gives it the caller's tables. params and binds may be NULL with a capacity of 0. */
static inline void sb_manifest_init(sb_manifest* m, sb_param* params, int param_cap, sb_bind* binds, int bind_cap) {
    memset(m, 0, sizeof(*m));
    m->format = SB_FORMAT_LATEST;
    m->target = GS_TARGET_SURFACE;
    m->target_from = GS_ORIGIN_DEFAULT;
    m->needs = SB_NEEDS_ES300;
    m->builtin = GS_TYPE_OFF;
    m->params = params;
    m->param_cap = params ? param_cap : 0;
    m->binds = binds;
    m->bind_cap = binds ? bind_cap : 0;
}

/* The limits of a format. */
static inline int sb_max_passes(int format) { return format == 1 ? SB_F1_MAX_PASSES : SB_MAX_PASSES; }
static inline int sb_max_params(int format) { return format == 1 ? SB_F1_MAX_PARAMS : SB_MAX_PARAMS; }
static inline int sb_max_luts(int format) { return format == 1 ? SB_F1_MAX_LUTS : SB_MAX_LUTS; }
static inline int sb_max_history(int format) { return format == 1 ? SB_F1_MAX_HISTORY : SB_MAX_HISTORY; }

/* The index of the param whose uniform (format 2: id) is name, or -1. */
static inline int sb_manifest_param(const sb_manifest* m, const char* name) {
    int i;
    for (i = 0; i < m->param_count; i++)
        if (strcmp(m->params[i].uniform, name) == 0) return i;
    return -1;
}

static inline int sb_manifest_lut(const sb_manifest* m, const char* name) {
    int i;
    for (i = 0; i < m->lut_count; i++)
        if (strcmp(m->luts[i].name, name) == 0) return i;
    return -1;
}

/* ---- Text helpers (internal) ------------------------------------------------------------------ */

/* The next space- or tab-separated token of *cur into out (cap bytes). 0 at the end of the text or
 * when the token does not fit. */
static inline int sb_tok_(const char** cur, char* out, size_t cap) {
    const char* s = *cur;
    size_t n = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '\0') {
        *cur = s;
        return 0;
    }
    while (s[n] != '\0' && s[n] != ' ' && s[n] != '\t') n++;
    if (n >= cap) return 0;
    memcpy(out, s, n);
    out[n] = '\0';
    *cur = s + n;
    return 1;
}

/* Whether nothing but spaces and tabs is left; *cur then shows what is. (sb_tok_ says 0 for a token
 * too long for its buffer as well.) */
static inline int sb_end_(const char** cur) {
    while (**cur == ' ' || **cur == '\t') (*cur)++;
    return **cur == '\0';
}

/* The rest of the line after leading spaces, into out. 0 when empty or too long. */
static inline int sb_rest_(const char* cur, char* out, size_t cap) {
    size_t n;
    while (*cur == ' ' || *cur == '\t') cur++;
    n = strlen(cur);
    while (n > 0 && (cur[n - 1] == ' ' || cur[n - 1] == '\t')) n--;
    if (n == 0 || n >= cap) return 0;
    memcpy(out, cur, n);
    out[n] = '\0';
    return 1;
}

/* A whole token as a long in lo..hi, decimal digits only (a leading '-' allowed when lo < 0). */
static inline int sb_int_(const char* t, long lo, long hi, long* out) {
    const char* p = t;
    long v = 0;
    int neg = 0;
    if (*p == '-' && lo < 0) {
        neg = 1;
        p++;
    }
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') {
        if (v > (hi > -lo ? hi : -lo) / 10 + 1) return 0;
        v = v * 10 + (*p - '0');
        p++;
    }
    if (*p != '\0') return 0;
    if (neg) v = -v;
    if (v < lo || v > hi) return 0;
    *out = v;
    return 1;
}

/* A whole token as a finite float: a decimal number, an optional '.' fraction and exponent, nothing
 * left over. The manifest always uses '.', whatever the process's locale: libthimsy-shade parses it
 * inside games, and a game may set LC_NUMERIC to a locale whose decimal point is a comma, which
 * strtof follows. So the token's '.' becomes the locale's decimal point before strtof reads it
 * (SHADE-CHAIN), which keeps strtof's exact rounding, the one sb_float_text's round trip needs. */
static inline int sb_float_(const char* t, float* out) {
    char buf[128];
    const char* dp;
    const struct lconv* lc;
    char* end = NULL;
    size_t n, dn, i, o = 0;
    float v;
    if (t == NULL || *t == '\0') return 0;
    n = strlen(t);
    for (i = 0; i < n; i++)
        if (!((t[i] >= '0' && t[i] <= '9') || t[i] == '.' || t[i] == '-' || t[i] == '+' || t[i] == 'e' || t[i] == 'E'))
            return 0;
    lc = localeconv();
    dp = lc != NULL && lc->decimal_point != NULL && lc->decimal_point[0] != '\0' ? lc->decimal_point : ".";
    dn = strlen(dp);
    for (i = 0; i < n; i++) {
        const char* piece = t[i] == '.' ? dp : t + i;
        const size_t pn = t[i] == '.' ? dn : 1;
        if (o + pn >= sizeof(buf)) return 0;
        memcpy(buf + o, piece, pn);
        o += pn;
    }
    buf[o] = '\0';
    v = strtof(buf, &end);
    if (end == buf || *end != '\0' || !gs_finite(v)) return 0;
    *out = v;
    return 1;
}

/* A whole token as a non-negative long long (the deps file's sizes and times). */
static inline int sb_ll_(const char* t, long long* out) {
    long long v = 0;
    const char* p = t;
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') {
        if (v > (0x7fffffffffffffffLL - 9) / 10) return 0;
        v = v * 10 + (*p - '0');
        p++;
    }
    if (*p != '\0') return 0;
    *out = v;
    return 1;
}

/* An identifier: a letter or '_', then letters, digits and '_'. */
static inline int sb_is_ident_(const char* s) {
    const char* p = s;
    if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '_')) return 0;
    for (p++; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_'))
            return 0;
    return 1;
}

/* A name the driver reports: identifier characters, '.', '[' and ']'. */
static inline int sb_is_glsl_name_(const char* s) {
    const char* p = s;
    if (*p == '\0') return 0;
    for (; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_' ||
              *p == '.' || *p == '[' || *p == ']'))
            return 0;
    return 1;
}

/* A file inside the bundle: not absolute, no "..", no '/' in format 2, printable. */
static inline int sb_is_bundle_file_(const char* s, int format) {
    const char* p;
    if (s[0] == '\0' || s[0] == '/' || strstr(s, "..") != NULL) return 0;
    for (p = s; *p; p++) {
        if ((unsigned char)*p <= ' ' || (unsigned char)*p >= 0x7f) return 0;
        if (format >= 2 && *p == '/') return 0;
    }
    return 1;
}

static inline int sb_fail_(char* err, size_t err_len, int line, const char* why, const char* what) {
    if (err && err_len) snprintf(err, err_len, "line %d: %s%s%s", line, why, what ? ": " : "", what ? what : "");
    return 0;
}

static inline int sb_parse_wrap_(const char* v, sb_wrap* out) {
    if (!strcmp(v, "edge") || !strcmp(v, "clamp") || !strcmp(v, "clamp_to_edge")) *out = SB_WRAP_EDGE;
    else if (!strcmp(v, "repeat")) *out = SB_WRAP_REPEAT;
    else if (!strcmp(v, "mirror") || !strcmp(v, "mirrored_repeat")) *out = SB_WRAP_MIRROR;
    else if (!strcmp(v, "border") || !strcmp(v, "clamp_to_border")) *out = SB_WRAP_BORDER;
    else return 0;
    return 1;
}

static inline const char* sb_wrap_name(sb_wrap w, int format) {
    switch (w) {
        case SB_WRAP_REPEAT: return "repeat";
        case SB_WRAP_MIRROR: return "mirror";
        case SB_WRAP_BORDER: return "border";
        case SB_WRAP_EDGE:
        default: return format == 1 ? "clamp" : "edge";
    }
}

static inline int sb_parse_flag_(const char* v, int* out) {
    if (!strcmp(v, "1")) *out = 1;
    else if (!strcmp(v, "0")) *out = 0;
    else return 0;
    return 1;
}

static inline int sb_parse_format_(const char* v, int format, sb_format* out) {
    const sb_format_row* rows = sb_format_rows();
    int i;
    for (i = 0; i < SB_FMT_COUNT; i++) {
        if (strcmp(v, rows[i].name) != 0) continue;
        if (format == 1 && !rows[i].in_f1) return 0;
        *out = (sb_format)i;
        return 1;
    }
    return 0;
}

static inline const char* sb_scale_type_name(sb_scale_type t) {
    switch (t) {
        case SB_SCALE_VIEWPORT: return "viewport";
        case SB_SCALE_ABSOLUTE: return "absolute";
        case SB_SCALE_ORIGINAL: return "original";
        case SB_SCALE_SOURCE:
        default: return "source";
    }
}

/* <type>:<factor>; the factor a number, or in format 1 @<param uniform>. */
static inline int sb_parse_axis_(const char* v, size_t n, int format, sb_scale_axis* out) {
    char type[16], fac[64];
    const char* colon = (const char*)memchr(v, ':', n);
    size_t tn;
    if (colon == NULL) return 0;
    tn = (size_t)(colon - v);
    if (tn == 0 || tn >= sizeof(type) || n - tn - 1 >= sizeof(fac) || n - tn - 1 == 0) return 0;
    memcpy(type, v, tn);
    type[tn] = '\0';
    memcpy(fac, colon + 1, n - tn - 1);
    fac[n - tn - 1] = '\0';
    if (!strcmp(type, "source")) out->type = SB_SCALE_SOURCE;
    else if (!strcmp(type, "viewport")) out->type = SB_SCALE_VIEWPORT;
    else if (!strcmp(type, "absolute")) out->type = SB_SCALE_ABSOLUTE;
    else if (!strcmp(type, "original") && format >= 2) out->type = SB_SCALE_ORIGINAL;
    else return 0;
    out->param[0] = '\0';
    if (fac[0] == '@') {
        if (format >= 2 || !sb_is_ident_(fac + 1) || strlen(fac + 1) >= sizeof(out->param)) return 0;
        memcpy(out->param, fac + 1, strlen(fac + 1) + 1);
        out->factor = 1.0f;
        return 1;
    }
    if (!sb_float_(fac, &out->factor) || !(out->factor > 0.0f)) return 0;
    /* The range check comes first, so a float out of long's range never reaches the cast. */
    if (out->type == SB_SCALE_ABSOLUTE && (out->factor > 65536.0f || out->factor != (float)(long)out->factor)) return 0;
    return 1;
}

/* ---- Parsing ---------------------------------------------------------------------------------- */

#define SB_PARSE_OK 1
#define SB_PARSE_FAIL 0
#define SB_PARSE_UNSUPPORTED (-1)

/* Which singleton items were seen. */
typedef struct {
    int needs, target, target_from, geometry, preamble, source, compiler, history, builtin, fragcoord;
} sb_seen_;

static inline int sb_parse_pass_(const char* rest, sb_manifest* m, char* err, size_t err_len, int line) {
    char tok[SB_LINE_MAX];
    tok[0] = '\0';
    const char* cur = rest;
    long index;
    sb_pass* p;
    int have[8] = {0, 0, 0, 0, 0, 0, 0, 0}; /* scale filter wrap mipmap format variants alias mod (format 2 duplicates) */
    if (!sb_tok_(&cur, tok, sizeof(tok)) || !sb_int_(tok, 0, sb_max_passes(m->format) - 1, &index))
        return sb_fail_(err, err_len, line, "pass needs an index within the format's limit", tok);
    if (index != m->pass_count) return sb_fail_(err, err_len, line, "passes must be numbered in order from 0", tok);
    p = &m->passes[index];
    memset(p, 0, sizeof(*p));
    p->sx.type = p->sy.type = SB_SCALE_SOURCE;
    p->sx.factor = p->sy.factor = 1.0f;
    p->filter = SB_FILTER_LINEAR;
    p->wrap = SB_WRAP_EDGE;
    p->format = SB_FMT_RGBA8;
    if (!sb_tok_(&cur, p->file, sizeof(p->file))) return sb_fail_(err, err_len, line, "pass needs a file", NULL);
    if (!sb_is_bundle_file_(p->file, m->format)) return sb_fail_(err, err_len, line, "a pass file stays in the bundle", p->file);
    while (sb_tok_(&cur, tok, sizeof(tok))) {
        char* eq;
        const char* v;
        int slot = -1;
        if (!strcmp(tok, "final-logical")) {
            if (p->final_logical && m->format >= 2) return sb_fail_(err, err_len, line, "option given twice", tok);
            p->final_logical = 1;
            continue;
        }
        eq = strchr(tok, '=');
        if (eq == NULL) return sb_fail_(err, err_len, line, "expected key=value", tok);
        *eq = '\0';
        v = eq + 1;
        if (!strcmp(tok, "scale")) {
            const char* comma = strchr(v, ',');
            slot = 0;
            if (comma) {
                if (!sb_parse_axis_(v, (size_t)(comma - v), m->format, &p->sx) ||
                    !sb_parse_axis_(comma + 1, strlen(comma + 1), m->format, &p->sy))
                    return sb_fail_(err, err_len, line, "bad scale", v);
            } else {
                if (m->format >= 2 || !sb_parse_axis_(v, strlen(v), m->format, &p->sx))
                    return sb_fail_(err, err_len, line, "bad scale", v);
                p->sy = p->sx;
            }
            p->scale_given = 1;
        } else if (!strcmp(tok, "filter")) {
            slot = 1;
            if (!strcmp(v, "linear")) p->filter = SB_FILTER_LINEAR;
            else if (!strcmp(v, "nearest")) p->filter = SB_FILTER_NEAREST;
            else if (!strcmp(v, "unspec") && m->format >= 2) p->filter = SB_FILTER_UNSPEC;
            else return sb_fail_(err, err_len, line, "bad filter", v);
        } else if (!strcmp(tok, "wrap")) {
            slot = 2;
            if (!sb_parse_wrap_(v, &p->wrap)) return sb_fail_(err, err_len, line, "bad wrap", v);
        } else if (!strcmp(tok, "mipmap")) {
            slot = 3;
            if (!sb_parse_flag_(v, &p->mipmap)) return sb_fail_(err, err_len, line, "bad mipmap", v);
        } else if (!strcmp(tok, "format")) {
            slot = 4;
            if (!sb_parse_format_(v, m->format, &p->format)) return sb_fail_(err, err_len, line, "bad format", v);
        } else if (!strcmp(tok, "variants") && m->format >= 2) {
            const char* s = v;
            slot = 5;
            p->variants = 0;
            while (*s) {
                const char* e = strchr(s, ',');
                size_t n = e ? (size_t)(e - s) : strlen(s);
                unsigned bit;
                int found = 0;
                for (bit = 1; bit <= SB_VARIANT_SPIRV; bit <<= 1) {
                    const char* name = sb_variant_name(bit);
                    if (strlen(name) == n && !strncmp(s, name, n)) {
                        if (p->variants & bit) return sb_fail_(err, err_len, line, "variant listed twice", v);
                        p->variants |= bit;
                        found = 1;
                    }
                }
                if (!found) return sb_fail_(err, err_len, line, "unknown variant", v);
                if (!e) break;
                s = e + 1;
                if (*s == '\0') return sb_fail_(err, err_len, line, "unknown variant", v);
            }
            if (!(p->variants & SB_VARIANT_GLSL)) return sb_fail_(err, err_len, line, "a pass needs a GLSL ES variant", v);
        } else if (!strcmp(tok, "alias")) {
            slot = 6;
            if (strlen(v) >= sizeof(p->alias) || (m->format >= 2 && !sb_is_ident_(v)) || v[0] == '\0')
                return sb_fail_(err, err_len, line, "bad alias", v);
            memcpy(p->alias, v, strlen(v) + 1);
        } else if (!strcmp(tok, "mod")) {
            long mod;
            slot = 7;
            if (!sb_int_(v, 0, 1L << 30, &mod)) return sb_fail_(err, err_len, line, "bad mod", v);
            p->frame_count_mod = (int)mod;
        } else {
            return sb_fail_(err, err_len, line, "unknown pass option", tok);
        }
        if (slot >= 0) {
            if (have[slot] && m->format >= 2) return sb_fail_(err, err_len, line, "option given twice", tok);
            have[slot] = 1;
        }
    }
    if (m->format >= 2) {
        if (!have[0] || !have[1] || !have[2] || !have[3] || !have[4] || !have[5])
            return sb_fail_(err, err_len, line, "a format-2 pass needs scale, filter, wrap, mipmap, format and variants", p->file);
    }
    m->pass_count++;
    return 1;
}

static inline int sb_parse_param_(const char* rest, sb_manifest* m, char* err, size_t err_len, int line) {
    char tok[SB_LINE_MAX];
    tok[0] = '\0';
    const char* cur = rest;
    sb_param* p;
    float vals[4];
    int i;
    if (m->param_count >= m->param_cap || m->param_count >= sb_max_params(m->format))
        return sb_fail_(err, err_len, line, "too many params", NULL);
    p = &m->params[m->param_count];
    memset(p, 0, sizeof(*p));
    if (!sb_tok_(&cur, p->uniform, sizeof(p->uniform)) || !sb_is_ident_(p->uniform))
        return sb_fail_(err, err_len, line, "param needs a name", NULL);
    if (sb_manifest_param(m, p->uniform) >= 0) return sb_fail_(err, err_len, line, "param listed twice", p->uniform);
    if (!sb_tok_(&cur, p->key, sizeof(p->key))) return sb_fail_(err, err_len, line, "param needs a key", p->uniform);
    if (m->format >= 2 && (strncmp(p->key, "file:", 5) != 0 || strcmp(p->key + 5, p->uniform) != 0))
        return sb_fail_(err, err_len, line, "a format-2 param's key is file:<its id>", p->key);
    for (i = 0; i < 4; i++)
        if (!sb_tok_(&cur, tok, sizeof(tok)) || !sb_float_(tok, &vals[i]))
            return sb_fail_(err, err_len, line, "param needs default min max step", p->uniform);
    p->def = vals[0];
    p->min = vals[1];
    p->max = vals[2];
    p->step = vals[3];
    if (p->min > p->max || p->def < p->min || p->def > p->max || p->step < 0.0f)
        return sb_fail_(err, err_len, line, "param range is inconsistent", p->uniform);
    if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
    m->param_count++;
    return 1;
}

static inline int sb_parse_lut_(const char* rest, sb_manifest* m, char* err, size_t err_len, int line) {
    char tok[SB_LINE_MAX];
    tok[0] = '\0';
    const char* cur = rest;
    sb_lut* l;
    long w, h;
    if (m->lut_count >= sb_max_luts(m->format)) return sb_fail_(err, err_len, line, "too many luts", NULL);
    l = &m->luts[m->lut_count];
    memset(l, 0, sizeof(*l));
    if (!sb_tok_(&cur, l->name, sizeof(l->name)) || !sb_is_ident_(l->name) || !sb_tok_(&cur, l->file, sizeof(l->file)))
        return sb_fail_(err, err_len, line, "lut needs a name and a file", NULL);
    if (sb_manifest_lut(m, l->name) >= 0) return sb_fail_(err, err_len, line, "lut listed twice", l->name);
    if (!sb_is_bundle_file_(l->file, m->format)) return sb_fail_(err, err_len, line, "a lut file stays in the bundle", l->file);
    if (!sb_tok_(&cur, tok, sizeof(tok)) || !sb_int_(tok, 1, SB_LUT_MAX_SIDE, &w) || !sb_tok_(&cur, tok, sizeof(tok)) ||
        !sb_int_(tok, 1, SB_LUT_MAX_SIDE, &h))
        return sb_fail_(err, err_len, line, "lut needs a width and a height", l->name);
    l->width = (int)w;
    l->height = (int)h;
    if (!sb_tok_(&cur, tok, sizeof(tok))) return sb_fail_(err, err_len, line, "lut needs filter wrap mipmap", l->name);
    if (!strcmp(tok, "linear")) l->filter_linear = 1;
    else if (!strcmp(tok, "nearest")) l->filter_linear = 0;
    else return sb_fail_(err, err_len, line, "bad lut filter", tok);
    if (!sb_tok_(&cur, tok, sizeof(tok)) || !sb_parse_wrap_(tok, &l->wrap) || !sb_tok_(&cur, tok, sizeof(tok)) ||
        !sb_parse_flag_(tok, &l->mipmap))
        return sb_fail_(err, err_len, line, "lut needs filter wrap mipmap", l->name);
    if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
    m->lut_count++;
    return 1;
}

static inline int sb_parse_bind_(const char* rest, sb_manifest* m, char* err, size_t err_len, int line) {
    char tok[SB_LINE_MAX];
    tok[0] = '\0';
    const char* cur = rest;
    const sb_bind_kind_row* rows = sb_bind_kind_rows();
    sb_bind* b;
    long pass;
    char* colon;
    int k;
    if (m->bind_count >= m->bind_cap) return sb_fail_(err, err_len, line, "too many binds", NULL);
    b = &m->binds[m->bind_count];
    memset(b, 0, sizeof(*b));
    b->index = -1;
    if (!sb_tok_(&cur, tok, sizeof(tok)) || !sb_int_(tok, 0, SB_MAX_PASSES - 1, &pass))
        return sb_fail_(err, err_len, line, "bind needs a pass", tok);
    b->pass = (int)pass;
    if (!sb_tok_(&cur, b->name, sizeof(b->name)) || !sb_is_glsl_name_(b->name))
        return sb_fail_(err, err_len, line, "bind needs a uniform name", NULL);
    if (!sb_tok_(&cur, tok, sizeof(tok))) return sb_fail_(err, err_len, line, "bind needs a kind", b->name);
    colon = strchr(tok, ':');
    if (colon) *colon = '\0';
    for (k = 0; k < SB_BIND_KIND_COUNT; k++)
        if (!strcmp(tok, rows[k].name)) break;
    if (k == SB_BIND_KIND_COUNT) return sb_fail_(err, err_len, line, "unknown bind kind", tok);
    b->kind = (sb_bind_kind)k;
    if (rows[k].arg == SB_ARG_NONE && colon) return sb_fail_(err, err_len, line, "this bind kind takes no argument", tok);
    if (rows[k].arg != SB_ARG_NONE && (!colon || colon[1] == '\0'))
        return sb_fail_(err, err_len, line, "this bind kind needs an argument", tok);
    if (rows[k].arg == SB_ARG_INDEX) {
        long idx;
        if (!sb_int_(colon + 1, 0, SB_MAX_PASSES > SB_MAX_HISTORY ? SB_MAX_PASSES : SB_MAX_HISTORY, &idx))
            return sb_fail_(err, err_len, line, "bad bind index", colon + 1);
        b->index = (int)idx;
    } else if (rows[k].arg == SB_ARG_NAME) {
        if (!sb_is_ident_(colon + 1) || strlen(colon + 1) >= sizeof(b->ref))
            return sb_fail_(err, err_len, line, "bad bind name", colon + 1);
        memcpy(b->ref, colon + 1, strlen(colon + 1) + 1);
    }
    if (sb_tok_(&cur, tok, sizeof(tok))) {
        if (strcmp(tok, "vec2") != 0) return sb_fail_(err, err_len, line, "trailing text", tok);
        b->vec2 = 1;
        if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
    }
    m->bind_count++;
    return 1;
}

/* Whether a format-1 @param factor names a uniform the bundle has: a param line's, or one its
 * builtin line binds from the shared model (each slider row's and switch's uniform of the type, and
 * Blur Fill's uOrientation), as manifest.c's builtin expansion adds them. */
static inline int sb_has_uniform_(const sb_manifest* m, const char* name) {
    int i, first, count = 0;
    if (sb_manifest_param(m, name) >= 0) return 1;
    if (m->builtin == GS_TYPE_OFF) return 0;
    first = gs_param_first(m->builtin, &count);
    for (i = first; first >= 0 && i < first + count; i++)
        if (!strcmp(gs_param_row_get(i)->uniform, name)) return 1;
    for (i = 0; i < GS_SWITCH_COUNT; i++)
        if (gs_switch_rows()[i].type == m->builtin && !strcmp(gs_switch_rows()[i].uniform, name)) return 1;
    return m->builtin == GS_TYPE_BLUR_FILL && !strcmp(name, "uOrientation");
}

/* The checks that need every line: references, required items, the needs line against the
 * variants. */
static inline int sb_parse_finish_(sb_manifest* m, const sb_seen_* seen, char* err, size_t err_len, int line) {
    int i;
    if (m->pass_count == 0) return sb_fail_(err, err_len, line, "no pass", NULL);
    for (i = 0; i < SB_MAX_PASSES; i++)
        if (m->feedback[i] && i >= m->pass_count) return sb_fail_(err, err_len, line, "feedback of a pass that does not exist", NULL);
    for (i = 0; i < m->pass_count; i++) {
        const sb_pass* p = &m->passes[i];
        if (p->final_logical && i != m->pass_count - 1)
            return sb_fail_(err, err_len, line, "final-logical is for the last pass", p->file);
        if (p->sx.param[0] && !sb_has_uniform_(m, p->sx.param))
            return sb_fail_(err, err_len, line, "scale names an unknown param", p->sx.param);
        if (p->sy.param[0] && !sb_has_uniform_(m, p->sy.param))
            return sb_fail_(err, err_len, line, "scale names an unknown param", p->sy.param);
    }
    if (m->format == 1) {
        /* Format 1's scale default: source:1 for every pass, viewport:1 for the last (shade_core.h). */
        sb_pass* last = &m->passes[m->pass_count - 1];
        if (!last->scale_given) last->sx.type = last->sy.type = SB_SCALE_VIEWPORT;
        return SB_PARSE_OK;
    }
    if (!seen->target || !seen->target_from || !seen->needs || !seen->geometry || !seen->preamble)
        return sb_fail_(err, err_len, line, "a format-2 manifest needs target, target-from, needs, geometry and preamble", NULL);
    for (i = 0; i < m->pass_count; i++) {
        const int v = sb_pass_min_version(m->passes[i].variants);
        if (v == 0 || v > (int)m->needs) return sb_fail_(err, err_len, line, "a pass has no variant at the needs level", m->passes[i].file);
    }
    for (i = 0; i < m->bind_count; i++) {
        const sb_bind* b = &m->binds[i];
        if (b->pass >= m->pass_count) return sb_fail_(err, err_len, line, "bind of a pass that does not exist", b->name);
        switch (b->kind) {
            case SB_BIND_PASS_OUTPUT:
            case SB_BIND_PASS_OUTPUT_SIZE:
                if (b->index >= b->pass) return sb_fail_(err, err_len, line, "pass-output must name an earlier pass", b->name);
                break;
            case SB_BIND_PASS_FEEDBACK:
            case SB_BIND_PASS_FEEDBACK_SIZE:
                if (b->index >= m->pass_count || !m->feedback[b->index])
                    return sb_fail_(err, err_len, line, "pass-feedback names a pass with no feedback line", b->name);
                break;
            case SB_BIND_HISTORY:
            case SB_BIND_HISTORY_SIZE:
                if (b->index > m->history) return sb_fail_(err, err_len, line, "history deeper than the history line", b->name);
                break;
            case SB_BIND_LUT:
            case SB_BIND_LUT_SIZE:
                if (sb_manifest_lut(m, b->ref) < 0) return sb_fail_(err, err_len, line, "bind names an unknown lut", b->ref);
                break;
            case SB_BIND_PARAM:
                if (sb_manifest_param(m, b->ref) < 0) return sb_fail_(err, err_len, line, "bind names an unknown param", b->ref);
                break;
            default: break;
        }
    }
    return SB_PARSE_OK;
}

/* Parses manifest text into m, whose tables were given by sb_manifest_init (they are kept; the rest
 * is cleared). SB_PARSE_OK, or SB_PARSE_FAIL with "line N: why" in err, or SB_PARSE_UNSUPPORTED
 * with "bundle format <n>" in err for a format this header does not know. */
static inline int sb_manifest_parse(const char* text, size_t len, sb_manifest* m, char* err, size_t err_len) {
    sb_seen_ seen;
    size_t pos = 0;
    int line = 0;
    sb_param* params = m->params;
    sb_bind* binds = m->binds;
    const int param_cap = m->param_cap, bind_cap = m->bind_cap;
    sb_manifest_init(m, params, param_cap, binds, bind_cap);
    memset(&seen, 0, sizeof(seen));
    m->format = 1;
    m->needs = SB_NEEDS_ES100;
    if (err && err_len) err[0] = '\0';
    while (pos < len) {
        char buf[SB_LINE_MAX];
        char word[32];
        const char* cur;
        size_t end = pos, n;
        while (end < len && text[end] != '\n') end++;
        n = end - pos;
        line++;
        if (n > 0 && text[pos + n - 1] == '\r') n--;
        if (n >= sizeof(buf)) return sb_fail_(err, err_len, line, "line too long", NULL);
        memcpy(buf, text + pos, n);
        buf[n] = '\0';
        pos = end + 1;
        if (memchr(buf, '\0', n) != NULL) return sb_fail_(err, err_len, line, "NUL in a line", NULL);
        { /* Any other control byte but a tab is refused, so a stray CR cannot reach a value that the writer then ends a line with. */
            size_t k;
            for (k = 0; k < n; k++) {
                const unsigned char c = (unsigned char)buf[k];
                if ((c < 0x20 && c != '\t') || c == 0x7f) return sb_fail_(err, err_len, line, "control character in a line", NULL);
            }
        }
        cur = buf;
        while (*cur == ' ' || *cur == '\t') cur++;
        if (*cur == '\0' || *cur == '#') continue; /* blank, or a comment */
        if (!sb_tok_(&cur, word, sizeof(word))) return sb_fail_(err, err_len, line, "unknown item", NULL);
        if (line == 1 && !strcmp(word, "thimsy-bundle")) {
            char v[32];
            long f;
            if (!sb_tok_(&cur, v, sizeof(v)) || !sb_int_(v, 0, 1000000, &f) || !sb_end_(&cur))
                return sb_fail_(err, err_len, line, "thimsy-bundle needs a format number", NULL);
            if (f != 2) {
                if (err && err_len) snprintf(err, err_len, "bundle format %ld", f);
                return SB_PARSE_UNSUPPORTED;
            }
            m->format = 2;
            m->needs = SB_NEEDS_ES300;
            continue;
        }
        if (!strcmp(word, "needs")) {
            char v[16];
            if (seen.needs) return sb_fail_(err, err_len, line, "needs listed twice", NULL);
            if (!sb_tok_(&cur, v, sizeof(v))) return sb_fail_(err, err_len, line, "needs needs a value", NULL);
            if (!strcmp(v, "es100")) m->needs = SB_NEEDS_ES100;
            else if (!strcmp(v, "es300")) m->needs = SB_NEEDS_ES300;
            else if (!strcmp(v, "es310")) m->needs = SB_NEEDS_ES310;
            else return sb_fail_(err, err_len, line, "unknown GLSL level", v);
            if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
            seen.needs = 1;
        } else if (!strcmp(word, "pass")) {
            if (!sb_parse_pass_(cur, m, err, err_len, line)) return SB_PARSE_FAIL;
        } else if (!strcmp(word, "param")) {
            if (!sb_parse_param_(cur, m, err, err_len, line)) return SB_PARSE_FAIL;
        } else if (!strcmp(word, "builtin")) {
            char name[32];
            gs_type t;
            if (seen.builtin) return sb_fail_(err, err_len, line, "builtin listed twice", NULL);
            if (!sb_tok_(&cur, name, sizeof(name))) return sb_fail_(err, err_len, line, "builtin needs a type", NULL);
            t = gs_type_parse(name);
            if (t == GS_TYPE_UNKNOWN || gs_type_is_custom(t) || strcmp(gs_type_name(t), name) != 0)
                return sb_fail_(err, err_len, line, "builtin names a built-in type by its name", name);
            if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
            m->builtin = t;
            seen.builtin = 1;
        } else if (!strcmp(word, "lut")) {
            if (!sb_parse_lut_(cur, m, err, err_len, line)) return SB_PARSE_FAIL;
        } else if (!strcmp(word, "history")) {
            char v[16];
            long d;
            if (seen.history && m->format >= 2) return sb_fail_(err, err_len, line, "history listed twice", NULL);
            if (!sb_tok_(&cur, v, sizeof(v)) || !sb_int_(v, 0, sb_max_history(m->format), &d))
                return sb_fail_(err, err_len, line, "history depth is beyond the format's limit", NULL);
            if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
            m->history = (int)d;
            seen.history = 1;
        } else if (!strcmp(word, "feedback")) {
            char v[16];
            long p;
            if (!sb_tok_(&cur, v, sizeof(v)) || !sb_int_(v, 0, sb_max_passes(m->format) - 1, &p))
                return sb_fail_(err, err_len, line, "feedback needs a pass index", NULL);
            if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
            if (m->feedback[p] && m->format >= 2) return sb_fail_(err, err_len, line, "feedback listed twice", v);
            m->feedback[p] = 1;
        } else if (!strcmp(word, "fragcoord-last")) {
            if (seen.fragcoord && m->format >= 2) return sb_fail_(err, err_len, line, "fragcoord-last listed twice", NULL);
            if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
            m->fragcoord_last = 1;
            seen.fragcoord = 1;
        } else if (m->format >= 2 && !strcmp(word, "target")) {
            char v[32];
            if (seen.target) return sb_fail_(err, err_len, line, "target listed twice", NULL);
            if (!sb_tok_(&cur, v, sizeof(v)) || !gs_target_parse_strict(v, strlen(v), &m->target))
                return sb_fail_(err, err_len, line, "target is surface or composition", NULL);
            if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
            seen.target = 1;
        } else if (m->format >= 2 && !strcmp(word, "target-from")) {
            char v[32];
            if (seen.target_from) return sb_fail_(err, err_len, line, "target-from listed twice", NULL);
            if (!sb_tok_(&cur, v, sizeof(v)) || !gs_target_origin_parse(v, strlen(v), &m->target_from) ||
                m->target_from == GS_ORIGIN_MENU)
                return sb_fail_(err, err_len, line, "target-from is preset, pragma or default", NULL);
            if (!sb_end_(&cur)) return sb_fail_(err, err_len, line, "trailing text", cur);
            seen.target_from = 1;
        } else if (m->format >= 2 && !strcmp(word, "geometry")) {
            char v[32];
            if (seen.geometry) return sb_fail_(err, err_len, line, "geometry listed twice", NULL);
            if (!sb_tok_(&cur, v, sizeof(v)) || strcmp(v, "quad01") != 0 || !sb_end_(&cur))
                return sb_fail_(err, err_len, line, "geometry is quad01", NULL);
            m->geometry_quad01 = 1;
            seen.geometry = 1;
        } else if (m->format >= 2 && !strcmp(word, "preamble")) {
            char v[32];
            if (seen.preamble) return sb_fail_(err, err_len, line, "preamble listed twice", NULL);
            if (!sb_tok_(&cur, v, sizeof(v)) || strcmp(v, "bare") != 0 || !sb_end_(&cur))
                return sb_fail_(err, err_len, line, "preamble is bare", NULL);
            m->preamble_bare = 1;
            seen.preamble = 1;
        } else if (m->format >= 2 && !strcmp(word, "source")) {
            if (seen.source) return sb_fail_(err, err_len, line, "source listed twice", NULL);
            if (!sb_rest_(cur, m->source, sizeof(m->source))) return sb_fail_(err, err_len, line, "source needs a path", NULL);
            seen.source = 1;
        } else if (m->format >= 2 && !strcmp(word, "compiler")) {
            if (seen.compiler) return sb_fail_(err, err_len, line, "compiler listed twice", NULL);
            if (!sb_rest_(cur, m->compiler, sizeof(m->compiler))) return sb_fail_(err, err_len, line, "compiler needs a text", NULL);
            seen.compiler = 1;
        } else if (m->format >= 2 && !strcmp(word, "bind")) {
            if (!sb_parse_bind_(cur, m, err, err_len, line)) return SB_PARSE_FAIL;
        } else {
            return sb_fail_(err, err_len, line, "unknown item", word);
        }
    }
    return sb_parse_finish_(m, &seen, err, err_len, line);
}

/* ---- Writing ---------------------------------------------------------------------------------- */

typedef struct {
    char* out;
    size_t cap;
    size_t len; /* what the whole text needs, even past cap */
} sb_out_;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static inline void sb_put_(sb_out_* o, const char* fmt, ...) {
    va_list ap;
    int n;
    char* dst = o->len < o->cap ? o->out + o->len : NULL;
    size_t room = o->len < o->cap ? o->cap - o->len : 0;
    va_start(ap, fmt);
    n = vsnprintf(dst, room, fmt, ap);
    va_end(ap);
    if (n > 0) o->len += (size_t)n;
}

/* A float as the shortest text strtof reads back to the same value: %.9g is always exact for a
 * float; shorter forms are tried first so the manifest stays readable. printf and strtof both follow
 * the process's locale, so the decimal point it wrote becomes '.' at the end (sb_float_ reads it). */
static inline void sb_float_text(float v, char* out, size_t cap) {
    const struct lconv* lc = localeconv();
    const char* dp = lc != NULL && lc->decimal_point != NULL ? lc->decimal_point : ".";
    char* at;
    int prec;
    if (cap == 0) return;
    for (prec = 6; prec <= 9; prec++) {
        snprintf(out, cap, "%.*g", prec, (double)v);
        if (strtof(out, NULL) == v) break;
    }
    if (dp[0] == '\0' || strcmp(dp, ".") == 0 || (at = strstr(out, dp)) == NULL) return;
    *at = '.';
    memmove(at + 1, at + strlen(dp), strlen(at + strlen(dp)) + 1);
}

static inline void sb_put_axis_(sb_out_* o, const sb_scale_axis* a) {
    char num[32];
    if (a->param[0]) {
        sb_put_(o, "%s:@%s", sb_scale_type_name(a->type), a->param);
        return;
    }
    sb_float_text(a->factor, num, sizeof(num));
    sb_put_(o, "%s:%s", sb_scale_type_name(a->type), num);
}

/* Writes m as manifest text, every item in one fixed order, into out (cap bytes, NUL-terminated
 * when cap > 0). Returns the length the whole text needs, as snprintf does: a return >= cap means
 * it was cut. Parsing the result gives m back (the round trip of test 12.3). */
static inline size_t sb_manifest_write(const sb_manifest* m, char* out, size_t cap) {
    sb_out_ o;
    int i;
    o.out = out;
    o.cap = cap;
    o.len = 0;
    if (cap > 0) out[0] = '\0';
    if (m->format >= 2) {
        sb_put_(&o, "thimsy-bundle %d\n", m->format);
        sb_put_(&o, "target %s\n", gs_target_name(m->target));
        sb_put_(&o, "target-from %s\n", gs_target_origin_name(m->target_from));
    }
    sb_put_(&o, "needs es%d\n", (int)m->needs);
    if (m->format >= 2) {
        sb_put_(&o, "geometry quad01\n");
        sb_put_(&o, "preamble bare\n");
        if (m->source[0]) sb_put_(&o, "source %s\n", m->source);
        if (m->compiler[0]) sb_put_(&o, "compiler %s\n", m->compiler);
    }
    for (i = 0; i < m->pass_count; i++) {
        const sb_pass* p = &m->passes[i];
        sb_put_(&o, "pass %d %s", i, p->file);
        if (p->scale_given || m->format >= 2) {
            sb_put_(&o, " scale=");
            sb_put_axis_(&o, &p->sx);
            sb_put_(&o, ",");
            sb_put_axis_(&o, &p->sy);
        }
        sb_put_(&o, " filter=%s", p->filter == SB_FILTER_NEAREST ? "nearest"
                                                                 : (p->filter == SB_FILTER_UNSPEC && m->format >= 2 ? "unspec" : "linear"));
        sb_put_(&o, " wrap=%s mipmap=%d format=%s", sb_wrap_name(p->wrap, m->format), p->mipmap ? 1 : 0,
                sb_format_name(p->format));
        if (p->alias[0]) sb_put_(&o, " alias=%s", p->alias);
        if (p->frame_count_mod > 0) sb_put_(&o, " mod=%d", p->frame_count_mod);
        if (p->final_logical) sb_put_(&o, " final-logical");
        if (m->format >= 2) {
            unsigned bit;
            const char* sep = "";
            sb_put_(&o, " variants=");
            for (bit = 1; bit <= SB_VARIANT_SPIRV; bit <<= 1) {
                if (!(p->variants & bit)) continue;
                sb_put_(&o, "%s%s", sep, sb_variant_name(bit));
                sep = ",";
            }
        }
        sb_put_(&o, "\n");
    }
    if (m->builtin != GS_TYPE_OFF) sb_put_(&o, "builtin %s\n", gs_type_name(m->builtin));
    for (i = 0; i < m->param_count; i++) {
        const sb_param* p = &m->params[i];
        char d[32], mn[32], mx[32], st[32];
        sb_float_text(p->def, d, sizeof(d));
        sb_float_text(p->min, mn, sizeof(mn));
        sb_float_text(p->max, mx, sizeof(mx));
        sb_float_text(p->step, st, sizeof(st));
        sb_put_(&o, "param %s %s %s %s %s %s\n", p->uniform, p->key, d, mn, mx, st);
    }
    for (i = 0; i < m->lut_count; i++) {
        const sb_lut* l = &m->luts[i];
        sb_put_(&o, "lut %s %s %d %d %s %s %d\n", l->name, l->file, l->width, l->height,
                l->filter_linear ? "linear" : "nearest", sb_wrap_name(l->wrap, m->format), l->mipmap ? 1 : 0);
    }
    if (m->history > 0) sb_put_(&o, "history %d\n", m->history);
    for (i = 0; i < m->pass_count; i++)
        if (m->feedback[i]) sb_put_(&o, "feedback %d\n", i);
    if (m->fragcoord_last) sb_put_(&o, "fragcoord-last\n");
    if (m->format >= 2) {
        for (i = 0; i < m->bind_count; i++) {
            const sb_bind* b = &m->binds[i];
            const sb_bind_kind_row* row = &sb_bind_kind_rows()[b->kind];
            sb_put_(&o, "bind %d %s %s", b->pass, b->name, row->name);
            if (row->arg == SB_ARG_INDEX) sb_put_(&o, ":%d", b->index);
            if (row->arg == SB_ARG_NAME) sb_put_(&o, ":%s", b->ref);
            if (b->vec2) sb_put_(&o, " vec2");
            sb_put_(&o, "\n");
        }
    }
    return o.len;
}

/* ---- The deps file (4.9) ---------------------------------------------------------------------- */

/* One line per file the compile read: "<size> <mtime_ns> <ctime_ns> <canonical path>". The path is
 * last so it may hold spaces. */
typedef struct {
    long long size;
    long long mtime_ns;
    long long ctime_ns;
    char path[SB_PATH_MAX];
} sb_dep;

static inline int sb_dep_format(const sb_dep* d, char* out, size_t out_len) {
    return snprintf(out, out_len, "%lld %lld %lld %s\n", d->size, d->mtime_ns, d->ctime_ns, d->path);
}

/* The next line of a deps file from text[*pos..len). 1 with *out set; 0 at the end. A line that
 * does not parse makes the whole file count as stale: *bad is set and 0 returned. */
static inline int sb_dep_next(const char* text, size_t len, size_t* pos, sb_dep* out, int* bad) {
    while (*pos < len) {
        char buf[SB_PATH_MAX + 96];
        char tok[32];
        const char* cur;
        size_t s = *pos, e = *pos, n;
        while (e < len && text[e] != '\n') e++;
        *pos = e < len ? e + 1 : e;
        n = e - s;
        if (n > 0 && text[s + n - 1] == '\r') n--;
        if (n == 0) continue;
        if (n >= sizeof(buf) || memchr(text + s, '\0', n) != NULL) {
            *bad = 1;
            return 0;
        }
        memcpy(buf, text + s, n);
        buf[n] = '\0';
        cur = buf;
        if (!sb_tok_(&cur, tok, sizeof(tok)) || !sb_ll_(tok, &out->size) || !sb_tok_(&cur, tok, sizeof(tok)) ||
            !sb_ll_(tok, &out->mtime_ns) || !sb_tok_(&cur, tok, sizeof(tok)) || !sb_ll_(tok, &out->ctime_ns) ||
            *cur != ' ' || cur[1] != '/') {
            *bad = 1;
            return 0;
        }
        if (strlen(cur + 1) >= sizeof(out->path)) {
            *bad = 1;
            return 0;
        }
        memcpy(out->path, cur + 1, strlen(cur + 1) + 1);
        return 1;
    }
    return 0;
}

/* ---- The file list (4.9) ---------------------------------------------------------------------- */

/* <key>/files: the size of every file a compile put in the bundle, one line each, "<size> <name>".
 * The manifest is the last line, so a list that was cut short shows. deps and atime are not in it:
 * they are written again while the bundle is used. Whoever is about to reuse a bundle (the launch
 * policy, shaderc) checks it with sb_files_ok, so one the card has damaged is compiled again; the
 * runners do not read it. */
#define SB_FILES_NAME "files"

/* Whether the bundle's file name has size bytes. */
typedef int (*sb_file_check)(void* ctx, const char* name, long long size);

static inline int sb_file_format(long long size, const char* name, char* out, size_t out_len) {
    return snprintf(out, out_len, "%lld %s\n", size, name);
}

/* 1 when the list is whole and has() holds for each of its lines, in order; else 0. */
static inline int sb_files_ok(const char* text, size_t len, sb_file_check has, void* ctx) {
    size_t pos = 0;
    int whole = 0;
    if (len == 0 || text[len - 1] != '\n') return 0;
    while (pos < len) {
        char buf[SB_FILE_MAX + 32];
        char tok[32];
        const char* cur = buf;
        long long size;
        size_t e = pos, n;
        while (text[e] != '\n') e++; /* the last byte is one */
        n = e - pos;
        if (n >= sizeof(buf) || memchr(text + pos, '\0', n) != NULL) return 0;
        memcpy(buf, text + pos, n);
        buf[n] = '\0';
        pos = e + 1;
        if (!sb_tok_(&cur, tok, sizeof(tok)) || !sb_ll_(tok, &size) || *cur != ' ' || !sb_is_bundle_file_(cur + 1, 2) ||
            !has(ctx, cur + 1, size))
            return 0;
        whole = strcmp(cur + 1, "manifest") == 0;
    }
    return whole;
}

/* ---- The published value (4.11) --------------------------------------------------------------- */

/* sys.thimsy.shader.bundle: "<effective target>:<32 hex digits>", for example surface:3f2a...; ""
 * on failure. One value, so a reader never pairs one bundle's target with another's key. */
static inline int sb_is_key_(const char* s, size_t n) {
    size_t i;
    if (n != SB_KEY_HEX) return 0;
    for (i = 0; i < n; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
    return 1;
}

static inline int sb_published_format(gs_target_choice target, const char* key, char* out, size_t out_len) {
    if ((target != GS_TARGET_SURFACE && target != GS_TARGET_COMPOSITION) || key == NULL || !sb_is_key_(key, strlen(key))) {
        if (out_len) out[0] = '\0';
        return -1;
    }
    return snprintf(out, out_len, "%s:%s", gs_target_name(target), key);
}

/* 1 with *target and key (SB_KEY_HEX + 1 bytes) set; 0 for "", a bad target or a bad key. */
static inline int sb_published_parse(const char* text, gs_target_choice* target, char* key) {
    const char* colon;
    size_t n;
    if (text == NULL) return 0;
    colon = strchr(text, ':');
    if (colon == NULL) return 0;
    if (!gs_target_parse_strict(text, (size_t)(colon - text), target)) return 0;
    n = strlen(colon + 1);
    if (!sb_is_key_(colon + 1, n)) return 0;
    memcpy(key, colon + 1, n + 1);
    return 1;
}

/* ---- SHA-256, the cache key and the names (4.9, 9.6) ------------------------------------------ */

typedef struct {
    uint32_t h[8];
    uint64_t bytes;
    unsigned char buf[64];
    size_t used;
} sb_sha256;

static inline uint32_t sb_ror_(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static inline void sb_sha256_block_(sb_sha256* s, const unsigned char* p) {
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    uint32_t w[64], a, b, c, d, e, f, g, h;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | (uint32_t)p[4 * i + 3];
    for (i = 16; i < 64; i++) {
        const uint32_t s0 = sb_ror_(w[i - 15], 7) ^ sb_ror_(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = sb_ror_(w[i - 2], 17) ^ sb_ror_(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0];
    b = s->h[1];
    c = s->h[2];
    d = s->h[3];
    e = s->h[4];
    f = s->h[5];
    g = s->h[6];
    h = s->h[7];
    for (i = 0; i < 64; i++) {
        const uint32_t S1 = sb_ror_(e, 6) ^ sb_ror_(e, 11) ^ sb_ror_(e, 25);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t t1 = h + S1 + ch + k[i] + w[i];
        const uint32_t S0 = sb_ror_(a, 2) ^ sb_ror_(a, 13) ^ sb_ror_(a, 22);
        const uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = S0 + mj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += h;
}

static inline void sb_sha256_init(sb_sha256* s) {
    static const uint32_t h0[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    memcpy(s->h, h0, sizeof(h0));
    s->bytes = 0;
    s->used = 0;
}

static inline void sb_sha256_update(sb_sha256* s, const void* data, size_t n) {
    const unsigned char* p = (const unsigned char*)data;
    s->bytes += n;
    while (n > 0) {
        size_t take = 64 - s->used;
        if (take > n) take = n;
        memcpy(s->buf + s->used, p, take);
        s->used += take;
        p += take;
        n -= take;
        if (s->used == 64) {
            sb_sha256_block_(s, s->buf);
            s->used = 0;
        }
    }
}

static inline void sb_sha256_final(sb_sha256* s, unsigned char out[32]) {
    const uint64_t bits = s->bytes * 8u;
    unsigned char pad = 0x80;
    unsigned char len[8];
    int i;
    sb_sha256_update(s, &pad, 1);
    pad = 0;
    while (s->used != 56) sb_sha256_update(s, &pad, 1);
    for (i = 0; i < 8; i++) len[i] = (unsigned char)(bits >> (56 - 8 * i));
    sb_sha256_update(s, len, 8);
    for (i = 0; i < 8; i++) {
        out[4 * i] = (unsigned char)(s->h[i] >> 24);
        out[4 * i + 1] = (unsigned char)(s->h[i] >> 16);
        out[4 * i + 2] = (unsigned char)(s->h[i] >> 8);
        out[4 * i + 3] = (unsigned char)s->h[i];
    }
}

/* The first SB_KEY_HEX hex digits (128 bits) of a digest, lower case, NUL-terminated. */
static inline void sb_digest_hex(const unsigned char digest[32], char out[SB_KEY_HEX + 1]) {
    static const char hex[] = "0123456789abcdef";
    int i;
    for (i = 0; i < SB_KEY_HEX / 2; i++) {
        out[2 * i] = hex[digest[i] >> 4];
        out[2 * i + 1] = hex[digest[i] & 15];
    }
    out[SB_KEY_HEX] = '\0';
}

/* The name of a preset's cache index entry, and of Nano's override file for it (9.6): the first 32
 * hex digits of the SHA-256 of its canonical path. One function for both. */
static inline void sb_path_name(const char* canonical_path, char out[SB_KEY_HEX + 1]) {
    sb_sha256 s;
    unsigned char d[32];
    sb_sha256_init(&s);
    sb_sha256_update(&s, canonical_path, strlen(canonical_path));
    sb_sha256_final(&s, d);
    sb_digest_hex(d, out);
}

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_SHADE_BUNDLE_H */
