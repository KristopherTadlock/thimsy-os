/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The pixel grid's worker (docs/linux/slang-global-shaders.md 7.3.2 step 3): a thread beside the
 * hook's own, at normal priority, that runs the shared tracker (nano/shade/PixelGrid.h) on the
 * profiles the frame path reads back, and hands the locks back. The frame path never waits for it:
 * it hands profiles over and reads the locks with a trylock, and keeps the last locks it read when
 * the worker holds the lock. Started the first time a profile is handed over; its memory (the
 * tracker with its workspace, four profiles and their raw lines' storage, about 3.3 MB) stays until
 * the game exits. With the locks it publishes whether the tracker wants the raw lines
 * (pg_tracker_wants_lines), which Pass A reads them by (nano-144 3ba12d96: grids under 1.5 texels
 * per pixel are tried and held on them).
 *
 * Generations. The frame path bumps tp_g.grid_gen whenever the analysed picture changes (the
 * buffer's size, the rotation, the mode, a new context); each profile carries the generation it was
 * made for, the worker starts the tracker over at a new one, and locks of an older generation are
 * never used.
 */
#define _GNU_SOURCE

#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shell/hook.h"

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int started; /* 1 running, -1 could not start (never retried) */

    /* Handed over by the frame path (under lock). */
    pg_profile* in_x;
    pg_profile* in_y;
    int in_ready;
    uint32_t in_gen;
    int in_turned;
    int in_debug;
    int64_t in_now;

    /* The worker's own (only the worker touches these, outside the lock). */
    pg_profile* work_x;
    pg_profile* work_y;
    pg_tracker* tracker;
    uint32_t tracker_gen;
    int tracker_fresh;

    /* Published by the worker (under lock). */
    pg_axis_lock out_x, out_y;
    uint32_t out_gen;
    int out_valid;
    int out_want_lines;

    /* The frame path's last read, for when the lock is busy. */
    pg_axis_lock seen_x, seen_y;
    uint32_t seen_gen;
    int seen_valid;
    int seen_want_lines;

    /* The four profiles' raw lines (PG_LINES_LEN floats each). */
    float* line_store[4];
} grid_worker;

static grid_worker s_w = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .cond = PTHREAD_COND_INITIALIZER,
    .out_want_lines = 1,
    .seen_want_lines = 1, /* as Android's wantLines{true}: the first frames carry the lines */
};

static void* worker_main(void* arg) {
    (void)arg;
    for (;;) {
        pg_profile* t;
        uint32_t gen;
        int turned, debug, changed;
        int64_t now;
        pthread_mutex_lock(&s_w.lock);
        while (!s_w.in_ready) pthread_cond_wait(&s_w.cond, &s_w.lock);
        t = s_w.in_x;
        s_w.in_x = s_w.work_x;
        s_w.work_x = t;
        t = s_w.in_y;
        s_w.in_y = s_w.work_y;
        s_w.work_y = t;
        s_w.in_ready = 0;
        gen = s_w.in_gen;
        turned = s_w.in_turned;
        debug = s_w.in_debug;
        now = s_w.in_now;
        pthread_mutex_unlock(&s_w.lock);

        if (!s_w.tracker_fresh || gen != s_w.tracker_gen) {
            pg_tracker_reset(s_w.tracker);
            s_w.tracker_gen = gen;
            s_w.tracker_fresh = 1;
        }
        pg_tracker_set_turned(s_w.tracker, turned);
        changed = pg_tracker_push(s_w.tracker, s_w.work_x, s_w.work_y, now);

        pthread_mutex_lock(&s_w.lock);
        s_w.out_x = s_w.tracker->x.lock;
        s_w.out_y = s_w.tracker->y.lock;
        s_w.out_gen = gen;
        s_w.out_valid = 1;
        s_w.out_want_lines = pg_tracker_wants_lines(s_w.tracker);
        pthread_mutex_unlock(&s_w.lock);

        if (changed && debug) {
            /* persist.gammaos.shader.crop.debug: each lock change, whatever THIMSY_PLANE_DEBUG says.
             * The texel baseline never applies here (the display does not enlarge the buffer). */
            char state[160];
            pg_format_state(&s_w.tracker->x.lock, &s_w.tracker->y.lock, 0, 0, state, sizeof(state));
            fprintf(stderr, "libthimsy-plane: pixel grid %s\n", state);
            /* And on overlay.sock, which the overlay mirrors in sys.gammaos.shader.crop.state
             * (PLANE-DISPLAY; Android's publishState). Kept, so a later overlay learns it. */
            tp_overlay_send_grid(state);
        }
    }
    return NULL;
}

