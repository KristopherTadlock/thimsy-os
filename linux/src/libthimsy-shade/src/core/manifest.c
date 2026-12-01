/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The bundle manifest, the pass graph, the parameter values file and the status values
 * (shade_core.h, global-shaders.md 5.1 and 5.3).
 */
#include "thimsy/shade_core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "core/text.h"

/* ---- The manifest ----------------------------------------------------------------------------- */

#define LINE_MAX_LEN 512

static int fail(char* err, size_t err_len, int line, const char* why, const char* what) {
    if (err && err_len) snprintf(err, err_len, "line %d: %s%s%s", line, why, what ? ": " : "", what ? what : "");
    return 0;
}

static int parse_wrap(const char* v, ts_wrap* out) {
    if (strcmp(v, "clamp") == 0 || strcmp(v, "clamp_to_edge") == 0) *out = TS_WRAP_CLAMP;
    else if (strcmp(v, "repeat") == 0) *out = TS_WRAP_REPEAT;
    else if (strcmp(v, "mirror") == 0 || strcmp(v, "mirrored_repeat") == 0) *out = TS_WRAP_MIRROR;
    else if (strcmp(v, "border") == 0 || strcmp(v, "clamp_to_border") == 0) *out = TS_WRAP_BORDER;
    else return 0;
    return 1;
}

static int parse_filter(const char* v, int* linear) {
    if (strcmp(v, "linear") == 0) *linear = 1;
    else if (strcmp(v, "nearest") == 0) *linear = 0;
    else return 0;
    return 1;
}

static int parse_flag(const char* v, int* out) {
    if (strcmp(v, "1") == 0) *out = 1;
    else if (strcmp(v, "0") == 0) *out = 0;
    else return 0;
    return 1;
}

/* <type>:<factor>, the factor a number or @<param uniform> (resolved after every line is read). */
static int parse_axis(const char* v, ts_scale_axis* out, char* param_name, size_t cap) {
    const char* colon = strchr(v, ':');
    char type[16];
    size_t n;
    if (colon == NULL) return 0;
    n = (size_t)(colon - v);
    if (n == 0 || n >= sizeof(type)) return 0;
    memcpy(type, v, n);
    type[n] = '\0';
    if (strcmp(type, "source") == 0) out->type = TS_SCALE_SOURCE;
    else if (strcmp(type, "viewport") == 0) out->type = TS_SCALE_VIEWPORT;
    else if (strcmp(type, "absolute") == 0) out->type = TS_SCALE_ABSOLUTE;
    else return 0;
    out->factor_param = -1;
    param_name[0] = '\0';
    if (colon[1] == '@') {
        if (!ts_text_copy(param_name, cap, colon + 2) || param_name[0] == '\0') return 0;
        out->factor = 1.0f;
        return 1;
    }
    if (!ts_text_float(colon + 1, &out->factor) || !(out->factor > 0.0f)) return 0;
    if (out->type == TS_SCALE_ABSOLUTE && out->factor != floorf(out->factor)) return 0;
    return 1;
}

typedef struct {
    char x[TS_NAME_MAX];
    char y[TS_NAME_MAX];
} pending_axes;

