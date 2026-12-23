/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The turned copy (ORIENT, task D4c; docs/linux/overlay.md 3.3 and Q16). A port whose own SDL2
 * cannot be replaced by Thimsy's (a dlopen'd copy, a static SDL, one built against a newer SDL than
 * Thimsy's) draws its picture at the panel's size with no rotation, so on a portrait panel it would
 * show sideways. nano-144 shows every app upright, whatever it draws with (the owner's answer to
 * Q16: "same behavior as nano-144"), so the hook turns such a game's frames itself:
 *
 *   - The game is shown a landscape panel: every mode it reads (the connector's list, the CRTC's
 *     current one) has its sizes swapped, and every mode it hands back (a mode set, a MODE_ID blob)
 *     is swapped again before the kernel sees it.
 *   - At each flip the game's landscape frame is drawn turned into one of the hook's scanout
 *     buffers at the panel's real size, and that buffer is flipped instead: one copy per frame,
 *     question Q16's cost, measured by check Z6.
 *
 * The session asks for it with THIMSY_TURN_COPY=1 (a definition whose rotation mode is `hook`); the turn is the
 * panel's own rotation (THIMSY_PANEL_ROTATION, tp_panel_rotation). This file is the pure part: no
 * libdrm, EGL or GL. Every space is y-down in memory order, as shade_core.h's geometry. */
#ifndef THIMSY_PLANE_TURN_H
#define THIMSY_PLANE_TURN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The hook's turn for this launch: the panel's rotation (90, 180 or 270, clockwise from picture to
 * panel, as tp_panel_rotation gives it) when THIMSY_TURN_COPY is exactly "1" or "auto", else 0. A
 * landscape panel (rotation 0) never turns. With "auto" (a launch whose program may or may not turn its own
 * picture: a PortMaster port, whose SDL is Thimsy's or its own) a descriptor registered as turned by the
 * program itself (THIMSY_TURN_SELF, which Thimsy's SDL does) is left alone (shell/turn_kms.c). */
int tp_turn_degrees(const char* turn_copy_env, int panel_rotation);

/* 1 when the turn swaps the panel's sizes for the game (90 and 270). */
int tp_turn_swaps(int degrees);

/* A box in a picture of picture_w x picture_h turned clockwise by degrees, in the turned space
 * (picture_h x picture_w for 90 and 270). Works for any unit, 16.16 fixed point included, since the
 * map has whole coefficients. Boxes may lie partly outside the picture (a CRTC_X below 0). */
typedef struct {
    int64_t x, y, w, h;
} tp_turn_box;

tp_turn_box tp_turn_box_map(int degrees, int64_t picture_w, int64_t picture_h, tp_turn_box in);

/* The primary plane's rectangle for the turned buffer, from the game's own (the eight values
 * SRC_X, SRC_Y, SRC_W, SRC_H in 16.16, then CRTC_X, CRTC_Y, CRTC_W, CRTC_H; CRTC_X and CRTC_Y as
 * signed 64-bit values in the uint64_t). fb_w x fb_h is the game's framebuffer; game_mode_w x
 * game_mode_h the mode as the game sees it (landscape). out takes the same eight values: SRC in
 * the turned buffer (fb_h x fb_w for 90 and 270), CRTC on the real mode. */
void tp_turn_rect(int degrees, uint32_t fb_w, uint32_t fb_h, uint32_t game_mode_w, uint32_t game_mode_h,
                  const uint64_t in[8], uint64_t out[8]);

/* The copy's sampling transform: the turned buffer's pixel position (gl_FragCoord in a framebuffer
 * object over a dma-buf, row 0 at y 0) to the game frame's texture coordinate, for a turned buffer
 * of out_w x out_h. Column-major 3x3, as glUniformMatrix3fv takes it with transpose GL_FALSE. */
void tp_turn_uv(int degrees, uint32_t out_w, uint32_t out_h, float m[9]);

/* The Screenshot tile's picture (parity-09, shell/shot.c): the panel as it shows the plane, a
 * mode_w x mode_h picture, black but for the plane's box, turned clockwise by degrees (the inverse
 * of the hook's turn, so the shot is upright; 0 without one). rect is the plane's eight values (as
 * tp_turn_rect's in) for a source of src_w x src_h. Both functions are for a shot of out_w x out_h,
 * mode_h x mode_w for 90 and 270.
 *
 * tp_turn_shot_box: the plane's box clipped to the mode, in the shot's pixels (row 0 at y 0); 0 when
 * nothing of it is on the panel. tp_turn_shot_uv: the shot's pixel position (gl_FragCoord, row 0 at
 * y 0) to the source's texture coordinate, as tp_turn_uv's matrix; meaningful inside the box. */
int tp_turn_shot_box(int degrees, uint32_t mode_w, uint32_t mode_h, const uint64_t rect[8], tp_turn_box* out);
void tp_turn_shot_uv(int degrees, uint32_t mode_w, uint32_t mode_h, uint32_t src_w, uint32_t src_h,
                     const uint64_t rect[8], float m[9]);

/* The live turn (parity item 20): a program that only took its turn at launch is turned by a delta
 * in the hook's copy, into a panel-sized buffer, scaled to fit with black bars when the turned
 * frame's shape differs from the panel's. tp_turn_fit gives the fitted box (in out_w x out_h) for
 * a src_w x src_h frame turned by degrees; tp_turn_uv_fit is tp_turn_uv for that box: an out
 * pixel outside the box maps outside [0,1] (the copy's shader paints it black). */
tp_turn_box tp_turn_fit(int degrees, uint32_t src_w, uint32_t src_h, uint32_t out_w, uint32_t out_h);
/* overlay.sock's `turn <delta>` and `rotation <deg>` carry the session's convention, the
 * counter-clockwise degrees of THIMSY_PANEL_ROTATION and launch.json's rotation (RetroArch's
 * video_rotation); the copy and the shader turn clockwise (tp_panel_rotation's (360 - v) mod 360).
 * Returns that clockwise turn for 0, 90, 180 or 270, and 0 for anything else. */
int tp_turn_clockwise(int session_degrees);
void tp_turn_uv_fit(int degrees, uint32_t src_w, uint32_t src_h, uint32_t out_w, uint32_t out_h,
                    float m[9]);

/* A mode's name as the game should read it: "WxH" or "WxHi" (libdrm's and the kernel's form) with
 * its two numbers swapped, into out (cap bytes, NUL-terminated); any other name is copied as it is.
 * Returns 1 when the name was swapped. */
int tp_turn_mode_name(const char* in, char* out, unsigned cap);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_TURN_H */
