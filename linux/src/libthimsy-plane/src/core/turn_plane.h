/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The turn by a display plane (docs/linux/DECISIONS.md CU-TURN-1; docs/linux/overlay.md 3.3): which plane
 * of the panel's CRTC can show a program's own buffer turned, what the program is told about it, and
 * where the picture goes on the panel. The pure part: no libdrm, EGL or GL (src/shell/turn_kms.c has
 * those). Angles are clockwise from the picture to the panel, as tp_panel_rotation gives them; DRM's
 * rotation property counts counter-clockwise.
 *
 * Thimsy's SDL has its own copy of two of these rules for its OpenGL ES windows (THIMSY_RankPlanes and
 * THIMSY_ModifierUsable in linux/gpl/patches/sdl2 and sdl3, which are under SDL's licence); the shared
 * fixture tests/fixtures/turn_planes.txt keeps the two alike. */
#ifndef THIMSY_PLANE_TURN_PLANE_H
#define THIMSY_PLANE_TURN_PLANE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* DRM_MODE_ROTATE_* and DRM_MODE_REFLECT_* (drm_mode.h). */
#define TP_TP_ROTATE_0 (1u << 0)
#define TP_TP_ROTATE_90 (1u << 1)
#define TP_TP_ROTATE_180 (1u << 2)
#define TP_TP_ROTATE_270 (1u << 3)
#define TP_TP_REFLECT_X (1u << 4)
#define TP_TP_REFLECT_Y (1u << 5)

#define TP_TP_PLANES 32

/* THIMSY_TURN_PATH, for tests and comparisons on a device: nothing set takes the plane where one does
 * it and the copy elsewhere. */
typedef enum {
    TP_TP_PATH_AUTO = 0,
    TP_TP_PATH_PLANE,   /* never the copy */
    TP_TP_PATH_OVERLAY, /* as AUTO, but never the primary plane turned in place */
    TP_TP_PATH_COPY     /* never a rotating plane */
} tp_tp_path;

typedef struct {
    uint32_t id;
    int type;                /* TP_PLANE_*: 0 overlay, 1 primary, 2 cursor */
    uint32_t possible_crtcs; /* bit i: the CRTC at index i */
    uint32_t crtc_id;        /* the CRTC it is on now, 0 for none */
    uint32_t rotations;      /* what its rotation property offers; 0 without one */
    uint64_t zpos;
    const uint32_t* formats; /* the formats it lists, for a plane without IN_FORMATS */
    int format_count;
    const void* in_formats;  /* its IN_FORMATS blob, or NULL */
    size_t in_formats_len;
} tp_tp_plane;

/* A format and a modifier. */
typedef struct {
    uint32_t format;
    uint64_t modifier;
} tp_tp_pair;

tp_tp_path tp_tp_path_from(const char* env);

/* The rotation property's value for a turn of cw degrees on a plane that offers supported, or 0 when it
 * cannot: half a turn is ROTATE_180, or both reflections where a plane has only those (VOP2's). */
uint32_t tp_tp_rotation(int cw, uint32_t supported);

/* Whether a rotated plane may scan out a buffer with this modifier, pitch_px pixels from line to line:
 * never DRM_FORMAT_MOD_INVALID; an Arm AFBC modifier at 90 or 270 only when the pitch is a multiple of
 * 64 pixels (the kernel's rockchip_drm_vop2.c refuses the rest). Whether a linear buffer may be rotated
 * is the kernel's answer to a test commit. */
int tp_tp_modifier_ok(uint64_t modifier, int cw, uint32_t pitch_px);

/* Whether the plane lists the format with the modifier; has_modifier 0: with no modifier named, which a
 * plane takes as linear. */
int tp_tp_accepts(const tp_tp_plane* p, uint32_t format, uint64_t modifier, int has_modifier);

/* The planes that could show a buffer turned on the CRTC at crtc_index (whose id is crtc_id), best
 * first, as indexes into planes: not a cursor, not on another CRTC, offering the turn and listing the
 * buffer's format and modifier; the primary first, then by zpos, then by id. Each still has to pass a
 * test commit. Writes up to max and returns how many. */
int tp_tp_rank(const tp_tp_plane* planes, int n, int crtc_index, uint32_t crtc_id, int cw, uint32_t format,
               uint64_t modifier, int has_modifier, uint32_t pitch_px, int* out, int max);

/* The modifiers the plane lists for format, up to max: with cw 0 all of them, else those it can turn
 * at this pitch. Returns how many. */
int tp_tp_modifiers(const tp_tp_plane* p, uint32_t format, int cw, uint32_t pitch_px, uint64_t* out, int max);

/* The formats a plane lists, from its IN_FORMATS blob or its format list. */
int tp_tp_formats(const tp_tp_plane* p, uint32_t* out, int max);

/* An IN_FORMATS blob (struct drm_format_modifier_blob) with these pairs, at most 64 formats. Returns its
 * size, with nothing written when out is NULL or cap is too small. */
size_t tp_tp_in_formats(const tp_tp_pair* pairs, int n, void* out, size_t cap);

/* The rectangle, in the order of tp_turn_rect, that shows a program's src_w x src_h buffer turned by a
 * plane on a panel whose mode is mode_w x mode_h. launch is the turn the program was given its mode for
 * (at 90 and 270 it sees mode_h x mode_w); delta is the live turn on top. own, when have_own, is the
 * rectangle the program set, in the mode it sees. SRC stays the program's: the plane reads the buffer as
 * it is. With a live turn the picture is fitted into the panel. */
void tp_tp_rects(int launch, int delta, uint32_t src_w, uint32_t src_h, uint32_t mode_w, uint32_t mode_h,
                 const uint64_t own[8], int have_own, uint64_t out[8]);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_TURN_PLANE_H */
