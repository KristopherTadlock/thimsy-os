/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The routing PCM against alsa-lib's null PCM (make check, when alsa-lib's headers are there). Each
 * "card" is a file PCM over null (thimsy_test_card<N>: the frames written to card<N>.raw), so the
 * test sees which card each frame reached. ALSA_CONFIG_PATH points alsa-lib at a configuration the
 * test writes, which loads the plugin built beside it (THIMSY_ROUTE_PLUGIN) through pcm_type.
 *
 *   - the stream opens on the key's card;
 *   - the key moves to card 1 (an atomic replace, as libthimsy's store writes it): the frames
 *     written after the next check reach card 1, none of them card 0;
 *   - the key names a card that cannot be opened: the stream stays on card 1;
 *   - the key moves to card 2: the next frames reach card 2;
 *   - with follow false the stream stays on its first card;
 *   - unset key: the conf's card;
 *   - a card that can be opened only after the key named it: the stream moves there with no new
 *     change of the key;
 *   - a card a sleep suspended while the program waited to write (tests/sleeper_pcm.c, beside the
 *     plugin: THIMSY_SLEEPER_PLUGIN): the write goes on.
 */
#define _GNU_SOURCE

#include <alsa/asoundlib.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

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

#define RATE 48000
#define CHANNELS 2
#define CHUNK 4800 /* 100 ms */

static char s_dir[256];

static void path_of(char* out, size_t size, const char* name) { snprintf(out, size, "%s/%s", s_dir, name); }

static void write_text(const char* name, const char* text) {
    char p[512], tmp[520];
    FILE* f;
    path_of(p, sizeof(p), name);
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    f = fopen(tmp, "w");
    if (!f) {
        perror(tmp);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
    if (rename(tmp, p) != 0) { /* atomic, as the store */
        perror(p);
        exit(2);
    }
}

static void set_key(const char* value) {
    char p[512];
    if (value) {
        write_text("props/sys.thimsy.audio.card", value);
    } else {
        path_of(p, sizeof(p), "props/sys.thimsy.audio.card");
        unlink(p);
    }
}

static void sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

/* What card<N>.raw holds: its size in frames, and in *only whether every sample is one of
 * `allowed` (a 0-terminated list). */
static long frames_in(int card, const int16_t* allowed, int* only) {
    char name[64], p[512];
    FILE* f;
    int16_t s;
    long samples = 0;
    snprintf(name, sizeof(name), "card%d.raw", card);
    path_of(p, sizeof(p), name);
    *only = 1;
    f = fopen(p, "rb");
    if (!f) return 0;
    while (fread(&s, sizeof(s), 1, f) == 1) {
        const int16_t* a;
        int ok = 0;
        for (a = allowed; *a; a++) ok |= s == *a;
        if (!ok) *only = 0;
        samples++;
    }
    fclose(f);
    return samples / CHANNELS;
}

static int write_chunk(snd_pcm_t* pcm, int16_t value) {
    static int16_t buf[CHUNK * CHANNELS];
    snd_pcm_sframes_t left = CHUNK;
    const int16_t* p = buf;
    int i;
    for (i = 0; i < CHUNK * CHANNELS; i++) buf[i] = value;
    while (left > 0) {
        snd_pcm_sframes_t n = snd_pcm_writei(pcm, p, (snd_pcm_uframes_t)left);
        if (n < 0) n = snd_pcm_recover(pcm, (int)n, 0);
        if (n < 0) return (int)n;
        p += n * CHANNELS;
        left -= n;
    }
    return 0;
}

static snd_pcm_t* open_route(const char* name) {
    snd_pcm_t* pcm = NULL;
    int err = snd_pcm_open(&pcm, name, SND_PCM_STREAM_PLAYBACK, 0);
    CHECK(err >= 0, "open %s: %s", name, snd_strerror(err));
    if (err < 0) return NULL;
    err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, CHANNELS, RATE, 0, 100000);
    CHECK(err >= 0, "set_params %s: %s", name, snd_strerror(err));
    if (err < 0) {
        snd_pcm_close(pcm);
        return NULL;
    }
    return pcm;
}

/* The configuration, with cards 0 to last. alsa-lib reads it again at the next open. */
static void write_conf(const char* plugin, const char* sleeper, int last) {
    char text[8192], props[512];
    int n, c;
    path_of(props, sizeof(props), "props");
    n = snprintf(text, sizeof(text),
                 "pcm_type.thimsy_route { lib \"%s\" }\n"
                 "pcm.null { type null }\n"
                 "pcm.route { type thimsy_route card 0 run_dir \"%s\" slave_prefix \"thimsy_test_card\" }\n"
                 "pcm.fixed { type thimsy_route card 0 run_dir \"%s\" slave_prefix \"thimsy_test_card\" follow false }\n"
                 "pcm.fallback { type thimsy_route card 3 run_dir \"%s\" slave_prefix \"thimsy_test_card\" }\n"
                 "pcm_type.thimsy_test_sleeper { lib \"%s\" }\n"
                 "pcm.thimsy_test_sleeper0 { type thimsy_test_sleeper }\n"
                 "pcm.slept { type thimsy_route card 0 run_dir \"%s\" slave_prefix \"thimsy_test_sleeper\" "
                 "follow false }\n",
                 plugin, props, props, props, sleeper, props);
    for (c = 0; c <= last; c++) {
        n += snprintf(text + n, sizeof(text) - (size_t)n,
                      "pcm.thimsy_test_card%d { type file slave.pcm \"null\" file \"%s/card%d.raw\" format raw }\n", c,
                      s_dir, c);
    }
    write_text("asound.conf", text);
}

int main(void) {
    const char* plugin = getenv("THIMSY_ROUTE_PLUGIN");
    const char* sleeper = getenv("THIMSY_SLEEPER_PLUGIN");
    const char* tmpdir = getenv("TMPDIR");
    char conf[512], props[512];
    const int16_t A[] = {0x1111, 0}, B[] = {0x2222, 0}, C[] = {0x3333, 0}, D[] = {0x4444, 0}, BC[] = {0x2222, 0x3333, 0};
    snd_pcm_t* pcm;
    int only;
    long f0, f1, f2;

    if (!plugin || !*plugin || !sleeper || !*sleeper) {
        fprintf(stderr, "THIMSY_ROUTE_PLUGIN or THIMSY_SLEEPER_PLUGIN is not set (run through make check)\n");
        return 2;
    }
    snprintf(s_dir, sizeof(s_dir), "%s/thimsy-route-test-XXXXXX", tmpdir && *tmpdir ? tmpdir : "/tmp");
    if (!mkdtemp(s_dir)) {
        perror("mkdtemp");
        return 2;
    }
    path_of(props, sizeof(props), "props");
    mkdir(props, 0755);
    write_conf(plugin, sleeper, 3);
    path_of(conf, sizeof(conf), "asound.conf");
    setenv("ALSA_CONFIG_PATH", conf, 1);
    unsetenv("THIMSY_RUN_DIR");

    /* Opens on the key's card, then follows it. */
    set_key("0");
    pcm = open_route("route");
    if (pcm) {
        CHECK(write_chunk(pcm, 0x1111) == 0, "write A");
        set_key("1");
        sleep_ms(150); /* past TR_CHECK_MS */
        CHECK(write_chunk(pcm, 0x2222) == 0, "write B");
        /* A card that is not there: the stream stays on card 1. */
        set_key("5");
        sleep_ms(150);
        CHECK(write_chunk(pcm, 0x3333) == 0, "write C");
        set_key("2");
        sleep_ms(150);
        CHECK(write_chunk(pcm, 0x4444) == 0, "write D");
        snd_pcm_close(pcm);
    }
    f0 = frames_in(0, A, &only);
    CHECK(f0 > 0 && only, "card 0 has A only (%ld frames, only=%d)", f0, only);
    f1 = frames_in(1, BC, &only);
    CHECK(f1 > 0 && only, "card 1 has B and C only (%ld frames, only=%d)", f1, only);
    frames_in(1, B, &only);
    CHECK(!only, "card 1 kept C: card 5 could not be opened");
    f2 = frames_in(2, D, &only);
    CHECK(f2 > 0 && only, "card 2 has D only (%ld frames, only=%d)", f2, only);
    /* A switch drops what the old card still held (at most one buffer), never plays a frame twice. */
    CHECK(f0 + f1 + f2 <= 4L * CHUNK, "no frame is played twice (%ld)", f0 + f1 + f2);

    /* follow false: the first card, whatever the key says later. */
    set_key("0");
    pcm = open_route("fixed");
    if (pcm) {
        CHECK(write_chunk(pcm, 0x1111) == 0, "fixed: write A");
        set_key("3");
        sleep_ms(150);
        CHECK(write_chunk(pcm, 0x1111) == 0, "fixed: write A again");
        snd_pcm_close(pcm);
    }
    f0 = frames_in(0, A, &only);
    CHECK(f0 > 0 && only, "fixed: card 0 (%ld frames)", f0);
    CHECK(frames_in(3, A, &only) == 0, "fixed: nothing on card 3");

    /* Unset key: the conf's card (3). */
    set_key(NULL);
    pcm = open_route("fallback");
    if (pcm) {
        CHECK(write_chunk(pcm, 0x3333) == 0, "fallback: write C");
        snd_pcm_close(pcm);
    }
    CHECK(frames_in(3, C, &only) > 0 && only, "the conf's card while the key is unset");

    /* The key names card 4 before it can be opened (not in the configuration yet). */
    set_key("1");
    pcm = open_route("route");
    if (pcm) {
        CHECK(write_chunk(pcm, 0x2222) == 0, "late: write B");
        set_key("4");
        sleep_ms(150);
        CHECK(write_chunk(pcm, 0x2222) == 0, "late: write B while card 4 cannot be opened");
        write_conf(plugin, sleeper, 4);
        sleep_ms(1200); /* past TR_RETRY_MS */
        CHECK(write_chunk(pcm, 0x4444) == 0, "late: write D");
        snd_pcm_close(pcm);
    }
    f1 = frames_in(1, B, &only);
    CHECK(f1 > 0 && only, "late: card 1 has B only (%ld frames, only=%d)", f1, only);
    CHECK(frames_in(4, D, &only) > 0 && only, "late: card 4 once it opens, the key unchanged");

    /* A sleep while the program waits to write: no error reaches it (-EIO ends a game's sound). */
    set_key("0");
    pcm = open_route("slept");
    if (pcm) {
        int i;
        for (i = 0; i < 4; i++) {
            const int err = write_chunk(pcm, 0x1111);
            CHECK(err == 0, "slept: write %d: %s", i, snd_strerror(err));
        }
        snd_pcm_close(pcm);
    }

    printf("%d tests, %d failed\n", s_tests, s_failed);
    if (!s_failed) {
        /* Leaves the directory behind on a failure, for a look. */
        char cmd[600];
        snprintf(cmd, sizeof(cmd), "rm -rf '%s'", s_dir);
        if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", s_dir);
    }
    return s_failed ? 1 : 0;
}
