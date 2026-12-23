/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The GPU Lock Test's core tests (make check): the modes, hog's tuning, probe's verdicts (the
 * rules of nano-144 f50cadc9's probe mode), the hang watch's queue and notes, the tag and the
 * written-pixel count. No GL.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "glt_core.h"

static int s_tests, s_failed;

#define CHECK(cond, ...)                                         \
    do {                                                         \
        s_tests++;                                               \
        if (!(cond)) {                                           \
            s_failed++;                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                        \
            fputc('\n', stderr);                                 \
        }                                                        \
    } while (0)

static void test_modes(void) {
    CHECK(glt_mode_parse("hog") == GLT_HOG && glt_mode_parse("ui-freeze") == GLT_UI_FREEZE &&
              glt_mode_parse("probe") == GLT_PROBE,
          "names");
    CHECK(glt_mode_parse("idle") == -1 && glt_mode_parse("HOG") == -1 && glt_mode_parse(NULL) == -1,
          "idle is not a mode to ask for; names are exact");
    CHECK(!strcmp(glt_mode_name(GLT_STALL), "stall") && !strcmp(glt_mode_name((glt_mode)42), "?"), "mode names");
    CHECK(glt_mode_for_key(1) == GLT_HOG && glt_mode_for_key(2) == GLT_HANG && glt_mode_for_key(3) == GLT_STALL &&
              glt_mode_for_key(4) == GLT_UI_FREEZE && glt_mode_for_key(5) == GLT_PROBE,
          "keys 1 to 5 as Android's buttons");
    CHECK(glt_mode_for_key(0) == GLT_IDLE && glt_mode_for_key(6) == GLT_IDLE, "other keys");
}

static void test_hog(void) {
    int tuned = -1, n;
    n = glt_hog_step(256, 10.0, &tuned);
    CHECK(n == 512 && tuned == 0, "a quick draw doubles N");
    n = glt_hog_step(4096, 200.0, &tuned);
    CHECK(n == 6144 && tuned == 1, "past half the target: one proportional step, then tuned (%d)", n);
    n = glt_hog_step(GLT_MAX_ITERATIONS, 1.0, &tuned);
    CHECK(n == GLT_MAX_ITERATIONS && tuned == 1, "N never passes the maximum");
    n = glt_hog_step(1000, 0.0, &tuned);
    CHECK(n == 2000 && tuned == 0, "a draw timed at 0 ms doubles");
    n = glt_hog_step(GLT_MAX_ITERATIONS / 2 + 1, 0.0, &tuned);
    CHECK(n == GLT_MAX_ITERATIONS / 2 + 1 && tuned == 1, "no time and no room: N stays");
    n = glt_hog_step(10, 100000.0, &tuned);
    CHECK(n == 1 && tuned == 1, "N is at least 1");
}

static void test_tag_and_pixels(void) {
    uint8_t px[4 * 4];
    char note[160];
    int t = 1, i;
    for (i = 0; i < GLT_TAG_MAX; i++) t = glt_next_tag(t);
    CHECK(t == 1, "the tag goes round 1..250");
    CHECK(glt_next_tag(250) == 1 && glt_next_tag(0) == 1 && glt_next_tag(17) == 18, "next tag");
    memset(px, 0, sizeof(px));
    /* pixel 0: this draw (tag 9); pixel 1: an earlier draw (tag 8); pixel 2: the clear; pixel 3: tag 9, alpha 254 */
    px[2] = 9;
    px[3] = 255;
    px[6] = 8;
    px[7] = 255;
    px[14] = 9;
    px[15] = 254;
    CHECK(glt_count_written(px, 4, 9) == 1, "only this draw's opaque pixels count");
    glt_centre_note(10, 20, 9, 9, note, sizeof(note));
    CHECK(strstr(note, "so it wrote there") && strstr(note, "(10, 20, 9)"), "centre written: %s", note);
    glt_centre_note(255, 0, 255, 9, note, sizeof(note));
    CHECK(strstr(note, "never wrote there") && strstr(note, "(9)"), "centre not written: %s", note);
}