static int parse_pass(const char* rest, ts_manifest* m, pending_axes* pend, char* err, size_t err_len,
                      int line) {
    char tok[LINE_MAX_LEN];
    const char* cur = rest;
    long index;
    ts_pass* p;
    int have_scale = 0;
    if (!ts_text_token(&cur, tok, sizeof(tok)) || !ts_text_int(tok, 0, TS_MAX_PASSES - 1, &index))
        return fail(err, err_len, line, "pass needs an index below", "32");
    if (index != m->pass_count) return fail(err, err_len, line, "passes must be numbered in order from 0", tok);
    p = &m->passes[index];
    memset(p, 0, sizeof(*p));
    p->sx.type = p->sy.type = TS_SCALE_SOURCE;
    p->sx.factor = p->sy.factor = 1.0f;
    p->sx.factor_param = p->sy.factor_param = -1;
    p->filter_linear = 1;
    pend[index].x[0] = pend[index].y[0] = '\0';
    if (!ts_text_token(&cur, p->file, sizeof(p->file))) return fail(err, err_len, line, "pass needs a file", NULL);
    if (strstr(p->file, "..") || p->file[0] == '/') return fail(err, err_len, line, "a pass file stays in the bundle", p->file);
    while (ts_text_token(&cur, tok, sizeof(tok))) {
        char* eq = strchr(tok, '=');
        const char* v;
        if (strcmp(tok, "final-logical") == 0) {
            p->final_logical = 1;
            continue;
        }
        if (eq == NULL) return fail(err, err_len, line, "expected key=value", tok);
        *eq = '\0';
        v = eq + 1;
        if (strcmp(tok, "scale") == 0) {
            char ax[LINE_MAX_LEN];
            const char* comma = strchr(v, ',');
            if (comma) {
                size_t n = (size_t)(comma - v);
                if (n >= sizeof(ax)) return fail(err, err_len, line, "bad scale", v);
                memcpy(ax, v, n);
                ax[n] = '\0';
                if (!parse_axis(ax, &p->sx, pend[index].x, sizeof(pend[index].x)) ||
                    !parse_axis(comma + 1, &p->sy, pend[index].y, sizeof(pend[index].y)))
                    return fail(err, err_len, line, "bad scale", v);
            } else {
                if (!parse_axis(v, &p->sx, pend[index].x, sizeof(pend[index].x)))
                    return fail(err, err_len, line, "bad scale", v);
                p->sy = p->sx;
                memcpy(pend[index].y, pend[index].x, sizeof(pend[index].y));
            }
            have_scale = 1;
        } else if (strcmp(tok, "filter") == 0) {
            if (!parse_filter(v, &p->filter_linear)) return fail(err, err_len, line, "bad filter", v);
        } else if (strcmp(tok, "wrap") == 0) {
            if (!parse_wrap(v, &p->wrap)) return fail(err, err_len, line, "bad wrap", v);
        } else if (strcmp(tok, "mipmap") == 0) {
            if (!parse_flag(v, &p->mipmap)) return fail(err, err_len, line, "bad mipmap", v);
        } else if (strcmp(tok, "format") == 0) {
            if (strcmp(v, "rgba8") == 0) p->format = TS_FMT_RGBA8;
            else if (strcmp(v, "rgba16f") == 0) p->format = TS_FMT_RGBA16F;
            else if (strcmp(v, "srgb8") == 0) p->format = TS_FMT_SRGB8;
            else return fail(err, err_len, line, "bad format", v);
        } else if (strcmp(tok, "alias") == 0) {
            if (!ts_text_copy(p->alias, sizeof(p->alias), v)) return fail(err, err_len, line, "alias too long", v);
        } else if (strcmp(tok, "mod") == 0) {
            long mod;
            if (!ts_text_int(v, 0, 1L << 30, &mod)) return fail(err, err_len, line, "bad mod", v);
            p->frame_count_mod = (int)mod;
        } else {
            return fail(err, err_len, line, "unknown pass option", tok);
        }
    }
    /* Marked so the last pass can default to viewport:1 once every pass is read. */
    if (!have_scale) p->sx.factor_param = p->sy.factor_param = -2;
    m->pass_count++;
    return 1;
}

static int parse_param(const char* rest, ts_manifest* m, char* err, size_t err_len, int line) {
    char tok[LINE_MAX_LEN];
    const char* cur = rest;
    ts_param* p;
    float vals[4];
    int i;
    if (m->param_count >= TS_MAX_PARAMS) return fail(err, err_len, line, "too many params", NULL);
    p = &m->params[m->param_count];
    if (!ts_text_token(&cur, p->uniform, sizeof(p->uniform))) return fail(err, err_len, line, "param needs a uniform", NULL);
    if (ts_manifest_param(m, p->uniform) >= 0) return fail(err, err_len, line, "param listed twice", p->uniform);
    if (!ts_text_token(&cur, p->key, sizeof(p->key))) return fail(err, err_len, line, "param needs a key", NULL);
    for (i = 0; i < 4; i++) {
        if (!ts_text_token(&cur, tok, sizeof(tok)) || !ts_text_float(tok, &vals[i]))
            return fail(err, err_len, line, "param needs default min max step", p->uniform);
    }
    p->def = vals[0];
    p->min = vals[1];
    p->max = vals[2];
    p->step = vals[3];
    if (p->min > p->max || p->def < p->min || p->def > p->max || p->step < 0.0f)
        return fail(err, err_len, line, "param range is inconsistent", p->uniform);
    if (ts_text_token(&cur, tok, sizeof(tok))) return fail(err, err_len, line, "trailing text", tok);
    m->param_count++;
    return 1;
}

