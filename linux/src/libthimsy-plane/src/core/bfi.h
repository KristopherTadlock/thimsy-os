/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Black Frame Insertion's cadence (parity item 15): pure decisions on an injected clock.
 * One content refresh, then black refreshes until the next content frame is due, and always at
 * least one black refresh after shown content. No refresh gate: the same rule runs at 59.96 Hz
 * (every other 60 fps frame dropped) and at 120 Hz (none dropped).
 *
 * The shell (shell/bfi_kms.c) holds every game flip while BFI runs and asks tp_bfi_vblank at each
 * real vblank what the next refresh shows; it reports what it actually put on screen with
 * tp_bfi_shown (a held frame, or the last one again) and tp_bfi_content_shown (a frame that
 * passed through without being held).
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

/* Parse the three ported keys' values (NULL = unset). Enable defaults off; mode defaults ctm as
 * Nano's row does (the shell falls back to layer, logged, where the CRTC or the game lacks it);
 * black floor defaults 0, is clamped to 0..1 and is read with a decimal point whatever locale the
 * game set. An unknown mode reads as ctm, the row's default. */
tp_bfi_settings tp_bfi_parse(const char* enable, const char* mode, const char* black_floor);
const char* tp_bfi_mode_name(tp_bfi_mode mode);

typedef enum {
    TP_BFI_SHOW_CONTENT = 0, /* this refresh shows the held frame (*frame_id) */
    TP_BFI_SHOW_BLACK,       /* this refresh is black */
    TP_BFI_SHOW_NOTHING,     /* off, menu up, disabled, or no frame yet: the shell commits nothing */
    TP_BFI_SHOW_REPEAT,      /* the game has stalled: its last frame (*frame_id) is shown again */
} tp_bfi_show;

typedef struct {
    int enabled;
    int menu_up;
    int disabled_for_launch; /* 3 missed black refreshes in one second */
    int64_t refresh_period_ns;
    int64_t content_period_ns; /* the game's measured frame period; 0 = unknown */
    uint64_t next_frame_id;
    uint64_t pending_id;  /* held frame waiting for a content refresh; 0 none */
    int64_t pending_at_ns;
    uint64_t shown_id;    /* the frame on screen, or last shown; 0 none since the cadence started */
    int64_t shown_at_ns;  /* the vblank it was shown at */
    int black_since_content;
    int64_t next_content_due_ns;
    int64_t last_flip_ns;   /* the game's last flip, for the stall rule */
    int64_t last_vblank_ns; /* the last vblank asked about: the phase of the refresh grid */
    uint64_t dropped_id;    /* most recent dropped frame */
    int64_t dropped_event_ns; /* the vblank it would have shown at without BFI */
    unsigned dropped_count;
    int64_t miss_times_ns[3];
    unsigned miss_count;
    int started_logged;
} tp_bfi;

void tp_bfi_init(tp_bfi* b, int64_t refresh_period_ns);
void tp_bfi_set_enabled(tp_bfi* b, int enabled);
/* The menu going up or down restarts the cadence: the frame under the menu is not BFI's, and the
 * first flip after the menu closes is shown at the next refresh. */
void tp_bfi_set_menu_up(tp_bfi* b, int menu_up);
void tp_bfi_set_periods(tp_bfi* b, int64_t refresh_period_ns, int64_t content_period_ns);
int tp_bfi_active(const tp_bfi* b);
/* The cadence starts again at the next flip (the mode changed, or the CRTC went off): nothing held,
 * nothing shown, and no black until then. */
void tp_bfi_restart(tp_bfi* b);

/* The first vblank strictly after t on the refresh grid anchored at the last vblank asked about
 * (t itself plus one refresh when no vblank is known yet). */
int64_t tp_bfi_next_vblank(const tp_bfi* b, int64_t t);

/* A game flip arrived at now_ns. Returns its frame id (monotonic from 1). If a held frame is
 * replaced, *dropped_id names it and *dropped_event_ns is the vblank it would have shown at without
 * BFI (the next vblank after its flip), where its page-flip event belongs. When BFI is not active,
 * nothing is held: the caller shows the frame and calls tp_bfi_content_shown. */
uint64_t tp_bfi_flip(tp_bfi* b, int64_t now_ns, uint64_t* dropped_id, int64_t* dropped_event_ns);

/* Decides the refresh at vblank_ns (times must increase). On TP_BFI_SHOW_CONTENT and
 * TP_BFI_SHOW_REPEAT, *frame_id is the frame to show; nothing changes until the shell calls
 * tp_bfi_shown, so a refused commit is tried again at the next vblank. On black or nothing,
 * *frame_id is 0. Black is decided once per content refresh; the shell keeps it on screen. */
tp_bfi_show tp_bfi_vblank(tp_bfi* b, int64_t vblank_ns, uint64_t* frame_id);

/* The shell put frame_id (the held frame, or the shown one again) on screen at vblank at_ns. */
void tp_bfi_shown(tp_bfi* b, uint64_t frame_id, int64_t at_ns);

/* A frame the core never held (a flip that passed through) is on screen from at_ns: it becomes the
 * shown frame, a held frame is forgotten, and the next vblank is black. */
void tp_bfi_content_shown(tp_bfi* b, int64_t at_ns);

/* The held frame could not be shown (refused twice, or its framebuffer removed): forgotten. */
void tp_bfi_drop_pending(tp_bfi* b);

/* A black refresh the shell committed was refused or missed its vblank. Returns 1 when this miss
 * disabled BFI for the launch (3 misses within one second). */
int tp_bfi_note_miss(tp_bfi* b, int64_t now_ns);

#endif
