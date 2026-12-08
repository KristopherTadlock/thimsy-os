/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Which plane carries the menu (menu_plane.h). Pure.
 */
#include "core/menu_plane.h"

#include <stdio.h>
#include <string.h>

/* ---- IN_FORMATS ------------------------------------------------------------------------------- */

/* drm_mode.h's layouts, read with memcpy so an unaligned blob is no fault. */
typedef struct {
    uint32_t version, flags, count_formats, formats_offset, count_modifiers, modifiers_offset;
} blob_head;

typedef struct {
    uint64_t formats;
    uint32_t offset, pad;
    uint64_t modifier;
} blob_mod;

/* For one format: whether linear is offered, and its AFBC modifiers. */
static int read_format(const void* blob, size_t len, uint32_t format, int* linear, uint64_t* afbc, int* afbc_count,
                       int afbc_cap) {
    const unsigned char* b = (const unsigned char*)blob;
    blob_head h;
    uint32_t i, fi = 0xffffffffu;
    *linear = 0;
    *afbc_count = 0;
    if (blob == NULL || len < sizeof(h)) return 0;
    memcpy(&h, b, sizeof(h));
    if ((uint64_t)h.formats_offset + (uint64_t)h.count_formats * 4u > len) return 0;
    if ((uint64_t)h.modifiers_offset + (uint64_t)h.count_modifiers * sizeof(blob_mod) > len) return 0;
    for (i = 0; i < h.count_formats; i++) {
        uint32_t f;
        memcpy(&f, b + h.formats_offset + (size_t)i * 4u, 4);
        if (f == format) {
            fi = i;
            break;
        }
    }
    if (fi == 0xffffffffu) return 1; /* a good blob without this format */
    for (i = 0; i < h.count_modifiers; i++) {
        blob_mod m;
        memcpy(&m, b + h.modifiers_offset + (size_t)i * sizeof(blob_mod), sizeof(m));
        /* bit k of formats applies to formats[offset + k] */
        if (fi < m.offset || fi - m.offset >= 64u || !((m.formats >> (fi - m.offset)) & 1u)) continue;
        if (m.modifier == TP_MOD_LINEAR) *linear = 1;
        else if (TP_MOD_IS_AFBC(m.modifier) && *afbc_count < afbc_cap) afbc[(*afbc_count)++] = m.modifier;
    }
    return 1;
}

int tp_plane_read_in_formats(const void* blob, size_t len, uint32_t format, tp_plane_info* p) {
    int linear, count;
    uint64_t mods[TP_PLANE_MODS];
    if (!read_format(blob, len, format, &linear, mods, &count, TP_PLANE_MODS)) return 0;
    p->argb_linear = linear;
    p->argb_afbc = count > 0;
    p->afbc_count = count;
    memcpy(p->afbc_mods, mods, sizeof(uint64_t) * (size_t)count);
    return 1;
}

int tp_plane_read_in_formats_xrgb(const void* blob, size_t len, tp_plane_info* p) {
    int linear, count;
    uint64_t mods[TP_PLANE_MODS];
    if (!read_format(blob, len, TP_FMT_XRGB8888, &linear, mods, &count, TP_PLANE_MODS)) return 0;
    p->xrgb_linear = linear;
    return 1;
}

/* ---- The pick --------------------------------------------------------------------------------- */

/* The zpos a plane ends at: its immutable value, or the end of its range we set it to. */
static uint64_t top_z(const tp_plane_info* p) { return p->zpos_immutable ? p->zpos_value : p->zpos_max; }
static uint64_t bottom_z(const tp_plane_info* p) { return p->zpos_immutable ? p->zpos_value : p->zpos_min; }

