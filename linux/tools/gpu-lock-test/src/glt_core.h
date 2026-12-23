/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The Linux GPU Lock Test's pure core (docs/linux/overlay.md 8.1, check Z12): the modes, hog's
 * tuning, probe's verdicts, the hang mode's pending-draw watch, the per-draw colour tag and the
 * written-pixel count. No GL here, so `make check` runs it on any host. The rules are the Android
 * tool's (tools/gpu-lock-test, nano-144 f50cadc9), restated from its README and behaviour: this
 * tool is MIT and copies no code from it.
 */
#ifndef THIMSY_GLT_CORE_H
#define THIMSY_GLT_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { GLT_IDLE = 0, GLT_HOG, GLT_HANG, GLT_STALL, GLT_UI_FREEZE, GLT_PROBE, GLT_MODES } glt_mode;

/* "idle", "hog", "hang", "stall", "ui-freeze", "probe". */
const char* glt_mode_name(glt_mode m);
/* -1 for an unknown name. */
int glt_mode_parse(const char* name);
/* The keys 1 to 5 pick hog, hang, stall, ui-freeze and probe, in that order (Android's buttons). */
glt_mode glt_mode_for_key(int digit);

/* HANG and STALL: the loop bound, 2^31 - 1. */
#define GLT_HANG_ITERATIONS 0x7fffffff
/* HOG: N is tuned until one draw takes about this long. */
#define GLT_TARGET_MS 300.0
#define GLT_FIRST_ITERATIONS 256
#define GLT_MAX_ITERATIONS (1 << 30)
/* PROBE: the offscreen target's side, the first loop bound, the "quicker than predicted" ratio,
 * and the time after which a draw that still runs is a real lock. */
#define GLT_PROBE_SIZE 64
#define GLT_PROBE_FIRST (1 << 10)
#define GLT_PROBE_CUT_RATIO 0.5
#define GLT_PROBE_LOCK_MS 30000.0
/* A draw of at least this long sets the rate the next draws are predicted from. */
#define GLT_PROBE_RATE_MIN_MS 20.0
/* HANG: draws whose completion is still watched; older ones are dropped unwatched. */
#define GLT_HANG_MAX_PENDING 64
/* HANG: a draw not seen finished this long after its submit is logged once as stuck. */
#define GLT_HANG_STUCK_MS 2000.0
/* The tags a draw writes in blue: 1 to 250. */
#define GLT_TAG_MAX 250

/* HOG's tuning: a draw of N took MS. Returns the next N; sets *TUNED once N is final (a draw
 * under half the target doubles N while it can; otherwise one proportional step, then done). */
int glt_hog_step(int n, double ms, int* tuned);

/* The next draw's tag: 1 to GLT_TAG_MAX, then 1 again. */
int glt_next_tag(int tag);

/* The pixels of an RGBA8 readback (row after row, 4 bytes a pixel) this draw wrote: alpha 255 and
 * blue the draw's TAG. A pixel the clear left (alpha 0) or an earlier draw left (another tag) is
 * not counted: on a tiler a stopped job leaves the tiles it never reached as they were. */
int glt_count_written(const uint8_t* rgba, int pixels, int tag);
/* STALL's note on the centre pixel: whether the draw wrote there. */
void glt_centre_note(uint8_t r, uint8_t g, uint8_t b, int tag, char* out, size_t len);

/* PROBE: one draw per frame into a GLT_PROBE_SIZE square, its loop bound doubling from
 * GLT_PROBE_FIRST to 2^31 - 1, each one waited on and read back. */
typedef enum { GLT_PROBE_NEXT, GLT_PROBE_STOPPED, GLT_PROBE_ALL_RAN, GLT_PROBE_NO_ANSWER } glt_probe_verdict;

typedef struct {
    int n;                /* the next draw's loop bound */
    int done;
    double ms_per_step;   /* from the largest complete draw of GLT_PROBE_RATE_MIN_MS or more; 0: none */
    char result[256];     /* for the status line */
} glt_probe;

void glt_probe_init(glt_probe* p);
/* The draw of P->n took MS and wrote WRITTEN of TOTAL pixels; RESET is the context's reset status
 * (0: none) and ERROR the GL error of the draw or its readback (0: none). LOG gets the line to log
 * for this draw. A draw that wrote fewer pixels, or a reset, stops the probe (it was cut short); fewer
 * pixels with a GL error and no reset stop it with no answer, as the draw or the readback may have been
 * refused; a complete draw much quicker than the rate predicts is only noted (the GPU clock may have
 * risen). */
glt_probe_verdict glt_probe_draw(glt_probe* p, double ms, int written, int total, unsigned reset, unsigned error,
                                 char* log, size_t log_len);
/* The line for a draw still running after MS (PROBE_LOCK_MS or more: a real lock). */
void glt_probe_lock_note(const glt_probe* p, double ms, char* out, size_t len);

/* HANG: the draws submitted and not yet seen finished, oldest first. Each has the fence the shell
 * made (an opaque handle), its draw number and its submit time. */
typedef struct {
    uint64_t fence;
    uint64_t draw;
    double submit_ms;
} glt_pending;

typedef struct {
    glt_pending q[GLT_HANG_MAX_PENDING + 1];
    int head, count;
    uint64_t finished_draw;  /* the last draw seen finished; 0: none yet */
    double last_done_ms;     /* how long after its submit it was seen finished; -1: none */
    int stuck_logged;
} glt_hang;

void glt_hang_init(glt_hang* h);
/* Adds a draw; the queue may then hold one more than GLT_HANG_MAX_PENDING until glt_hang_trim.
 * Returns 0. Only if the shell never trimmed and the queue is full is the oldest dropped first:
 * its fence goes into *DROPPED (to delete) and 1 is returned. */
int glt_hang_push(glt_hang* h, uint64_t fence, uint64_t draw, double now_ms, uint64_t* dropped);
/* After the frame's poll (Android's order: add, poll, trim): while more than GLT_HANG_MAX_PENDING
 * wait, the oldest is dropped unwatched. Returns 1 with its fence in *DROPPED (to delete; call
 * again until 0), else 0. */
int glt_hang_trim(glt_hang* h, uint64_t* dropped);
/* The oldest pending draw, or NULL. */
const glt_pending* glt_hang_oldest(const glt_hang* h);
/* The oldest draw was seen finished at NOW_MS: it leaves the queue (delete its fence). */
void glt_hang_finished(glt_hang* h, double now_ms);
/* 1 once, when the oldest draw has waited GLT_HANG_STUCK_MS: OUT gets the line to log. */
int glt_hang_stuck(glt_hang* h, double now_ms, char* out, size_t len);
/* The log's note: when the last draw was seen finished (and that its job must have ended early),
 * how many wait, and the oldest one's age. */
void glt_hang_note(const glt_hang* h, double now_ms, char* out, size_t len);

#ifdef __cplusplus
}
#endif

#endif
