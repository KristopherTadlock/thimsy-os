/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The global shaders' model, shared by Nano on both platforms and by Linux's shader runner
 * (libthimsy-shade, which the plane hook links into games): the types and their aliases, the
 * built-in parameters, how a stored value is parsed and clamped, the option lists, a preset's target
 * and its order of precedence (gs_target_resolve, which thimsy-shaderc calls too), the parameter
 * files of a custom preset and the status values. One copy, so the menu shows what the screen
 * renders on Android and on Linux (OA-72, OA-73; docs/linux/global-shaders.md 6).
 *
 * The rules are the GammaOS base renderengine's, read from GammaOSNextDistribution-14 at
 * 0bc531e2d64698316f28cedc8992ffa0e44f1a76 (frameworks/native/libs/renderengine/skia/
 * SkiaRenderEngine.cpp's dispatch and skia/filters/Gamma*.cpp), the commit Thimsy's patch is built
 * on. Each function names the base code it follows.
 *
 * C11 that also compiles as C++ (Nano includes it): header-only, static inline, no heap, no global
 * state, no Android or Linux headers. The tables live inside the accessor functions so a file that
 * includes this header and uses only part of it gets no unused-variable warning.
 */
#ifndef THIMSY_GLOBAL_SHADER_MODEL_H
#define THIMSY_GLOBAL_SHADER_MODEL_H

#include <float.h>
#include <locale.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GS_KEY_PREFIX "persist.gammaos.shader."
#define GS_UNBOUNDED FLT_MAX

/* ---- Types ------------------------------------------------------------------------------------ */

/* GS_TYPE_OFF is never parsed from the type key: it is the master switch being off. */
typedef enum {
    GS_TYPE_OFF = 0,
    GS_TYPE_CRT_SIMPLE,
    GS_TYPE_LCD3X,
    GS_TYPE_LCD,
    GS_TYPE_BLUR_FILL,
    GS_TYPE_4X3_CROPPED,
    GS_TYPE_8X7_CROPPED,
    GS_TYPE_CUSTOM_VK,
    GS_TYPE_CUSTOM_GL,
    GS_TYPE_CUSTOM_SKSL,
    GS_TYPE_UNKNOWN,
    GS_TYPE_COUNT
} gs_type;

typedef struct {
    gs_type type;
    const char* name;        /* the canonical value of persist.gammaos.shader.type, "" for Off */
    const char* label;       /* the menu's label (English; Nano translates it) */
    const char* aliases[3];  /* other values that select it, NULL-terminated */
    unsigned char is_custom; /* a custom engine: its chain is a compiled preset */
    unsigned char is_crop;   /* Android's surface types (4x3.exclude, 4x3.window) */
    signed char menu_index;  /* its place in the menus' type list, -1 when not offered there */
} gs_type_row;

/* The rows, indexed by gs_type. The aliases are exactly what SkiaRenderEngine.cpp's dispatch sends
 * to each filter: lcd_shader and lcdshader to the LCD shader, blurfill and blur_fill to Blur Fill.
 * "lcd" is not one: the dispatch sends it to CRT Simple, which draws nothing for a type that is not
 * crt-simple, so it is GS_TYPE_UNKNOWN. "custom" is the SkSL engine, which ShaderControl offers and
 * Nano's lists do not. */
static inline const gs_type_row* gs_type_rows(void) {
    static const gs_type_row k[GS_TYPE_COUNT] = {
        {GS_TYPE_OFF, "", "Off", {NULL, NULL, NULL}, 0, 0, 0},
        {GS_TYPE_CRT_SIMPLE, "crt-simple", "CRT", {NULL, NULL, NULL}, 0, 0, 1},
        {GS_TYPE_LCD3X, "lcd3x", "LCD3x", {NULL, NULL, NULL}, 0, 0, 2},
        {GS_TYPE_LCD, "lcd-shader", "LCD", {"lcd_shader", "lcdshader", NULL}, 0, 0, 3},
        {GS_TYPE_BLUR_FILL, "blur-fill", "Blur Fill", {"blurfill", "blur_fill", NULL}, 0, 0, 4},
        {GS_TYPE_4X3_CROPPED, "4x3-cropped", "4:3 Cropped", {NULL, NULL, NULL}, 0, 1, 5},
        {GS_TYPE_8X7_CROPPED, "8x7-cropped", "8:7 Cropped", {NULL, NULL, NULL}, 0, 1, 6},
        {GS_TYPE_CUSTOM_VK, "custom-vk", "Custom (Vulkan)", {NULL, NULL, NULL}, 1, 0, 7},
        {GS_TYPE_CUSTOM_GL, "custom-gl", "Custom (GLSL)", {NULL, NULL, NULL}, 1, 0, 8},
        {GS_TYPE_CUSTOM_SKSL, "custom", "Custom (SkSL)", {NULL, NULL, NULL}, 1, 0, -1},
        {GS_TYPE_UNKNOWN, "", "", {NULL, NULL, NULL}, 0, 0, -1},
    };
    return k;
}

/* The menus' type list (Nano's Global Shaders submenu and the video player's): Off first. */
#define GS_MENU_COUNT 9

static inline gs_type gs_menu_type(int index) {
    const gs_type_row* rows = gs_type_rows();
    int t;
    for (t = 0; t < GS_TYPE_COUNT; t++)
        if (rows[t].menu_index == index && index >= 0) return (gs_type)t;
    return GS_TYPE_UNKNOWN;
}

static inline const gs_type_row* gs_type_row_get(gs_type t) {
    if ((int)t < 0 || t >= GS_TYPE_COUNT) t = GS_TYPE_UNKNOWN;
    return &gs_type_rows()[t];
}

/* The type a stored persist.gammaos.shader.type names. Unset and "" are crt-simple (the dispatch's
 * GetProperty(..., "crt-simple") and its empty check); the aliases fold to their type; anything
 * else is GS_TYPE_UNKNOWN, which draws no shader (the dispatch hands it to CRT Simple, which
 * refuses it, and the fallback blit shows the plain picture). */
static inline gs_type gs_type_parse(const char* text) {
    const gs_type_row* rows = gs_type_rows();
    int t, a;
    if (text == NULL || text[0] == '\0') return GS_TYPE_CRT_SIMPLE;
    for (t = GS_TYPE_CRT_SIMPLE; t < GS_TYPE_UNKNOWN; t++) {
        if (strcmp(text, rows[t].name) == 0) return (gs_type)t;
        for (a = 0; a < 3 && rows[t].aliases[a] != NULL; a++)
            if (strcmp(text, rows[t].aliases[a]) == 0) return (gs_type)t;
    }
    return GS_TYPE_UNKNOWN;
}

/* The canonical name ("crt-simple", ..., "custom"), also the built-in bundle's folder name; "" for
 * Off and unknown. */
static inline const char* gs_type_name(gs_type t) { return gs_type_row_get(t)->name; }
static inline const char* gs_type_label(gs_type t) { return gs_type_row_get(t)->label; }
static inline int gs_type_is_custom(gs_type t) { return gs_type_row_get(t)->is_custom; }
static inline int gs_type_is_crop(gs_type t) { return gs_type_row_get(t)->is_crop; }
/* CRT Simple, LCD3x, LCD or Blur Fill: the types with parameters of their own. */
static inline int gs_type_has_params(gs_type t) {
    return t == GS_TYPE_CRT_SIMPLE || t == GS_TYPE_LCD3X || t == GS_TYPE_LCD || t == GS_TYPE_BLUR_FILL;
}

/* ---- Booleans --------------------------------------------------------------------------------- */

/* A stored boolean as android::base::GetBoolProperty reads it, which every renderengine filter and
 * SurfaceFlinger use for persist.gammaos.shader.enable and the switches: 1, y, yes, on, true are
 * true; 0, n, no, off, false are false; anything else, NULL and "" give def. */
static inline int gs_parse_bool(const char* text, int def) {
    static const char* const kTrue[] = {"1", "y", "yes", "on", "true"};
    static const char* const kFalse[] = {"0", "n", "no", "off", "false"};
    int i;
    if (text == NULL) return def;
    for (i = 0; i < 5; i++) {
        if (strcmp(text, kTrue[i]) == 0) return 1;
        if (strcmp(text, kFalse[i]) == 0) return 0;
    }
    return def;
}

/* The shader that is on: GS_TYPE_OFF unless persist.gammaos.shader.enable is true, else the type. */
static inline gs_type gs_current_type(const char* enable_text, const char* type_text) {
    if (!gs_parse_bool(enable_text, 0)) return GS_TYPE_OFF;
    return gs_type_parse(type_text);
}

/* ---- Numbers ---------------------------------------------------------------------------------- */

/* Not NaN and not infinite, without <math.h>'s macros (they differ between C and C++). On the bits, as
 * NanoJson.h's nonFinite: Nano is built with -ffast-math, under which v == v is always true. */
static inline int gs_finite(float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return ((bits >> 23) & 0xffu) != 0xffu;
}

/* The characters a number strtof reads can hold (decimal and hexadecimal), less the decimal point. */
static inline int gs_float_char_(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == '+' || c == '-' ||
           c == 'x' || c == 'X' || c == 'p' || c == 'P';
}

/* strtof's reading of text, as the filters' atof (CRT Simple, LCD3x, LCD) and strtof (Blur Fill)
 * read it in the C locale: leading space skipped, the longest number prefix taken, the rest
 * ignored. 0 when no number starts the text (or it is not finite); *ok says which.
 * The C locale's reading whatever LC_NUMERIC says (SHADE-CHAIN): Linux's hook reads the sliders and
 * .shader_params inside games, and a game may set a locale whose decimal point is a comma, which
 * strtof follows. Then the leading run of number characters is copied with '.' as the locale's
 * point (a comma in the text still ends the number, as in the C locale), and strtof reads that.
 * Where the point is '.' (Android's bionic always, the C locale) strtof reads the text itself. */
static inline float gs_parse_float(const char* text, int* ok) {
    char buf[96];
    const char* src = text;
    const struct lconv* lc;
    const char* dp;
    char* end = NULL;
    float v;
    *ok = 0;
    if (text == NULL) return 0.0f;
    lc = localeconv();
    dp = lc != NULL && lc->decimal_point != NULL && lc->decimal_point[0] != '\0' ? lc->decimal_point : ".";
    if (strcmp(dp, ".") != 0) {
        const size_t dn = strlen(dp);
        const char* p = text;
        size_t o = 0;
        while (*p == ' ' || (*p >= '\t' && *p <= '\r')) p++; /* strtof's isspace in the C locale */
        for (; *p == '.' || gs_float_char_(*p); p++) {
            const char* piece = *p == '.' ? dp : p;
            const size_t pn = *p == '.' ? dn : 1;
            if (o + pn >= sizeof(buf)) break; /* a longer number is no setting's: its prefix is read */
            memcpy(buf + o, piece, pn);
            o += pn;
        }
        buf[o] = '\0';
        src = buf;
    }
    v = strtof(src, &end);
    if (end == src || !gs_finite(v)) return 0.0f;
    *ok = 1;
    return v;
}

static inline float gs_clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* ---- Built-in parameters ---------------------------------------------------------------------- */

typedef enum { GS_BAD_ZERO = 0, GS_BAD_DEFAULT } gs_bad_text;

#define GS_PARAM(id, ty, suffix, label, uniform, mn, mx, step, def, dec, lo, hi, bad, menu) GS_P_##id,
typedef enum {
#include "GlobalShaderParams.inc"
    GS_PARAM_COUNT
} gs_param_id;
#undef GS_PARAM

typedef struct {
    gs_type type;
    const char* suffix;  /* the key is persist.gammaos.shader.<suffix> */
    const char* label;   /* the Parameters row's label (English) */
    const char* uniform; /* the built-in bundle's uniform for it */
    float min, max, step, def;
    int decimals;
    float lo, hi;        /* the renderengine's clamp */
    gs_bad_text bad;
    int in_menu;
} gs_param_row;

static inline const gs_param_row* gs_param_rows(void) {
#define GS_PARAM(id, ty, suffix, label, uniform, mn, mx, step, def, dec, lo, hi, bad, menu) \
    {ty, suffix, label, uniform, mn, mx, step, def, dec, lo, hi, bad, menu},
    static const gs_param_row k[GS_PARAM_COUNT] = {
#include "GlobalShaderParams.inc"
    };
#undef GS_PARAM
    return k;
}

static inline const gs_param_row* gs_param_row_get(int id) {
    if (id < 0 || id >= GS_PARAM_COUNT) return NULL;
    return &gs_param_rows()[id];
}

/* The first row of type t, with *count set to how many follow it (its rows are contiguous); -1 and
 * 0 for a type with none. */
static inline int gs_param_first(gs_type t, int* count) {
    const gs_param_row* rows = gs_param_rows();
    int i, first = -1, n = 0;
    for (i = 0; i < GS_PARAM_COUNT; i++) {
        if (rows[i].type != t) continue;
        if (first < 0) first = i;
        n++;
    }
    if (count) *count = n;
    return first;
}

/* The value a stored slider key has on screen. Unset and "" give the default (GetProperty's
 * default). Text that starts with no number gives 0 for CRT Simple, LCD3x and LCD (their atof) and
 * the default for Blur Fill (its strtof check); so "abc" and "0,5" give 0 and 0 there. Then the
 * renderengine's clamp for that key. Nano shows this value, so its slider never disagrees with the
 * picture. */
static inline float gs_param_parse(const gs_param_row* r, const char* text) {
    int ok;
    float v;
    if (r == NULL) return 0.0f;
    if (text == NULL || text[0] == '\0') return r->def;
    v = gs_parse_float(text, &ok);
    if (!ok && r->bad == GS_BAD_DEFAULT) v = r->def;
    return gs_clampf(v, r->lo, r->hi);
}

/* Makes the decimal point of a number printf wrote '.': printf follows LC_NUMERIC as strtof does, and
 * the readers of these files take a comma for the end of the number. Returns how many bytes shorter
 * the text became (a locale's point can be more than one byte). */
static inline size_t gs_point_(char* text) {
    const struct lconv* lc = localeconv();
    const char* dp = lc != NULL && lc->decimal_point != NULL ? lc->decimal_point : ".";
    char* at;
    size_t dn;
    if (dp[0] == '\0' || strcmp(dp, ".") == 0 || (at = strstr(text, dp)) == NULL) return 0;
    dn = strlen(dp);
    *at = '.';
    memmove(at + 1, at + dn, strlen(at + dn) + 1);
    return dn - 1;
}

/* The most decimals a value is written with. */
#define GS_DECIMALS_MAX 6

/* The text Nano stores for a value: printf's %.*f with the row's decimals (0 to GS_DECIMALS_MAX), with a
 * '.' in every locale, and "0.00" for a value a hair under 0 (a slider that crosses 0 lands there), not
 * "-0.00", which would count as another value than the preset's own 0. The return is snprintf's. */
static inline int gs_format_value(float v, int decimals, char* out, size_t out_len) {
    int n;
    if (decimals < 0) decimals = 0;
    if (decimals > GS_DECIMALS_MAX) decimals = GS_DECIMALS_MAX;
    n = snprintf(out, out_len, "%.*f", decimals, (double)v);
    if (n < 0 || out == NULL || (size_t)n >= out_len) return n;
    n -= (int)gs_point_(out);
    if (out[0] == '-' && strspn(out + 1, "0.") == strlen(out + 1)) {
        memmove(out, out + 1, strlen(out));
        n--;
    }
    return n;
}

/* ---- Switches --------------------------------------------------------------------------------- */

/* The boolean keys a built-in reads (GetBoolProperty, default false), none in the Quick Menu:
 * half_res (the Settings tree) and shader.fast, which strips CRT Simple's cosmetics. */
typedef struct {
    gs_type type;
    const char* suffix;
    const char* uniform;
} gs_switch_row;

#define GS_SWITCH_COUNT 4

static inline const gs_switch_row* gs_switch_rows(void) {
    static const gs_switch_row k[GS_SWITCH_COUNT] = {
        {GS_TYPE_CRT_SIMPLE, "crt-simple.half_res", "uHalfRes"},
        {GS_TYPE_CRT_SIMPLE, "fast", "uFast"},
        {GS_TYPE_LCD3X, "lcd3x.half_res", "uHalfRes"},
        {GS_TYPE_LCD, "lcd.half_res", "uHalfRes"},
    };
    return k;
}

/* ---- Option lists ----------------------------------------------------------------------------- */

typedef struct {
    const char* value; /* what is stored */
    const char* label; /* the chooser's label (English) */
} gs_option;

/* persist.gammaos.shader.custom.res_scale as the menus offer it. */
static inline const gs_option* gs_res_scale_options(int* count) {
    static const gs_option k[] = {{"auto", "Auto"}, {"full", "Full"}, {"1/2", "1/2"}, {"1/3", "1/3"},
                                  {"1/4", "1/4"},   {"1/6", "1/6"},   {"1/8", "1/8"}};
    *count = (int)(sizeof(k) / sizeof(k[0]));
    return k;
}

/* persist.gammaos.shader.custom.scanline_density. */
static inline const gs_option* gs_scanline_density_options(int* count) {
    static const gs_option k[] = {{"auto", "Auto"}, {"fine", "Fine"}, {"coarse", "Coarse"}, {"off", "Off"}};
    *count = (int)(sizeof(k) / sizeof(k[0]));
    return k;
}

/* persist.gammaos.shader.blurfill.orientation. */
static inline const gs_option* gs_blur_orientation_options(int* count) {
    static const gs_option k[] = {{"auto", "Auto"}, {"vertical", "Vertical"}, {"horizontal", "Horizontal"}};
    *count = (int)(sizeof(k) / sizeof(k[0]));
    return k;
}

/* The three keys nano-144 added (W34-2): class M in tools/nano-tree/prefs.json, ini
 * device.*.shader.<suffix>, the same values on both builds (global-shaders.md 6.1). The first option
 * of each list is its default. */

/* persist.gammaos.shader.crop.reconstruct: Sharpen Pixels, under 4:3 and 8:7 Cropped. Off scales
 * the picture smoothly; on finds the game's own pixels and keeps each one sharp (OA-78: off by
 * default). */
static inline const gs_option* gs_reconstruct_options(int* count) {
    static const gs_option k[] = {{"off", "Off"}, {"on", "On"}};
    *count = (int)(sizeof(k) / sizeof(k[0]));
    return k;
}

/* persist.gammaos.shader.custom.target: Apply To, for a custom preset. "" is the preset's own choice
 * (its thimsy_target key or #pragma, else Just Games); surface runs it on the game's own pixels,
 * composition over the whole screen. */
static inline const gs_option* gs_custom_target_options(int* count) {
    static const gs_option k[] = {{"", "Preset's Choice"}, {"surface", "Just Games"}, {"composition", "Whole Screen"}};
    *count = (int)(sizeof(k) / sizeof(k[0]));
    return k;
}

/* persist.gammaos.shader.custom.crop: Shape, for a custom preset on the game's own pixels. none keeps
 * the picture where the emulator put it; 4x3 and 8x7 stretch and crop it as 4:3 and 8:7 Cropped do. */
static inline const gs_option* gs_custom_crop_options(int* count) {
    static const gs_option k[] = {{"none", "As Shown"}, {"4x3", "4:3 Cropped"}, {"8x7", "8:7 Cropped"}};
    *count = (int)(sizeof(k) / sizeof(k[0]));
    return k;
}

/* How the three keys are read, as Android's SurfaceFlinger reads them (ThimsySurfaceScaler.cpp,
 * ThimsySurfaceFilter.h and ThimsyShaderTarget.h in patches/thimsy's frameworks-native part). Linux's
 * libthimsy-shade reads them through these (W37-shade); nothing on Android calls them yet. */

/* crop.reconstruct: "on", and the old default "auto", turn Sharpen Pixels on; anything else, unset
 * included, is off. */
static inline int gs_reconstruct_parse(const char* text) {
    return text != NULL && (strcmp(text, "on") == 0 || strcmp(text, "auto") == 0);
}

/* crop.border: whether the pixel grid is read from the border ring an emulator's Thimsy shader draws, where
 * there is one (BorderGrid.h). "off" alone turns it off, and the picture's own grid is then always
 * detected; anything else, unset included, is on. A developer's switch with no row in Nano. */
static inline int gs_border_parse(const char* text) { return text == NULL || strcmp(text, "off") != 0; }

/* custom.target: Apply To. "surface" and "composition" in any case, with or without quotes
 * (Android's parseTarget); anything else, unset included, is the preset's own choice. */
typedef enum { GS_TARGET_PRESET = 0, GS_TARGET_SURFACE, GS_TARGET_COMPOSITION } gs_target_choice;

static inline int gs_word_is_(const char* text, size_t n, const char* word) {
    size_t i;
    if (strlen(word) != n) return 0;
    for (i = 0; i < n; i++) {
        char c = text[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != word[i]) return 0;
    }
    return 1;
}

static inline gs_target_choice gs_custom_target_parse(const char* text) {
    size_t n;
    if (text == NULL) return GS_TARGET_PRESET;
    while (*text == ' ' || *text == '\t') text++;
    n = strlen(text);
    while (n > 0 && (text[n - 1] == ' ' || text[n - 1] == '\t')) n--;
    if (n >= 2 && (text[0] == '"' || text[0] == '\'') && text[n - 1] == text[0]) {
        text++;
        n -= 2;
    }
    if (gs_word_is_(text, n, "surface")) return GS_TARGET_SURFACE;
    if (gs_word_is_(text, n, "composition")) return GS_TARGET_COMPOSITION;
    return GS_TARGET_PRESET;
}

/* ---- The preset's target (slang-global-shaders.md 3.6) ----------------------------------------- */

/* Where an effective target came from, in the order of 3.6 read backwards: the default (surface),
 * the source's #pragma thimsy_target, the preset key thimsy_target, the Apply To row. The bundle's
 * target-from and .shader_target never say menu: the menu's choice is applied at run time only. */
typedef enum { GS_ORIGIN_DEFAULT = 0, GS_ORIGIN_PRAGMA, GS_ORIGIN_PRESET, GS_ORIGIN_MENU } gs_target_origin;

/* A resolved target: always GS_TARGET_SURFACE or GS_TARGET_COMPOSITION, never GS_TARGET_PRESET. */
typedef struct {
    gs_target_choice target;
    gs_target_origin origin;
} gs_target_resolved;

/* "surface" or "composition"; "" for GS_TARGET_PRESET (no choice). The bundle's target line, the
 * published sys.thimsy.shader.bundle value and sys.gammaos.shader.custom.target_now use these. */
static inline const char* gs_target_name(gs_target_choice t) {
    switch (t) {
        case GS_TARGET_SURFACE: return "surface";
        case GS_TARGET_COMPOSITION: return "composition";
        case GS_TARGET_PRESET:
        default: return "";
    }
}

/* The strict reading the compiler and the bundle use (3.1: case-sensitive ASCII, no quotes):
 * exactly "surface" or "composition" in text[0..n). 1 with *out set, else 0. The Apply To property
 * keeps its lenient reader, gs_custom_target_parse, as Android reads it. */
static inline int gs_target_parse_strict(const char* text, size_t n, gs_target_choice* out) {
    if (text == NULL) return 0;
    if (n == 7 && memcmp(text, "surface", 7) == 0) {
        *out = GS_TARGET_SURFACE;
        return 1;
    }
    if (n == 11 && memcmp(text, "composition", 11) == 0) {
        *out = GS_TARGET_COMPOSITION;
        return 1;
    }
    return 0;
}

static inline const char* gs_target_origin_name(gs_target_origin o) {
    switch (o) {
        case GS_ORIGIN_PRAGMA: return "pragma";
        case GS_ORIGIN_PRESET: return "preset";
        case GS_ORIGIN_MENU: return "menu";
        case GS_ORIGIN_DEFAULT:
        default: return "default";
    }
}

/* "default", "pragma", "preset" or "menu" exactly in text[0..n). 1 with *out set, else 0. */
static inline int gs_target_origin_parse(const char* text, size_t n, gs_target_origin* out) {
    static const gs_target_origin k[4] = {GS_ORIGIN_DEFAULT, GS_ORIGIN_PRAGMA, GS_ORIGIN_PRESET, GS_ORIGIN_MENU};
    int i;
    if (text == NULL) return 0;
    for (i = 0; i < 4; i++) {
        const char* name = gs_target_origin_name(k[i]);
        if (strlen(name) == n && memcmp(text, name, n) == 0) {
            *out = k[i];
            return 1;
        }
    }
    return 0;
}

/* OA-74's order of precedence (3.6), written once: the menu's choice, then the preset key
 * thimsy_target, then the source's #pragma thimsy_target, then surface. Each input is
 * GS_TARGET_PRESET when it is not set. thimsy-shaderc calls it with no menu value and writes the
 * result as the bundle's own target; Nano calls it with the menu value and the bundle's own target
 * in the slot its origin names (gs_target_resolve_own). */
static inline gs_target_resolved gs_target_resolve(gs_target_choice menu, gs_target_choice preset_key,
                                                   gs_target_choice pragma) {
    gs_target_resolved r;
    if (menu == GS_TARGET_SURFACE || menu == GS_TARGET_COMPOSITION) {
        r.target = menu;
        r.origin = GS_ORIGIN_MENU;
    } else if (preset_key == GS_TARGET_SURFACE || preset_key == GS_TARGET_COMPOSITION) {
        r.target = preset_key;
        r.origin = GS_ORIGIN_PRESET;
    } else if (pragma == GS_TARGET_SURFACE || pragma == GS_TARGET_COMPOSITION) {
        r.target = pragma;
        r.origin = GS_ORIGIN_PRAGMA;
    } else {
        r.target = GS_TARGET_SURFACE;
        r.origin = GS_ORIGIN_DEFAULT;
    }
    return r;
}

/* The effective target from the menu's choice and a bundle's own target (its target and
 * target-from lines, or .shader_target): the own target goes into the slot its origin names, so
 * the order is still gs_target_resolve's. */
static inline gs_target_resolved gs_target_resolve_own(gs_target_choice menu, gs_target_resolved own) {
    gs_target_choice key = GS_TARGET_PRESET, pragma = GS_TARGET_PRESET;
    if (own.origin == GS_ORIGIN_PRESET) key = own.target;
    if (own.origin == GS_ORIGIN_PRAGMA) pragma = own.target;
    return gs_target_resolve(menu, key, pragma);
}

/* GammaShader/.shader_target (slang-global-shaders.md 9.1, 4.11): one line, "<target> <origin>",
 * the preset's own target (orders 2 to 4 of 3.6), written by thimsy-shaderc before it compiles. */
#define GS_TARGET_FILE ".shader_target"

/* The file's text, with its newline. Returns snprintf's value. */
static inline int gs_shader_target_format(gs_target_resolved r, char* out, size_t out_len) {
    return snprintf(out, out_len, "%s %s\n", gs_target_name(r.target), gs_target_origin_name(r.origin));
}

/* Reads the first line of text[0..len): a strict target, one space, a strict origin other than
 * menu (the default's is always surface), then the end of the line (a trailing \r is allowed). 1 with
 * *out set, else 0, so a damaged or foreign file reads as "not known yet" and never as a target. */
static inline int gs_shader_target_parse(const char* text, size_t len, gs_target_resolved* out) {
    size_t end = 0, sp;
    gs_target_resolved r;
    if (text == NULL) return 0;
    while (end < len && text[end] != '\n') end++;
    if (end > 0 && text[end - 1] == '\r') end--;
    for (sp = 0; sp < end && text[sp] != ' '; sp++) {
    }
    if (sp == end) return 0;
    if (!gs_target_parse_strict(text, sp, &r.target)) return 0;
    if (!gs_target_origin_parse(text + sp + 1, end - sp - 1, &r.origin) || r.origin == GS_ORIGIN_MENU) return 0;
    if (r.origin == GS_ORIGIN_DEFAULT && r.target != GS_TARGET_SURFACE) return 0;
    *out = r;
    return 1;
}

/* custom.crop: Shape. "4x3" and "8x7" exactly; anything else, unset included, is none (As Shown). */
typedef enum { GS_SHAPE_NONE = 0, GS_SHAPE_4X3, GS_SHAPE_8X7 } gs_shape;

static inline gs_shape gs_custom_crop_parse(const char* text) {
    if (text != NULL && strcmp(text, "4x3") == 0) return GS_SHAPE_4X3;
    if (text != NULL && strcmp(text, "8x7") == 0) return GS_SHAPE_8X7;
    return GS_SHAPE_NONE;
}

typedef enum { GS_ORIENT_AUTO = 0, GS_ORIENT_VERTICAL = 1, GS_ORIENT_HORIZONTAL = 2 } gs_orientation;

/* GammaBlurFill.cpp: vertical, pillar and v force the left and right bands (pillarbox); horizontal,
 * letterbox and h the top and bottom bands (letterbox); anything else, unset included, is auto. */
static inline gs_orientation gs_blur_orientation_parse(const char* text) {
    if (text == NULL) return GS_ORIENT_AUTO;
    if (!strcmp(text, "vertical") || !strcmp(text, "pillar") || !strcmp(text, "v")) return GS_ORIENT_VERTICAL;
    if (!strcmp(text, "horizontal") || !strcmp(text, "letterbox") || !strcmp(text, "h")) return GS_ORIENT_HORIZONTAL;
    return GS_ORIENT_AUTO;
}

/* GammaGLSLShaderChain.cpp parseResScale: the base resolution as a fraction of the output.
 * *is_auto is set for unset, "" and "auto" (the chain then picks per preset); "full" and anything
 * not listed give 1. */
static inline float gs_res_scale_parse(const char* text, int* is_auto) {
    *is_auto = text == NULL || text[0] == '\0' || strcmp(text, "auto") == 0;
    if (*is_auto) return 1.0f;
    if (!strcmp(text, "3/4") || !strcmp(text, "0.75")) return 0.75f;
    if (!strcmp(text, "1/2") || !strcmp(text, "0.5") || !strcmp(text, "0.50")) return 0.5f;
    if (!strcmp(text, "1/3") || !strcmp(text, "0.33")) return 1.0f / 3.0f;
    if (!strcmp(text, "1/4") || !strcmp(text, "0.25")) return 0.25f;
    if (!strcmp(text, "1/5") || !strcmp(text, "0.2")) return 0.2f;
    if (!strcmp(text, "1/6")) return 1.0f / 6.0f;
    if (!strcmp(text, "1/8") || !strcmp(text, "0.125")) return 0.125f;
    return 1.0f;
}

/* GammaGLSLShaderChain.cpp computeEffectHeight: the source height a low-resolution preset is told,
 * so its scanlines keep a fixed period in output pixels (4.5 fine, 8 coarse, 6 otherwise), held to
 * 64..384 lines; 0 for "off" (no decouple). */
static inline int gs_effect_height(const char* density, int out_h) {
    float period = 6.0f;
    int h;
    if (density != NULL && strcmp(density, "off") == 0) return 0;
    if (density != NULL && strcmp(density, "fine") == 0) period = 4.5f;
    if (density != NULL && strcmp(density, "coarse") == 0) period = 8.0f;
    h = (int)((float)out_h / period + 0.5f);
    return h < 64 ? 64 : (h > 384 ? 384 : h);
}

/* ---- Status ----------------------------------------------------------------------------------- */

/* sys.gammaos.shader.status, and sys.thimsy.shader.compile while it is not ok (slang-global-shaders.md
 * 10). GS_STATUS_OTHER is any other text, which Nano still flags. The values after GS_STATUS_OTHER
 * came with thimsy-shaderc (SHADERC); they are appended so the older values keep their numbers.
 *   GS_STATUS_COMPILING        "compiling": the launcher, while thimsy-shaderc runs
 *   GS_STATUS_UNSUPPORTED      "unsupported": the runner, with no variant for its context, no route
 *                              for a Vulkan RenderEngine or an unknown bundle format
 *   GS_STATUS_NO_FLOAT_BUFFERS "no_float_buffers": the runner, for a preset on Just Games on a GPU
 *                              whose RGBA16F targets do not render (W37-shade-3). The preset runs,
 *                              on the game's own pixels: the pixel grid cannot be detected there.
 *                              Not a failure (gs_status_is_failure). */
typedef enum {
    GS_STATUS_OK = 0,
    GS_STATUS_PASSES,
    GS_STATUS_PARSE_FAIL,
    GS_STATUS_COMPILE_FAIL,
    GS_STATUS_OTHER,
    GS_STATUS_COMPILING,
    GS_STATUS_UNSUPPORTED,
    GS_STATUS_NO_FLOAT_BUFFERS
} gs_status;

/* "ok", "passes:<n>" (or "passes:<n>/<max>" as the GL chain writes it, when max > 0), "parse_fail",
 * "compile_fail", "compiling", "unsupported", "no_float_buffers". Returns snprintf's value;
 * GS_STATUS_OTHER writes "". */
static inline int gs_status_format(gs_status s, int passes, int max, char* out, size_t out_len) {
    switch (s) {
        case GS_STATUS_OK: return snprintf(out, out_len, "ok");
        case GS_STATUS_PASSES:
            return max > 0 ? snprintf(out, out_len, "passes:%d/%d", passes, max)
                           : snprintf(out, out_len, "passes:%d", passes);
        case GS_STATUS_PARSE_FAIL: return snprintf(out, out_len, "parse_fail");
        case GS_STATUS_COMPILE_FAIL: return snprintf(out, out_len, "compile_fail");
        case GS_STATUS_COMPILING: return snprintf(out, out_len, "compiling");
        case GS_STATUS_UNSUPPORTED: return snprintf(out, out_len, "unsupported");
        case GS_STATUS_NO_FLOAT_BUFFERS: return snprintf(out, out_len, "no_float_buffers");
        case GS_STATUS_OTHER:
        default: return snprintf(out, out_len, "%s", "");
    }
}

/* Unset, "" and "ok" are GS_STATUS_OK (Nano's property_get default is "ok"). */
static inline gs_status gs_status_parse(const char* text) {
    if (text == NULL || text[0] == '\0' || strcmp(text, "ok") == 0) return GS_STATUS_OK;
    if (strncmp(text, "passes:", 7) == 0) return GS_STATUS_PASSES;
    if (strcmp(text, "parse_fail") == 0) return GS_STATUS_PARSE_FAIL;
    if (strcmp(text, "compile_fail") == 0) return GS_STATUS_COMPILE_FAIL;
    if (strcmp(text, "compiling") == 0) return GS_STATUS_COMPILING;
    if (strcmp(text, "unsupported") == 0) return GS_STATUS_UNSUPPORTED;
    if (strcmp(text, "no_float_buffers") == 0) return GS_STATUS_NO_FLOAT_BUFFERS;
    return GS_STATUS_OTHER;
}

/* What the Custom Shader row says after the preset's name (English; Nano translates it); NULL for
 * GS_STATUS_OK. */
static inline const char* gs_status_reason(gs_status s) {
    switch (s) {
        case GS_STATUS_OK: return NULL;
        case GS_STATUS_PASSES: return "Incompatible (too many passes)";
        case GS_STATUS_PARSE_FAIL: return "Incompatible (invalid preset)";
        case GS_STATUS_COMPILE_FAIL: return "Incompatible (unsupported)";
        case GS_STATUS_COMPILING: return "Preparing...";
        case GS_STATUS_UNSUPPORTED: return "Incompatible (this device)";
        case GS_STATUS_NO_FLOAT_BUFFERS: return "Native pixels not available on this GPU";
        case GS_STATUS_OTHER:
        default: return "Incompatible";
    }
}

/* Whether the preset does not run: every value but ok, compiling and no_float_buffers. */
static inline int gs_status_is_failure(gs_status s) {
    return !(s == GS_STATUS_OK || s == GS_STATUS_COMPILING || s == GS_STATUS_NO_FLOAT_BUFFERS);
}

/* ---- A custom preset's parameter files (GammaShader/) ----------------------------------------- */

#define GS_PARAM_META_FILE ".shader_param_meta"
#define GS_PARAM_VALUES_FILE ".shader_params"
/* Whose values .shader_params holds: the canonical preset path and a newline, written beside it
 * by whoever writes the values (the menu, the launch policy). The one-time migration (9.6) may
 * take .shader_params to be the current preset's only when this file is absent (from before it
 * existed) or names that preset; a preset changed by any other route (the Settings tree's row, a
 * restored backup) then gets its own saved values or none, never the previous preset's. */
#define GS_PARAM_VALUES_PRESET_FILE ".shader_params.preset"
#define GS_PARAM_ID_MAX 128
#define GS_PARAM_DESC_MAX 256

/* One line of .shader_param_meta: id|desc|initial|min|max|step, as the custom chains write it from
 * a preset's #pragma parameter lines (the last field takes the rest of the line). */
typedef struct {
    char id[GS_PARAM_ID_MAX];
    char desc[GS_PARAM_DESC_MAX];
    float initial, min, max, step;
    int decimals;
} gs_param_meta;

static inline size_t gs_copy_field_(char* dst, size_t cap, const char* src, size_t n) {
    if (cap == 0) return 0;
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
    return n;
}

/* A number of a preset's row: 0 for text, "nan" and "inf" (told by their letters: -ffast-math folds a NaN
 * check away), and within +-1e9. */
static inline float gs_param_number_(const char* text) {
    const char* p = text;
    int ok;
    while (*p == ' ' || (*p >= '\t' && *p <= '\r')) p++;
    if (*p == '+' || *p == '-') p++;
    if (*p != '.' && !(*p >= '0' && *p <= '9')) return 0.0f;
    return gs_clampf(gs_parse_float(text, &ok), -1e9f, 1e9f);
}

/* The decimals v needs to be written as itself, from least up: 2 for 0.25, 3 for 0.031. A value no
 * short decimal says (pi, 1/3) stops at 4, or later while 4 would lose more than a hundredth of it.
 * v is within +-1e9 (gs_param_number_), so the product fits. */
static inline int gs_decimals_(float v, int least) {
    const double a = v < 0.0f ? -(double)v : (double)v;
    double scale = 1.0;
    int d;
    for (d = 0; d < least; d++) scale *= 10.0;
    for (; d < GS_DECIMALS_MAX; d++, scale *= 10.0) {
        const double shown = (double)(long long)(a * scale + 0.5) / scale;
        const double off = shown < a ? a - shown : shown - a;
        if (off <= a * (d < 4 ? 5e-7 : 0.01)) break;
    }
    return d;
}

/* Parses one line (len bytes, no newline needed; a trailing \r is ignored). 0 for an empty line,
 * one with fewer than six fields, or an id that is empty or too long to hold (cut short it could name
 * another parameter). Numbers are strtof's (gs_param_number_). A step that is not above 0
 * becomes (max - min) / 100, then 0.01 if that is not above 0 either, and one under a ten-thousandth of
 * the range becomes that. The decimals are at least the step's size (0 from 1, 1 from 0.1, 2 from
 * 0.01, else 3), and as many as the step, the range's ends and the initial value need to be written as
 * themselves: every value the slider can reach is a sum of those, and all of a preset's values are
 * written when one of them moves. With the step's size alone a step of 0.25 was saved as 0.2. */
static inline int gs_param_meta_parse(const char* line, size_t len, gs_param_meta* out) {
    const char* f[6] = {NULL, NULL, NULL, NULL, NULL, NULL};
    size_t flen[6] = {0, 0, 0, 0, 0, 0};
    size_t pos = 0, start = 0;
    int n = 0;
    char num[64];
    if (len > 0 && line[len - 1] == '\r') len--;
    if (len == 0) return 0;
    while (n < 6) {
        if (n == 5) {
            f[n] = line + start;
            flen[n] = len - start;
            n++;
            break;
        }
        while (pos < len && line[pos] != '|') pos++;
        if (pos >= len) break;
        f[n] = line + start;
        flen[n] = pos - start;
        n++;
        pos++;
        start = pos;
    }
    if (n < 6 || flen[0] == 0 || flen[0] >= sizeof(out->id)) return 0;
    gs_copy_field_(out->id, sizeof(out->id), f[0], flen[0]);
    gs_copy_field_(out->desc, sizeof(out->desc), f[1], flen[1]);
    gs_copy_field_(num, sizeof(num), f[2], flen[2]);
    out->initial = gs_param_number_(num);
    gs_copy_field_(num, sizeof(num), f[3], flen[3]);
    out->min = gs_param_number_(num);
    gs_copy_field_(num, sizeof(num), f[4], flen[4]);
    out->max = gs_param_number_(num);
    gs_copy_field_(num, sizeof(num), f[5], flen[5]);
    out->step = gs_param_number_(num);
    if (out->step <= 0.0f) out->step = (out->max - out->min) / 100.0f;
    if (out->step <= 0.0f) out->step = 0.01f;
    if (out->step < (out->max - out->min) / 10000.0f) out->step = (out->max - out->min) / 10000.0f;
    out->decimals = out->step >= 1.0f ? 0 : (out->step >= 0.1f ? 1 : (out->step >= 0.01f ? 2 : 3));
    out->decimals = gs_decimals_(out->step, out->decimals);
    out->decimals = gs_decimals_(out->min, out->decimals);
    out->decimals = gs_decimals_(out->max, out->decimals);
    out->decimals = gs_decimals_(out->initial, out->decimals);
    return 1;
}

/* One id=value line of .shader_params for Nano to write: the value with the row's decimals and a
 * newline. Returns snprintf's value. */
static inline int gs_param_values_line(const char* id, float value, int decimals, char* out, size_t out_len) {
    char num[48];
    gs_format_value(value, decimals, num, sizeof(num));
    return snprintf(out, out_len, "%s=%s\n", id, num);
}

/* Reads the next id=value line of .shader_params from text[*pos..len), as the custom chains read
 * it (GammaGLSLShaderChain.cpp): spaces trimmed around the line, the id and the value, empty lines
 * and lines starting with '#' or without '=' skipped, and those whose id is empty or longer than id
 * holds (cut short it could name another parameter), the value strtof's (0 for text) and never
 * clamped: the chains use what the file says. Returns 1 with id and *value set, 0 at the end. */
static inline int gs_param_values_next(const char* text, size_t len, size_t* pos, char* id, size_t id_len,
                                       float* value) {
    while (*pos < len) {
        size_t s = *pos, e = *pos, eq, ks, ke, vs, ve;
        char num[64];
        int ok;
        while (e < len && text[e] != '\n') e++;
        *pos = e < len ? e + 1 : e;
        while (s < e && (text[s] == ' ' || text[s] == '\t' || text[s] == '\r')) s++;
        while (e > s && (text[e - 1] == ' ' || text[e - 1] == '\t' || text[e - 1] == '\r')) e--;
        if (s == e || text[s] == '#') continue;
        for (eq = s; eq < e && text[eq] != '='; eq++) {
        }
        if (eq == e) continue;
        ks = s;
        ke = eq;
        while (ke > ks && (text[ke - 1] == ' ' || text[ke - 1] == '\t')) ke--;
        if (ke == ks || ke - ks >= id_len) continue;
        vs = eq + 1;
        ve = e;
        while (vs < ve && (text[vs] == ' ' || text[vs] == '\t')) vs++;
        gs_copy_field_(id, id_len, text + ks, ke - ks);
        gs_copy_field_(num, sizeof(num), text + vs, ve - vs);
        *value = gs_parse_float(num, &ok);
        return 1;
    }
    return 0;
}

/* ---- A custom preset's saved values: GammaShader/.params/<name>.ovr (9.6) --------------------- */

/* The per-preset override file, written and read by Nano only (the launch policy reads it before
 * it publishes a bundle, and migrates .shader_params into it once): the values the user set for
 * one preset, so they return when the preset is picked again and survive a cache rebuild. <name>
 * is the first 32 hex digits of the sha256 of the preset's canonical path, sb_path_name in
 * ShadeBundle.h, the cache index's name too. The format, one item per line:
 *
 *   thimsy-overrides 1
 *   preset /data/media/0/GammaShader/crt/crt-geom.slangp
 *   param CURVATURE 0.50
 *
 * Only values that differ from the preset's own are written, compared as text at the meta's
 * decimals, so float noise never writes a line; when nothing is left to save the file is deleted
 * (gs_override_format returns 0 and the caller deletes it). There is no target line: the target is
 * persist.gammaos.shader.custom.target, and a target line in an older file is an unknown line,
 * skipped like any other, so a later version can add items. The file sits in shared storage other
 * apps can write, so the reader is strict: a first line that is not the header, a preset line
 * that does not name this preset (a copied file, a hash collision), a second preset line, a NUL
 * byte or a malformed param line make the whole file count as no overrides, never a part of it.
 * A parameter the preset no longer declares is ignored on read and dropped at the next write. */
#define GS_OVERRIDE_DIR ".params"
#define GS_OVERRIDE_EXT ".ovr"
#define GS_OVERRIDE_HEADER "thimsy-overrides 1"

/* ---- A custom preset whose path is too long for its setting ----------------------------------- */

/* persist.gammaos.shader.custom.preset holds the preset's path, and a property at most 91 bytes. A
 * longer path is the one line of GammaShader/.params/<name>.path (<name> as the override file's, made
 * from that line), and the setting holds that file's path. Any other value is the preset's path itself,
 * as every value stored before this was: a preset ends in .glslp or .slangp. */
#define GS_PRESET_PATH_EXT ".path"

/* Whether a value of the setting names such a file. */
static inline int gs_preset_value_is_file(const char* value) {
    static const char kDir[] = "/" GS_OVERRIDE_DIR "/";
    const size_t dir = sizeof(kDir) - 1, name = 32, ext = sizeof(GS_PRESET_PATH_EXT) - 1;
    const size_t n = value ? strlen(value) : 0;
    const char* p;
    size_t i;
    if (n < dir + name + ext || value[0] != '/') return 0;
    p = value + n - (dir + name + ext);
    if (memcmp(p, kDir, dir) != 0 || strcmp(p + dir + name, GS_PRESET_PATH_EXT) != 0) return 0;
    for (i = 0; i < name; i++) {
        const char c = p[dir + i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

/* One parameter of the preset that is on, as the override file sees it: the meta's id, initial
 * value and decimals, and the current value (the initial until an override or a slider sets it). */
typedef struct {
    char id[GS_PARAM_ID_MAX];
    float initial;
    float value;
    int decimals;
} gs_override_entry;

/* A parameter id a param line can hold: the identifier #pragma parameter declares (a letter or
 * '_', then letters, digits and '_'), so no id can break the line it is written on, start a
 * comment in .shader_params, or carry a '=' into it. */
static inline int gs_override_id_ok_(const char* id, size_t n) {
    size_t i;
    if (n == 0 || n >= GS_PARAM_ID_MAX) return 0;
    if (!((id[0] >= 'A' && id[0] <= 'Z') || (id[0] >= 'a' && id[0] <= 'z') || id[0] == '_')) return 0;
    for (i = 1; i < n; i++)
        if (!((id[i] >= 'A' && id[i] <= 'Z') || (id[i] >= 'a' && id[i] <= 'z') ||
              (id[i] >= '0' && id[i] <= '9') || id[i] == '_'))
            return 0;
    return 1;
}

/* An entry the writer can write: an id a param line can hold (read within its field, never
 * past it) and a finite value. */
static inline int gs_override_entry_ok_(const gs_override_entry* e) {
    size_t n = 0;
    while (n < sizeof(e->id) && e->id[n] != '\0') n++;
    return gs_override_id_ok_(e->id, n) && gs_finite(e->value);
}

/* Whether two entries name the same id, read within their fields. */
static inline int gs_override_same_id_(const gs_override_entry* a, const gs_override_entry* b) {
    size_t i = 0;
    while (i < sizeof(a->id) && a->id[i] != '\0' && a->id[i] == b->id[i]) i++;
    return i < sizeof(a->id) && a->id[i] == '\0' && b->id[i] == '\0';
}

/* Whether value is saved for a parameter whose own value is initial: their texts at the meta's
 * decimals differ. */
static inline int gs_override_differs(float value, float initial, int decimals) {
    char a[48], b[48];
    if (value == initial) return 0; /* -0.0 is the preset's own 0.0, not a saved "-0.00" */
    gs_format_value(value, decimals, a, sizeof(a));
    gs_format_value(initial, decimals, b, sizeof(b));
    return strcmp(a, b) != 0;
}

/* Whether entries[i] gets a param line: one that can be written, not at the preset's own value, and the
 * last with its id. For a repeated id (a meta with the parameter twice) the last entry is the value, as
 * a reader applying the lines in order would leave it. */
static inline int gs_override_written_(const gs_override_entry* entries, int n, int i) {
    const gs_override_entry* e = &entries[i];
    int j;
    if (!gs_override_entry_ok_(e) || !gs_override_differs(e->value, e->initial, e->decimals)) return 0;
    for (j = i + 1; j < n; j++)
        if (gs_override_same_id_(&entries[j], e)) return 0;
    return 1;
}

/* The override file's text for entries[0..n) and the preset at canonical_preset, with a param
 * line only for a value that differs from the preset's own (and is finite, with an id a param
 * line can hold). Returns the bytes the text needs, without the NUL, snprintf's way (out may be
 * NULL when out_len is 0, to size it); 0 when nothing differs, so the caller deletes the file
 * instead, and for a preset path a preset line cannot hold (empty, or with a newline). */
static inline int gs_override_format(const gs_override_entry* entries, int n, const char* canonical_preset,
                                     char* out, size_t out_len) {
    int need = 0, i;
    if (entries == NULL || n <= 0 || canonical_preset == NULL || canonical_preset[0] == '\0' ||
        strchr(canonical_preset, '\n') != NULL || strchr(canonical_preset, '\r') != NULL)
        return 0;
    for (i = 0; i < n; i++)
        if (gs_override_written_(entries, n, i)) break;
    if (i == n) return 0;
#define GS_OVR_ADD(...)                                                                                                \
    do {                                                                                                               \
        const int wrote_ = snprintf(out != NULL && (size_t)need < out_len ? out + need : NULL,                         \
                                    out != NULL && (size_t)need < out_len ? out_len - (size_t)need : 0, __VA_ARGS__);  \
        if (wrote_ > 0) need += wrote_;                                                                                \
    } while (0)
    GS_OVR_ADD("%s\npreset %s\n", GS_OVERRIDE_HEADER, canonical_preset);
    for (i = 0; i < n; i++) {
        const gs_override_entry* e = &entries[i];
        char num[48];
        if (!gs_override_written_(entries, n, i)) continue;
        gs_format_value(e->value, e->decimals, num, sizeof(num));
        GS_OVR_ADD("param %s %s\n", e->id, num);
    }
#undef GS_OVR_ADD
    return need;
}

/* The next line of text[*pos..len), without its newline or a trailing \r: 1 with the line's start
 * and length, 0 at the end. A last line with no newline counts. */
static inline int gs_override_line_(const char* text, size_t len, size_t* pos, size_t* start, size_t* line_len) {
    size_t e;
    if (*pos >= len) return 0;
    *start = *pos;
    e = *pos;
    while (e < len && text[e] != '\n') e++;
    *pos = e < len ? e + 1 : e;
    if (e > *start && text[e - 1] == '\r') e--;
    *line_len = e - *start;
    return 1;
}

/* A param line's value token, strictly: a decimal number and nothing else (the writer's %.*f, a
 * hand edit's exponent allowed), finite. 1 with *value set, else 0. */
static inline int gs_override_number_(const char* text, size_t n, float* value) {
    size_t i = 0;
    int digits = 0, ok;
    char num[64];
    if (n == 0 || n >= sizeof(num)) return 0;
    if (text[i] == '+' || text[i] == '-') i++;
    while (i < n && text[i] >= '0' && text[i] <= '9') {
        i++;
        digits++;
    }
    if (i < n && text[i] == '.') {
        i++;
        while (i < n && text[i] >= '0' && text[i] <= '9') {
            i++;
            digits++;
        }
    }
    if (digits == 0) return 0;
    if (i < n && (text[i] == 'e' || text[i] == 'E')) {
        int exp_digits = 0;
        i++;
        if (i < n && (text[i] == '+' || text[i] == '-')) i++;
        while (i < n && text[i] >= '0' && text[i] <= '9') {
            i++;
            exp_digits++;
        }
        if (exp_digits == 0) return 0;
    }
    if (i != n) return 0;
    gs_copy_field_(num, sizeof(num), text, n);
    *value = gs_parse_float(num, &ok);
    return ok;
}

/* One line after the header and the preset line: 1 for a param line, with its id and value token
 * (and the value), 0 for an unknown line (a target line among them), -1 for a malformed param or
 * preset line, which makes the whole file count as no overrides. */
static inline int gs_override_param_line_(const char* line, size_t len, const char** id, size_t* id_len,
                                         const char** token, size_t* token_len, float* value) {
    size_t i, s;
    if (len >= 6 && memcmp(line, "preset", 6) == 0 && (len == 6 || line[6] == ' ' || line[6] == '\t')) return -1;
    if (len < 5 || memcmp(line, "param", 5) != 0 || (len > 5 && line[5] != ' ' && line[5] != '\t')) return 0;
    i = 5;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    s = i;
    while (i < len && line[i] != ' ' && line[i] != '\t') i++;
    *id = line + s;
    *id_len = i - s;
    if (!gs_override_id_ok_(*id, *id_len)) return -1;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    s = i;
    while (i < len && line[i] != ' ' && line[i] != '\t') i++;
    *token = line + s;
    *token_len = i - s;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    if (i != len || !gs_override_number_(*token, *token_len, value)) return -1;
    return 1;
}

/* Whether text[0..len) is an override file for the preset at canonical_preset: the header, then
 * its preset line, then no malformed param or preset line. Unknown lines are skipped. */
static inline int gs_override_valid(const char* text, size_t len, const char* canonical_preset) {
    size_t pos = 0, start, line_len, preset_len;
    const char* id;
    const char* token;
    size_t id_len, token_len;
    float value;
    if (text == NULL || canonical_preset == NULL || canonical_preset[0] == '\0') return 0;
    if (memchr(text, '\0', len) != NULL) return 0;
    if (!gs_override_line_(text, len, &pos, &start, &line_len)) return 0;
    if (line_len != strlen(GS_OVERRIDE_HEADER) || memcmp(text + start, GS_OVERRIDE_HEADER, line_len) != 0) return 0;
    if (!gs_override_line_(text, len, &pos, &start, &line_len)) return 0;
    preset_len = strlen(canonical_preset);
    if (line_len != 7 + preset_len || memcmp(text + start, "preset ", 7) != 0 ||
        memcmp(text + start + 7, canonical_preset, preset_len) != 0)
        return 0;
    while (gs_override_line_(text, len, &pos, &start, &line_len))
        if (gs_override_param_line_(text + start, line_len, &id, &id_len, &token, &token_len, &value) < 0) return 0;
    return 1;
}

/* Reads an override file into entries[0..n): each param line whose id an entry has sets that
 * entry's value, every entry's of a repeated id (a later line for one id wins); an id no entry has is
 * ignored. Returns how many param lines were applied; 0 for a file that is not this preset's override file, with no entry
 * touched, so a bad file means no overrides and never a part of them. */
static inline int gs_override_apply(const char* text, size_t len, const char* canonical_preset,
                                    gs_override_entry* entries, int n) {
    size_t pos = 0, start, line_len;
    int applied = 0, line_no = 0;
    if (entries == NULL || n <= 0 || !gs_override_valid(text, len, canonical_preset)) return 0;
    while (gs_override_line_(text, len, &pos, &start, &line_len)) {
        const char* id;
        const char* token;
        size_t id_len, token_len;
        float value;
        int i, found = 0;
        if (++line_no <= 2) continue; /* the header and the preset line, checked above */
        if (gs_override_param_line_(text + start, line_len, &id, &id_len, &token, &token_len, &value) != 1) continue;
        for (i = 0; i < n; i++) {
            if (strlen(entries[i].id) == id_len && memcmp(entries[i].id, id, id_len) == 0) {
                entries[i].value = value;
                found = 1;
            }
        }
        applied += found;
    }
    return applied;
}

/* The .shader_params text an override file stands for, id=value a line, the value's token as the
 * file holds it (no meta is needed to write it, so a preset's values are in place before its
 * compile publishes the meta). Returns the bytes needed, snprintf's way; 0 for a file that is not
 * this preset's, or one with no param line, so the caller writes an empty .shader_params and the
 * preset's own values stand. An id the preset no longer declares rides along, ignored by the
 * runner and dropped at the next write. */
static inline int gs_override_values_text(const char* text, size_t len, const char* canonical_preset, char* out,
                                          size_t out_len) {
    size_t pos = 0, start, line_len;
    int need = 0, line_no = 0;
    if (!gs_override_valid(text, len, canonical_preset)) return 0;
    while (gs_override_line_(text, len, &pos, &start, &line_len)) {
        const char* id;
        const char* token;
        size_t id_len, token_len;
        float value;
        int wrote;
        if (++line_no <= 2) continue;
        if (gs_override_param_line_(text + start, line_len, &id, &id_len, &token, &token_len, &value) != 1) continue;
        wrote = snprintf(out != NULL && (size_t)need < out_len ? out + need : NULL,
                         out != NULL && (size_t)need < out_len ? out_len - (size_t)need : 0, "%.*s=%.*s\n",
                         (int)id_len, id, (int)token_len, token);
        if (wrote > 0) need += wrote;
    }
    return need;
}

/* Whether a GS_PARAM_VALUES_PRESET_FILE's text names preset: the canonical path alone, with a
 * trailing newline (or \r\n) allowed and nothing else. */
static inline int gs_param_values_preset_is(const char* text, size_t len, const char* preset) {
    size_t n;
    if (text == NULL || preset == NULL) return 0;
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r')) len--;
    n = strlen(preset);
    return len == n && memcmp(text, preset, n) == 0;
}

/* How a file the Parameters rows depend on was found: absent, read whole, or there but not
 * readable whole (unreadable, over the read limit, not a file). */
typedef enum { GS_ROWS_FILE_ABSENT = 0, GS_ROWS_FILE_READ, GS_ROWS_FILE_BAD } gs_rows_file;

/* Where a custom preset's Parameters rows take their values from, over the meta's defaults. */
typedef enum {
    GS_ROWS_VALUES = 0, /* .shader_params: the values are this preset's */
    GS_ROWS_OVERRIDE,   /* the preset's own override file: .shader_params is not this preset's */
    GS_ROWS_DEFAULTS,   /* the meta's defaults alone: no saved values to know of */
    GS_ROWS_HIDE        /* no rows: the saved values are there but cannot be known */
} gs_rows_source;

/* The rows must hold the preset's whole set of values, or a slider's confirm saves (or, at the
 * default, deletes) its override file from the defaults alone and the saved values are lost.
 * .shader_params is the set only while it is this preset's: GS_PARAM_VALUES_PRESET_FILE (owner)
 * names this preset, or is absent (from before it existed, as the migration reads it); a preset
 * changed by another route (the Settings tree's row) leaves another preset's values there, and an
 * owner there but unreadable says nothing. Otherwise, or with no .shader_params to read whole,
 * the preset's own override file (ovr) is the set over the defaults; with none, the defaults are.
 * An override file there but unreadable, or not this preset's valid file, hides the rows: no
 * confirm may write over saved values it cannot read (the migration leaves a bad file alone too).
 * canonical: the current preset's canonical path; "" or NULL (the preset is gone) is the
 * defaults, which no confirm saves. owner and ovr are read only when *_state is
 * GS_ROWS_FILE_READ. */
static inline gs_rows_source gs_param_rows_source(const char* canonical, gs_rows_file owner_state, const char* owner,
                                                  size_t owner_len, gs_rows_file values_state, gs_rows_file ovr_state,
                                                  const char* ovr, size_t ovr_len) {
    int mine;
    if (canonical == NULL || canonical[0] == '\0') return GS_ROWS_DEFAULTS;
    mine = owner_state == GS_ROWS_FILE_ABSENT ||
           (owner_state == GS_ROWS_FILE_READ && gs_param_values_preset_is(owner, owner_len, canonical));
    if (mine && values_state == GS_ROWS_FILE_READ) return GS_ROWS_VALUES;
    if (ovr_state == GS_ROWS_FILE_ABSENT) return GS_ROWS_DEFAULTS;
    if (ovr_state == GS_ROWS_FILE_READ && gs_override_valid(ovr, ovr_len, canonical)) return GS_ROWS_OVERRIDE;
    return GS_ROWS_HIDE;
}

/* The one-time migration (9.6): .shader_params holds the current preset's values from before the
 * override file existed, which the caller has established from GS_PARAM_VALUES_PRESET_FILE. Entries start at their initial values and take the file's values for the
 * ids they have (an id the preset no longer declares is dropped); the caller then writes
 * gs_override_format's text, or no file when it returns 0. Returns how many entries differ from
 * the preset's own, the lines gs_override_format writes. */
static inline int gs_override_migrate(const char* values_text, size_t len, gs_override_entry* entries, int n) {
    size_t pos = 0;
    int i, differing = 0;
    char id[GS_PARAM_ID_MAX];
    float value;
    if (entries == NULL || n <= 0) return 0;
    for (i = 0; i < n; i++) entries[i].value = entries[i].initial;
    if (values_text != NULL)
        while (gs_param_values_next(values_text, len, &pos, id, sizeof(id), &value))
            for (i = 0; i < n; i++)
                if (strcmp(entries[i].id, id) == 0) entries[i].value = value;
    for (i = 0; i < n; i++) differing += gs_override_written_(entries, n, i);
    return differing;
}

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_GLOBAL_SHADER_MODEL_H */