static int parse_lut(const char* rest, ts_manifest* m, char* err, size_t err_len, int line) {
    char tok[LINE_MAX_LEN];
    const char* cur = rest;
    ts_lut* l;
    long w, h;
    if (m->lut_count >= TS_MAX_LUTS) return fail(err, err_len, line, "too many luts", NULL);
    l = &m->luts[m->lut_count];
    memset(l, 0, sizeof(*l));
    if (!ts_text_token(&cur, l->name, sizeof(l->name)) || !ts_text_token(&cur, l->file, sizeof(l->file)))
        return fail(err, err_len, line, "lut needs a name and a file", NULL);
    if (strstr(l->file, "..") || l->file[0] == '/') return fail(err, err_len, line, "a lut file stays in the bundle", l->file);
    if (!ts_text_token(&cur, tok, sizeof(tok)) || !ts_text_int(tok, 1, 8192, &w) ||
        !ts_text_token(&cur, tok, sizeof(tok)) || !ts_text_int(tok, 1, 8192, &h))
        return fail(err, err_len, line, "lut needs a width and a height", l->name);
    l->width = (int)w;
    l->height = (int)h;
    if (!ts_text_token(&cur, tok, sizeof(tok)) || !parse_filter(tok, &l->filter_linear) ||
        !ts_text_token(&cur, tok, sizeof(tok)) || !parse_wrap(tok, &l->wrap) ||
        !ts_text_token(&cur, tok, sizeof(tok)) || !parse_flag(tok, &l->mipmap))
        return fail(err, err_len, line, "lut needs filter wrap mipmap", l->name);
    m->lut_count++;
    return 1;
}

static int add_bound(ts_manifest* m, const char* uniform, const char* key, float def, float mn, float mx, float step,
                     ts_bind bind, int index, char* err, size_t err_len, int line) {
    ts_param* p;
    if (m->param_count >= TS_MAX_PARAMS) return fail(err, err_len, line, "too many params", NULL);
    if (ts_manifest_param(m, uniform) >= 0) return fail(err, err_len, line, "param listed twice", uniform);
    p = &m->params[m->param_count];
    memset(p, 0, sizeof(*p));
    if (!ts_text_copy(p->uniform, sizeof(p->uniform), uniform) || !ts_text_copy(p->key, sizeof(p->key), key))
        return fail(err, err_len, line, "param name too long", uniform);
    p->def = def;
    p->min = mn;
    p->max = mx;
    p->step = step;
    p->bind = bind;
    p->bind_index = index;
    m->param_count++;
    return 1;
}

/* builtin <type>: the type's parameters from the shared model (GlobalShaderModel.h), so no built-in
 * bundle lists them: each slider row of the type as a float uniform, its switches as 0 or 1, and Blur
 * Fill's orientation as 0 (auto), 1 (vertical) or 2 (horizontal). */
static int parse_builtin(const char* rest, ts_manifest* m, char* err, size_t err_len, int line) {
    char name[32];
    char key[TS_NAME_MAX * 2];
    const char* cur = rest;
    gs_type t;
    int i, first, count = 0;
    if (m->builtin != GS_TYPE_OFF) return fail(err, err_len, line, "builtin listed twice", NULL);
    if (!ts_text_token(&cur, name, sizeof(name))) return fail(err, err_len, line, "builtin needs a type", NULL);
    t = gs_type_parse(name);
    if (t == GS_TYPE_UNKNOWN || gs_type_is_custom(t) || strcmp(gs_type_name(t), name) != 0)
        return fail(err, err_len, line, "builtin names a built-in type by its name", name);
    m->builtin = t;
    first = gs_param_first(t, &count);
    for (i = first; first >= 0 && i < first + count; i++) {
        const gs_param_row* r = gs_param_row_get(i);
        if (!add_bound(m, r->uniform, r->suffix, r->def, r->min, r->max, r->step, TS_BIND_SLIDER, i, err, err_len, line))
            return 0;
    }
    for (i = 0; i < GS_SWITCH_COUNT; i++) {
        const gs_switch_row* s = &gs_switch_rows()[i];
        if (s->type != t) continue;
        if (!ts_text_join(key, sizeof(key), "bool:", s->suffix) ||
            !add_bound(m, s->uniform, key, 0.0f, 0.0f, 1.0f, 1.0f, TS_BIND_SWITCH, i, err, err_len, line))
            return 0;
    }
    if (t == GS_TYPE_BLUR_FILL &&
        !add_bound(m, "uOrientation", "blurfill.orientation", 0.0f, 0.0f, 2.0f, 1.0f, TS_BIND_ORIENTATION, 0, err,
                   err_len, line))
        return 0;
    if (ts_text_token(&cur, name, sizeof(name))) return fail(err, err_len, line, "trailing text", name);
    return 1;
}

