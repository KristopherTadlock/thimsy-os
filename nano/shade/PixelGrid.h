/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The pixel-grid detector, shared by both builds (OA-78, OA-79 Q16; docs/linux/
 * slang-global-shaders.md 7.3.2). It finds, per axis, the native pixel grid an emulator scaled its
 * frame from, from the per-column and per-row profiles Pass A measures on the game's picture, keeps
 * a stable lock on it across frames, and plans Pass B (the native image), Pass C (the draw) and a
 * custom preset's native view. 4:3 Cropped and 8:7 Cropped use it behind Sharpen Pixels
 * (persist.gammaos.shader.crop.reconstruct); every custom preset whose target is surface runs on the
 * native image it rebuilds.
 *
 * A port of Android's ThimsyPixelGrid (frameworks/native/libs/renderengine/skia/filters/
 * ThimsyPixelGrid.cpp and .h in patches/thimsy's frameworks-native part, nano-144 ad08f59d, 2b90598d,
 * ed72365b, 3ba12d96: grids from 1.1 to 1.5 texels per pixel through the exact fit of raw lines,
 * pixel_grid_plan.md section 16, and builds 49 and 50: sharp grids, fractions of coarse grids, the
 * art-grid check, overlays, snap-back and the verified lock), with the same rules, tuning and arithmetic, step for step, and
 * Android's crop geometry (gammaCropScale, ThimsySurfaceFilter.h). Until Android's SurfaceFlinger moves to this copy at its
 * next AOSP window (SA1), its C++ is the reference: a host test runs both on the same synthetic
 * frames and requires the same locks after every frame (linux/src/libthimsy-shade/tests/
 * pixel_grid_parity.cpp, `make check`).
 *
 * C11 that also compiles as C++ (Android will include it from C++): no heap, no global state, no
 * threads, no GL and no I/O; the clock is passed in. The caller owns every buffer: a pg_tracker
 * (about 1.4 MB, with its workspace) is allocated once per game and reset when the picture's region
 * changes, and a profile that carries raw lines points at PG_LINES_LEN floats the caller owns (about
 * 0.4 MB). Profiles longer than PG_MAX_LEN (a frame wider or taller than 4096 pixels) are refused, and
 * that frame is then not analysed.
 *
 * Positions are in the analysed region's texel units: texel j covers [j, j + 1).
 */
#ifndef THIMSY_PIXEL_GRID_H
#define THIMSY_PIXEL_GRID_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PG_MAX_LEN 4096        /* the longest profile: a frame's width or height */
#define PG_MAX_WINDOWS 16      /* tuning.windows is held to 2 .. this */
#define PG_MAX_PHASES 16       /* the bob detector's history; tuning.bob_pairs is held to 14 */
#define PG_MAX_NATIVE_OUTPUT 4096
#define PG_EXACT_LINES 8       /* kExactLines: the raw lines Pass A reads per axis for the exact fit */
#define PG_PASS_A_ROWS (4 + 2 * PG_EXACT_LINES) /* Pass A's rows with the raw lines (kPassARows) */
#define PG_LINES_LEN (PG_EXACT_LINES * 3 * PG_MAX_LEN) /* floats a profile's raw lines take at most */
#define PG_MAX_TAPS 6          /* kMaxTaps: Pass B's taps per pixel and axis, from the tap tables */
#define PG_TAP_ROWS 2          /* kTapRows: rows of an axis's tap table */
#define PG_TAP_CACHE 8192      /* slots of pg_tap_cache (a power of two, twice PG_MAX_LEN) */

/* ---- Tuning ----------------------------------------------------------------------------------- */