static void test_probe(void) {
    glt_probe p;
    char log[512], lock[256];
    const int total = GLT_PROBE_SIZE * GLT_PROBE_SIZE;
    glt_probe_verdict v;
    glt_probe_init(&p);
    CHECK(p.n == 1024 && !p.done && !strcmp(p.result, "probing..."), "starts at N=1024");
    v = glt_probe_draw(&p, 1.0, total, total, 0, 0, log, sizeof(log));
    CHECK(v == GLT_PROBE_NEXT && p.n == 2048 && p.ms_per_step == 0, "a short complete draw doubles N, no rate yet");
    CHECK(strstr(log, "N=1024 took 1.0 ms") && strstr(log, "wrote 4096 of 4096"), "the log line: %s", log);
    p.n = 1 << 20;
    v = glt_probe_draw(&p, 40.0, total, total, 0, 0, log, sizeof(log));
    CHECK(v == GLT_PROBE_NEXT && p.ms_per_step > 0 && p.n == 1 << 21, "a draw of 20 ms or more sets the rate");
    /* predicted 80 ms; 30 ms complete is quicker than predicted, only noted */
    v = glt_probe_draw(&p, 30.0, total, total, 0, 0, log, sizeof(log));
    CHECK(v == GLT_PROBE_NEXT && strstr(log, "predicts 80 ms") && strstr(log, "quicker than predicted but complete"),
          "quicker but complete is noted: %s", log);
    /* predicted (30 / 2^21) * 2^22 = 60 ms; it wrote half the pixels: stopped */
    v = glt_probe_draw(&p, 25.0, total / 2, total, 0, 0, log, sizeof(log));
    CHECK(v == GLT_PROBE_STOPPED && p.done, "fewer pixels: cut short");
    CHECK(strstr(p.result, "the draw of N=4194304 stopped after 25 ms with 2048 of 4096 pixels written") &&
              strstr(p.result, "predicts 60 ms"),
          "the result: %s", p.result);

    glt_probe_init(&p);
    v = glt_probe_draw(&p, 3.0, total, total, 0x8253, 0, log, sizeof(log));
    CHECK(v == GLT_PROBE_STOPPED && strstr(p.result, "reset status 0x8253") && strstr(p.result, "predicts nothing yet"),
          "a reset stops it: %s", p.result);

    /* 0x505: GL_OUT_OF_MEMORY, as from a readback that could not be made */
    glt_probe_init(&p);
    v = glt_probe_draw(&p, 3.0, 0, total, 0, 0x505, log, sizeof(log));
    CHECK(v == GLT_PROBE_NO_ANSWER && p.done && !strstr(p.result, "stopped") &&
              strstr(p.result, "no answer: the draw of N=1024 ended in GL error 0x505"),
          "a GL error is not the driver stopping the draw: %s", p.result);
    glt_probe_init(&p);
    v = glt_probe_draw(&p, 3.0, 0, total, 0x8253, 0x507, log, sizeof(log));
    CHECK(v == GLT_PROBE_STOPPED, "a reset is a stop whatever the GL error");
    glt_probe_init(&p);
    v = glt_probe_draw(&p, 3.0, total, total, 0, 0x505, log, sizeof(log));
    CHECK(v == GLT_PROBE_NEXT, "a draw that wrote every pixel ran to its end");

    glt_probe_init(&p);
    p.n = 1 << 30;
    v = glt_probe_draw(&p, 9000.0, total, total, 0, 0, log, sizeof(log));
    CHECK(v == GLT_PROBE_NEXT && p.n == GLT_HANG_ITERATIONS, "after 2^30 comes 2^31 - 1");
    v = glt_probe_draw(&p, 18000.0, total, total, 0, 0, log, sizeof(log));
    CHECK(v == GLT_PROBE_ALL_RAN && p.done && strstr(p.result, "every draw ran to its end, up to N=2^31-1 (18.0 s)"),
          "every draw ran: %s", p.result);

    glt_probe_init(&p);
    glt_probe_lock_note(&p, 30500.0, lock, sizeof(lock));
    CHECK(!strcmp(lock, "the draw of N=1024 has held the GPU for 30 s and is still running: a real lock (waiting on it)"),
          "the lock note: %s", lock);
}

