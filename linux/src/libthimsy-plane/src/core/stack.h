/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Dual-Stack Display's stacked view (DUAL-PANEL-c2; docs/linux/DECISIONS.md CU-DUAL-PANEL-9). On
 * nano-144's RG DS a dual-stack app draws one 640x960 canvas whose top half shows on the top panel
 * and bottom half on the other (the framework's DualStackController). On Linux the session leases
 * such a game both panels in one lease (CU-DUAL-PANEL-8) and names them THIMSY_OUTPUT (the top)
 * and THIMSY_OUTPUT_BELOW (the one under it). The hook then shows the game one connector, the top
 * one, with one mode: both panels' modes stacked, as tall as the two together. The game draws that
 * tall frame; at its mode set and each flip the hook shows the frame's top part on the top panel's
 * CRTC and the rest on the other CRTC, scanned out of the same framebuffer at a y offset. No copy.
 *
 * This file is the pure part: no libdrm. */
#ifndef THIMSY_PLANE_STACK_H
#define THIMSY_PLANE_STACK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A mode's timing: drmModeModeInfo's numbers, which the shell copies in and out. */
typedef struct {
    uint32_t clock; /* kHz */
    uint16_t hdisplay, hsync_start, hsync_end, htotal, hskew;
    uint16_t vdisplay, vsync_start, vsync_end, vtotal, vscan;
    uint32_t vrefresh;
} tp_stack_timing;

/* THIMSY_OUTPUT_BELOW: the lower panel's connector name into out (cap bytes), when the variable
 * names one ("" and anything as long as cap are none). Returns 1 when it does. */
int tp_stack_below(const char* env, char* out, unsigned cap);

/* Whether the stacked view goes with the hook's turn for this launch (tp_turn_degrees): only with
 * none. A turned game's frame is the hook's own copy at one panel's size (core/turn.h), which no
 * second CRTC can scan the rest of, at a quarter turn or at 180 degrees alike; such a game keeps the
 * top panel and its turn (CU-DUAL-PANEL-9). */
int tp_stack_with_turn(int turn_degrees);

/* The stacked mode from the top panel's and the lower panel's: the top's horizontal timing, its
 * vertical timing with the lower panel's lines added to the active part, and the pixel clock grown
 * with the total so the refresh rate the game works out stays the top's. 0 (out untouched) when the
 * two are not the same width, either is empty, or the sum does not fit a mode. */
int tp_stack_mode(const tp_stack_timing* top, const tp_stack_timing* below, tp_stack_timing* out);

/* The mode's name, "WxH", into out (cap bytes, NUL-terminated). */
void tp_stack_mode_name(uint32_t w, uint32_t h, char* out, unsigned cap);

/* Where the lower panel's part starts in the stacked frame: the line the game's y offset y plus the
 * top panel's height. */
uint32_t tp_stack_below_y(uint32_t game_y, const tp_stack_timing* top);

/* A lower-panel flip the kernel refuses with EBUSY (that panel's last flip has not completed) leaves
 * the panel a frame behind the top one. A game that goes on flipping puts that right itself: its
 * next frame goes to both. For a game that does not (held at the gate under the Quick Menu, or
 * stalled), the hook's thread sends the refused frame again: first once the game has not flipped for
 * TP_STACK_RETRY_PERIODS frame periods (the re-shade's rule for "paused or stalled",
 * shadestate.h), then that long after each try the kernel still refuses, TP_STACK_RETRY_TRIES tries
 * in all. Not sooner: a frame sent again while the game still flips would itself be the pending
 * flip that gets the game's next one refused. */
#define TP_STACK_RETRY_PERIODS 2
#define TP_STACK_RETRY_TRIES 5

/* When the frame refused, or last tried, at at_ns is tried next. A frame period under 1 ns (none
 * known) counts as 60 Hz's. */
int64_t tp_stack_retry_at(int64_t at_ns, int64_t frame_period_ns);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_STACK_H */
