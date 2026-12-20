/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Black Frame Insertion's cadence (parity item 15): pure decisions on an injected clock.
 * One content refresh, then black refreshes until the next content frame is due, and always
 * at least one black refresh after shown content. No refresh gate: the same rule runs at
 * 59.96 Hz (every other 60 fps frame dropped) and at 120 Hz (none dropped).
 */
#ifndef THIMSY_PLANE_CORE_BFI_H
#define THIMSY_PLANE_CORE_BFI_H

#include <stdint.h>

typedef enum {
    TP_BFI_MODE_LAYER = 0,
    TP_BFI_MODE_CTM,
    TP_BFI_MODE_GAMMA,
} tp_bfi_mode;

typedef struct {
    int enabled;
    tp_bfi_mode mode;
    double black_floor; /* 0..1 */
} tp_bfi_settings;

/* Parse the three ported keys' values (NULL = unset). Enable defaults off; mode defaults
 * ctm as Nano's row does (the shell falls back to layer, logged, where the CRTC lacks it);
 * black floor defaults 0 and is clamped. Unknown mode reads as ctm, the row's default. */
tp_bfi_settings tp_bfi_parse(const char* enable, const char* mode, const char* black_floor);
const char* tp_bfi_mode_name(tp_bfi_mode mode);

typedef enum {
    TP_BFI_SHOW_CONTENT = 0, /* this vblank shows the pending/shown content frame */
    TP_BFI_SHOW_BLACK,       /* this vblank is a black refresh */
    TP_BFI_SHOW_NOTHING,     /* disabled/menu/no frame: the shell commits nothing */
} tp_bfi_show;

typedef struct {
    int enabled;
    int menu_up;
    int disabled_for_launch; /* 3 solo-commit misses in one second */
    int64_t refresh_period_ns;
    int64_t content_period_ns; /* measured/declared game frame period; 0 = one per refresh pair */
    uint64_t next_frame_id;
    uint64_t pending_id;  /* held frame awaiting a content refresh; 0 none */
    int64_t pending_at_ns;
    uint64_t shown_id;    /* frame on screen / last shown */
    int64_t shown_at_ns;  /* vblank time it was shown */
    int black_since_content;
    int64_t next_content_due_ns;
    uint64_t dropped_id;  /* most recent dropped frame, for its event */
    int64_t dropped_event_ns;
    unsigned dropped_count;
    int64_t miss_times_ns[3];
    unsigned miss_count;
    int started_logged;
} tp_bfi;

void tp_bfi_init(tp_bfi* b, int64_t refresh_period_ns);
void tp_bfi_set_enabled(tp_bfi* b, int enabled, int64_t now_ns);
void tp_bfi_set_menu_up(tp_bfi* b, int menu_up, int64_t now_ns);
void tp_bfi_set_periods(tp_bfi* b, int64_t refresh_period_ns, int64_t content_period_ns);

/* A game flip arrived at now_ns. Returns its frame id (monotonic from 1). If a pending
 * frame is replaced, dropped_id and dropped_event_ns name it and the vblank at which its
 * page-flip event is due (the next content refresh it would have shown at). When BFI is
 * off/menu up/disabled, the frame is simply the shown frame and nothing is held. */
uint64_t tp_bfi_flip(tp_bfi* b, int64_t now_ns, uint64_t* dropped_id, int64_t* dropped_event_ns);

/* Decide the vblank at vblank_ns (sequence is the caller's; times must increase).
 * On TP_BFI_SHOW_CONTENT, *frame_id is the frame to show (pending if any, else shown).
 * On black/nothing, *frame_id is 0. */
tp_bfi_show tp_bfi_vblank(tp_bfi* b, int64_t vblank_ns, uint64_t* frame_id);

/* The shell's solo black commit missed its vblank. Returns 1 when this miss disabled BFI
 * for the launch (3 misses within one second). */
int tp_bfi_note_miss(tp_bfi* b, int64_t now_ns);

#endif
