/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 */

// The pixel grid from an emulator's border ring.
//
// Thimsy's emulator shader (thimsy-border: sharp bilinear in one pass) writes the viewport's outermost
// screen pixel on each side as (1 + d, 0, 1) / 255, d a 2-bit digit: a near-black ring. Its digits
// (format 5) form 53-pixel tiles end to end along each edge: the sync 3 0 3 0, then 41 data digits,
// then 8 check digits. Data, each field least significant digit first: the frame's width (7 digits),
// its height (7), the viewport's width (7), its height (7), the edge (1: top row, bottom row, left
// column, right column), the tile's number along it (5), the inset (7). Check (tgb_check): h = 0, then
// h = (h * 31 + d + 1) mod 65521 for each data digit d; 8 digits. Rows run along x and own the corners;
// columns run along y from the second row; a tile cut short at an edge's end is 0s. Where the viewport
// runs past the window's first row or column, the shader draws that edge there instead, inset pixels
// in from the viewport's edge.
//
// The reader never sees the whole picture. It publishes a plan (which rows and columns of the game's
// buffer it wants, and how often), the caller copies those lines and pushes them, and the reader
// answers with the border it holds and the next plan. A ring found gives the viewport and the
// emulator's frame, so the native grid is exact. What the lines leave open (a picture turned or
// mirrored on one line, two rings) is read again or reported as no border. One thing the ring doesn't
// say is measured: a frame that only repeats a smaller picture's pixels (320x240 drawn as 640x480) gets
// that picture's grid. It is used only while every scan line is exactly what the smaller picture would
// draw, but for what the emulator laid over it on the screen's own pixels.
//
// Plain C11 that also compiles as C++17: no heap, threads, GPU, clock, I/O or globals but constant
// tables, so Android's SurfaceFlinger and the Linux build carry this file and ThimsyGridBorder.c byte
// for byte. One thread at a time per reader. Positions are whole-buffer pixels, never the layer's
// region. Time is counted in new game frames: a game that stands still shows no new picture, so
// nothing expires.

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TGB_TILE 53       // sync 4 + data 41 + check 8
#define TGB_SYNC 4
#define TGB_DATA 41
#define TGB_MAX_SIDE 4096 // larger buffers: the reader stays off
#define TGB_MAX_RUNS 8    // reading asks for 4 rows and 4 columns anywhere, a run each
#define TGB_MAX_LINES 32  // slots of the line surface
#define TGB_MAX_PLACES 16 // placements told apart in one set of lines
#define TGB_MAX_FACTOR 16
#define TGB_SCANS 10      // scan lines per axis when a multiple is measured

typedef enum {
    TGB_PROBE, // looked at for ring pixels, which name the lines to read
    TGB_RING,  // read for tiles
    TGB_SCAN,  // measured for a multiple
} tgb_role;

typedef struct {     // line k is row (or column) first + k * step
    int32_t columns; // 0: rows, read along x; 1: columns, read along y
    int32_t first, step, count;
    int32_t role;    // a tgb_role; nothing the caller needs
} tgb_run;

typedef struct {
    uint32_t serial;           // changes with every new plan; 0: no lines wanted
    int32_t run_count;         // slots are the runs' lines in order
    tgb_run run[TGB_MAX_RUNS];
    int32_t every;             // 0: once; N: on every Nth new frame until the plan changes
    int32_t wait;              // new frames to let pass first
    int32_t still;             // also runs on compositions without a new frame; never set on a plan that
                               // confirms a tile or measures: it would read the same picture again
    int32_t detector;          // the picture's own detector (Pass A, the tracker) runs too
} tgb_plan;

// Along one buffer axis: whether the frame is a whole multiple of a smaller picture, each pixel of
// which is drawn factor times, and where its pixels start: the edges between them fall before frame
// pixels phase, phase + factor, ...
typedef struct {
    int32_t decided, factor, phase;
} tgb_multiple;

