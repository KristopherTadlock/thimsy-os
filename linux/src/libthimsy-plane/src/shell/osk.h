/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Nano's keyboard over a game, the shell's side (osk.c): the store's keys and the bridge's files.
 * Internal; the API is thimsy_plane_osk_* in thimsy/plane.h.
 */
#ifndef THIMSY_PLANE_SHELL_OSK_H
#define THIMSY_PLANE_SHELL_OSK_H

/* Tests only: the clock (CLOCK_MONOTONIC in ms otherwise); NULL puts it back. */
void tp_osk_set_clock(long long (*now_ms)(void));

/* overlay.sock closed (overlay_link.c: the overlay exited, or the stage killed it to start it
 * again): a keyboard that overlay had up is gone with it, so the next thimsy_plane_osk_poll answers
 * THIMSY_PLANE_OSK_CANCEL (core/osk.h, tp_osk_lost). Any thread; takes only the keyboard's own
 * mutex. */
void tp_osk_overlay_lost(void);

#endif /* THIMSY_PLANE_SHELL_OSK_H */
