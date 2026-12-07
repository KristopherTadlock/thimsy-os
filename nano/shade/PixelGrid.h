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
 * ThimsyPixelGrid.cpp and .h in patches/thimsy/0001-thimsy.patch, nano-144 ad08f59d, 2b90598d,
 * ed72365b), with the same rules, tuning and arithmetic, step for step, and Android's crop geometry
 * (gammaCropScale, ThimsySurfaceFilter.h). Until Android's SurfaceFlinger moves to this copy at its
 * next AOSP window (SA1), its C++ is the reference: a host test runs both on the same synthetic
 * frames and requires the same locks after every frame (linux/src/libthimsy-shade/tests/
 * pixel_grid_parity.cpp, `make check`).
 *
 * C11 that also compiles as C++ (Android will include it from C++): no heap, no global state, no
 * threads, no GL and no I/O; the clock is passed in. The caller owns every buffer: a pg_tracker
 * (about 0.8 MB, with its workspace) is allocated once per game and reset when the picture's region
 * changes. Profiles longer than PG_MAX_LEN (a frame wider or taller than 4096 pixels) are refused, and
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
} pg_profile;

/* n entries, all 0. 0 when n is negative or over PG_MAX_LEN (p->n is then 0). */
int pg_profile_resize(pg_profile* p, int n);

/* The sample lines Pass A sums: line r of `lines`, across an axis of `across` texels. */
int pg_sample_line(int r, int lines, int across);

/* What Pass A computes, on an RGBA8888 image region: the reference the GPU passes follow (SkSL on
 * Android, GLSL ES on Linux), used by the tests. Either profile may be NULL. 0 when the region is
 * longer than PG_MAX_LEN on an axis asked for. */
int pg_compute_profiles(const uint8_t* rgba, size_t row_bytes, int left, int top, int width, int height,
                        const pg_tuning* t, pg_profile* horizontal, pg_profile* vertical);

/* IEEE half to float (Pass A's readback is RGBA F16). */
float pg_half_to_float(uint16_t h);

/* Unpacks Pass A's readback, an RGBA F16 image four rows high with alpha 1 throughout: rows 0 and 1
 * hold the column profile (width entries; E, F, spread in row 0, the red, green and blue maxima in
 * row 1), rows 2 and 3 the row profile (height entries). Values that are not finite or are negative
 * read as 0. */
int pg_unpack_profiles(const uint16_t* rgba_f16, size_t row_bytes, int width, int height, pg_profile* horizontal,
                       pg_profile* vertical);

/* ---- Estimator -------------------------------------------------------------------------------- */

typedef struct {
    int start;
    int end; /* exclusive */
} pg_span;

typedef enum {
    PG_BILINEAR = 0, /* piecewise linear between the native centres */
    PG_PLATEAU = 1   /* nearest or sharp bilinear: flat with steps at the native boundaries */
} pg_grid_type;

/* Native pixel k covers [origin + k*s, origin + (k + 1)*s), k = 0 .. n - 1. */
typedef struct {
    double s;
    double origin;
    int n;
    pg_grid_type type;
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

typedef struct {
    pg_events plateau;
    pg_events bilinear;
    pg_events scratch;
    double fft_re[4 * PG_MAX_LEN];
    double fft_im[4 * PG_MAX_LEN];
    pg_edge_end ends[2 * PG_MAX_LEN];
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

/* One frame's estimate for one axis: the coarsest grid that explains the events. */
void pg_estimate(const pg_profile* p, pg_span span, const pg_tuning* t, pg_workspace* ws, pg_axis_frame* out);

/* Whether two grids are the same within the agreement tolerances. */
int pg_same_grid(const pg_grid* a, const pg_grid* b, const pg_tuning* t);

/* ---- Temporal tracker ------------------------------------------------------------------------- */

typedef struct {
    int locked;
    pg_grid grid;
    int bob; /* vertical axis forced unlocked by bob deinterlacing */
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
} pg_axis_tracker;

/* tuning NULL: the defaults. */
void pg_axis_tracker_init(pg_axis_tracker* a, int vertical, const pg_tuning* tuning);
void pg_axis_tracker_reset(pg_axis_tracker* a);
/* One analysed frame. Returns 1 when the lock changed. */
int pg_axis_tracker_push(pg_axis_tracker* a, const pg_profile* p, int64_t time_ns, pg_workspace* ws);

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
void pg_tracker_reset(pg_tracker* t);

/* sys.gammaos.shader.crop.state, for example "x=320/2.250/bilinear y=unlocked(bob)". texel_x and
 * texel_y say an unlocked axis uses its texel baseline. Returns snprintf's count. */
int pg_format_state(const pg_axis_lock* x, const pg_axis_lock* y, int texel_x, int texel_y, char* out, size_t cap);

/* ---- Reconstruction (Pass B) and resampling (Pass C), as the GPU passes compute them ---------- */

/* Up to two texel taps whose weighted sum is native pixel k's value along one axis. Taps stay in
 * [lo, hi), the span the buffer's texels are read from. */
typedef struct {
    int index[2];
    double weight[2];
} pg_taps;
pg_taps pg_native_taps(const pg_grid* g, int k, int lo, int hi);

/* Sharp bilinear: the coordinate (in grid cells, cell centres at k + 1/2) a hardware bilinear fetch
 * is made at, for position u in grid cells, with k display pixels per cell. */
double pg_sharp_coordinate(double u, double k);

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

/* Pass B's uniforms for one texel axis: native pixel k (mode 1 plateau, 2 bilinear) or texel lo + k
 * (mode 0), from the texels in [lo, hi). */
typedef struct {
    int mode;
    double s, origin;
    int lo, hi;
    int size; /* pixels along this axis */
} pg_recon_axis;

/* Pass B's uniforms for one axis of lock (origin relative to the region [lo, hi)). */
pg_recon_axis pg_recon_axis_of(const pg_axis_lock* lock, int lo, int hi);

typedef struct {
    pg_affine display_to_texel;
    pg_rect dst;       /* the visible picture, in display coordinates */
    pg_rect src_clamp; /* the region's texel centres */
    pg_irect region;
    pg_resample_axis x, y;
    pg_recon_axis recon_x, recon_y;
    int reconstruct;   /* Pass C samples Pass B's image */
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