typedef struct {
    /* Pass A */
    int sample_lines;          /* lines summed per profile index */
    float dead_zone2;          /* second difference, per channel */
    float dead_zone1;          /* first difference, per channel */
    /* Span */
    float black_level;         /* every channel's largest value at or below: a black bar */
    float uniform_level;       /* spread at or below: uniform; also the colour match */
    /* Evidence */
    int min_events;            /* indices with energy */
    float min_energy;          /* in-span E + F sum */
    int windows;               /* phase-fit windows */
    float window_min_share;    /* of the energy, for a window to count */
    int min_windows;
    /* Candidates */
    double s_min;
    double s_max;
    /* Under exact_below texels per pixel a grid's events overlap on every texel and only the exact
     * fit of the raw sample lines (pg_exact_fit) can confirm it: its residual per degree of freedom
     * at most exact_rms_max, and at least exact_contrast_min times lower than half a pixel off. */
    double exact_below;
    double exact_rms_max;
    double exact_contrast_min;
    /* A spacing a pixel off over the span fitting this much worse, on acquisition. */
    double exact_spacing_contrast_min;
    double exact_rms_against;  /* a held fine lock's fit above: decisively wrong */
    /* Coherence */
    double rho_acquire;
    double rho_hold;
    double rho_decisive;
    double rho_against;        /* the locked grid's coherence below: decisively wrong */
    double origin_tolerance;   /* cycles: agreement between frames and with the span */
    double hold_phase_tolerance;
    double fit_rms_max;
    double fit_rms_decisive;
    double off_grid_max;       /* energy share farther than a texel from the grid */
    /* Frames */
    float duplicate_share;     /* of the in-span energy */
    float duplicate_level;     /* channel maxima and spread */
    int lock_frames;           /* distinct frames that agree, to lock */
    int lock_frames_doubtful;
    int refine_frames;
    int span_change_frames;
    int bob_pairs;
    double bob_tolerance;      /* cycles away from 1/2 */
    int64_t bob_hold_ns;
    /* A lock whose content has stayed at least a native pixel inside it at one end for this long
     * counts as moved: content that widened it and went away (an on-screen notification in the black
     * bar) no longer holds its count or grid, so it snaps back to the picture. Both ends shrunk is a
     * move at once; one end waits this long, as dark scenery at one edge may come back. */
    int64_t snap_back_ns;
    /* A held lock is checked again on up to this many distinct frames when an on-screen notification
     * in a bar comes or goes, and when the other axis's lock changes while this one is suspect (made
     * while the other axis had no lock, or with a notification up): a coarser grid that a fresh
     * estimate finds decisively on lock_frames of them replaces it; one that finds the lock's own grid
     * ends the check, not the suspicion. Also when a bilinear lock under 2 texels per pixel becomes much
     * more coherent than the frames it was made on: a menu that hid the grid it is the alias of has
     * closed. */
    int verify_frames;
} pg_tuning;

/* Android's Tuning defaults. */
void pg_tuning_default(pg_tuning* t);

/* ---- Profiles (Pass A's output) --------------------------------------------------------------- */

/* One axis of Pass A's output. Index j is texel column j (horizontal axis) or row j (vertical). */
typedef struct {
    int n;
    float e[PG_MAX_LEN];      /* second-difference energy at texel j */
    float f[PG_MAX_LEN];      /* first-difference energy at the boundary j + 1 */
    float max_r[PG_MAX_LEN];  /* largest red, green and blue on the sample lines */
    float max_g[PG_MAX_LEN];
    float max_b[PG_MAX_LEN];
    float range[PG_MAX_LEN];  /* spread: the largest of the channels' max - min on the sample lines */
    /* The raw lines along the axis (texel rows for the horizontal axis, columns for the vertical one),
     * spread evenly across it like the sample lines: line l's channel c at index j is
     * lines[(l * 3 + c) * n + j]. `lines` is storage the caller owns, at least PG_LINES_LEN floats, or
     * NULL (a profile that never carries them); line_count is 0 when Pass A didn't read them. */
    float* lines;
    int line_count;
    /* What the raw lines were asked for: pg_tracker_wants_lines's answer that Pass A was drawn with, some
     * frames before this one's push. 0: not known, taken as PG_ASKED_ALL. */
    int asked;
} pg_profile;

/* What wants the raw lines: the tries of schedule [0] or [1] (pg_axis_tracker's fine_wait), and all of
 * it. PG_ASKED_AGAIN: the frames after a grid was found (fine_again). */
#define PG_ASKED_AGAIN 4
#define PG_ASKED_ALL 7

/* n entries, all 0, and no raw lines (the storage stays). 0 when n is negative or over PG_MAX_LEN
 * (p->n is then 0). */
int pg_profile_resize(pg_profile* p, int n);

/* The sample lines Pass A sums: line r of `lines`, across an axis of `across` texels. */
int pg_sample_line(int r, int lines, int across);

/* The texel row (horizontal axis) or column (vertical) raw line l of `lines` is read from, across an
 * axis of `across` texels (exactLine). */
int pg_exact_line(int l, int lines, int across);

/* What Pass A computes, on an RGBA8888 image region: the reference the GPU passes follow (SkSL on
 * Android, GLSL ES on Linux), used by the tests. Either profile may be NULL. raw_lines raw lines per
 * axis (PG_EXACT_LINES as Pass A reads them, 0 for none) go into a profile's `lines` when it has
 * storage. 0 when the region is longer than PG_MAX_LEN on an axis asked for, or raw_lines is over
 * PG_EXACT_LINES. */
