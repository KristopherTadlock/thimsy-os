/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The pixel grid's worker (docs/linux/slang-global-shaders.md 7.3.2 step 3): a thread beside the
 * hook's own, at normal priority, that runs the shared decisions (nano/shade/BorderGrid.h: the reader of
 * an emulator's border ring, and the tracker) on what the frame path reads back, and publishes what they
 * found: a bg_view, with the locks and what to read next. The frame path never waits for it: it hands
 * readbacks over and takes the view with a trylock, and keeps the last view it took when the worker
 * holds the lock. Started the first time something is handed over; its memory (the tracker with its
 * workspace, the reader, four profiles and their raw lines' storage, about 3.4 MB, and up to 1 MB each
 * for the ring's lines and the tap counts, only as far as they are used) stays until the game exits.
 *
 * Two slots, one for Pass A's profiles and one for the ring's lines. A newer profile replaces one the
 * worker has not taken: only the latest matters. Lines never replace lines: a plan that is read once has
 * one answer, so they stay in the GPU's readback until the slot is free (tp_grid_input_begin's lines).
 * With both waiting, the lines go first, as they were drawn.
 *
 * Generations. The frame path bumps tp_g.grid_gen whenever the analysed picture changes (the
 * buffer's size, the rotation, the mode, the border's reader on or off, a new context); each readback
 * carries the buffer it was made of with its generation, everything starts over at a new one, and a view
 * of an older generation is never drawn with (bg_plan_frame).
 */
#define _GNU_SOURCE

#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shell/hook.h"

typedef struct {
    bg_buffer buffer;
    uint32_t frame;
    int64_t now;
} stamp;

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int started; /* 1 running, -1 could not start (never retried) */

    /* Handed over by the frame path (under lock). */
    pg_profile* in_x;
    pg_profile* in_y;
    stamp in;
    int in_ready;
    uint8_t* in_rgba;
    ts_grid_lines_info in_info;
    stamp in_lines;
    int in_lines_ready;
    int in_custom;
    int in_debug;

    /* The worker's own (only the worker touches these, outside the lock). */
    pg_profile* work_x;
    pg_profile* work_y;
    uint8_t* work_rgba;
    bg_layer* layer;
    char state[TP_GRID_STATE_MAX]; /* the last text sent */

    /* Published by the worker (under lock). */
    bg_view out;
    uint32_t out_seq; /* 0: nothing yet */

    /* The frame path's last read, for when the lock is busy. */
    bg_view seen;
    uint32_t seen_seq;
    int seen_made;

    /* The four profiles' raw lines (PG_LINES_LEN floats each). */
    float* line_store[4];
} grid_worker;

static grid_worker s_w = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .cond = PTHREAD_COND_INITIALIZER,
};

/* persist.gammaos.shader.crop.debug: the state's text when it changed, whatever THIMSY_PLANE_DEBUG says,
 * with the border beside it in the log. The texel baseline never applies here (the display does not
 * enlarge the buffer). */
static void tell_state(int custom) {
    char state[TP_GRID_STATE_MAX], border[200];
    bg_format_state(&s_w.layer->view, custom, 0, 0, state, sizeof(state));
    if (strcmp(state, s_w.state) == 0) return;
    memcpy(s_w.state, state, sizeof(state));
    bg_format_border(&s_w.layer->view.border, border, sizeof(border));
    fprintf(stderr, "libthimsy-plane: pixel grid %s%s%s\n", state, border[0] ? ": " : "", border);
    /* And on overlay.sock, which the overlay mirrors in sys.gammaos.shader.crop.state
     * (PLANE-DISPLAY; Android's publishState). Kept, so a later overlay learns it. */
    tp_overlay_send_grid(state);
}