static int ensure_started(void) {
    pthread_attr_t attr;
    struct sched_param param;
    pthread_t thread;
    int i, short_of = 0;
    if (s_w.started) return s_w.started > 0;
    s_w.started = -1;
    s_w.in_x = (pg_profile*)malloc(sizeof(pg_profile));
    s_w.in_y = (pg_profile*)malloc(sizeof(pg_profile));
    s_w.work_x = (pg_profile*)malloc(sizeof(pg_profile));
    s_w.work_y = (pg_profile*)malloc(sizeof(pg_profile));
    s_w.tracker = (pg_tracker*)malloc(sizeof(pg_tracker));
    for (i = 0; i < 4; i++) {
        s_w.line_store[i] = (float*)malloc(sizeof(float) * PG_LINES_LEN);
        short_of |= s_w.line_store[i] == NULL;
    }
    if (!s_w.in_x || !s_w.in_y || !s_w.work_x || !s_w.work_y || !s_w.tracker || short_of) {
        free(s_w.in_x);
        free(s_w.in_y);
        free(s_w.work_x);
        free(s_w.work_y);
        free(s_w.tracker);
        for (i = 0; i < 4; i++) {
            free(s_w.line_store[i]);
            s_w.line_store[i] = NULL;
        }
        s_w.in_x = s_w.in_y = s_w.work_x = s_w.work_y = NULL;
        s_w.tracker = NULL;
        tp_log("pixel grid: no memory for the worker; nothing is detected");
        return 0;
    }
    s_w.in_x->n = s_w.in_y->n = s_w.work_x->n = s_w.work_y->n = 0;
    /* Each profile keeps its own line storage as the in and work profiles swap. */
    s_w.in_x->lines = s_w.line_store[0];
    s_w.in_y->lines = s_w.line_store[1];
    s_w.work_x->lines = s_w.line_store[2];
    s_w.work_y->lines = s_w.line_store[3];
    s_w.in_x->line_count = s_w.in_y->line_count = s_w.work_x->line_count = s_w.work_y->line_count = 0;
    pg_tracker_init(s_w.tracker, NULL);
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    /* Never real-time, whatever the game's flip thread is (as Android's worker). */
    memset(&param, 0, sizeof(param));
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_OTHER);
    pthread_attr_setschedparam(&attr, &param);
    if (pthread_create(&thread, &attr, worker_main, NULL) == 0) {
        s_w.started = 1;
    } else {
        tp_log("pixel grid: no worker thread; nothing is detected");
    }
    pthread_attr_destroy(&attr);
    return s_w.started > 0;
}

int tp_grid_input_begin(pg_profile** x, pg_profile** y) {
    if (tp_g.forked || !ensure_started()) return 0;
    if (pthread_mutex_trylock(&s_w.lock) != 0) return 0;
    *x = s_w.in_x;
    *y = s_w.in_y;
    return 1;
}

void tp_grid_input_end(int posted, uint32_t gen, int turned, int64_t now_ns, int debug) {
    if (posted) {
        s_w.in_ready = 1;
        s_w.in_gen = gen;
        s_w.in_turned = turned;
        s_w.in_now = now_ns;
        s_w.in_debug = debug;
        pthread_cond_signal(&s_w.cond);
    }
    pthread_mutex_unlock(&s_w.lock);
}

void tp_grid_locks(uint32_t gen, pg_axis_lock* x, pg_axis_lock* y) {
    if (s_w.started > 0 && pthread_mutex_trylock(&s_w.lock) == 0) {
        if (s_w.out_valid) {
            s_w.seen_x = s_w.out_x;
            s_w.seen_y = s_w.out_y;
            s_w.seen_gen = s_w.out_gen;
            s_w.seen_valid = 1;
            s_w.seen_want_lines = s_w.out_want_lines;
        }
        pthread_mutex_unlock(&s_w.lock);
    }
    if (s_w.seen_valid && s_w.seen_gen == gen) {
        *x = s_w.seen_x;
        *y = s_w.seen_y;
        return;
    }
    pg_axis_lock_init(x);
    pg_axis_lock_init(y);
}

int tp_grid_wants_lines(void) {
    /* The value tp_grid_locks last read (the frame path calls it every frame the grid runs); a
     * worker of an older generation's answer still applies until the new one has run, and asks for
     * the lines at its first frames anyway. */
    return s_w.seen_want_lines;
}