int pg_compute_profiles(const uint8_t* rgba, size_t row_bytes, int left, int top, int width, int height,
                        const pg_tuning* t, pg_profile* horizontal, pg_profile* vertical, int raw_lines);

/* IEEE half to float (Pass A's readback is RGBA F16). */
float pg_half_to_float(uint16_t h);

/* IEEE float to half, rounded to nearest (finite values; out of range saturates): floatToHalf, for
 * Pass B's tap tables. */
uint16_t pg_float_to_half(float f);

/* Unpacks Pass A's readback, an RGBA F16 image 4 + 2 * raw_lines rows high with alpha 1 throughout:
 * rows 0 and 1 hold the column profile (width entries; E, F, spread in row 0, the red, green and blue
 * maxima in row 1), rows 2 and 3 the row profile (height entries), then raw_lines rows of the
 * horizontal axis's raw lines (RGB) and raw_lines rows of the vertical axis's. Values that are not
 * finite or are negative read as 0. 0 when raw_lines is negative or over PG_EXACT_LINES, or is above
 * 0 for a profile without line storage. */
int pg_unpack_profiles(const uint16_t* rgba_f16, size_t row_bytes, int width, int height, pg_profile* horizontal,
                       pg_profile* vertical, int raw_lines);

/* ---- Estimator -------------------------------------------------------------------------------- */

typedef struct {
    int start;
    int end; /* exclusive */
} pg_span;

typedef enum {
    PG_BILINEAR = 0, /* piecewise linear between the native centres */
    PG_PLATEAU = 1,  /* nearest or sharp bilinear: flat with steps at the native boundaries */
    /* Sharp bilinear, exactly: flat, with each step a ramp `ramp` texels wide centred on its boundary
     * (linear, or a smoothstep when `smooth`). Area coverage of the nearest picture (sharp-
     * shimmerless; RetroArch's sharp bilinear at whole scales) is a linear ramp 1 texel wide, an
     * integer prescale with nearest then bilinear (PCSX2's Bilinear (Sharp), a picture doubled by an
     * emulator's internal resolution) one prescaled pixel wide, s / M; PPSSPP's UpscaleSharpBilinear a
     * smoothstep 1 texel wide. Only the exact fit finds it (the fine stage). */
    PG_SHARP = 2
} pg_grid_type;

/* Native pixel k covers [origin + k*s, origin + (k + 1)*s), k = 0 .. n - 1. */
typedef struct {
    double s;
    double origin;
    int n;
    pg_grid_type type;
    double ramp; /* PG_SHARP: the steps' width, in texels (< s) */
    int smooth;  /* PG_SHARP: smoothstep ramps */
} pg_grid;

typedef enum { PG_EVIDENCE_NONE = 0, PG_EVIDENCE_UNSTABLE, PG_EVIDENCE_GRID } pg_evidence;
typedef enum { PG_CONFIDENCE_NORMAL = 0, PG_CONFIDENCE_DECISIVE, PG_CONFIDENCE_DOUBTFUL } pg_confidence;

/* The estimator's result for one axis of one frame. */
typedef struct {
    pg_evidence evidence;
    int duplicate;
    pg_span span;  /* the span the grid was fitted on (measured or mirrored) */
    int mirrored;
    pg_grid grid;  /* when evidence is PG_EVIDENCE_GRID */
    double rho;
    double fit_rms;
    double off_grid;
    pg_confidence confidence;
    /* The origin is far from both edges of the span where the grid could be an alias: reported for
     * the bob detector, never locked. */
    int edge_far;
    /* No grid from exact_below up, but grids under it to try (on a frame given to them, with the raw
     * lines). */
    int fine_candidates;
    /* The grid is one of 2 whose pairs were too dark to tell it from one of 4/3 (a PSP picture on 640
     * columns): a lock made on it is checked on the first frames that can tell. */
    int pairs_dark;
    /* A grid under exact_below (or a sharp one) whose exact fit left out a flat part of the picture. */
    int past_flat;
} pg_axis_frame;

/* Coherence of one grid hypothesis. */
typedef struct {
    double rho;         /* 1: every event on the grid */
    double origin;      /* measured, nearest to the hypothesis */
    double phase_error; /* measured origin - hypothesis, cycles in [-1/2, 1/2) */
    double off_grid;    /* energy share farther than a texel from the grid's event positions */
    double energy;
} pg_coherence;