static void* worker_main(void* arg) {
    (void)arg;
    for (;;) {
        ts_grid_lines_info info;
        stamp at;
        int lines, custom, debug, used;
        pthread_mutex_lock(&s_w.lock);
        while (!s_w.in_ready && !s_w.in_lines_ready) pthread_cond_wait(&s_w.cond, &s_w.lock);
        lines = s_w.in_lines_ready;
        if (lines) {
            uint8_t* t = s_w.in_rgba;
            s_w.in_rgba = s_w.work_rgba;
            s_w.work_rgba = t;
            s_w.in_lines_ready = 0;
            at = s_w.in_lines;
            info = s_w.in_info;
        } else {
            pg_profile* t = s_w.in_x;
            s_w.in_x = s_w.work_x;
            s_w.work_x = t;
            t = s_w.in_y;
            s_w.in_y = s_w.work_y;
            s_w.work_y = t;
            s_w.in_ready = 0;
            at = s_w.in;
        }
        custom = s_w.in_custom;
        debug = s_w.in_debug;
        pthread_mutex_unlock(&s_w.lock);

        if (lines) {
            used = bg_push_lines(s_w.layer, &at.buffer, at.frame, info.custom, &info.plan, s_w.work_rgba, info.row_bytes);
        } else {
            /* Not used: an older buffer's, or late, now that the border gives the grid. */
            used = bg_push_profiles(s_w.layer, &at.buffer, at.frame, s_w.work_x, s_w.work_y, at.now, NULL);
        }
        if (!used) continue;

        pthread_mutex_lock(&s_w.lock);
        s_w.out = s_w.layer->view;
        if (++s_w.out_seq == 0) s_w.out_seq = 1;
        pthread_mutex_unlock(&s_w.lock);

        if (debug) tell_state(custom);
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
    s_w.in_rgba = (uint8_t*)malloc(TS_LINES_BYTES);
    s_w.work_rgba = (uint8_t*)malloc(TS_LINES_BYTES);
    s_w.layer = (bg_layer*)malloc(sizeof(bg_layer));
    for (i = 0; i < 4; i++) {
        s_w.line_store[i] = (float*)malloc(sizeof(float) * PG_LINES_LEN);
        short_of |= s_w.line_store[i] == NULL;
    }
    if (!s_w.in_x || !s_w.in_y || !s_w.work_x || !s_w.work_y || !s_w.in_rgba || !s_w.work_rgba || !s_w.layer || short_of) {
        free(s_w.in_x);
        free(s_w.in_y);
        free(s_w.work_x);
        free(s_w.work_y);
        free(s_w.in_rgba);
        free(s_w.work_rgba);
        free(s_w.layer);
        for (i = 0; i < 4; i++) {
            free(s_w.line_store[i]);
            s_w.line_store[i] = NULL;
        }
        s_w.in_x = s_w.in_y = s_w.work_x = s_w.work_y = NULL;
        s_w.in_rgba = s_w.work_rgba = NULL;
        s_w.layer = NULL;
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
    bg_layer_init(s_w.layer, NULL);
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

int tp_grid_input_begin(tp_grid_input* in) {
    if (tp_g.forked || !ensure_started()) return 0;
    if (pthread_mutex_trylock(&s_w.lock) != 0) return 0;
    in->x = s_w.in_x;
    in->y = s_w.in_y;
    in->rgba = s_w.in_lines_ready ? NULL : s_w.in_rgba;
    return 1;
}

void tp_grid_post_profiles(const bg_buffer* buffer, uint32_t frame, int64_t now_ns) {
    s_w.in.buffer = *buffer;
    s_w.in.frame = frame;
    s_w.in.now = now_ns;
    s_w.in_ready = 1;
}

void tp_grid_post_lines(const bg_buffer* buffer, uint32_t frame, const ts_grid_lines_info* info) {
    s_w.in_lines.buffer = *buffer;
    s_w.in_lines.frame = frame;
    s_w.in_info = *info;
    s_w.in_lines_ready = 1;
}

void tp_grid_input_end(int custom, int debug) {
    s_w.in_custom = custom;
    s_w.in_debug = debug;
    if (s_w.in_ready || s_w.in_lines_ready) pthread_cond_signal(&s_w.cond);
    pthread_mutex_unlock(&s_w.lock);
}

const bg_view* tp_grid_view(void) {
    if (!s_w.seen_made) {
        /* As Android's first view: no locks, and the first profiles carry the raw lines. */
        bg_view_init(&s_w.seen);
        s_w.seen_made = 1;
    }
    if (s_w.started > 0 && pthread_mutex_trylock(&s_w.lock) == 0) {
        if (s_w.seen_seq != s_w.out_seq) {
            s_w.seen = s_w.out;
            s_w.seen_seq = s_w.out_seq;
        }
        pthread_mutex_unlock(&s_w.lock);
    }
    return &s_w.seen;
}
