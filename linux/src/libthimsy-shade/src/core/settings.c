/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Types, the built-in parameters and the settings read from the store (shade_core.h).
 */
#include "thimsy/shade_core.h"

#include <string.h>

#include "core/text.h"

/* ---- Types ------------------------------------------------------------------------------------ */

ts_type ts_type_parse(const char* v) {
    if (v == NULL || v[0] == '\0') return TS_TYPE_CRT_SIMPLE;
    if (strcmp(v, "crt-simple") == 0) return TS_TYPE_CRT_SIMPLE;
    if (strcmp(v, "lcd3x") == 0) return TS_TYPE_LCD3X;
    if (strcmp(v, "lcd-shader") == 0 || strcmp(v, "lcd_shader") == 0 || strcmp(v, "lcdshader") == 0 ||
        strcmp(v, "lcd") == 0)
        return TS_TYPE_LCD;
    if (strcmp(v, "blur-fill") == 0 || strcmp(v, "blurfill") == 0 || strcmp(v, "blur_fill") == 0)
        return TS_TYPE_BLUR_FILL;
    if (strcmp(v, "4x3-cropped") == 0) return TS_TYPE_4X3_CROPPED;
    if (strcmp(v, "8x7-cropped") == 0) return TS_TYPE_8X7_CROPPED;
    if (strcmp(v, "custom-vk") == 0) return TS_TYPE_CUSTOM_VK;
    if (strcmp(v, "custom-gl") == 0) return TS_TYPE_CUSTOM_GL;
    if (strcmp(v, "custom") == 0) return TS_TYPE_CUSTOM_SKSL;
    return TS_TYPE_UNKNOWN;
}

const char* ts_type_name(ts_type t) {
    switch (t) {
        case TS_TYPE_CRT_SIMPLE: return "crt-simple";
        case TS_TYPE_LCD3X: return "lcd3x";
        case TS_TYPE_LCD: return "lcd-shader";
        case TS_TYPE_BLUR_FILL: return "blur-fill";
        case TS_TYPE_4X3_CROPPED: return "4x3-cropped";
        case TS_TYPE_8X7_CROPPED: return "8x7-cropped";
        case TS_TYPE_CUSTOM_VK: return "custom-vk";
        case TS_TYPE_CUSTOM_GL: return "custom-gl";
        case TS_TYPE_CUSTOM_SKSL: return "custom";
        case TS_TYPE_OFF:
        case TS_TYPE_UNKNOWN:
        default: return "";
    }
}

int ts_type_is_custom(ts_type t) {
    return t == TS_TYPE_CUSTOM_VK || t == TS_TYPE_CUSTOM_GL || t == TS_TYPE_CUSTOM_SKSL;
}

int ts_type_is_crop(ts_type t) { return t == TS_TYPE_4X3_CROPPED || t == TS_TYPE_8X7_CROPPED; }

/* ---- Built-in parameters ---------------------------------------------------------------------- */

#define TS_PARAM(name, type, suffix, uniform, mn, mx, step, def) {type, suffix, uniform, mn, mx, step, def},
static const ts_param_def kParams[TS_PARAM_COUNT] = {
#include "thimsy/shade_params.inc"
};
#undef TS_PARAM

const ts_param_def* ts_param_def_get(int id) {
    if (id < 0 || id >= TS_PARAM_COUNT) return NULL;
    return &kParams[id];
}

float ts_param_parse(const ts_param_def* def, const char* value) {
    float v;
    if (def == NULL) return 0.0f;
    if (!ts_text_float(value, &v)) return def->def;
    return ts_clampf(v, def->min, def->max);
}

/* ---- Booleans and lists ----------------------------------------------------------------------- */

int ts_parse_bool(const char* v, int def) {
    if (v == NULL) return def;
    if (strcmp(v, "1") == 0 || strcmp(v, "y") == 0 || strcmp(v, "yes") == 0 || strcmp(v, "on") == 0 ||
        strcmp(v, "true") == 0)
        return 1;
    if (strcmp(v, "0") == 0 || strcmp(v, "n") == 0 || strcmp(v, "no") == 0 || strcmp(v, "off") == 0 ||
        strcmp(v, "false") == 0)
        return 0;
    return def;
}