/* The estimator's scratch memory: the events of both grid types, the spectrum and the edge fit.
 * One per tracker (pg_tracker holds one); never shared between threads. */
typedef struct {
    double pos[PG_MAX_LEN];
    double weight[PG_MAX_LEN];
    int count;
    double total;
} pg_events;

typedef struct {
    double x;
    double w;
} pg_edge_end;

/* The coarse stage's frequencies at most: 16 peaks of each event kind's spectrum and their mirrors. */
#define PG_MAX_GRID_FREQS 64

typedef struct {
    pg_events plateau;
    pg_events bilinear;
    pg_events scratch;
    double fft_re[4 * PG_MAX_LEN];
    double fft_im[4 * PG_MAX_LEN];
    pg_edge_end ends[2 * PG_MAX_LEN];
    /* Each event kind's spectrum (squared magnitudes up to the Nyquist bin). */
    double power_plateau[2 * PG_MAX_LEN + 1];
    double power_bilinear[2 * PG_MAX_LEN + 1];
    /* The exact fit: the raw lines' channel averages, and the tridiagonal solve's scratch. */
    double fit_values[PG_EXACT_LINES][PG_MAX_LEN];
    double fit_scratch[5 * PG_MAX_LEN + 16];
    int fit_k[PG_MAX_LEN];
    /* The coarse stage's grids whose phase runs straight through the span (estimate's `phased`): two
     * per frequency tried at most. */
    pg_grid phased[2 * PG_MAX_GRID_FREQS];
    int phased_count;
} pg_workspace;

/* The measured span: first to last index that is not a bar (black, or uniform with the colour of the
 * outermost index on its side). Empty ({0, 0}) when there is no content. */
pg_span pg_find_span(const pg_profile* p, const pg_tuning* t);

/* The span widened to be symmetric about the profile's centre, using the narrower bar. */
pg_span pg_mirror_span(pg_span s, int size);

/* Whether cur repeats prev on this axis. */
int pg_is_duplicate(const pg_profile* cur, const pg_profile* prev, pg_span span, const pg_tuning* t);

/* Whether the span holds enough edge energy, spread widely enough, to measure a grid. */
int pg_has_evidence(const pg_profile* p, pg_span span, const pg_tuning* t);

/* Coherence of the profile's events with a grid of period s, origin near `origin`, of `type`. */
pg_coherence pg_measure(const pg_profile* p, pg_span span, pg_grid_type type, double s, double origin,
                        const pg_tuning* t, pg_workspace* ws);

/* The exact fit of a grid to the profile's raw lines (ExactFit): the native values that best explain
 * the texels in the span (bilinear: linear between the native centres; plateau: flat cells). rms is
 * the residual per degree of freedom, contrast how much worse the same grid fits half a pixel off
 * (smooth content fits any grid, so it is about 1 there). search > 0 is an acquisition: the spacing
 * and origin are measured, and ok needs rms at most exact_rms_max, contrast at least
 * exact_contrast_min and spacing_contrast at least exact_spacing_contrast_min. 0 checks a held grid:
 * on its origin or half a pixel off, whichever fits (the origin says which). < 0 is the quick screen:
 * rms and contrast at the best origin, ok never set. */
typedef struct {
    int ok;
    int measured;  /* the lines had content to fit */
    double rms;
    double contrast;
    double origin;
    double s;      /* the spacing, measured on acquisition */
    double spacing_contrast; /* how much worse a spacing a pixel off over the span fits (acquisition) */
    int past_flat; /* a flat part of the picture said next to nothing about the origin and counted so (acquisition) */
} pg_exact;

pg_exact pg_exact_fit(const pg_profile* p, pg_span span, const pg_grid* g, const pg_tuning* t, int search,
                      pg_workspace* ws);

/* One frame's estimate for one axis: the coarsest grid that explains the events. Grids under
 * exact_below are tried only when `fine` and the profile has raw lines (their exact fits are the
 * costly part of a scan); otherwise a frame that has them reports fine_candidates. */
void pg_estimate(const pg_profile* p, pg_span span, const pg_tuning* t, int fine, pg_workspace* ws,
                 pg_axis_frame* out);

/* Whether two grids are the same within the agreement tolerances. */
int pg_same_grid(const pg_grid* a, const pg_grid* b, const pg_tuning* t);

