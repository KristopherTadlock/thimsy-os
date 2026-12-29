/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The border ring and the detector joined (BorderGrid.h): Android's ThimsyBorderGrid.cpp in C11 that
 * also compiles as C++. Each function keeps the C++'s name in its comment and its order of steps.
 */
#include "BorderGrid.h"

#include <stdio.h>
#include <string.h>

/* after(): whether frame a comes after frame b, counters that wrap. */
static int bg_after(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

/* sameMultiple() */
static int bg_same_multiple(const tgb_multiple* a, const tgb_multiple* b) {
    return a->factor == b->factor && a->phase == b->phase;
}

/* sameRing(): whether two borders are one ring: the same viewport and frame. */
static int bg_same_ring(const tgb_border* a, const tgb_border* b) {
    return a->valid && b->valid && a->x == b->x && a->y == b->y && a->width == b->width && a->height == b->height &&
           a->frame_width == b->frame_width && a->frame_height == b->frame_height && a->rotation == b->rotation &&
           a->mirrored == b->mirrored;
}

/* sameBorder(): whether two borders give the same grid. */
static int bg_same_border(const tgb_border* a, const tgb_border* b) {
    if (!a->valid || !b->valid) return !a->valid && !b->valid;
    return bg_same_ring(a, b) && bg_same_multiple(&a->mx, &b->mx) && bg_same_multiple(&a->my, &b->my);
}

/* borderLock() */
pg_axis_lock bg_border_lock(const tgb_axis* a) {
    pg_axis_lock lock;
    pg_axis_lock_init(&lock);
    if (a->kind == TGB_NONE) return lock;
    lock.locked = 1;
    lock.grid.s = a->s;
    lock.grid.origin = a->origin;
    lock.grid.n = a->n;
    lock.grid.type = a->kind == TGB_BILINEAR ? PG_BILINEAR : a->kind == TGB_SHARP ? PG_SHARP : PG_PLATEAU;
    lock.grid.ramp = a->kind == TGB_SHARP ? a->ramp : 0.0;
    lock.tap_lo = a->tap_lo;
    lock.tap_hi = a->tap_hi;
    return lock;
}

void bg_grids_init(bg_grids* g) {
    pg_axis_lock_init(&g->x);
    pg_axis_lock_init(&g->y);
    g->crop = g->custom = BG_NONE;
}

/* The taps lambda of borderGrids(). Only a table's size depends on more than the mode, and it takes
 * solving the axis. */
static int bg_taps(const pg_recon_axis* r, bg_workspace* ws) {
    int n;
    if (r->mode != 3) return r->mode == 2 ? 2 : 1;
    n = pg_axis_taps(r, ws->run, PG_MAX_LEN, &ws->cache);
    return n > 0 ? pg_tap_count(ws->run, n) : PG_MAX_TAPS;
}

/* borderGrids() */
bg_grids bg_border_grids(const tgb_border* border, const pg_irect* region, int image_w, int image_h, bg_workspace* ws) {
    bg_grids g;
    tgb_axis ax, ay;
    pg_recon_axis rx, ry;
    int tables, taps_x, taps_y;
    const int w = region->right - region->left, h = region->bottom - region->top;
    bg_grids_init(&g);
    if (!border->valid) return g;
    tgb_axis_of(border, 1, region->left, region->right, image_w, &ax);
    tgb_axis_of(border, 0, region->top, region->bottom, image_h, &ay);
    g.x = bg_border_lock(&ax);
    g.y = bg_border_lock(&ay);
    if (!g.x.locked || !g.y.locked) {
        bg_grids_init(&g);
        return g;
    }
    if (tgb_same_size(border)) {
        g.crop = g.custom = BG_SAME_SIZE;
        return g;
    }
    rx = pg_recon_axis_of(&g.x, region->left, region->right);
    ry = pg_recon_axis_of(&g.y, region->top, region->bottom);
    tables = rx.mode == 3 || ry.mode == 3;
    taps_x = bg_taps(&rx, ws);
    taps_y = bg_taps(&ry, ws);
    /* The buffer's own pixels on both axes: a crop draws no Pass B at all. */
    g.crop = (pg_screen_pixels(&g.x) && pg_screen_pixels(&g.y)) ||
                             tgb_fits(rx.size, ry.size, taps_x, taps_y, tables, w, h, 0)
                     ? BG_LOCKED
                     : BG_DETAIL;
    g.custom = tgb_fits(rx.size, ry.size, taps_x, taps_y, tables, w, h, 1) ? BG_LOCKED : BG_DETAIL;
    return g;
}

/* GridView */
void bg_view_init(bg_view* v) {
    memset(v, 0, sizeof(*v));
    pg_axis_lock_init(&v->x);
    pg_axis_lock_init(&v->y);
    bg_grids_init(&v->grids);
    v->want_lines = PG_ASKED_ALL;
}

bg_case bg_use(const bg_view* v, int custom_preset) { return custom_preset ? v->grids.custom : v->grids.crop; }

/* The axis lambda of locksOf(). Until a check of the ring has confirmed the tracker's lock, the axis has
 * none: the picture may have changed since the ring was read. */
static pg_axis_lock bg_detail_axis(const pg_axis_lock* tracker, int shown, const pg_axis_lock* ring) {
    pg_axis_lock none;
    if (!tracker->locked) return *tracker;
    if (shown) return *ring;
    pg_axis_lock_init(&none);
    return none;
}

/* locksOf() */
void bg_locks_of(const bg_view* v, int custom_preset, pg_axis_lock* x, pg_axis_lock* y) {
    switch (bg_use(v, custom_preset)) {
        case BG_LOCKED:
            *x = v->grids.x;
            *y = v->grids.y;
            return;
        case BG_DETAIL:
            *x = bg_detail_axis(&v->x, v->shown_x, &v->grids.x);
            *y = bg_detail_axis(&v->y, v->shown_y, &v->grids.y);
            return;
        case BG_NONE:
        case BG_SAME_SIZE:
            break;
    }
    *x = v->x;
    *y = v->y;
}

static void bg_no_changes(bg_layer* l) {
    l->change_x.any = l->change_y.any = 0;
    l->change_x.frame = l->change_y.frame = 0;
}

/* LayerGrids::LayerGrids() */
void bg_layer_init(bg_layer* l, const pg_tuning* tuning) {
    pg_tuning_default(&l->defaults);
    pg_tracker_init(&l->tracker, tuning != NULL ? tuning : &l->defaults);
    tgb_init(&l->reader, 0, 0);
    bg_view_init(&l->view);
    l->view.plan = *tgb_plan_of(&l->reader);
    memset(&l->buffer, 0, sizeof(l->buffer));
    l->stale = 1;
    l->custom = 0;
    l->seen = l->asked = 0;
    l->seen_frame = l->asked_frame = 0;
    l->handed = l->seed = 0;
    bg_no_changes(l);
}

/* LayerGrids::begin(): takes a readback's generation; 0 when a newer one has begun. */
static int bg_begin(bg_layer* l, const bg_buffer* b) {
    const int want_lines = l->view.want_lines; /* as the tracker left it, until it has seen a frame */
    if (l->buffer.generation == b->generation && b->generation != 0) return 1;
    if (l->buffer.generation != 0 && !bg_after(b->generation, l->buffer.generation)) return 0;
    l->buffer = *b;
    tgb_init(&l->reader, b->image_w, b->image_h);
    l->stale = 1;
    l->seen = l->asked = 0;
    l->handed = l->seed = 0;
    bg_no_changes(l);
    bg_view_init(&l->view);
    l->view.generation = b->generation;
    l->view.want_lines = want_lines;
    l->view.plan = *tgb_plan_of(&l->reader);
    return 1;
}

/* The confirmed lambda of LayerGrids::update(): the ring was read on the frame an axis locked on, or
 * later, so the lock is this picture's. */
static int bg_confirmed(const bg_layer* l, const pg_axis_lock* lock, const bg_change* change) {
    return lock->locked && l->seen && !(change->any && bg_after(change->frame, l->seen_frame));
}

/* The ask lambda: else the ring is read on the next frame, once for each change. */
static void bg_ask(bg_layer* l, const pg_axis_lock* lock, int shown, const bg_change* change) {
    if (!lock->locked || shown || !change->any || (l->asked && !bg_after(change->frame, l->asked_frame))) return;
    l->asked = 1;
    l->asked_frame = change->frame;
    tgb_set_use(&l->reader, TGB_USE_CHECK_NOW);
}

/* LayerGrids::update(): after either kind of readback, tells the reader what its border is used for,
 * which decides what it reads next and whether the detector runs, and publishes the result. */
static void bg_update(bg_layer* l) {
    bg_view* const v = &l->view;
    if (v->border.valid) {
        const bg_case use = bg_use(v, l->custom);
        tgb_set_use(&l->reader, use == BG_LOCKED ? TGB_USE_LOCKED : use == BG_DETAIL ? TGB_USE_DETAIL : TGB_USE_SAME_SIZE);
        v->shown_x = bg_confirmed(l, &v->x, &l->change_x);
        v->shown_y = bg_confirmed(l, &v->y, &l->change_y);
        if (use == BG_DETAIL) {
            bg_ask(l, &v->x, v->shown_x, &l->change_x);
            bg_ask(l, &v->y, v->shown_y, &l->change_y);
        }
    } else {
        v->shown_x = v->shown_y = 0;
    }
    v->plan = *tgb_plan_of(&l->reader);
    if (!v->plan.detector) {
        /* The border's grid is used: the tracker's is over, and it starts afresh if it is needed. */
        l->stale = 1;
        l->handed = l->seed = 0;
        bg_no_changes(l);
        pg_axis_lock_init(&v->x);
        pg_axis_lock_init(&v->y);
        v->shown_x = v->shown_y = 0;
        v->want_lines = PG_ASKED_ALL;
    }
}

/* seedOf(): a border's lock as the tracker would have it: a multiple at under 1.1 texels per frame pixel
 * steps from texel to texel, a plateau grid, sampled over the whole region. As a sharp one its raw lines
 * would be held to it exactly, which a message fails. The screen's own pixels are no grid to hold. */
static pg_axis_lock bg_seed_of(const pg_axis_lock* border) {
    pg_axis_lock l;
    pg_axis_lock_init(&l);
    if (pg_screen_pixels(border)) return l;
    l = *border;
    l.grid.type = PG_PLATEAU;
    l.grid.ramp = 0.0;
    l.tap_lo = l.tap_hi = 0;
    return l;
}

/* LayerGrids::newGrids(): the border's grids after a change of it, and who holds them. A multiple that
 * ends where the lines can't tell a message from the frame's own detail may only be covered: its grid goes
 * to the tracker, which keeps it or drops it by the picture, as it would have its own. */
static void bg_new_grids(bg_layer* l, const tgb_border* now) {
    bg_view* const v = &l->view;
    const bg_grids was = v->grids;
    const int same = bg_same_ring(now, &v->border);
    const int ended_x = same && v->border.mx.factor > 1 && now->mx.factor == 1;
    const int ended_y = same && v->border.my.factor > 1 && now->my.factor == 1;
    v->grids = bg_border_grids(now, &l->buffer.region, l->buffer.image_w, l->buffer.image_h, &l->ws);
    if ((ended_x && pg_screen_pixels(&v->grids.x)) || (ended_y && pg_screen_pixels(&v->grids.y))) {
        /* With the detector on the tracker has its own locks. */
        if (!v->plan.detector) {
            v->x = bg_seed_of(&was.x);
            v->y = bg_seed_of(&was.y);
            l->handed = (v->x.locked ? 1 : 0) | (v->y.locked ? 2 : 0);
            l->seed = 1;
        }
    } else if (!same || ((!(l->handed & 1) || now->mx.factor > 1) && (!(l->handed & 2) || now->my.factor > 1))) {
        l->handed = 0;
    }
    if (l->handed) v->grids.crop = v->grids.custom = BG_SAME_SIZE;
}

/* LayerGrids::takeBack(): what the tracker was given isn't the grid of this picture. A tracker that holds
 * it on for want of evidence against it has it from the ring alone, so it starts from nothing. */
static void bg_take_back(bg_layer* l) {
    bg_view* const v = &l->view;
    l->handed = l->seed = 0;
    l->stale = 1;
    bg_no_changes(l);
    pg_axis_lock_init(&v->x);
    pg_axis_lock_init(&v->y);
    v->want_lines = PG_ASKED_ALL;
    v->grids = bg_border_grids(&v->border, &l->buffer.region, l->buffer.image_w, l->buffer.image_h, &l->ws);
}

/* The note lambda of LayerGrids::pushProfiles(). */
static void bg_note(const bg_layer* l, const pg_axis_lock* before, const pg_axis_lock* now, uint32_t frame,
                    bg_change* change) {
    if (now->locked && !(before->locked && pg_same_grid(&before->grid, &now->grid, &l->defaults))) {
        change->any = 1;
        change->frame = frame;
    }
}

/* withoutLine(): texel j of a profile, one of the ring's, as its neighbour `pic`, the picture's first or
 * last texel: the step between them goes to j's other side. Else the near-black line would be an edge of
 * the picture that no grid of 2 texels a pixel or under explains. */
static void bg_without_line(pg_profile* p, int j, int pic) {
    const int n = p->n, start = pic > j;
    int k;
    float step;
    if (j < 0 || pic < 0 || j >= n || pic >= n || n < 4) return;
    step = p->f[start ? j : pic];
    p->f[start ? j : pic] = 0.f;
    p->e[pic] = p->f[start ? pic : pic - 1];
    if (start ? j > 0 : j < n - 1) {
        p->f[start ? j - 1 : j] = p->e[j] = p->e[start ? j - 1 : j + 1] = step;
    } else {
        p->e[j] = 0.f;
    }
    p->max_r[j] = p->max_r[pic];
    p->max_g[j] = p->max_g[pic];
    p->max_b[j] = p->max_b[pic];
    p->range[j] = p->range[pic];
    if (p->lines == NULL) return;
    for (k = 0; k < p->line_count * 3; k++) p->lines[(size_t)k * n + j] = p->lines[(size_t)k * n + pic];
}

/* withoutRing(): the viewport's outermost texels on the buffer, on an axis whose region starts at lo. */
static void bg_without_ring(pg_profile* p, int at, int length, int side, int lo) {
    const int first = (at > 0 ? at : 0) - lo, last = (at + length < side ? at + length : side) - 1 - lo;
    if (last - first < 4) return;
    bg_without_line(p, first, first + 1);
    bg_without_line(p, last, last - 1);
}

/* LayerGrids::pushProfiles() */
int bg_push_profiles(bg_layer* l, const bg_buffer* b, uint32_t frame, pg_profile* horizontal, pg_profile* vertical,
                     int64_t time_ns, int* reset) {
    const tgb_border* const ring = &l->view.border;
    pg_axis_lock x, y;
    if (reset != NULL) *reset = 0;
    if (!bg_begin(l, b) || !l->view.plan.detector) return 0;
    if (l->stale) {
        pg_tracker_set_turned(&l->tracker, b->turned);
        pg_tracker_reset(&l->tracker);
        if (l->seed) pg_tracker_hold(&l->tracker, &l->view.x, &l->view.y);
        l->stale = l->seed = 0;
        if (reset != NULL) *reset = 1;
    }
    if (ring->valid) {
        bg_without_ring(horizontal, ring->x, ring->width, b->image_w, b->region.left);
        bg_without_ring(vertical, ring->y, ring->height, b->image_h, b->region.top);
    }
    x = l->tracker.x.lock;
    y = l->tracker.y.lock;
    pg_tracker_push(&l->tracker, horizontal, vertical, time_ns);
    bg_note(l, &x, &l->tracker.x.lock, frame, &l->change_x);
    bg_note(l, &y, &l->tracker.y.lock, frame, &l->change_y);
    l->view.want_lines = pg_tracker_wants_lines(&l->tracker);
    l->view.x = l->tracker.x.lock;
    l->view.y = l->tracker.y.lock;
    if (((l->handed & 1) && !l->view.x.locked) || ((l->handed & 2) && !l->view.y.locked)) bg_take_back(l);
    bg_update(l);
    return 1;
}

/* LayerGrids::pushLines() */
int bg_push_lines(bg_layer* l, const bg_buffer* b, uint32_t frame, int custom_preset, const tgb_plan* plan,
                  const uint8_t* rgba, size_t row_bytes) {
    const tgb_border* border;
    if (!bg_begin(l, b)) return 0;
    l->custom = custom_preset != 0;
    tgb_push(&l->reader, plan, rgba, row_bytes);
    border = tgb_border_of(&l->reader);
    if (tgb_seen(&l->reader)) {
        l->seen = 1;
        l->seen_frame = frame;
    } else if (!border->valid) {
        l->seen = 0;
    }
    if (!bg_same_border(border, &l->view.border)) bg_new_grids(l, border);
    l->view.border = *border;
    if (((l->handed & 1) && tgb_multiple_gone(&l->reader, 1)) || ((l->handed & 2) && tgb_multiple_gone(&l->reader, 0)))
        bg_take_back(l);
    bg_update(l);
    return 1;
}

/* planFrame() */
void bg_plan_frame(const bg_view* view, const bg_buffer* b, int custom_preset, int read_border, int new_frame,
                   int lines_in_flight, int lines_lost, tgb_pace* pace, bg_frame_plan* f) {
    int cap, due;
    if (view->generation == b->generation) {
        f->plan = view->plan;
        bg_locks_of(view, custom_preset, &f->x, &f->y);
    } else {
        tgb_first_plan(b->image_w, b->image_h, &f->plan);
        pg_axis_lock_init(&f->x);
        pg_axis_lock_init(&f->y);
    }
    if (!read_border) {
        memset(&f->plan, 0, sizeof(f->plan));
        f->plan.detector = 1;
    }
    if (lines_lost && f->plan.every == 0 && pace->serial == f->plan.serial && pace->issued > 0) tgb_not_issued(pace);
    cap = f->plan.every > 0 ? BG_MAX_LINES_IN_FLIGHT : 1;
    due = tgb_due(pace, &f->plan, new_frame, lines_in_flight < cap);
    f->lines = (due & TGB_DUE_LINES) != 0;
    if (new_frame) f->plan.still = 0; /* its answer shows a picture of its own */
    f->detector = (due & TGB_DUE_DETECTOR) != 0;
}

/* formatState() */
int bg_format_state(const bg_view* view, int custom_preset, int texel_x, int texel_y, char* out, size_t cap) {
    pg_axis_lock x, y;
    const char* border = "";
    char state[160];
    bg_locks_of(view, custom_preset, &x, &y);
    pg_format_state(&x, &y, texel_x, texel_y, state, sizeof(state));
    switch (bg_use(view, custom_preset)) {
        case BG_NONE:
            break;
        case BG_SAME_SIZE:
            border = " border=same-size";
            break;
        case BG_DETAIL:
            border = " border=detail";
            break;
        case BG_LOCKED:
            border = " border=held";
            break;
    }
    return snprintf(out, cap, "%s%s", state, border);
}

/* formatBorder() */
int bg_format_border(const tgb_border* b, char* out, size_t cap) {
    if (!b->valid) return snprintf(out, cap, "%s", "");
    return snprintf(out, cap, "frame %dx%d in %dx%d at %d,%d turned %d%s, multiples %d/%d %d/%d", (int)b->frame_width,
                    (int)b->frame_height, (int)b->width, (int)b->height, (int)b->x, (int)b->y, 90 * (int)b->rotation,
                    b->mirrored ? " mirrored" : "", (int)b->mx.factor, (int)b->mx.phase, (int)b->my.factor,
                    (int)b->my.phase);
}
