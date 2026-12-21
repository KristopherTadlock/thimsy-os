/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#include "core/bfi.h"

#include <stdlib.h>
#include <string.h>

static int truthy(const char* v) {
    return v && (strcmp(v, "true") == 0 || strcmp(v, "1") == 0 || strcmp(v, "yes") == 0 || strcmp(v, "on") == 0);
}

tp_bfi_settings tp_bfi_parse(const char* enable, const char* mode, const char* black_floor) {
    tp_bfi_settings s;
    char* end = NULL;
    double floor_v;
    s.enabled = truthy(enable);
    s.mode = TP_BFI_MODE_CTM;
    if (mode && strcmp(mode, "layer") == 0)
        s.mode = TP_BFI_MODE_LAYER;
    else if (mode && strcmp(mode, "gamma") == 0)
        s.mode = TP_BFI_MODE_GAMMA;
    s.black_floor = 0.0;
    if (black_floor && *black_floor) {
        floor_v = strtod(black_floor, &end);
        if (end != black_floor) s.black_floor = floor_v;
    }
    if (!(s.black_floor >= 0.0)) s.black_floor = 0.0; /* NaN and negatives */
    if (s.black_floor > 1.0) s.black_floor = 1.0;
    return s;
}

const char* tp_bfi_mode_name(tp_bfi_mode mode) {
    switch (mode) {
        case TP_BFI_MODE_LAYER: return "layer";
        case TP_BFI_MODE_GAMMA: return "gamma";
        case TP_BFI_MODE_CTM:
        default: return "ctm";
    }
}

void tp_bfi_init(tp_bfi* b, int64_t refresh_period_ns) {
    memset(b, 0, sizeof(*b));
    b->refresh_period_ns = refresh_period_ns > 0 ? refresh_period_ns : 16666667;
    b->next_frame_id = 1;
}

int tp_bfi_active(const tp_bfi* b) { return b->enabled && !b->menu_up && !b->disabled_for_launch; }

/* The cadence starts again at the next flip: nothing held, nothing shown. */
static void restart(tp_bfi* b) {
    b->pending_id = 0;
    b->pending_at_ns = 0;
    b->shown_id = 0;
    b->shown_at_ns = 0;
    b->black_since_content = 0;
    b->next_content_due_ns = 0;
}

void tp_bfi_set_enabled(tp_bfi* b, int enabled) {
    if (b->enabled == !!enabled) return;
    b->enabled = !!enabled;
    restart(b);
    if (!b->enabled) b->started_logged = 0;
}

void tp_bfi_set_menu_up(tp_bfi* b, int menu_up) {
    if (b->menu_up == !!menu_up) return;
    b->menu_up = !!menu_up;
    restart(b);
}

void tp_bfi_set_periods(tp_bfi* b, int64_t refresh_period_ns, int64_t content_period_ns) {
    if (refresh_period_ns > 0) b->refresh_period_ns = refresh_period_ns;
    if (content_period_ns > 0) b->content_period_ns = content_period_ns;
}

int64_t tp_bfi_next_vblank(const tp_bfi* b, int64_t t) {
    const int64_t p = b->refresh_period_ns;
    int64_t d, q;
    if (b->last_vblank_ns == 0) return t + p;
    d = t - b->last_vblank_ns;
    q = d / p;
    if (d < 0 && d % p != 0) q -= 1; /* floor, not truncation */
    return b->last_vblank_ns + (q + 1) * p;
}

/* When the next content frame may show after one shown at shown_at_ns: one content refresh and
 * at least one black refresh, so two refreshes on; later when the game's own frames come
 * slower than that. */
static int64_t content_due(const tp_bfi* b, int64_t shown_at_ns) {
    int64_t due = shown_at_ns + 2 * b->refresh_period_ns;
    if (b->content_period_ns > 0 && shown_at_ns + b->content_period_ns > due) due = shown_at_ns + b->content_period_ns;
    return due;
}

/* How long without a game flip before the last frame is shown again: two content intervals. A
 * paused or loading game then flickers on its last frame, as SurfaceFlinger's BFI does, instead
 * of going black. */