/* How far past a lock's ends content may reach and still be the locked picture (nano-144
 * 96912f2c, SYNC54 slice 8): half a native pixel, at least a texel -- except a plateau
 * grid, whose reach stays one texel however coarse it is (nano-144's rule). Content
 * reaching just past an end (a bright edge texel, a notification touching the picture)
 * keeps the lock; farther past it, the picture moved or resized. */
double pg_lock_reach(const pg_grid* g);
/* Whether content [start, end) reaches farther than pg_lock_reach past either end of g. */
int pg_content_outside_lock(const pg_grid* g, double start, double end);

/* ---- Temporal tracker ------------------------------------------------------------------------- */

typedef struct {
    int locked;
    pg_grid grid;
    int bob; /* vertical axis forced unlocked by bob deinterlacing */
    /* The texels that may be sampled, relative to the region, when tap_hi > tap_lo: a grid read from an
     * emulator's border ring leaves the ring's own lines out (BorderGrid.h). Never set by the tracker,
     * whose grids are sampled over the whole region. */
    int tap_lo, tap_hi;
} pg_axis_lock;

void pg_axis_lock_init(pg_axis_lock* l);
/* Android's AxisLock::operator==: an unlocked lock compares its bob flag only. */
int pg_axis_lock_equal(const pg_axis_lock* a, const pg_axis_lock* b);

typedef struct {
    int good;
    int against; /* decisively against the lock */
} pg_hold;

typedef struct {
    int vertical; /* the game's vertical axis, where bob deinterlacing alternates */
    pg_tuning t;
    pg_axis_lock lock;
    pg_axis_frame frame;
    pg_profile prev;
    int have_prev;
    int prev_scored; /* prev gave evidence, so a repeat of it may complete its decision */
    int distinct;

    pg_span uni;
    int span_changes;
    /* The last distinct frame's picture moved or resized, and the lock still fits it: moved_grid is
     * the lock's grid with its bounds moved to that frame's span. */
    int moved_fits;
    pg_grid moved_grid;

    /* Acquisition */
    pg_grid candidate;
    int candidate_frames;
    int candidate_doubtful;
    int candidate_decisive;
    int candidate_dark; /* one of its frames was pairs_dark */
    int candidate_past_flat; /* one of its frames was past_flat */
    int duplicate_used;

    /* Holding: the last 3 distinct frames */
    pg_hold hold[3];
    int hold_count;
    int last_against;

    /* Refining */
    int refine_factor;
    int refine_frames;
    pg_grid refine_grid;

    /* Bob */
    pg_grid phases[PG_MAX_PHASES];
    int phase_count;
    int64_t bob_until;

    /* Since when the content has been inside the lock, or inside the span it was locked on, at one
     * end only (snap_back_ns), or -1. measured: this frame's span, for lock_to; lock_span: the span when
     * the lock was made. */
    int64_t shrink_since;
    pg_span measured;
    pg_span lock_span;
    /* This frame's content had a notification in a bar left out (withoutOverlay). */
    int overlay;
    int suspect;
    int verify;        /* distinct frames left to check the lock on */
    int verify_frames; /* frames a coarser decisive grid was found on, in a row */
    pg_grid verify_grid;
    /* A bilinear lock from exact_below to 2 texels per pixel: the coherence it was last checked at (on
     * the frame it was made on, then that of each check), or -1. */
    double lock_rho;
    /* A lock at 2 made on frames too dark to tell it from 4/3: the frames that can tell it is still
     * checked on (verify_frames of them). */
    int pair_checks;

    /* Grids under exact_below: after PG_FINE_TRIES_BEFORE_SPACING tries that found none, a try waits
     * PG_FINE_EVERY - 1 distinct frames with candidates, and after PG_FINE_TRIES_BEFORE_BACKOFF,
     * PG_FINE_BACKOFF_EVERY - 1. A frame without the raw lines tries nothing and doesn't count, nor
     * does one whose lines only something else asked for: they come some frames after they were asked
     * for, and a schedule tried on them before its own come would have all its next tries early.
     * Two such schedules run side by side, and a frame is tried when either is due: a grid found on a
     * try of [0] starts it over, and is one more try on [1], so that a frame that happens to show the
     * grid through what covers it doesn't move the spaced tries past a later one that shows it well.
     * A fine lock starts [0] over, so that the next frames try once it's lost, and what [0] counted goes
     * on as [1]. A grid found past a flat part of the picture has the two change places, and a lock made
     * on one (lock_past_flat) starts [1] over while [0] goes on counting the locked frames: with every
     * part of the picture asked there would be no such lock, only spaced tries, and one of them may be
     * the first frame after a menu. A lock that only all lines together hold, past text on some of them,
     * becomes one of those: without them it would be lost, and the other axis would get no lines from it.
     * Any grid found has the next PG_FINE_TRIES_BEFORE_SPACING frames try too (fine_again).
     * fine_recent: the last estimate had candidates (or there was none yet). */
    int fine_tries[2];
    int fine_wait[2];
    int fine_again;
    int lock_past_flat;
    int fine_recent;
} pg_axis_tracker;

