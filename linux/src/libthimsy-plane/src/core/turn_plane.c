/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#include "core/turn_plane.h"

#include <string.h>

#include "core/turn.h"

#define MOD_INVALID 0x00ffffffffffffffULL
#define MOD_LINEAR 0ULL

/* struct drm_format_modifier_blob and struct drm_format_modifier (drm_mode.h). */
typedef struct {
    uint32_t version, flags, count_formats, formats_offset, count_modifiers, modifiers_offset;
} blob_head;

typedef struct {
    uint64_t formats;
    uint32_t offset, pad;
    uint64_t modifier;
} blob_mod;

tp_tp_path tp_tp_path_from(const char* env) {
    if (env == NULL) return TP_TP_PATH_AUTO;
    if (strcmp(env, "plane") == 0) return TP_TP_PATH_PLANE;
    if (strcmp(env, "overlay") == 0) return TP_TP_PATH_OVERLAY;
    if (strcmp(env, "copy") == 0) return TP_TP_PATH_COPY;
    return TP_TP_PATH_AUTO;
}

uint32_t tp_tp_rotation(int cw, uint32_t supported) {
    const uint32_t both = TP_TP_ROTATE_0 | TP_TP_REFLECT_X | TP_TP_REFLECT_Y;
    switch (cw) {
        case 0: return supported & TP_TP_ROTATE_0;
        case 90: return supported & TP_TP_ROTATE_270;
        case 180:
            if (supported & TP_TP_ROTATE_180) return TP_TP_ROTATE_180;
            return (supported & both) == both ? both : 0;
        case 270: return supported & TP_TP_ROTATE_90;
        default: return 0;
    }
}

int tp_tp_modifier_ok(uint64_t modifier, int cw, uint32_t pitch_px) {
    const int arm_afbc = (modifier >> 56) == 0x08 && ((modifier >> 52) & 0xfu) == 0;
    if (modifier == MOD_INVALID) return 0;
    if (arm_afbc && (cw == 90 || cw == 270) && (pitch_px == 0 || pitch_px % 64 != 0)) return 0;
    return 1;
}

/* The blob's header, checked against its length: 1 when its tables lie inside it. */
static int head_of(const void* blob, size_t len, blob_head* h) {
    if (blob == NULL || len < sizeof(*h)) return 0;
    memcpy(h, blob, sizeof(*h));
    if (h->formats_offset > len || h->modifiers_offset > len) return 0;
    if (h->count_formats > (len - h->formats_offset) / sizeof(uint32_t)) return 0;
    if (h->count_modifiers > (len - h->modifiers_offset) / sizeof(blob_mod)) return 0;
    return 1;
}

static uint32_t format_at(const void* blob, const blob_head* h, uint32_t i) {
    uint32_t f;
    memcpy(&f, (const char*)blob + h->formats_offset + (size_t)i * sizeof(f), sizeof(f));
    return f;
}

/* Whether the modifier entry m covers format. */
static int entry_has(const void* blob, const blob_head* h, const blob_mod* m, uint32_t format) {
    uint32_t bit;
    for (bit = 0; bit < 64; bit++) {
        const uint64_t i = (uint64_t)m->offset + bit;
        if (!((m->formats >> bit) & 1u)) continue;
        if (i < h->count_formats && format_at(blob, h, (uint32_t)i) == format) return 1;
    }
    return 0;
}

static int lists_format(const tp_tp_plane* p, uint32_t format) {
    int i;
    for (i = 0; i < p->format_count; i++)
        if (p->formats[i] == format) return 1;
    return 0;
}

int tp_tp_modifiers(const tp_tp_plane* p, uint32_t format, int cw, uint32_t pitch_px, uint64_t* out, int max) {
    blob_head h;
    uint32_t i;
    int n = 0;
    if (!head_of(p->in_formats, p->in_formats_len, &h)) {
        if (max > 0 && lists_format(p, format)) out[n++] = MOD_LINEAR;
        return n;
    }
    for (i = 0; i < h.count_modifiers && n < max; i++) {
        blob_mod m;
        memcpy(&m, (const char*)p->in_formats + h.modifiers_offset + (size_t)i * sizeof(m), sizeof(m));
        if (!entry_has(p->in_formats, &h, &m, format) || m.modifier == MOD_INVALID) continue;
        if (cw != 0 && !tp_tp_modifier_ok(m.modifier, cw, pitch_px)) continue;
        out[n++] = m.modifier;
    }
    return n;
}

int tp_tp_accepts(const tp_tp_plane* p, uint32_t format, uint64_t modifier, int has_modifier) {
    const uint64_t want = has_modifier && modifier != MOD_INVALID ? modifier : MOD_LINEAR;
    blob_head h;
    uint32_t i;
    if (!head_of(p->in_formats, p->in_formats_len, &h)) return want == MOD_LINEAR && lists_format(p, format);
    for (i = 0; i < h.count_modifiers; i++) {
        blob_mod m;
        memcpy(&m, (const char*)p->in_formats + h.modifiers_offset + (size_t)i * sizeof(m), sizeof(m));
        if (m.modifier == want && entry_has(p->in_formats, &h, &m, format)) return 1;
    }
    return 0;
}