typedef struct {
    int32_t valid;
    int32_t x, y, width, height;       // the viewport in the buffer (as shown); may run past it
    int32_t frame_width, frame_height; // the emulator's frame, before rotation
    int32_t rotation;                  // turned clockwise by rotation * 90 degrees after the shader
    int32_t mirrored;                  // the ring drawn mirrored (GL apps that count rows from below)
    tgb_multiple mx, my;               // along the buffer's x and y
    int32_t tiles, conflicting;        // when it was read: tiles that agreed, and that didn't
} tgb_border;

typedef enum {
    TGB_SEARCH, // no ring known
    TGB_READ,   // ring-coloured lines found: reading them
    TGB_HELD,   // a border is known and was there in the last lines
    TGB_LOST,   // it is still in use, but the last lines didn't show it
} tgb_state;

// What the caller does with the held border (tgb_same_size, tgb_fits).
typedef enum {
    TGB_USE_LOCKED,    // its grid is used and the detector is off: the ring is checked on every frame
    TGB_USE_DETAIL,    // the detector decides when to lock: every 8th frame
    TGB_USE_SAME_SIZE, // not used, the detector does it all: every 8th frame
    TGB_USE_CHECK_NOW, // as TGB_USE_DETAIL, and on the next frame too
} tgb_use;

// Measuring one buffer axis (private to the reader).
typedef struct {
    int32_t eligible;
    int32_t burst, flat;    // measured on every frame; answers in a row too flat to tell
    int32_t factor, phase;  // a multiple seen, not taken yet
    int32_t clean, need;    // measurements in a row that showed it and nothing against it, and wanted
    int32_t last;           // the scan lines of the last one counted (their first)
    int32_t steady;         // frames a multiple has been held
    int32_t doubt, calm;    // frame pixels that didn't fit it, and measurements without any since
    int32_t ended, ended_phase;  // the last multiple held that ended, 0 when there is none
    int32_t gone;           // measurements in a row whose lines no longer show it
} tgb_meter;

// Where the shader samples the frame for one buffer pixel: between the centres of frame pixels `at` and
// at + 1, whose weight is `next`.
typedef struct {
    float next;
    int32_t at;
} tgb_tap;

// One per layer; private, defined here so that callers can embed it. About 90 KB.
typedef struct {
    int32_t width, height, phases;
    tgb_state state;
    tgb_use use;
    tgb_plan plan;
    tgb_border border;
    tgb_border lost;                        // the last border dropped: its lines are looked at again
    tgb_border pending;                     // seen from a single tile, waiting for a second sighting
    int32_t seen;                           // the last push showed the border held
    int32_t misses, reads, failed;
    int32_t probes, phase, frames;          // this search: plans made, the next phase, frames passed
    int32_t since;                          // measuring: checks since the last one
    int32_t pass, shift, scan;              // where the next scan lines lie, and the next single one
    int32_t soon;                           // a multiple ended: measured more often for this many frames
    int32_t looks;                          // checks that saw the ring
    tgb_meter meter[2];
    uint32_t tried[2][TGB_MAX_SIDE / 32];   // rows, columns already read without finding a tile
    uint8_t hits[2][TGB_MAX_SIDE];          // ring pixels a probe saw on each row, column
    uint8_t edge[TGB_MAX_SIDE];             // measuring: boundaries where a clear edge was seen
    uint8_t mark[TGB_MAX_SIDE];             // frame pixels where a scan line doesn't fit
    tgb_tap tap[2][TGB_MAX_SIDE];           // the held border's, along x and along y
    uint16_t change[TGB_MAX_SIDE];          // and the change there on one line
} tgb_reader;

// The first plan for a buffer of this size, as tgb_init sets it: for the render thread, before the
// reader has answered for a new buffer.
void tgb_first_plan(int width, int height, tgb_plan* out);
// A new buffer, region or orientation: everything starts over.
void tgb_init(tgb_reader* r, int width, int height);

