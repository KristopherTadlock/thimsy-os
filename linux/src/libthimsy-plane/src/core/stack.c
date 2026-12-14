/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Dual-Stack Display's stacked view: the pure part (stack.h). */
#include "stack.h"

#include <stdio.h>
#include <string.h>

int tp_stack_below(const char* env, char* out, unsigned cap) {
    size_t n;
    if (out == NULL || cap == 0) return 0;
    out[0] = '\0';
    if (env == NULL) return 0;
    n = strlen(env);
    if (n == 0 || n >= cap) return 0;
    memcpy(out, env, n + 1);
    return 1;
}

int tp_stack_with_turn(int turn_degrees) { return turn_degrees == 0; }

int tp_stack_mode(const tp_stack_timing* top, const tp_stack_timing* below, tp_stack_timing* out) {
    uint32_t add, v, vss, vse, vt;
    uint64_t clock;
    if (top == NULL || below == NULL || out == NULL) return 0;
    if (top->hdisplay == 0 || top->vdisplay == 0 || below->vdisplay == 0 || top->vtotal == 0) return 0;
    if (top->hdisplay != below->hdisplay) return 0;
    add = below->vdisplay;
    v = (uint32_t)top->vdisplay + add;
    vss = (uint32_t)top->vsync_start + add;
    vse = (uint32_t)top->vsync_end + add;
    vt = (uint32_t)top->vtotal + add;
    if (vt > 0xffff) return 0;
    clock = ((uint64_t)top->clock * vt + top->vtotal / 2) / top->vtotal;
    if (clock > 0xffffffffull) return 0;
    *out = *top;
    out->vdisplay = (uint16_t)v;
    out->vsync_start = (uint16_t)vss;
    out->vsync_end = (uint16_t)vse;
    out->vtotal = (uint16_t)vt;
    out->clock = (uint32_t)clock;
    return 1;
}

void tp_stack_mode_name(uint32_t w, uint32_t h, char* out, unsigned cap) {
    if (out == NULL || cap == 0) return;
    snprintf(out, cap, "%ux%u", (unsigned)w, (unsigned)h);
}

uint32_t tp_stack_below_y(uint32_t game_y, const tp_stack_timing* top) {
    return game_y + (top != NULL ? top->vdisplay : 0);
}

int64_t tp_stack_retry_at(int64_t at_ns, int64_t frame_period_ns) {
    if (frame_period_ns < 1) frame_period_ns = 16666667;
    return at_ns + TP_STACK_RETRY_PERIODS * frame_period_ns;
}