#define PG_FINE_TRIES_BEFORE_SPACING 3
#define PG_FINE_EVERY 8
#define PG_FINE_TRIES_BEFORE_BACKOFF 10
#define PG_FINE_BACKOFF_EVERY 32

/* tuning NULL: the defaults. */
void pg_axis_tracker_init(pg_axis_tracker* a, int vertical, const pg_tuning* tuning);
void pg_axis_tracker_reset(pg_axis_tracker* a);
/* One analysed frame. Returns 1 when the lock changed. */
int pg_axis_tracker_push(pg_axis_tracker* a, const pg_profile* p, int64_t time_ns, pg_workspace* ws);
/* Check the held lock again on the next verify_frames distinct frames (verify; see pg_tuning). */
void pg_axis_tracker_verify(pg_axis_tracker* a);
/* Whether the next frames' profiles should have the raw lines (wantsLines): a lock under exact_below
 * is checked on them on every frame, and grids under it are tried on the frames given to them. Pass A
 * reads them only then. 0, or what they are for (PG_ASKED_ALL's bits), which goes with the frame's
 * profiles (pg_profile.asked). */
int pg_axis_tracker_wants_lines(const pg_axis_tracker* a);

/* Both axes of one picture. Reset when the analysed region or buffer changes. */
typedef struct {
    pg_axis_tracker x;
    pg_axis_tracker y;
    pg_workspace ws;
} pg_tracker;

void pg_tracker_init(pg_tracker* t, const pg_tuning* tuning);
/* A buffer turned a quarter (its texel x runs along the game's rows' height): the bob detector
 * watches texel x, the game's vertical axis, instead of texel y. Starts both axes over when it
 * changes. */
void pg_tracker_set_turned(pg_tracker* t, int turned);
/* Returns 1 when either axis's lock changed. */
int pg_tracker_push(pg_tracker* t, const pg_profile* horizontal, const pg_profile* vertical, int64_t time_ns);
/* Whether Pass A should read the raw lines for the next frames, and what for (either axis's). */
int pg_tracker_wants_lines(const pg_tracker* t);
void pg_tracker_reset(pg_tracker* t);
/* Starts from these locks (after a reset; an unlocked axis stays so): grids known from elsewhere, held and
 * judged from here on as the tracker's own. */
void pg_tracker_hold(pg_tracker* t, const pg_axis_lock* x, const pg_axis_lock* y);

/* sys.gammaos.shader.crop.state, for example "x=320/2.250/bilinear y=unlocked(bob)". texel_x and
 * texel_y say an unlocked axis uses its texel baseline. Returns snprintf's count. */
int pg_format_state(const pg_axis_lock* x, const pg_axis_lock* y, int texel_x, int texel_y, char* out, size_t cap);

/* ---- Reconstruction (Pass B) and resampling (Pass C), as the GPU passes compute them ---------- */

/* Up to two texel taps whose weighted sum is native pixel k's value along one axis. Taps stay in
 * [lo, hi), the span the buffer's texels are read from. Exact for plateau grids and for bilinear ones
 * of 2 texels per pixel or more (two texel centres on one segment of the knot). */
typedef struct {
    int index[2];
    double weight[2];
} pg_taps;
pg_taps pg_native_taps(const pg_grid* g, int k, int lo, int hi);

/* Sharp bilinear: the coordinate (in grid cells, cell centres at k + 1/2) a hardware bilinear fetch
 * is made at, for position u in grid cells, with k display pixels per cell. */
double pg_sharp_coordinate(double u, double k);

/* Pass B's taps for one pixel along one axis: texels first, first + 1, ..., first + count - 1,
 * weighted (TapRun). */
typedef struct {
    int first;
    int count;
    double weight[PG_MAX_TAPS];
} pg_tap_run;