int ts_list_has(const char* list, const char* pkg) {
    size_t n;
    if (list == NULL || pkg == NULL || pkg[0] == '\0') return 0;
    n = strlen(pkg);
    while (*list) {
        const char* start = list;
        const char* end;
        while (*list && *list != ',') list++;
        end = list;
        while (start < end && (*start == ' ' || *start == '\t')) start++;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        if ((size_t)(end - start) == n && memcmp(start, pkg, n) == 0) return 1;
        if (*list == ',') list++;
    }
    return 0;
}

/* ---- Settings --------------------------------------------------------------------------------- */

#define KEY_PREFIX "persist.gammaos.shader."

static const char* get_shader_key(const ts_store* st, const char* suffix) {
    char key[TS_STORE_KEY_MAX];
    if (ts_text_join(key, sizeof(key), KEY_PREFIX, suffix) == 0) return NULL;
    return ts_store_get(st, key);
}

static void copy_value(char* dst, size_t cap, const char* src) {
    if (src == NULL) src = "";
    ts_text_copy(dst, cap, src);
}

void ts_settings_read(const ts_store* st, ts_settings* out) {
    static const char* const kHalfRes[TS_HALF_COUNT] = {"crt-simple.half_res", "lcd3x.half_res",
                                                        "lcd.half_res"};
    const char* orient;
    const char* grace;
    float g;
    int i;

    memset(out, 0, sizeof(*out));
    /* Nano's shaderCurType reads "1" or "true"; SurfaceFlinger's GetBoolProperty also takes the
     * other spellings. Nano writes "1" and "0". */
    out->enabled = ts_parse_bool(get_shader_key(st, "enable"), 0);
    out->type = out->enabled ? ts_type_parse(get_shader_key(st, "type")) : TS_TYPE_OFF;
    for (i = 0; i < TS_PARAM_COUNT; i++) {
        const ts_param_def* d = ts_param_def_get(i);
        out->params[i] = ts_param_parse(d, get_shader_key(st, d->suffix));
    }
    for (i = 0; i < TS_HALF_COUNT; i++) out->half_res[i] = ts_parse_bool(get_shader_key(st, kHalfRes[i]), 0);

    orient = get_shader_key(st, "blurfill.orientation");
    out->blur_orientation = TS_ORIENT_AUTO;
    if (orient && strcmp(orient, "vertical") == 0) out->blur_orientation = TS_ORIENT_VERTICAL;
    if (orient && strcmp(orient, "horizontal") == 0) out->blur_orientation = TS_ORIENT_HORIZONTAL;

    grace = get_shader_key(st, "bp_grace_frames");
    out->bp_grace_frames = 6;
    if (ts_text_float(grace, &g) && g >= 0.0f && g <= 600.0f) out->bp_grace_frames = (int)g;

    out->debug = ts_parse_bool(get_shader_key(st, "debug"), 0);
    copy_value(out->custom_preset, sizeof(out->custom_preset), get_shader_key(st, "custom.preset"));
    copy_value(out->res_scale, sizeof(out->res_scale), get_shader_key(st, "custom.res_scale"));
    copy_value(out->scanline_density, sizeof(out->scanline_density),
               get_shader_key(st, "custom.scanline_density"));
    copy_value(out->bundle, sizeof(out->bundle), ts_store_get(st, "sys.thimsy.shader.bundle"));

    /* 4:3 and 8:7 Cropped act only on a launched app, as Android's thimsySurfaceFilterTarget
     * requires sys.gammaos.nano.app_launched (the Linux launcher sets it at a launch and the
     * session clears it when the game ends, so inside a game it is 1). They skip a package in
     * 4x3.exclude, and one whose 4x3.window.<package> is false: on Linux every game draws its
     * picture into its whole frame, Android's window case (global-shaders.md 4.3, 4.4), so turning
     * the window mode off leaves nothing to project. */
    if (ts_type_is_crop(out->type)) {
        const char* app = ts_store_get(st, "sys.gammaos.nano.launch_app");
        if (!ts_parse_bool(ts_store_get(st, "sys.gammaos.nano.app_launched"), 0)) out->crop_skipped = 1;
        if (app && app[0]) {
            char suffix[TS_STORE_KEY_MAX];
            if (ts_list_has(get_shader_key(st, "4x3.exclude"), app)) out->crop_skipped = 1;
            if (ts_text_join(suffix, sizeof(suffix), "4x3.window.", app) &&
                ts_parse_bool(get_shader_key(st, suffix), 1) == 0)
                out->crop_skipped = 1;
        }
    }
}
