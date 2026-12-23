/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The Linux GPU Lock Test's pure core (glt_core.h).
 */
#include "glt_core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const char* const kNames[GLT_MODES] = {"idle", "hog", "hang", "stall", "ui-freeze", "probe"};

const char* glt_mode_name(glt_mode m) {
    return ((int)m >= 0 && (int)m < GLT_MODES) ? kNames[(int)m] : "?";
}

int glt_mode_parse(const char* name) {
    int i;
    if (!name) return -1;
    for (i = GLT_HOG; i < GLT_MODES; i++) {
        if (!strcmp(name, kNames[i])) return i;
    }
    return -1;
}

glt_mode glt_mode_for_key(int digit) {
    static const glt_mode kKeys[] = {GLT_HOG, GLT_HANG, GLT_STALL, GLT_UI_FREEZE, GLT_PROBE};
    if (digit < 1 || digit > 5) return GLT_IDLE;
    return kKeys[digit - 1];
}

int glt_hog_step(int n, double ms, int* tuned) {
    long long scaled;
    if (ms < GLT_TARGET_MS / 2 && n <= GLT_MAX_ITERATIONS / 2) {
        *tuned = 0;
        return n * 2;
    }
    scaled = ms > 0 ? llround((double)n * GLT_TARGET_MS / ms) : n;
    if (scaled < 1) scaled = 1;
    if (scaled > GLT_MAX_ITERATIONS) scaled = GLT_MAX_ITERATIONS;
    *tuned = 1;
    return (int)scaled;
}

int glt_next_tag(int tag) {
    if (tag < 0) tag = 0;
    return tag % GLT_TAG_MAX + 1;
}

int glt_count_written(const uint8_t* rgba, int pixels, int tag) {
    int i, n = 0;
    for (i = 0; i < pixels; i++) {
        if (rgba[4 * i + 3] == 255 && rgba[4 * i + 2] == (uint8_t)tag) n++;
    }
    return n;
}

void glt_centre_note(uint8_t r, uint8_t g, uint8_t b, int tag, char* out, size_t len) {
    if (b == (uint8_t)tag) {
        snprintf(out, len, "centre pixel (%u, %u, %u): this draw's tag, so it wrote there", r, g, b);
    } else {
        snprintf(out, len, "centre pixel (%u, %u, %u): not this draw's tag (%d), so it never wrote there", r, g, b, tag);
    }
}

void glt_probe_init(glt_probe* p) {
    memset(p, 0, sizeof(*p));
    p->n = GLT_PROBE_FIRST;
    snprintf(p->result, sizeof(p->result), "probing...");
}

glt_probe_verdict glt_probe_draw(glt_probe* p, double ms, int written, int total, unsigned reset, unsigned error,
                                 char* log, size_t log_len) {
    int n = p->n;
    double expected = p->ms_per_step > 0 ? p->ms_per_step * n : -1;
    int quick = expected > 50 && ms < expected * GLT_PROBE_CUT_RATIO;
    char predicted[64] = "";
    if (expected > 0) snprintf(predicted, sizeof(predicted), " (the smaller draws' rate predicts %.0f ms)", expected);
    snprintf(log, log_len, "probe: N=%d took %.1f ms%s, wrote %d of %d pixels (reset status 0x%x)%s", n, ms, predicted,
             written, total, reset,
             quick && written == total && !reset ? "; quicker than predicted but complete (the GPU clock may have risen)"
                                                 : "");
    if (written < total && error && !reset) {
        p->done = 1;
        snprintf(p->result, sizeof(p->result),
                 "no answer: the draw of N=%d ended in GL error 0x%x after %.0f ms, with %d of %d pixels read back", n,
                 error, ms, written, total);
        return GLT_PROBE_NO_ANSWER;
    }
    if (written < total || reset) {
        char rs[32] = "", pr[32];
        if (reset) snprintf(rs, sizeof(rs), ", reset status 0x%x", reset);
        if (expected > 0) {
            snprintf(pr, sizeof(pr), "%.0f ms", expected);
        } else {
            snprintf(pr, sizeof(pr), "nothing yet");
        }
        p->done = 1;
        snprintf(p->result, sizeof(p->result),
                 "the draw of N=%d stopped after %.0f ms with %d of %d pixels written%s (the rate of smaller draws "
                 "predicts %s)",
                 n, ms, written, total, rs, pr);
        return GLT_PROBE_STOPPED;
    }
    if (ms >= GLT_PROBE_RATE_MIN_MS) p->ms_per_step = ms / n;
    if (n == GLT_HANG_ITERATIONS) {
        p->done = 1;
        snprintf(p->result, sizeof(p->result), "every draw ran to its end, up to N=2^31-1 (%.1f s)", ms / 1000.0);
        return GLT_PROBE_ALL_RAN;
    }
    p->n = n >= (1 << 30) ? GLT_HANG_ITERATIONS : n * 2;
    snprintf(p->result, sizeof(p->result), "N=%d ran to its end in %.0f ms; next N=%d", n, ms, p->n);
    return GLT_PROBE_NEXT;
}