static void test_hang(void) {
    glt_hang h;
    char note[256], line[256];
    uint64_t dropped = 0;
    int i;
    glt_hang_init(&h);
    glt_hang_note(&h, 0, note, sizeof(note));
    CHECK(!strcmp(note, "no draw finished yet"), "nothing yet");
    CHECK(glt_hang_oldest(&h) == NULL && h.last_done_ms == -1, "empty");
    glt_hang_push(&h, 101, 1, 1000.0, &dropped);
    glt_hang_push(&h, 102, 2, 1016.0, &dropped);
    glt_hang_note(&h, 2500.0, note, sizeof(note));
    CHECK(!strcmp(note, "no draw finished yet (the oldest, #1, 1.5 s ago)"), "%s", note);
    CHECK(!glt_hang_stuck(&h, 2900.0, line, sizeof(line)), "not stuck before 2 s");
    CHECK(glt_hang_stuck(&h, 3100.0, line, sizeof(line)) && !strcmp(line, "hang: draw #1 not seen finished 2.1 s after its submit"),
          "stuck: %s", line);
    CHECK(!glt_hang_stuck(&h, 9000.0, line, sizeof(line)), "logged once");
    glt_hang_finished(&h, 1003.5);
    CHECK(h.finished_draw == 1 && h.last_done_ms == 3.5 && h.count == 1 && glt_hang_oldest(&h)->draw == 2,
          "the oldest finished");
    glt_hang_note(&h, 1516.0, note, sizeof(note));
    CHECK(strstr(note, "draw #1 was seen finished within 3.5 ms of its submit") &&
              strstr(note, "its job ended early") && strstr(note, "1 draws pending") &&
              strstr(note, "(the oldest 0.5 s ago)"),
          "%s", note);
    glt_hang_finished(&h, 70000.0);
    glt_hang_note(&h, 70000.0, note, sizeof(note));
    CHECK(strstr(note, "within 68984.0 ms") && !strstr(note, "ended early") && strstr(note, "0 draws pending"),
          "a draw that took over a minute is not called early: %s", note);
    for (i = 0; i < GLT_HANG_MAX_PENDING; i++) {
        CHECK(!glt_hang_push(&h, 200 + (uint64_t)i, 10 + (uint64_t)i, 100.0 + i, &dropped), "push %d", i);
    }
    CHECK(!glt_hang_trim(&h, &dropped), "at the limit nothing is trimmed");
    CHECK(!glt_hang_push(&h, 999, 99, 500.0, &dropped), "the push past the limit keeps every draw for the poll");
    CHECK(h.count == GLT_HANG_MAX_PENDING + 1 && glt_hang_oldest(&h)->fence == 200, "the oldest waits for the poll");
    /* Android's order: the poll sees the oldest finished before the trim, so its record is kept */
    glt_hang_finished(&h, 112.5);
    CHECK(h.finished_draw == 10 && h.last_done_ms == 12.5, "the oldest seen finished before the trim");
    CHECK(!glt_hang_trim(&h, &dropped) && h.count == GLT_HANG_MAX_PENDING, "the poll brought it back to the limit");
    CHECK(!glt_hang_push(&h, 1000, 100, 501.0, &dropped), "one more past the limit");
    dropped = 0;
    CHECK(glt_hang_trim(&h, &dropped) && dropped == 201, "a draw still pending after the poll is trimmed");
    CHECK(!glt_hang_trim(&h, &dropped), "trimmed once");
    CHECK(h.count == GLT_HANG_MAX_PENDING && glt_hang_oldest(&h)->fence == 202, "the queue keeps the newest");
    /* a shell that never trims: a push into the full queue drops the oldest itself */
    CHECK(!glt_hang_push(&h, 1001, 101, 502.0, &dropped), "fills the spare slot");
    dropped = 0;
    CHECK(glt_hang_push(&h, 1002, 102, 503.0, &dropped) && dropped == 202, "a full queue drops the oldest");
    CHECK(h.count == GLT_HANG_MAX_PENDING + 1 && glt_hang_oldest(&h)->fence == 203, "never past the capacity");
}

int main(void) {
    test_modes();
    test_hog();
    test_tag_and_pixels();
    test_probe();
    test_hang();
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
