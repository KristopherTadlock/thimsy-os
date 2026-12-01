/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The game's framebuffers, as the hook records them at drmModeAddFB* and forgets them at
 * drmModeRmFB / drmModeCloseFB (docs/linux/global-shaders.md 3.1 step 1). Pure: no libdrm, no GL.
 *
 * The kernel reuses framebuffer ids, so an id is never served from a stale record: adding an id
 * that is already recorded replaces the record and hands back the old import to free, and each add
 * gets a new generation. Each record carries an opaque import cookie (the shell's EGLImage and
 * texture); the table never interprets it.
 */
#ifndef THIMSY_PLANE_FBTABLE_H
#define THIMSY_PLANE_FBTABLE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Games cycle two or three buffers; SDL and RetroArch make a framebuffer per GBM buffer. 16 also
 * covers a mode set that makes a new set before the old one is removed. */
#define TP_FB_MAX 16

typedef struct {
    uint32_t fb_id;
    uint32_t width, height;
    uint32_t format;   /* DRM fourcc */
    uint64_t modifier;
    int has_modifier;  /* the game passed DRM_MODE_FB_MODIFIERS */
    uint32_t handles[4], pitches[4], offsets[4];
    int own_handles;   /* handles came from GETFB2 and are the hook's to close */
    /* Set by the table. */
    uint32_t generation;
    uint32_t last_use; /* the table's use clock when it was last found */
    uintptr_t cookie;  /* the shell's import, 0 for none */
    int in_use;
} tp_fb;

typedef struct {
    tp_fb fbs[TP_FB_MAX];
    uint32_t next_generation;
    uint32_t use_clock;
} tp_fbtable;

void tp_fbtable_init(tp_fbtable* t);

/* Records fb (its fb_id must not be 0). An existing record with the same id is replaced; when the
 * table is full, the least recently used record is dropped. Either way the dropped record is
 * copied into *dropped (in_use 1) so the shell can free its import and handles; otherwise
 * dropped->in_use is 0. Returns the new record. */
tp_fb* tp_fbtable_add(tp_fbtable* t, const tp_fb* fb, tp_fb* dropped);

/* Forgets fb_id. Returns 1 and copies the record into *removed when it was recorded. */
int tp_fbtable_remove(tp_fbtable* t, uint32_t fb_id, tp_fb* removed);

/* The record for fb_id, or NULL. Marks it used. */
tp_fb* tp_fbtable_find(tp_fbtable* t, uint32_t fb_id);

/* The fourcc of a legacy drmModeAddFB(depth, bpp), or 0 for a pair with no 32/16-bit RGB format. */
uint32_t tp_legacy_format(uint32_t depth, uint32_t bpp);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_FBTABLE_H */