int tp_tp_formats(const tp_tp_plane* p, uint32_t* out, int max) {
    blob_head h;
    uint32_t i;
    int n = 0;
    if (head_of(p->in_formats, p->in_formats_len, &h)) {
        for (i = 0; i < h.count_formats && n < max; i++) out[n++] = format_at(p->in_formats, &h, i);
        return n;
    }
    for (n = 0; n < p->format_count && n < max; n++) out[n] = p->formats[n];
    return n;
}

/* 1 when a comes before b. */
static int before(const tp_tp_plane* a, const tp_tp_plane* b) {
    if ((a->type == 1) != (b->type == 1)) return a->type == 1;
    if (a->zpos != b->zpos) return a->zpos < b->zpos;
    return a->id < b->id;
}

int tp_tp_rank(const tp_tp_plane* planes, int n, int crtc_index, uint32_t crtc_id, int cw, uint32_t format,
               uint64_t modifier, int has_modifier, uint32_t pitch_px, int* out, int max) {
    int i, j, count = 0;
    if (crtc_index < 0 || crtc_index > 31 || max <= 0) return 0;
    for (i = 0; i < n; i++) {
        const tp_tp_plane* p = &planes[i];
        if (p->type == 2 || !(p->possible_crtcs & (1u << crtc_index))) continue;
        if (p->crtc_id != 0 && p->crtc_id != crtc_id) continue; /* another CRTC's picture */
        if (tp_tp_rotation(cw, p->rotations) == 0 || !tp_tp_accepts(p, format, modifier, has_modifier)) continue;
        if (has_modifier && !tp_tp_modifier_ok(modifier, cw, pitch_px)) continue;
        for (j = count; j > 0 && before(p, &planes[out[j - 1]]); j--)
            if (j < max) out[j] = out[j - 1];
        if (j < max) out[j] = i;
        if (count < max) count++;
    }
    return count;
}

size_t tp_tp_in_formats(const tp_tp_pair* pairs, int n, void* out, size_t cap) {
    uint32_t formats[64];
    uint64_t mods[64];
    blob_head h;
    size_t size;
    int i, k, nf = 0, nm = 0;
    char* o = (char*)out;
    for (i = 0; i < n; i++) {
        for (k = 0; k < nf && formats[k] != pairs[i].format; k++) {
        }
        if (k == nf && nf < 64) formats[nf++] = pairs[i].format;
        for (k = 0; k < nm && mods[k] != pairs[i].modifier; k++) {
        }
        if (k == nm && nm < 64) mods[nm++] = pairs[i].modifier;
    }
    memset(&h, 0, sizeof(h));
    h.version = 1; /* FORMAT_BLOB_CURRENT */
    h.count_formats = (uint32_t)nf;
    h.formats_offset = (uint32_t)sizeof(h);
    h.count_modifiers = (uint32_t)nm;
    h.modifiers_offset = (uint32_t)((sizeof(h) + (size_t)nf * sizeof(uint32_t) + 7u) & ~(size_t)7u);
    size = h.modifiers_offset + (size_t)nm * sizeof(blob_mod);
    if (out == NULL || cap < size) return size;
    memset(out, 0, size);
    memcpy(o, &h, sizeof(h));
    memcpy(o + h.formats_offset, formats, (size_t)nf * sizeof(uint32_t));
    for (k = 0; k < nm; k++) {
        blob_mod m;
        memset(&m, 0, sizeof(m));
        m.modifier = mods[k];
        for (i = 0; i < n; i++) {
            int f;
            if (pairs[i].modifier != mods[k]) continue;
            for (f = 0; f < nf; f++)
                if (formats[f] == pairs[i].format) m.formats |= 1ULL << f;
        }
        memcpy(o + h.modifiers_offset + (size_t)k * sizeof(m), &m, sizeof(m));
    }
    return size;
}

void tp_tp_rects(int launch, int delta, uint32_t src_w, uint32_t src_h, uint32_t mode_w, uint32_t mode_h,
                 const uint64_t own[8], int have_own, uint64_t out[8]) {
    const uint32_t seen_w = tp_turn_swaps(launch) ? mode_h : mode_w;
    const uint32_t seen_h = tp_turn_swaps(launch) ? mode_w : mode_h;
    tp_turn_box b;
    if (have_own) {
        memcpy(out, own, 4 * sizeof(out[0]));
        b.x = (int64_t)own[4];
        b.y = (int64_t)own[5];
        b.w = (int64_t)own[6];
        b.h = (int64_t)own[7];
    } else {
        out[0] = out[1] = 0;
        out[2] = (uint64_t)src_w << 16;
        out[3] = (uint64_t)src_h << 16;
        b.x = b.y = 0;
        b.w = seen_w;
        b.h = seen_h;
    }
    if (delta % 360 != 0)
        b = tp_turn_fit((launch + delta) % 360, (uint32_t)(out[2] >> 16), (uint32_t)(out[3] >> 16), mode_w, mode_h);
    else
        b = tp_turn_box_map(launch, seen_w, seen_h, b);
    out[4] = (uint64_t)b.x;
    out[5] = (uint64_t)b.y;
    out[6] = (uint64_t)b.w;
    out[7] = (uint64_t)b.h;
}
