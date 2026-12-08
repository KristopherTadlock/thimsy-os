/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The bundle manifest, the pass graph and the parameter values (shade_core.h, global-shaders.md 5.1
 * and 5.3). The manifest is read by the shared parser nano/shade/ShadeBundle.h, formats 1 and 2
 * (slang-global-shaders.md 5.5); the sizes and the budget are the shared planner's
 * (ShadeChainPlan.h). What stays here is Linux's: a built-in's builtin line expanded into its bound
 * parameters, and their values read from the device store.
 */
#include "thimsy/shade_core.h"

#include <stdio.h>
#include <string.h>

#include "core/text.h"

/* ---- The manifest ----------------------------------------------------------------------------- */

static int fail(char* err, size_t err_len, const char* why, const char* what) {
    if (err && err_len) snprintf(err, err_len, "builtin: %s%s%s", why, what ? ": " : "", what ? what : "");
    return 0;
}

/* Appends a param the builtin line binds from the shared model. */
static int add_bound(ts_manifest* m, const char* uniform, const char* key, float def, float mn, float mx, float step,
                     ts_bind bind, int index, char* err, size_t err_len) {
    sb_param* p;
    const int cap = sb_max_params(m->sb.format) < m->sb.param_cap ? sb_max_params(m->sb.format) : m->sb.param_cap;
    if (m->sb.param_count >= cap) return fail(err, err_len, "too many params", NULL);
    if (sb_manifest_param(&m->sb, uniform) >= 0) return fail(err, err_len, "param listed twice", uniform);
    p = &m->sb.params[m->sb.param_count];
    memset(p, 0, sizeof(*p));
    if (!ts_text_copy(p->uniform, sizeof(p->uniform), uniform) || !ts_text_copy(p->key, sizeof(p->key), key))
        return fail(err, err_len, "param name too long", uniform);
    p->def = def;
    p->min = mn;
    p->max = mx;
    p->step = step;
    m->param_binds[m->sb.param_count].bind = bind;
    m->param_binds[m->sb.param_count].bind_index = index;
    m->sb.param_count++;
    return 1;
}

/* builtin <type>: the type's parameters from the shared model (GlobalShaderModel.h), so no built-in
 * bundle lists them: each slider row of the type as a float uniform, its switches as 0 or 1, and Blur
 * Fill's orientation as 0 (auto), 1 (vertical) or 2 (horizontal). */
static int expand_builtin(ts_manifest* m, char* err, size_t err_len) {
    char key[TS_NAME_MAX * 2];
    const gs_type t = m->sb.builtin;
    int i, first, count = 0;
    first = gs_param_first(t, &count);
    for (i = first; first >= 0 && i < first + count; i++) {
        const gs_param_row* r = gs_param_row_get(i);
        if (!add_bound(m, r->uniform, r->suffix, r->def, r->min, r->max, r->step, TS_BIND_SLIDER, i, err, err_len))
            return 0;
    }
    for (i = 0; i < GS_SWITCH_COUNT; i++) {
        const gs_switch_row* s = &gs_switch_rows()[i];
        if (s->type != t) continue;
        if (!ts_text_join(key, sizeof(key), "bool:", s->suffix) ||
            !add_bound(m, s->uniform, key, 0.0f, 0.0f, 1.0f, 1.0f, TS_BIND_SWITCH, i, err, err_len))
            return 0;
    }
    if (t == GS_TYPE_BLUR_FILL &&
        !add_bound(m, "uOrientation", "blurfill.orientation", 0.0f, 0.0f, 2.0f, 1.0f, TS_BIND_ORIENTATION, 0, err, err_len))
        return 0;
    return 1;
}

int ts_manifest_parse_ex(const char* text, size_t len, ts_manifest* out, gs_status* status, char* err,
                         size_t err_len) {
    int rc;
    gs_status local;
    if (status == NULL) status = &local;
    sb_manifest_init(&out->sb, out->params, TS_MAX_PARAMS, out->binds, TS_MAX_BINDS);
    memset(out->param_binds, 0, sizeof(out->param_binds));
    rc = sb_manifest_parse(text, len, &out->sb, err, err_len);
    if (rc == SB_PARSE_UNSUPPORTED) {
        *status = GS_STATUS_UNSUPPORTED;
        return 0;
    }
    if (rc != SB_PARSE_OK) {
        *status = GS_STATUS_PARSE_FAIL;
        return 0;
    }
    if (out->sb.builtin != GS_TYPE_OFF && !expand_builtin(out, err, err_len)) {
        *status = GS_STATUS_PARSE_FAIL;
        return 0;
    }
    *status = GS_STATUS_OK;
    return 1;
}

int ts_manifest_parse(const char* text, size_t len, ts_manifest* out, char* err, size_t err_len) {
    return ts_manifest_parse_ex(text, len, out, NULL, err, err_len);
}

void ts_manifest_copy(ts_manifest* dst, const ts_manifest* src) {
    if (dst == src) return;
    memcpy(&dst->sb, &src->sb, sizeof(dst->sb));
    if (src->sb.param_count > 0) {
        memcpy(dst->params, src->params, (size_t)src->sb.param_count * sizeof(dst->params[0]));
        memcpy(dst->param_binds, src->param_binds, (size_t)src->sb.param_count * sizeof(dst->param_binds[0]));
    }
    if (src->sb.bind_count > 0) memcpy(dst->binds, src->binds, (size_t)src->sb.bind_count * sizeof(dst->binds[0]));
    dst->sb.params = dst->params;
    dst->sb.param_cap = TS_MAX_PARAMS;
    dst->sb.binds = dst->binds;
    dst->sb.bind_cap = TS_MAX_BINDS;
}

