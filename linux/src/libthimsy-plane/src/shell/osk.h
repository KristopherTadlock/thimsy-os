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

#endif /* THIMSY_PLANE_SHELL_OSK_H */