/* Native pixel k of a bilinear grid under exact_below texels per pixel, where a knot's segments often
 * hold one texel centre each and no two taps rebuild it (or of a sharp grid, with no flat texel in
 * every pixel) (exactTaps): `count` contiguous texels in
 * [lo, hi), inside the grid, whose weights rebuild it exactly from a frame scaled from the grid, the
 * window with the least noise; summing to 1. At the grid's ends, where the texture clamp leaves too
 * few texels, the nearest to exact (*exact says which; exact may be NULL). */
pg_tap_run pg_exact_taps(const pg_grid* g, int k, int lo, int hi, int count, int* exact);

/* The interior pixels' solutions, by where a pixel's centre falls in its texel (exactAxisTaps keeps
 * them in a map): the caller's scratch for pg_exact_tap_count and pg_axis_taps (about 0.6 MB). */
typedef struct {
    int64_t key[PG_TAP_CACHE];
    unsigned char used[PG_TAP_CACHE];
    pg_tap_run run[PG_TAP_CACHE];
} pg_tap_cache;

/* The fewest taps (2 to PG_MAX_TAPS) that rebuild every pixel of a bilinear grid exactly, away from
 * its ends (exactTapCount). */
int pg_exact_tap_count(const pg_grid* g, int lo, int hi, pg_tap_cache* cache);

/* ---- Geometry of the draw --------------------------------------------------------------------- */

/* x' = sx x + kx y + tx, y' = ky x + sy y + ty (SkMatrix's scaleX, skewX, transX, skewY, scaleY,
 * transY). */
typedef struct {
    double sx, kx, tx;
    double ky, sy, ty;
} pg_affine;

pg_affine pg_affine_identity(void);
/* a, then next. */
pg_affine pg_affine_then(const pg_affine* a, const pg_affine* next);
int pg_affine_invert(const pg_affine* a, pg_affine* out);
void pg_affine_map(const pg_affine* a, double x, double y, double* ox, double* oy);

typedef struct {
    double left, top, right, bottom;
} pg_rect;

typedef struct {
    int left, top, right, bottom;
} pg_irect;

/* The texels of an image a layer shows: its bounds through layer_to_texel, to whole texels. */
pg_irect pg_layer_region(const pg_affine* layer_to_texel, const pg_rect* layer_bounds, int image_w, int image_h);

/* Whether a map keeps the axes (scales, flips, quarter turns only). */
int pg_axis_aligned(const pg_affine* m);

/* Pass C's uniforms for one texel axis: inside [span0, span1) the position t is resampled at
 * u = (t - origin) / period, with sharp bilinear at sharp_k display pixels per cell (1: plain
 * bilinear), from the reconstruction at u' + recon_offset, clamped to [recon_lo, recon_hi]. Outside
 * it the buffer is sampled directly with bilinear. */
typedef struct {
    double span0, span1;
    double period, origin, sharp_k;
    double recon_offset, recon_lo, recon_hi;
    int locked;
    int texel; /* the texel baseline */
} pg_resample_axis;

/* Pass B's uniforms for one texel axis: native pixel k (mode 1 plateau, or sharp with a flat texel in
 * every pixel; 2 bilinear; 3 bilinear under exact_below texels per pixel, or sharp without, from the
 * tap tables) or texel lo + k (mode 0), from the texels in [lo, hi). `type`, `ramp` and `smooth` are
 * the lock's model, for the tables. */
typedef struct {
    int mode;
    double s, origin;
    int lo, hi;
    int size; /* pixels along this axis */
    pg_grid_type type;
    double ramp;
    int smooth;
} pg_recon_axis;

/* Pass B's uniforms for one axis of lock (origin relative to the region [lo, hi)); the texels it may
 * read are the lock's own where it has them. */
pg_recon_axis pg_recon_axis_of(const pg_axis_lock* lock, int lo, int hi);

/* A border's axis whose grid is the buffer's own pixels (the frame is larger than its viewport, or
 * nearly its size). With both axes so there is nothing to rebuild: Pass C samples the buffer itself
 * (screenPixels). */
int pg_screen_pixels(const pg_axis_lock* lock);

/* Every pixel of one Pass B axis (r->size of them, into out, which holds cap): texel lo + k (mode 0),
 * the native centre's texel (1, plateau, or sharp with a flat texel in every pixel), pg_native_taps
 * (2, bilinear from exact_below texels per pixel), pg_exact_taps (3, bilinear under it, or sharp
 * without, on the lock's model) (axisTaps). When either axis is mode 3, Pass B reads
 * both axes' taps from tables. Returns r->size, or 0 when it is over cap or not positive. */