void glt_probe_lock_note(const glt_probe* p, double ms, char* out, size_t len) {
    snprintf(out, len, "the draw of N=%d has held the GPU for %.0f s and is still running: a real lock (waiting on it)",
             p->n, floor(ms / 1000.0));
}

void glt_hang_init(glt_hang* h) {
    memset(h, 0, sizeof(*h));
    h->last_done_ms = -1;
}

#define CAP (GLT_HANG_MAX_PENDING + 1)

/* Drops the oldest draw: its fence goes into *DROPPED. */
static void drop_oldest(glt_hang* h, uint64_t* dropped) {
    if (dropped) *dropped = h->q[h->head].fence;
    h->head = (h->head + 1) % CAP;
    h->count--;
}

int glt_hang_push(glt_hang* h, uint64_t fence, uint64_t draw, double now_ms, uint64_t* dropped) {
    glt_pending* e;
    int full = h->count >= CAP; /* only when the shell skipped glt_hang_trim */
    if (full) drop_oldest(h, dropped);
    e = &h->q[(h->head + h->count) % CAP];
    e->fence = fence;
    e->draw = draw;
    e->submit_ms = now_ms;
    h->count++;
    return full;
}

int glt_hang_trim(glt_hang* h, uint64_t* dropped) {
    if (h->count <= GLT_HANG_MAX_PENDING) return 0;
    drop_oldest(h, dropped);
    return 1;
}

const glt_pending* glt_hang_oldest(const glt_hang* h) {
    return h->count ? &h->q[h->head] : NULL;
}

void glt_hang_finished(glt_hang* h, double now_ms) {
    const glt_pending* e = glt_hang_oldest(h);
    if (!e) return;
    h->finished_draw = e->draw;
    h->last_done_ms = now_ms - e->submit_ms;
    h->head = (h->head + 1) % CAP;
    h->count--;
}

int glt_hang_stuck(glt_hang* h, double now_ms, char* out, size_t len) {
    const glt_pending* e = glt_hang_oldest(h);
    if (!e || h->stuck_logged || now_ms - e->submit_ms <= GLT_HANG_STUCK_MS) return 0;
    h->stuck_logged = 1;
    snprintf(out, len, "hang: draw #%llu not seen finished %.1f s after its submit", (unsigned long long)e->draw,
             (now_ms - e->submit_ms) / 1000.0);
    return 1;
}

void glt_hang_note(const glt_hang* h, double now_ms, char* out, size_t len) {
    const glt_pending* e = glt_hang_oldest(h);
    if (h->finished_draw == 0) {
        if (!e) {
            snprintf(out, len, "no draw finished yet");
        } else {
            snprintf(out, len, "no draw finished yet (the oldest, #%llu, %.1f s ago)", (unsigned long long)e->draw,
                     (now_ms - e->submit_ms) / 1000.0);
        }
        return;
    }
    snprintf(out, len, "draw #%llu was seen finished within %.1f ms of its submit%s; %d draws pending",
             (unsigned long long)h->finished_draw, h->last_done_ms,
             h->last_done_ms < 60000.0 ? " (its loop alone would take hours: its job ended early)" : "", h->count);
    if (e) {
        size_t used = strlen(out);
        if (used + 1 < len) {
            snprintf(out + used, len - used, " (the oldest %.1f s ago)", (now_ms - e->submit_ms) / 1000.0);
        }
    }
}