static int64_t stall_after(const tp_bfi* b) {
    int64_t gap = 2 * b->refresh_period_ns;
    if (b->content_period_ns > gap) gap = b->content_period_ns;
    return 2 * gap;
}

uint64_t tp_bfi_flip(tp_bfi* b, int64_t now_ns, uint64_t* dropped_id, int64_t* dropped_event_ns) {
    const uint64_t id = b->next_frame_id++;
    if (dropped_id) *dropped_id = 0;
    if (dropped_event_ns) *dropped_event_ns = 0;
    b->last_flip_ns = now_ns;
    if (!tp_bfi_active(b)) return id;
    if (b->pending_id) {
        b->dropped_id = b->pending_id;
        b->dropped_event_ns = tp_bfi_next_vblank(b, b->pending_at_ns);
        b->dropped_count++;
        if (dropped_id) *dropped_id = b->dropped_id;
        if (dropped_event_ns) *dropped_event_ns = b->dropped_event_ns;
    }
    b->pending_id = id;
    b->pending_at_ns = now_ns;
    return id;
}

tp_bfi_show tp_bfi_vblank(tp_bfi* b, int64_t vblank_ns, uint64_t* frame_id) {
    if (frame_id) *frame_id = 0;
    b->last_vblank_ns = vblank_ns;
    if (!tp_bfi_active(b)) return TP_BFI_SHOW_NOTHING;
    if (b->shown_id == 0) {
        /* The cadence's first frame shows at once. */
        if (b->pending_id == 0) return TP_BFI_SHOW_NOTHING;
        if (frame_id) *frame_id = b->pending_id;
        return TP_BFI_SHOW_CONTENT;
    }
    if (!b->black_since_content) {
        /* The first refresh after content is black, always. */
        b->black_since_content = 1;
        return TP_BFI_SHOW_BLACK;
    }
    /* Half a refresh of tolerance: a vblank's timestamp jitters around the grid. */
    if (vblank_ns + b->refresh_period_ns / 2 < b->next_content_due_ns) return TP_BFI_SHOW_BLACK;
    if (b->pending_id) {
        if (frame_id) *frame_id = b->pending_id;
        return TP_BFI_SHOW_CONTENT;
    }
    if (vblank_ns - b->last_flip_ns >= stall_after(b)) {
        if (frame_id) *frame_id = b->shown_id;
        return TP_BFI_SHOW_REPEAT;
    }
    return TP_BFI_SHOW_BLACK;
}

void tp_bfi_shown(tp_bfi* b, uint64_t frame_id, int64_t at_ns) {
    if (frame_id != 0 && frame_id == b->pending_id) b->pending_id = 0;
    b->shown_id = frame_id;
    b->shown_at_ns = at_ns;
    b->black_since_content = 0;
    b->next_content_due_ns = content_due(b, at_ns);
}

void tp_bfi_content_shown(tp_bfi* b, int64_t at_ns) {
    b->shown_id = b->next_frame_id++;
    b->shown_at_ns = at_ns;
    b->pending_id = 0;
    b->black_since_content = 0;
    b->next_content_due_ns = content_due(b, at_ns);
    b->last_flip_ns = at_ns;
}

void tp_bfi_drop_pending(tp_bfi* b) {
    if (b->pending_id == 0) return;
    b->dropped_id = b->pending_id;
    b->dropped_count++;
    b->pending_id = 0;
}

int tp_bfi_note_miss(tp_bfi* b, int64_t now_ns) {
    unsigned i, kept = 0;
    if (b->disabled_for_launch) return 1;
    for (i = 0; i < b->miss_count && i < 3; i++)
        if (now_ns - b->miss_times_ns[i] < 1000000000LL) b->miss_times_ns[kept++] = b->miss_times_ns[i];
    b->miss_count = kept;
    if (b->miss_count < 3) b->miss_times_ns[b->miss_count++] = now_ns;
    if (b->miss_count >= 3) {
        b->disabled_for_launch = 1;
        return 1;
    }
    return 0;
}
