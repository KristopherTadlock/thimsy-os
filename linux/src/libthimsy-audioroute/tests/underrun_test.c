/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The routing PCM over a card that runs dry (make check, when alsa-lib's headers are there). The file
 * and null PCMs of the other tests never do; tests/stub_card.c does when told to, at any point, with
 * no clock of its own. The buffer is the image's: 2048 frames in periods of 512.
 *
 *   - an underrun, or the card's loss, while the program waits: the wait says "write", the next write
 *     goes through (it was -EIO, on which RetroArch ends its sound);
 *   - the slave starts again at the stream's start threshold, not with the first write, or after
 *     TR_RESTART_MS with less;
 *   - the same after a pause, which the dmix cannot do;
 *   - a blocking writer (Nano) gets through an underrun in the middle of a write.
 */
#define _GNU_SOURCE

#include <alsa/asoundlib.h>

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "stub_card.h"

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

#define BUFFER 2048
#define PERIOD 512
#define THRESHOLD 1024 /* RetroArch's: half the buffer */

static stub_play_fn s_play;
static stub_next_fn s_next;
static stub_look_fn s_look;
static int16_t s_frames[BUFFER * 4 * 2];

static const char* need(const char* name) {
    const char* v = getenv(name);
    if (!v || !*v) {
        fprintf(stderr, "%s is not set (run through make check)\n", name);
        exit(2);
    }
    return v;
}

static void sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static long put(snd_pcm_t* pcm, unsigned long frames) { return snd_pcm_writei(pcm, s_frames, frames); }

/* A stream as RetroArch sets it up, its buffer full and playing. */
static snd_pcm_t* playing(int mode) {
    snd_pcm_t* pcm = NULL;
    snd_pcm_hw_params_t* hw;
    snd_pcm_sw_params_t* sw;
    int err;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_sw_params_alloca(&sw);
    if ((err = snd_pcm_open(&pcm, "route", SND_PCM_STREAM_PLAYBACK, mode)) < 0 ||
        (err = snd_pcm_hw_params_any(pcm, hw)) < 0 ||
        (err = snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (err = snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S16_LE)) < 0 ||
        (err = snd_pcm_hw_params_set_channels(pcm, hw, 2)) < 0 ||
        (err = snd_pcm_hw_params_set_rate(pcm, hw, 48000, 0)) < 0 ||
        (err = snd_pcm_hw_params_set_buffer_size(pcm, hw, BUFFER)) < 0 ||
        (err = snd_pcm_hw_params(pcm, hw)) < 0 || (err = snd_pcm_sw_params_current(pcm, sw)) < 0 ||
        (err = snd_pcm_sw_params_set_start_threshold(pcm, sw, THRESHOLD)) < 0 ||
        (err = snd_pcm_sw_params_set_avail_min(pcm, sw, PERIOD)) < 0 || (err = snd_pcm_sw_params(pcm, sw)) < 0) {
        fprintf(stderr, "cannot set the stream up: %s\n", snd_strerror(err));
        exit(2);
    }
    CHECK(put(pcm, BUFFER) == BUFFER, "a full buffer");
    CHECK(s_look().running && s_look().queued == BUFFER, "plays (%lu frames held)", s_look().queued);
    return pcm;
}

static void test_wait(enum stub_event event, const char* what, int opens) {
    snd_pcm_t* pcm = playing(SND_PCM_NONBLOCK);
    int before = s_look().opens, err;
    s_next(event);
    err = snd_pcm_wait(pcm, 1000);
    CHECK(err == 1, "%s in a wait: %s", what, snd_strerror(err));
    CHECK(put(pcm, 800) == 800, "%s: the next write", what);
    CHECK(s_look().queued == 800 && s_look().opens == before + opens, "%s: the card has it (%lu frames, %d opens)", what,
          s_look().queued, s_look().opens - before);
    CHECK(snd_pcm_state(pcm) == SND_PCM_STATE_RUNNING, "%s: the stream still runs", what);
    snd_pcm_close(pcm);
}

static void test_restart(void) {
    snd_pcm_t* pcm = playing(SND_PCM_NONBLOCK);
    int starts = s_look().starts;
    s_play(BUFFER);
    CHECK(!s_look().running, "ran dry");
    CHECK(put(pcm, 400) == 400 && put(pcm, 400) == 400, "written after the underrun");
    CHECK(!s_look().running && s_look().queued == 800, "one video frame is held back (%lu)", s_look().queued);
    CHECK(put(pcm, 400) == 400 && s_look().running && s_look().starts == starts + 1, "starts at the threshold");
    CHECK(s_look().held_at_start == 1200, "with a cushion (%lu)", s_look().held_at_start);
    snd_pcm_close(pcm);
}

static void test_short_end(void) {
    snd_pcm_t* pcm = playing(SND_PCM_NONBLOCK);
    snd_pcm_sframes_t delay = 0;
    s_play(BUFFER);
    CHECK(put(pcm, 100) == 100 && !s_look().running, "the last 100 frames of a sound");
    sleep_ms(80);
    CHECK(snd_pcm_delay(pcm, &delay) == 0 && delay == 100 && s_look().running, "play when nothing follows (%ld)", delay);
    snd_pcm_close(pcm);

    pcm = playing(SND_PCM_NONBLOCK);
    s_play(BUFFER);
    CHECK(put(pcm, 100) == 100 && !s_look().running, "the same");
    sleep_ms(80);
    CHECK(snd_pcm_avail_update(pcm) == BUFFER - 100 && s_look().running, "for a program that asks for the room");
    snd_pcm_close(pcm);

    pcm = playing(0);
    s_play(BUFFER);
    CHECK(put(pcm, 100) == 100 && !s_look().running, "the same");
    snd_pcm_drain(pcm);
    CHECK(s_look().held_at_start == 100, "drain plays it (%lu)", s_look().held_at_start);
    snd_pcm_close(pcm);
}

static void test_pause(void) {
    snd_pcm_t* pcm = playing(SND_PCM_NONBLOCK);
    CHECK(snd_pcm_pause(pcm, 1) == 0 && !s_look().running, "pauses");
    CHECK(snd_pcm_pause(pcm, 0) == 0, "goes on");
    CHECK(put(pcm, 800) == 800 && !s_look().running, "not on the first write");
    CHECK(put(pcm, 800) == 800 && s_look().running && s_look().queued == 1600, "but at the threshold");
    snd_pcm_close(pcm);
}

static void test_blocking(void) {
    snd_pcm_t* pcm = playing(0);
    unsigned long before = s_look().written;
    long n;
    s_next(STUB_UNDERRUNS);
    n = put(pcm, BUFFER * 4);
    CHECK(n == BUFFER * 4 && s_look().written - before == BUFFER * 4, "a blocking write over an underrun: %ld", n);
    CHECK(s_look().running, "and it plays");
    snd_pcm_close(pcm);
}

int main(void) {
    const char* tmpdir = getenv("TMPDIR");
    const char* card = need("THIMSY_STUB_CARD");
    char dir[256], conf[300], cmd[600];
    void* lib = dlopen(card, RTLD_NOW);
    FILE* f;

    if (!lib) {
        fprintf(stderr, "%s\n", dlerror());
        return 2;
    }
    *(void**)&s_play = dlsym(lib, "stub_play");
    *(void**)&s_next = dlsym(lib, "stub_next");
    *(void**)&s_look = dlsym(lib, "stub_look");
    if (!s_play || !s_next || !s_look) return 2;

    snprintf(dir, sizeof(dir), "%s/thimsy-underrun-test-XXXXXX", tmpdir && *tmpdir ? tmpdir : "/tmp");
    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        return 2;
    }
    snprintf(conf, sizeof(conf), "%s/asound.conf", dir);
    f = fopen(conf, "w");
    if (!f) {
        perror(conf);
        return 2;
    }
    fprintf(f,
            "pcm_type.thimsy_route { lib \"%s\" }\n"
            "pcm_type.thimsy_stub_card { lib \"%s\" }\n"
            "pcm.route { type thimsy_route card 0 run_dir \"%s\" slave_prefix \"thimsy_test_card\" }\n"
            "pcm.thimsy_test_card0 { type thimsy_stub_card }\n",
            need("THIMSY_ROUTE_PLUGIN"), card, dir);
    fclose(f);
    setenv("ALSA_CONFIG_PATH", conf, 1);
    unsetenv("THIMSY_RUN_DIR");

    test_wait(STUB_UNDERRUNS, "an underrun", 0);
    test_wait(STUB_GOES, "the card's loss", 1);
    test_restart();
    test_short_end();
    test_pause();
    test_blocking();
    snd_config_update_free_global();

    printf("%d tests, %d failed\n", s_tests, s_failed);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    if (!s_failed && system(cmd) != 0) fprintf(stderr, "could not remove %s\n", dir);
    return s_failed ? 1 : 0;
}