void tp_plane_pick_menu(const tp_plane_info* planes, int n, int crtc_index, uint32_t crtc_id, const char* driver,
                        tp_plane_pick* out) {
    uint32_t bit;
    int i, any_zpos = 0, best = -1, best_score = 0;
    uint64_t best_z = 0;
    const tp_plane_info* g;
    memset(out, 0, sizeof(*out));
    out->menu = out->primary = out->game = -1;
    out->alpha = TP_ALPHA_PREMULT;
    if (planes == NULL || n <= 0 || crtc_index < 0 || crtc_index >= 32) {
        snprintf(out->reason, sizeof(out->reason), "the game's CRTC is unknown");
        return;
    }
    bit = 1u << crtc_index;

    /* The CRTC's primary: the one on this CRTC now, else the first that can be. */
    for (i = 0; i < n; i++) {
        if (planes[i].type != TP_PLANE_PRIMARY || !(planes[i].possible_crtcs & bit)) continue;
        if (planes[i].crtc_id == crtc_id) {
            out->primary = i;
            break;
        }
        if (out->primary < 0) out->primary = i;
    }
    /* The game's plane: the highest one an atomic game uses, else the primary. */
    out->game = out->primary;
    for (i = 0; i < n; i++) {
        if (!planes[i].game_uses || !(planes[i].possible_crtcs & bit)) continue;
        if (out->game < 0 || !planes[out->game].game_uses || planes[i].zpos_value > planes[out->game].zpos_value)
            out->game = i;
    }
    for (i = 0; i < n; i++)
        if ((planes[i].possible_crtcs & bit) && planes[i].has_zpos) any_zpos = 1;
    if (out->game < 0) {
        snprintf(out->reason, sizeof(out->reason), "no primary plane on the game's CRTC");
        return;
    }
    g = &planes[out->game];

    for (i = 0; i < n; i++) {
        const tp_plane_info* p = &planes[i];
        int score;
        uint64_t z = 0;
        if (!(p->possible_crtcs & bit) || i == out->game || p->game_uses) continue;
        if (tp_plane_busy_elsewhere(p, crtc_id)) continue; /* another CRTC shows it (4.3, docked) */
        if (!p->argb_linear && !p->argb_afbc) continue;
        if (p->type == TP_PLANE_CURSOR) {
            /* Path (b): only on a CRTC with a fixed order, where the cursor is on top. */
            if (any_zpos || !TP_MENU_CURSOR_PATH_ON_FIXED_ORDER || !p->argb_linear) continue;
            score = 3;
        } else if (p->type == TP_PLANE_PRIMARY) {
            /* The primary only when the game shows its frames on another plane (Z5). */
            if (i != out->primary || out->game == out->primary) continue;
            if (!p->argb_linear) continue; /* the linear set (2A.3) */
            score = 2;
        } else {
            score = p->argb_linear ? 2 : 1;
        }
        if (p->has_zpos && g->has_zpos) {
            z = top_z(p);
            if (z <= bottom_z(g)) continue; /* cannot sit above the game */
        } else if (p->has_zpos) {
            z = top_z(p); /* the game's plane has no zpos: the menu's is still set explicitly */
        } else if (g->has_zpos) {
            continue; /* no way to order it above the game's plane */
        }
        if (best < 0 || score > best_score || (score == best_score && z > best_z)) {
            best = i;
            best_score = score;
            best_z = z;
        }
    }
    if (best < 0) {
        snprintf(out->reason, sizeof(out->reason), "no plane above the game's on this CRTC");
        return;
    }
    {
        const tp_plane_info* m = &planes[best];
        out->menu = best;
        out->kind = m->type == TP_PLANE_CURSOR ? TP_PICK_CURSOR : TP_PICK_PLANE;
        out->menu_on_primary = best == out->primary;
        out->nano_allocates = !m->argb_linear && m->argb_afbc;
        if (m->has_zpos && !m->zpos_immutable) {
            out->set_zpos = 1;
            out->zpos = m->zpos_max;
        }
        if (g->has_zpos && !g->zpos_immutable && m->has_zpos) {
            out->set_game_zpos = 1;
            out->game_zpos = g->zpos_min;
        }
        if (m->has_blend && m->blend_premult_ok) {
            out->set_blend = 1;
            out->blend = m->blend_premult;
            out->alpha = TP_ALPHA_PREMULT;
        } else if (driver != NULL && strcmp(driver, "sun4i-drm") == 0) {
            out->alpha = TP_ALPHA_STRAIGHT; /* TODO(Z1): the H700 mixer's form, confirmed on the device */
        } else {
            out->alpha = TP_ALPHA_PREMULT;
        }
        if (m->has_alpha && m->alpha_max > 0) {
            out->set_alpha = 1;
            out->alpha_value = m->alpha_max;
        }
        snprintf(out->reason, sizeof(out->reason), "%s plane %u%s",
                 out->kind == TP_PICK_CURSOR ? "cursor" : out->menu_on_primary ? "primary" : "overlay",
                 (unsigned)m->id, out->nano_allocates ? " (AFBC)" : "");
    }
}
