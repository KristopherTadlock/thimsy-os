/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#include "core/fbtable.h"

#include <string.h>

/* drm_fourcc.h's values, spelled out so the core needs no libdrm header. */
#define TP_FOURCC(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

void tp_fbtable_init(tp_fbtable* t) {
    memset(t, 0, sizeof(*t));
    t->next_generation = 1;
}

static tp_fb* slot_of(tp_fbtable* t, uint32_t fb_id) {
    int i;
    for (i = 0; i < TP_FB_MAX; i++)
        if (t->fbs[i].in_use && t->fbs[i].fb_id == fb_id) return &t->fbs[i];
    return NULL;
}

tp_fb* tp_fbtable_add(tp_fbtable* t, const tp_fb* fb, tp_fb* dropped) {
    tp_fb* s;
    int i;
    dropped->in_use = 0;
    if (fb->fb_id == 0) return NULL;
    s = slot_of(t, fb->fb_id);
    if (s == NULL) {
        for (i = 0; i < TP_FB_MAX && s == NULL; i++)
            if (!t->fbs[i].in_use) s = &t->fbs[i];
    }
    if (s == NULL) { /* full: the least recently used goes */
        s = &t->fbs[0];
        for (i = 1; i < TP_FB_MAX; i++)
            if ((int32_t)(t->fbs[i].last_use - s->last_use) < 0) s = &t->fbs[i];
    }
    if (s->in_use) *dropped = *s;
    *s = *fb;
    s->in_use = 1;
    s->cookie = 0;
    s->generation = t->next_generation++;
    if (t->next_generation == 0) t->next_generation = 1;
    s->last_use = ++t->use_clock;
    return s;
}

int tp_fbtable_remove(tp_fbtable* t, uint32_t fb_id, tp_fb* removed) {
    tp_fb* s = slot_of(t, fb_id);
    if (s == NULL) return 0;
    *removed = *s;
    memset(s, 0, sizeof(*s));
    return 1;
}

tp_fb* tp_fbtable_find(tp_fbtable* t, uint32_t fb_id) {
    tp_fb* s = slot_of(t, fb_id);
    if (s) s->last_use = ++t->use_clock;
    return s;
}

uint32_t tp_legacy_format(uint32_t depth, uint32_t bpp) {
    /* drm_mode_legacy_fb_format's table for the formats games use. */
    if (bpp == 32 && depth == 24) return TP_FOURCC('X', 'R', '2', '4');
    if (bpp == 32 && depth == 32) return TP_FOURCC('A', 'R', '2', '4');
    if (bpp == 32 && depth == 30) return TP_FOURCC('X', 'R', '3', '0');
    if (bpp == 16 && depth == 16) return TP_FOURCC('R', 'G', '1', '6');
    if (bpp == 16 && depth == 15) return TP_FOURCC('X', 'R', '1', '5');
    return 0;
}