// One readback: the pixels of `plan`'s lines (the plan it was issued with, not necessarily the current
// one), RGBA8888, slot k at rgba + k * row_bytes. Pushed in the order issued. A caller that issued a
// `still` plan on a new frame clears `still` in the copy it pushes: two such readbacks in a row are two
// pictures. Returns 1 when the border or the plan changed.
int tgb_push(tgb_reader* r, const tgb_plan* plan, const uint8_t* rgba, size_t row_bytes);

const tgb_border* tgb_border_of(const tgb_reader* r); // valid in TGB_HELD, and in TGB_LOST
const tgb_plan* tgb_plan_of(const tgb_reader* r);
tgb_state tgb_state_of(const tgb_reader* r);
// Whether the last push showed the ring of the border held (one read from it included). An answer to an
// older plan, without that ring's lines, shows nothing and leaves the state as it was.
int tgb_seen(const tgb_reader* r);

// Whether the multiple that was held along the buffer's x (along_x) or y, and ended, isn't in the picture any
// more: twice in a row hardly a scan line showed it. 0 while most of the picture still shows it, so that
// only something over it can have ended it, and while there is too little detail to tell.
int tgb_multiple_gone(const tgb_reader* r, int along_x);

// Sets the plan's detector flag and how often the ring is checked. A new border starts as
// TGB_USE_SAME_SIZE or TGB_USE_LOCKED. Returns 1 when the plan changed.
int tgb_set_use(tgb_reader* r, tgb_use use);

// Pacing on the render thread, zeroed for a new generation. tgb_due is called once per composition.
typedef struct {
    uint32_t serial;
    int32_t frames, issued;
} tgb_pace;
#define TGB_DUE_LINES 1    // issue the plan's lines
#define TGB_DUE_DETECTOR 2 // run the detector
// can_issue: 0 while the readbacks in flight are at their cap; the lines are then not due yet, and a
// plan that was due stays due (a one-shot plan isn't used up).
int tgb_due(tgb_pace* p, const tgb_plan* plan, int new_frame, int can_issue);
// The lines tgb_due asked for couldn't be drawn or read back: due again in 32 new frames.
void tgb_not_issued(tgb_pace* p);

typedef enum {
    TGB_NONE,
    TGB_SCREEN,   // the screen's own pixels: a frame larger than its viewport, or within 1.1 of it
    TGB_BILINEAR, // the shader's integer prescale is 1
    TGB_SHARP,    // steps between native pixels over `ramp` buffer pixels
} tgb_kind;

// One buffer axis's grid: native pixel k, 0 <= k < n, spans [origin + k * s, origin + (k + 1) * s).
typedef struct {
    tgb_kind kind;
    int32_t n;              // only the pixels on the screen
    double s, origin, ramp; // origin relative to lo
    int32_t tap_lo, tap_hi; // relative to lo: the texels that may be sampled, the ring left out
} tgb_axis;

// The border's grid on the buffer's x (along_x) or y. lo, hi: the layer's region on it; len: the
// buffer's side.
void tgb_axis_of(const tgb_border* b, int along_x, int lo, int hi, int len, tgb_axis* out);

// Whether the border says nothing about the grid: the frame is exactly the viewport's size (an
// emulator that scaled the picture before the shader, or a true 1:1 one) and isn't a multiple on both
// axes. The detector decides then.
int tgb_same_size(const tgb_border* b);

// Whether rebuilding nx * ny native pixels costs no more than the detector's passes did, so that the
// border may lock outright. taps: texels per axis (1 or 2, or the exact taps' count, with tables).
int tgb_fits(int nx, int ny, int taps_x, int taps_y, int tables, int region_w, int region_h, int custom);

// The format, for tests and synthetic frames: the check of a tile's TGB_DATA digits, and the digit at
// position i of an edge len pixels long.
uint32_t tgb_check(const int32_t* data);
int tgb_encode_digit(int frame_width, int frame_height, int view_width, int view_height, int edge, int i,
                     int len, int inset);

#ifdef __cplusplus
}
#endif