int ts_manifest_param(const ts_manifest* m, const char* uniform) { return sb_manifest_param(&m->sb, uniform); }

int ts_manifest_own_target(const ts_manifest* m, gs_target_resolved* out) {
    if (m->sb.format < 2) return 0;
    out->target = m->sb.target;
    out->origin = m->sb.target_from;
    return 1;
}

/* ---- The pass graph --------------------------------------------------------------------------- */

int ts_pass_sizes(const ts_manifest* m, ts_size original, ts_size viewport, const float* param_values,
                  int max_dim, long budget_px, ts_size* out_sizes) {
    scp_size o, v, sizes[TS_MAX_PASSES];
    int i;
    o.w = original.width;
    o.h = original.height;
    v.w = viewport.width;
    v.h = viewport.height;
    scp_pass_sizes(&m->sb, o, v, param_values, max_dim, sizes);
    for (i = 0; i < m->sb.pass_count; i++) {
        out_sizes[i].width = sizes[i].w;
        out_sizes[i].height = sizes[i].h;
    }
    /* The budget is in pixels of RGBA8; the planner counts bytes, float targets at their size. */
    if (budget_px > 0 && scp_chain_bytes(&m->sb, NULL, sizes, o, NULL, 0) > (long long)budget_px * 4) return 0;
    return 1;
}

uint32_t ts_pass_frame_count(const sb_pass* p, uint32_t frame_count) { return scp_pass_frame_count(p, frame_count); }

/* ---- Parameter values ------------------------------------------------------------------------- */

int ts_param_file_apply(const ts_manifest* m, const char* text, size_t len, float* values) {
    size_t pos = 0;
    int applied = 0;
    char id[GS_PARAM_ID_MAX];
    float v;
    /* The shared reader reads the file as the custom chains do, and the value is used unclamped. */
    while (gs_param_values_next(text, len, &pos, id, sizeof(id), &v)) {
        int i;
        for (i = 0; i < m->sb.param_count; i++) {
            const sb_param* p = &m->sb.params[i];
            if (strncmp(p->key, "file:", 5) != 0 || strcmp(p->key + 5, id) != 0) continue;
            values[i] = v;
            applied++;
        }
    }
    return applied;
}

/* enum:<suffix>:<v0>,<v1>,...: the index of the stored value among the listed values, or -1 when
 * the key is unset or holds something else. */
static int enum_index(const char* spec, const ts_store* st) {
    const char* colon = strchr(spec, ':');
    char suffix[TS_NAME_MAX * 2];
    char key[TS_STORE_KEY_MAX];
    const char* value;
    const char* v;
    size_t n, len;
    int index = 0;
    if (colon == NULL) return -1;
    n = (size_t)(colon - spec);
    if (n == 0 || n >= sizeof(suffix)) return -1;
    memcpy(suffix, spec, n);
    suffix[n] = '\0';
    if (!ts_text_join(key, sizeof(key), "persist.gammaos.shader.", suffix)) return -1;
    value = ts_store_get(st, key);
    if (value == NULL) return -1;
    len = strlen(value);
    v = colon + 1;
    while (*v) {
        const char* end = strchr(v, ',');
        size_t vn = end ? (size_t)(end - v) : strlen(v);
        if (vn == len && strncmp(v, value, len) == 0) return index;
        if (end == NULL) break;
        v = end + 1;
        index++;
    }
    return -1;
}

static const char* shader_key(const ts_store* st, const char* suffix) {
    char key[TS_STORE_KEY_MAX];
    if (!ts_text_join(key, sizeof(key), GS_KEY_PREFIX, suffix)) return NULL;
    return ts_store_get(st, key);
}

void ts_param_values_from_store(const ts_manifest* m, const ts_store* st, float* values) {
    int i;
    for (i = 0; i < m->sb.param_count; i++) {
        const sb_param* p = &m->sb.params[i];
        const ts_param_bind* b = &m->param_binds[i];
        float v = p->def;
        if (b->bind == TS_BIND_SLIDER) {
            /* The renderengine's parse and clamp, the value Nano's slider shows (GlobalShaderModel.h). */
            v = gs_param_parse(gs_param_row_get(b->bind_index), shader_key(st, p->key));
        } else if (b->bind == TS_BIND_SWITCH) {
            v = gs_parse_bool(shader_key(st, gs_switch_rows()[b->bind_index].suffix), 0) ? 1.0f : 0.0f;
        } else if (b->bind == TS_BIND_ORIENTATION) {
            v = (float)gs_blur_orientation_parse(shader_key(st, p->key));
        } else if (strncmp(p->key, "enum:", 5) == 0) {
            const int index = enum_index(p->key + 5, st);
            if (index >= 0) v = ts_clampf((float)index, p->min, p->max);
        } else if (strncmp(p->key, "file:", 5) != 0) {
            char key[TS_STORE_KEY_MAX];
            float parsed;
            if (ts_text_join(key, sizeof(key), "persist.gammaos.shader.", p->key) &&
                ts_text_float(ts_store_get(st, key), &parsed))
                v = ts_clampf(parsed, p->min, p->max);
        }
        values[i] = v;
    }
}
