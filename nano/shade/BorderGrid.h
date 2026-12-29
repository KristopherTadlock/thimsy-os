/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Joins the two ways of finding a layer's native pixels: an emulator's border ring, read by
 * ThimsyGridBorder.h (exact, a few lines of the buffer), and the picture's own grid, found by
 * PixelGrid.h's tracker from Pass A's profiles. A ring that is there wins, and the tracker and Pass A
 * stop; without one everything is as if there were no reader.
 *
 * Everything decided about the two is here, with no GL, no threads and no heap: bg_layer is the worker
 * thread's side of one layer, bg_plan_frame the drawing thread's, from the last bg_view the worker
 * published.
 *
 * A port of Android's ThimsyBorderGrid (frameworks/native/libs/renderengine/skia/filters/
 * ThimsyBorderGrid.cpp and .h in patches/thimsy, gridborder59 7557d331) with the same rules in the same
 * order. Its C++ is the reference until SurfaceFlinger moves to this copy with PixelGrid.h's (SA1): a
 * host test runs both in step on Android's own tests and requires the same views, locks, plans and
 * state texts after every readback and frame (linux/src/libthimsy-shade/tests/border/). C11 that also
 * compiles as C++, as PixelGrid.h; the game process must not need a C++ runtime for it.
 */
#ifndef THIMSY_BORDER_GRID_H
#define THIMSY_BORDER_GRID_H

#include <stddef.h>
#include <stdint.h>

#include "PixelGrid.h"
#include "ThimsyGridBorder.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What a known border is used for. */
typedef enum {
    BG_NONE = 0,  /* no border, or too little of it on the screen: the detector decides */
    BG_SAME_SIZE, /* it says nothing about the grid (tgb_same_size): the detector decides */
    /* Rebuilding its grid would cost more than the detector's passes do (tgb_fits): the detector
     * decides when an axis locks, and it then locks to the border's grid. */
    BG_DETAIL,
    BG_LOCKED     /* both axes are the border's; the detector is off */
} bg_case;

/* The scratch of the tap counts, about 0.9 MB; only a border whose grid needs tap tables touches it. */
typedef struct {
    pg_tap_cache cache;
    pg_tap_run run[PG_MAX_LEN];
} bg_workspace;

/* One axis of a border as a lock: never outside the ring, whose own pixels aren't the picture's. */
pg_axis_lock bg_border_lock(const tgb_axis* axis);

/* A border's grid on a layer's region, and what it is used for: by 4:3 and 8:7 Cropped, and by a
 * custom preset (which always draws Pass B, so the border may cost more there). */
typedef struct {
    pg_axis_lock x, y;
    bg_case crop, custom;
} bg_grids;
void bg_grids_init(bg_grids* g);
bg_grids bg_border_grids(const tgb_border* border, const pg_irect* region, int image_w, int image_h, bg_workspace* ws);

/* The buffer a readback was made of. A new size, region or orientation is a new generation; 0 is
 * none. */
typedef struct {
    uint32_t generation;
    int image_w, image_h;
    pg_irect region;
    int turned; /* texel x is the game's vertical axis */
} bg_buffer;

/* What the worker publishes for the drawing thread. */
typedef struct {
    uint32_t generation;
    pg_axis_lock x, y;    /* the tracker's; unlocked while the detector is off */
    int want_lines;       /* the tracker wants Pass A's raw lines: 0, or what for (pg_tracker_wants_lines) */
    tgb_plan plan;        /* the lines to read next, and whether the detector runs */
    tgb_border border;    /* valid while there is one */
    bg_grids grids;       /* its grid */
    int shown_x, shown_y; /* detail: the tracker's lock was made on a picture that still had this border */
} bg_view;
void bg_view_init(bg_view* v);
bg_case bg_use(const bg_view* v, int custom_preset);

/* The locks to draw with. */
void bg_locks_of(const bg_view* v, int custom_preset, pg_axis_lock* x, pg_axis_lock* y);

/* The frame an axis's tracker lock was last made or changed on. */
typedef struct {
    int any;
    uint32_t frame;
} bg_change;

/* The worker's side of one layer, about 2.4 MB: allocated once per game. One thread at a time. */
typedef struct {
    pg_tuning defaults;
    pg_tracker tracker;
    tgb_reader reader;
    bg_view view;
    bg_buffer buffer;
    int stale;            /* the tracker starts over with the next profile */
    int custom;           /* the kind of shader the last lines were read for */
    int seen;             /* the border was on the lines of frame seen_frame */
    uint32_t seen_frame;
    bg_change change_x, change_y;
    int asked;            /* a check of the ring was asked for, for a lock changed on asked_frame */
    uint32_t asked_frame;
    /* A held multiple ended where a message can't be told from the frame's own detail (under 1.1 screen
     * pixels per frame pixel): the tracker was given its grid, on x (1), y (2) or both, to hold and to
     * judge. Over when it drops one of them, the reader sees nothing of the multiple any more
     * (tgb_multiple_gone), the multiple is back or the ring changes. */
    int handed;
    int seed;             /* view.x and view.y are that grid, the tracker has yet to take it */
    bg_workspace ws;
} bg_layer;

/* tuning NULL: the default. */
void bg_layer_init(bg_layer* l, const pg_tuning* tuning);

/* Pass A's result. frame counts the generation's new game frames, for both kinds of readback. 0: not
 * used (an old generation's, or late, after the detector stopped). *reset (may be NULL): the tracker
 * was started over before it. While there is a border its lines are taken out of the two profiles, so
 * that the picture is measured as if the emulator drew none. */
int bg_push_profiles(bg_layer* l, const bg_buffer* buffer, uint32_t frame, pg_profile* horizontal,
                     pg_profile* vertical, int64_t time_ns, int* reset);
/* The lines of plan, as tgb_push takes them. 0 for an old generation's. */
int bg_push_lines(bg_layer* l, const bg_buffer* buffer, uint32_t frame, int custom_preset, const tgb_plan* plan,
                  const uint8_t* rgba, size_t row_bytes);

/* What the drawing thread does for one composition of a layer that is analysed. */
typedef struct {
    tgb_plan plan;     /* the lines to read, when lines */
    int lines;
    int detector;      /* run Pass A */
    pg_axis_lock x, y; /* draw with these */
} bg_frame_plan;

/* The line readbacks in flight at most: a repeating plan's, and one that is read once. */
#define BG_MAX_LINES_IN_FLIGHT 3

/* view: the last published. pace: the layer's own, zeroed when a generation starts. read_border 0: the
 * reader is off (a layer's switch between the two starts a new generation). lines_lost: a line readback
 * has failed since the last call; a plan that is read once is then due again. Called once per
 * composition. */
void bg_plan_frame(const bg_view* view, const bg_buffer* buffer, int custom_preset, int read_border, int new_frame,
                   int lines_in_flight, int lines_lost, tgb_pace* pace, bg_frame_plan* out);

/* sys.gammaos.shader.crop.state: pg_format_state's, then " border=held", "detail" or "same-size" while
 * there is a border. As snprintf returns. */
int bg_format_state(const bg_view* view, int custom_preset, int texel_x, int texel_y, char* out, size_t cap);
/* The border itself, for the log; "" without one. As snprintf returns. */
int bg_format_border(const tgb_border* b, char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_BORDER_GRID_H */