int pg_axis_taps(const pg_recon_axis* r, pg_tap_run* out, int cap, pg_tap_cache* cache);

/* The most taps any pixel of the axis has: Pass B's loop count along it (tapCount). */
int pg_tap_count(const pg_tap_run* taps, int n);

/* Packs taps into Pass B's table, an RGBA F16 image n wide and PG_TAP_ROWS high (packTaps): pixel
 * (k, 0) is (w0, w1, w2, w3), pixel (k, 1) is (w4, w5, first / 64, first % 64), so the texel index is
 * exact in half precision; weights past a pixel's taps are 0. Row-major halves, n * PG_TAP_ROWS * 4
 * of them into out. */
void pg_pack_taps(const pg_tap_run* taps, int n, uint16_t* out);

typedef struct {
    pg_affine display_to_texel;
    pg_rect dst;       /* the visible picture, in display coordinates */
    pg_rect src_clamp; /* the region's texel centres */
    pg_irect region;
    pg_resample_axis x, y;
    pg_recon_axis recon_x, recon_y;
    int reconstruct;   /* Pass C samples Pass B's image */
    /* Both axes are the buffer's own pixels (pg_screen_pixels): Pass C samples the buffer with sharp
     * bilinear, clamped inside the ring, and Pass B isn't drawn (a custom preset still needs it). */
    int direct;
    double per_px_x, per_px_y; /* texels per display pixel along each texel axis */
} pg_resample_plan;

/* Plans the draw: the frame (the layer's picture placed by layer_to_display) is scaled by (scale_x,
 * scale_y) about the display's centre and cropped to display_clip. x and y are the locks found on
 * the layer's region (origins relative to the region); analyse is 0 when there is no reconstruction
 * of them. sharpen is 0 when reconstruction is off: plain bilinear on both axes, with neither the
 * locks nor the texel baseline. 0 when nothing of the picture is visible, a map cannot be inverted,
 * or a map is not axis-aligned (the picture is then drawn normally). */
int pg_plan_resample(const pg_affine* layer_to_texel, const pg_affine* layer_to_display, const pg_rect* layer_bounds,
                     const pg_rect* display_clip, double scale_x, double scale_y, int image_w, int image_h,
                     const pg_axis_lock* x, const pg_axis_lock* y, int analyse, int sharpen, pg_resample_plan* plan);

/* ---- A custom preset on the native pixels ----------------------------------------------------- */

/* How the texel axes sit in the layer's own (upright) axes, where the game's rows are horizontal:
 * swapped for a buffer turned a quarter, then flipped. */
typedef struct {
    int swap;   /* texel x runs along the layer's y */
    int flip_x; /* upright x runs against the texel axis it comes from */
    int flip_y;
} pg_upright;
pg_upright pg_upright_of(const pg_affine* layer_to_texel);

/* What a custom preset runs on and draws: the native image (Pass B, every axis: the grid's native
 * pixels where locked, the texels where not) turned upright, and the picture's size on the display. */
typedef struct {
    pg_rect texel;            /* the native image's area, in texels */
    int native_w, native_h;   /* its pixels along the texel axes (Pass B's size) */
    pg_upright upright;
    int upright_w, upright_h; /* the same pixels, upright: the preset's source */
    int out_w, out_h;         /* display pixels the area covers, upright: the preset's output */
    pg_affine upright_to_native; /* an upright native pixel position to its texel-axes one */
    pg_affine texel_to_output;   /* a texel position to its position in the preset's output */
} pg_native_view;

/* The plan's native view (from pg_plan_resample, with the locks and analyse and sharpen 1), or 0 when
 * it has no area or the output would be empty. */
int pg_plan_native(const pg_resample_plan* plan, const pg_affine* layer_to_texel, pg_native_view* view);

/* ---- Android's crop geometry (gammaCropScale, ThimsySurfaceFilter.h) -------------------------- */

typedef enum { PG_CROP_NONE = 0, PG_CROP_4X3, PG_CROP_8X7 } pg_crop;

/* The per-axis factors the frame is scaled by about the display's centre; 0 for an empty display.
 * 4:3 Cropped: 10/9 on both axes. 8:7 Cropped: (10/9) m / A.width across and m / A.height down, m the
 * display's shorter side and A its largest centred 4:3 area. None: 1 and 1. In float, as Android
 * computes them. */
int pg_crop_scale(pg_crop crop, float display_w, float display_h, float* sx, float* sy);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PIXEL_GRID_H */
