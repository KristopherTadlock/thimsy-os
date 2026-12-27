/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The settings read from the store (shade_core.h). The types, the parameters, the switches and how
 * each stored value is read are the shared model's (nano/shade/GlobalShaderModel.h), which Nano
 * compiles too; this file only fetches the store's values for it. The published bundle value
 * "<target>:<key>" is read by the shared ShadeBundle.h, and the effective target is resolved by the
 * shared gs_target_resolve (slang-global-shaders.md 3.6, 4.11; SHADE-CHAIN).
 */
#include "thimsy/shade_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/text.h"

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

static const char* get_shader_key(const ts_store* st, const char* suffix) {
    char key[TS_STORE_KEY_MAX];
    if (ts_text_join(key, sizeof(key), GS_KEY_PREFIX, suffix) == 0) return NULL;
    return ts_store_get(st, key);
}

static void copy_value(char* dst, size_t cap, const char* src) {
    if (src == NULL) src = "";
    ts_text_copy(dst, cap, src);
}

void ts_settings_read(const ts_store* st, ts_settings* out) {
    int i;

    memset(out, 0, sizeof(*out));
    out->enabled = gs_parse_bool(get_shader_key(st, "enable"), 0);
    out->type = gs_current_type(get_shader_key(st, "enable"), get_shader_key(st, "type"));
    for (i = 0; i < GS_PARAM_COUNT; i++) {
        const gs_param_row* r = gs_param_row_get(i);
        out->params[i] = gs_param_parse(r, get_shader_key(st, r->suffix));
    }
    for (i = 0; i < GS_SWITCH_COUNT; i++)
        out->switches[i] = gs_parse_bool(get_shader_key(st, gs_switch_rows()[i].suffix), 0);
    out->blur_orientation = gs_blur_orientation_parse(get_shader_key(st, "blurfill.orientation"));

    out->debug = gs_parse_bool(get_shader_key(st, "debug"), 0);
    copy_value(out->custom_preset, sizeof(out->custom_preset), get_shader_key(st, "custom.preset"));
    copy_value(out->res_scale, sizeof(out->res_scale), get_shader_key(st, "custom.res_scale"));
    copy_value(out->scanline_density, sizeof(out->scanline_density),
               get_shader_key(st, "custom.scanline_density"));
    {
        /* "<effective target>:<key>"; anything else names no bundle (the old path form included). */
        const char* published = ts_store_get(st, "sys.thimsy.shader.bundle");
        if (published != NULL && published[0] != '\0') {
            if (sb_published_parse(published, &out->bundle_target, out->bundle_key))
                copy_value(out->bundle, sizeof(out->bundle), published);
            else
                out->bundle_bad = 1;
        }
    }
    out->test_overlay = gs_parse_bool(get_shader_key(st, "test_overlay"), 0);
    out->crop_reconstruct = gs_reconstruct_parse(get_shader_key(st, "crop.reconstruct"));
    out->custom_target = gs_custom_target_parse(get_shader_key(st, "custom.target"));
    out->custom_crop = gs_custom_crop_parse(get_shader_key(st, "custom.crop"));
    out->crop_debug = gs_parse_bool(get_shader_key(st, "crop.debug"), 0);
    out->crop_border = gs_border_parse(get_shader_key(st, "crop.border"));

    /* 4:3 and 8:7 Cropped act only on a launched app, as Android's thimsySurfaceFilterTarget
     * requires sys.gammaos.nano.app_launched (the Linux launcher sets it at a launch and the
     * session clears it when the game ends, so inside a game it is 1). They skip a package in
     * 4x3.exclude, and one whose 4x3.window.<package> is false: on Linux every game draws its
     * picture into its whole frame, Android's window case (global-shaders.md 4.3, 4.4), so turning
     * the window mode off leaves nothing to project. The running game's package is the session's
     * sys.thimsy.game.package: Android's sys.gammaos.nano.launch_app is empty here by the time a
     * game runs, because Linux's launcher clears the handshake once it has handed the launch over. */
    if (gs_type_is_crop(out->type)) {
        const char* app = ts_store_get(st, "sys.thimsy.game.package");
        if (!gs_parse_bool(ts_store_get(st, "sys.gammaos.nano.app_launched"), 0)) out->crop_skipped = 1;
        if (app && app[0]) {
            char suffix[TS_STORE_KEY_MAX];
            if (ts_list_has(get_shader_key(st, "4x3.exclude"), app)) out->crop_skipped = 1;
            if (ts_text_join(suffix, sizeof(suffix), "4x3.window.", app) &&
                gs_parse_bool(get_shader_key(st, suffix), 1) == 0)
                out->crop_skipped = 1;
        }
    }
}

gs_target_resolved ts_target_effective(const ts_settings* s) {
    if (s->have_own_target) return gs_target_resolve_own(s->custom_target, s->own_target);
    /* Before the bundle is read: the target Nano published with the key (already effective when
     * Nano wrote it) in the preset key's slot, so Apply To still comes first. */
    return gs_target_resolve(s->custom_target, s->bundle_target, GS_TARGET_PRESET);
}

void ts_settings_set_own_target(ts_settings* s, const gs_target_resolved* own) {
    if (own == NULL) {
        s->have_own_target = 0;
        return;
    }
    s->have_own_target = 1;
    s->own_target = *own;
}

static const char* real_getenv(const char* name) { return getenv(name); }

const char* ts_shader_cache_root(ts_getenv_fn getenv_fn) {
    const char* v = (getenv_fn ? getenv_fn : real_getenv)("THIMSY_SHADER_CACHE");
    return v != NULL && v[0] != '\0' ? v : "/storage/.cache/thimsy/shaders";
}

int ts_bundle_dir(const ts_settings* s, const char* cache_root, char* out, size_t cap) {
    int n;
    if (cap > 0) out[0] = '\0';
    if (s->bundle[0] == '\0' || s->bundle_key[0] == '\0' || cache_root == NULL || cache_root[0] == '\0') return 0;
    n = snprintf(out, cap, "%s/%s", cache_root, s->bundle_key);
    if (n <= 0 || (size_t)n >= cap) {
        if (cap > 0) out[0] = '\0';
        return 0;
    }
    return 1;
}