int ts_manifest_param(const ts_manifest* m, const char* uniform) {
    int i;
    for (i = 0; i < m->param_count; i++)
        if (strcmp(m->params[i].uniform, uniform) == 0) return i;
    return -1;
}

int ts_manifest_parse(const char* text, size_t len, ts_manifest* out, char* err, size_t err_len) {
    pending_axes pend[TS_MAX_PASSES]; /* @param scale factors, resolved once every param is read */
    size_t pos = 0;
    int line = 0;
    int have_needs = 0;
    int i;
    memset(out, 0, sizeof(*out));
    out->needs = TS_NEEDS_ES100;
    if (err && err_len) err[0] = '\0';
    while (pos < len) {
        char buf[LINE_MAX_LEN];
        char word[32];
        const char* cur;
        size_t end = pos, n;
        while (end < len && text[end] != '\n') end++;
        n = end - pos;
        line++;
        if (n >= sizeof(buf)) return fail(err, err_len, line, "line too long", NULL);
        memcpy(buf, text + pos, n);
        buf[n] = '\0';
        pos = end + 1;
        cur = buf;
        if (!ts_text_token(&cur, word, sizeof(word))) continue; /* blank */
        if (word[0] == '#') continue;
        if (strcmp(word, "needs") == 0) {
            char v[16];
            if (have_needs) return fail(err, err_len, line, "needs listed twice", NULL);
            if (!ts_text_token(&cur, v, sizeof(v))) return fail(err, err_len, line, "needs needs a value", NULL);
            if (strcmp(v, "es100") == 0) out->needs = TS_NEEDS_ES100;
            else if (strcmp(v, "es300") == 0) out->needs = TS_NEEDS_ES300;
            else if (strcmp(v, "es310") == 0) out->needs = TS_NEEDS_ES310;
            else return fail(err, err_len, line, "unknown GLSL level", v);
            have_needs = 1;
        } else if (strcmp(word, "pass") == 0) {
            if (!parse_pass(cur, out, pend, err, err_len, line)) return 0;
        } else if (strcmp(word, "param") == 0) {
            if (!parse_param(cur, out, err, err_len, line)) return 0;
        } else if (strcmp(word, "builtin") == 0) {
            if (!parse_builtin(cur, out, err, err_len, line)) return 0;
        } else if (strcmp(word, "lut") == 0) {
            if (!parse_lut(cur, out, err, err_len, line)) return 0;
        } else if (strcmp(word, "history") == 0) {
            char v[16];
            long d;
            if (!ts_text_token(&cur, v, sizeof(v)) || !ts_text_int(v, 0, TS_MAX_HISTORY, &d))
                return fail(err, err_len, line, "history depth is 0 to", "16");
            out->history = (int)d;
        } else if (strcmp(word, "feedback") == 0) {
            char v[16];
            long p;
            if (!ts_text_token(&cur, v, sizeof(v)) || !ts_text_int(v, 0, TS_MAX_PASSES - 1, &p))
                return fail(err, err_len, line, "feedback needs a pass index", NULL);
            out->feedback[p] = 1;
        } else if (strcmp(word, "fragcoord-last") == 0) {
            out->fragcoord_last = 1;
        } else {
            return fail(err, err_len, line, "unknown item", word);
        }
    }
    if (out->pass_count == 0) return fail(err, err_len, line, "no pass", NULL);
    for (i = 0; i < TS_MAX_PASSES; i++)
        if (out->feedback[i] && i >= out->pass_count) return fail(err, err_len, line, "feedback of a pass that does not exist", NULL);
    for (i = 0; i < out->pass_count; i++) {
        ts_pass* p = &out->passes[i];
        if (p->sx.factor_param == -2) { /* no scale= given */
            p->sx.factor_param = p->sy.factor_param = -1;
            if (i == out->pass_count - 1) p->sx.type = p->sy.type = TS_SCALE_VIEWPORT;
            continue;
        }
        if (pend[i].x[0]) {
            p->sx.factor_param = ts_manifest_param(out, pend[i].x);
            if (p->sx.factor_param < 0) return fail(err, err_len, 0, "scale names an unknown param", pend[i].x);
        }
        if (pend[i].y[0]) {
            p->sy.factor_param = ts_manifest_param(out, pend[i].y);
            if (p->sy.factor_param < 0) return fail(err, err_len, 0, "scale names an unknown param", pend[i].y);
        }
        if (p->final_logical && i != out->pass_count - 1)
            return fail(err, err_len, 0, "final-logical is for the last pass", p->file);
    }
    return 1;
}

