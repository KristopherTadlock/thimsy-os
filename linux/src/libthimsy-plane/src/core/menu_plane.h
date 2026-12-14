/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Which plane carries the menu over the game's CRTC (docs/linux/overlay.md 4.3), from the planes
 * the shell read from the kernel. Pure: the shell fills tp_plane_info from drmModeGetPlane and the
 * planes' properties, and this decides. The rules are general, not a table per chip, so a device
 * kernel that differs from mainline (ROCKNIX's VOP2 window reorder) still gets a correct answer;
 * check Z0's plane dump is what confirms each family:
 *
 *   - the game's plane is the CRTC's primary, or the plane an atomic game put its framebuffer on;
 *   - the menu plane is another plane of that CRTC (possible_crtcs) that takes ARGB8888, linear
 *     (the hook's dumb buffers) or ARM AFBC only (VOP2's Cluster0: Nano allocates the buffers),
 *     and that no other CRTC is showing now: a plane shared between CRTCs is free for the game's
 *     only while the other is off (the docked ARC: Cluster0 on VP0, the HDMI CRTC, while the
 *     panel's VP1 is off; PLANE-DISPLAY);
 *   - it must sit above the game's plane: its zpos is set to its maximum, the game plane's to its
 *     minimum where that is mutable; with no zpos property on either, the driver's fixed order
 *     puts overlay and cursor planes above the primary (RK3326's VOP, win0 < win1 < win2);
 *   - on a CRTC whose planes have no zpos at all, a cursor plane that takes linear ARGB8888 is
 *     preferred and gives path (b) (RK3326's win2: no flip conversion is needed); otherwise an
 *     overlay plane gives path (a), linear before AFBC;
 *   - the alpha form: premultiplied where the plane has "pixel blend mode" (set to
 *     "Pre-multiplied"); straight on sun4i-drm, whose mixer never sets its premultiply bit (H700);
 *     premultiplied otherwise (VOP's fixed blend). Check Z1 confirms the form on each family.
 */
#ifndef THIMSY_PLANE_MENU_PLANE_H
#define THIMSY_PLANE_MENU_PLANE_H

#include <stddef.h>
#include <stdint.h>

#include "core/menu_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* DRM's plane types (drm_mode.h's DRM_PLANE_TYPE_*), so the core needs no libdrm header. */
#define TP_PLANE_OVERLAY 0
#define TP_PLANE_PRIMARY 1
#define TP_PLANE_CURSOR 2

#define TP_FOURCC(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define TP_FMT_ARGB8888 TP_FOURCC('A', 'R', '2', '4')
#define TP_FMT_XRGB8888 TP_FOURCC('X', 'R', '2', '4')
#define TP_MOD_LINEAR 0ull
#define TP_MOD_INVALID 0x00ffffffffffffffull
/* drm_fourcc.h: DRM_FORMAT_MOD_VENDOR_ARM is 0x08, and an ARM modifier whose type nibble (bits 52
 * to 55) is 0 is AFBC. */
#define TP_MOD_IS_AFBC(m) (((((uint64_t)(m)) >> 56) == 0x08ull) && (((((uint64_t)(m)) >> 52) & 0xfull) == 0ull))

#define TP_PLANE_MODS 8

/* The cursor plane on a CRTC with no zpos (RK3326's win2) carries the menu by path (b). Whether
 * win2 takes a full-panel ARGB8888 buffer is check Z8; if it does not, set this to 0 and RK3326
 * uses path (a) on win1 (overlay.md 2A.4 b). TODO(Z8): confirm on an RK3326 device. */
#define TP_MENU_CURSOR_PATH_ON_FIXED_ORDER 1

typedef struct {
    uint32_t id;
    int type;                /* TP_PLANE_* */
    uint32_t possible_crtcs; /* bit i: the CRTC at index i of drmModeGetResources */
    uint32_t crtc_id, fb_id; /* the plane's current state */
    int argb_linear;         /* takes ARGB8888 with the linear modifier (or with no modifier list) */
    int argb_afbc;           /* takes ARGB8888 with an AFBC modifier */
    int xrgb_linear;         /* takes XRGB8888 linear: path (d)'s opaque frame on a primary */
    uint64_t afbc_mods[TP_PLANE_MODS];
    int afbc_count;
    int has_zpos, zpos_immutable;
    uint64_t zpos_min, zpos_max, zpos_value; /* the range, and the current value */
    int has_alpha;
    uint64_t alpha_max;
    int has_blend, blend_premult_ok;
    uint64_t blend_premult; /* the "pixel blend mode" enum value named "Pre-multiplied" */
    int game_uses;          /* an atomic game put a framebuffer on it */
} tp_plane_info;

typedef enum { TP_PICK_NONE = 0, TP_PICK_PLANE, TP_PICK_CURSOR } tp_pick_kind;

typedef struct {
    tp_pick_kind kind;  /* PLANE: path (a); CURSOR: path (b); NONE: (c) or (d) */
    int menu;           /* index into the planes, -1 for none */
    int primary;        /* the CRTC's primary plane, -1 when none was found */
    int game;           /* the plane the game shows its frames on (the primary, or its own) */
    int nano_allocates; /* the menu plane takes only AFBC: Nano allocates set 0 */
    int menu_on_primary;/* the menu plane is the primary (an atomic game on another plane, Z5) */
    tp_alpha_form alpha;
    int set_zpos;
    uint64_t zpos;
    int set_game_zpos;
    uint64_t game_zpos;
    int set_blend;
    uint64_t blend;
    int set_alpha;
    uint64_t alpha_value;
    char reason[96];
} tp_plane_pick;

/* A plane another CRTC is showing now (its CRTC_ID is set and is not crtc_id): never the menu's,
 * which would take it from that CRTC's picture. */
static inline int tp_plane_busy_elsewhere(const tp_plane_info* p, uint32_t crtc_id) {
    return p->crtc_id != 0 && p->crtc_id != crtc_id;
}

/* Picks the menu plane for the CRTC at crtc_index (crtc_id is its object id). driver is
 * drmGetVersion's name ("rockchip", "sun4i-drm", "meson", "msm"), or NULL. */
void tp_plane_pick_menu(const tp_plane_info* planes, int n, int crtc_index, uint32_t crtc_id, const char* driver,
                        tp_plane_pick* out);

/* Reads an IN_FORMATS blob (struct drm_format_modifier_blob, drm_mode.h) for one format: whether
 * the linear modifier is offered and which AFBC modifiers are, into the plane info. Returns 0 for a
 * blob that is not one (too short, offsets out of range); the plane info is then unchanged. */
int tp_plane_read_in_formats(const void* blob, size_t len, uint32_t format, tp_plane_info* p);

/* As tp_plane_read_in_formats, for XRGB8888's linear entry only. */
int tp_plane_read_in_formats_xrgb(const void* blob, size_t len, tp_plane_info* p);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_MENU_PLANE_H */