/* ---- The pass graph --------------------------------------------------------------------------- */

static int axis_size(const ts_scale_axis* a, int source, int viewport, const float* param_values) {
    float f = a->factor;
    double v;
    if (a->factor_param >= 0 && param_values) f = param_values[a->factor_param];
    switch (a->type) {
        case TS_SCALE_VIEWPORT: v = (double)viewport * f; break;
        case TS_SCALE_ABSOLUTE: v = (double)f; break;
        case TS_SCALE_SOURCE:
        default: v = (double)source * f; break;
    }
    if (!(v >= 1.0)) return 1;
    if (v > 1e7) return 10000000;
    return (int)floor(v + 0.5);
}

int ts_pass_sizes(const ts_manifest* m, ts_size original, ts_size viewport, const float* param_values,
                  int max_dim, long budget_px, ts_size* out_sizes) {
    ts_size source = original;
    long total = 0;
    int i;
    for (i = 0; i < m->pass_count; i++) {
        const ts_pass* p = &m->passes[i];
        ts_size s;
        s.width = axis_size(&p->sx, source.width, viewport.width, param_values);
        s.height = axis_size(&p->sy, source.height, viewport.height, param_values);
        if (max_dim > 0) {
            if (s.width > max_dim) s.width = max_dim;
            if (s.height > max_dim) s.height = max_dim;
        }
        out_sizes[i] = s;
        total += (long)s.width * (long)s.height;
        source = s;
    }
    if (budget_px > 0 && total > budget_px) return 0;
    return 1;
}

uint32_t ts_pass_frame_count(const ts_pass* p, uint32_t frame_count) {
    if (p->frame_count_mod > 0) return frame_count % (uint32_t)p->frame_count_mod;
    return frame_count;
}

/* ---- Parameter values ------------------------------------------------------------------------- */

int ts_param_file_apply(const ts_manifest* m, const char* text, size_t len, float* values) {
    size_t pos = 0;
    int applied = 0;
    char id[GS_PARAM_ID_MAX];
    float v;
    /* The shared reader reads the file as the custom chains do, and the value is used unclamped. */
    while (gs_param_values_next(text, len, &pos, id, sizeof(id), &v)) {
        int i;
        for (i = 0; i < m->param_count; i++) {
            const ts_param* p = &m->params[i];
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
    for (i = 0; i < m->param_count; i++) {
        const ts_param* p = &m->params[i];
        float v = p->def;
        if (p->bind == TS_BIND_SLIDER) {
            /* The renderengine's parse and clamp, the value Nano's slider shows (GlobalShaderModel.h). */
            v = gs_param_parse(gs_param_row_get(p->bind_index), shader_key(st, p->key));
        } else if (p->bind == TS_BIND_SWITCH) {
            v = gs_parse_bool(shader_key(st, gs_switch_rows()[p->bind_index].suffix), 0) ? 1.0f : 0.0f;
        } else if (p->bind == TS_BIND_ORIENTATION) {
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
