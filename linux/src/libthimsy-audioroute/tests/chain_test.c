/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The image's own "default", opened as Nano and RetroArch open it (make check, when alsa-lib's
 * headers are there). The RG ARC-D's first starts were silent: 10-thimsy-default.conf, 20-route.conf
 * and 30-eq.conf were each tested, never together, and the EQ's extplug (as plug's own conversions)
 * writes into its slave through mmap only, which the routing PCM did not offer. alsa-lib said "Slave
 * PCM not usable" and no stream opened.
 *
 * So the configuration under test is those three files, unchanged. Only the end is replaced, by a
 * later "pcm.!thimsy_card" (the dmix needs a sound card): a file over alsa-lib's null PCM, which
 * keeps what reached card N in card<N>.raw, S16 stereo at 48 kHz as the dmix mixes. Each end of THIMSY_AUDIO_ROUTE (live, launch) and of
 * THIMSY_AUDIO_EQ (plugin, plain) is tried, with
 *   - RetroArch's set-up: non-blocking, FLOAT when it is offered, 48 kHz with no resampling, 64 ms in
 *     four periods, a wait before each write;
 *   - Nano's: S16 at 48 kHz and at 44.1 kHz (plug's rate conversion), 20 ms and 100 ms.
 *
 * THIMSY_ROUTE_PLUGIN is the routing PCM, THIMSY_EQ_PLUGIN the EQ's (or tests/stub_eq.c, an extplug
 * with its shape), THIMSY_CONF_D the image's /etc/alsa/conf.d.
 */
#define _GNU_SOURCE

#include <alsa/asoundlib.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

#define FRAMES 9600
#define CHUNK 800 /* a 60 Hz frame at 48 kHz */

static char s_dir[256];

static const char* need(const char* name) {
    const char* v = getenv(name);
    if (!v || !*v) {
        fprintf(stderr, "%s is not set (run through make check)\n", name);
        exit(2);
    }
    return v;
}

static void write_file(const char* name, const char* text) {
    char p[512];
    FILE* f;
    snprintf(p, sizeof(p), "%s/%s", s_dir, name);
    f = fopen(p, "w");
    if (!f) {
        perror(p);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}

static void write_conf(void) {
    const char* conf_d = need("THIMSY_CONF_D");
    char text[4096];
    snprintf(text, sizeof(text),
             "pcm_type.thimsy_route { lib \"%s\" }\n"
             "pcm_type.thimsyeq { lib \"%s\" }\n"
             "<%s/10-thimsy-default.conf>\n"
             "<%s/20-route.conf>\n"
             "<%s/30-eq.conf>\n"
             "pcm.thimsy_test_null { type null }\n"
             "pcm.thimsy_test_file {\n"
             "  @args [ CARD ]\n"
             "  @args.CARD { type string }\n"
             "  type file\n"
             "  slave.pcm \"thimsy_test_null\"\n"
             "  file { @func concat strings [ \"%s/card\" $CARD \".raw\" ] }\n"
             "  format raw\n"
             "}\n"
             "pcm.!thimsy_card {\n"
             "  @args [ CARD ]\n"
             "  @args.CARD { type string default \"9\" }\n"
             "  type plug\n"
             "  slave {\n"
             "    pcm { @func refer name { @func concat strings [ \"pcm.thimsy_test_file:CARD=\" $CARD ] } }\n"
             "    format S16_LE channels 2 rate 48000\n"
             "  }\n"
             "}\n",
             need("THIMSY_ROUTE_PLUGIN"), need("THIMSY_EQ_PLUGIN"), conf_d, conf_d, conf_d, s_dir);
    write_file("asound.conf", text);
}

/* The frames of card<N>.raw, and in *loudest its largest sample. */
static long frames_on(int card, int* loudest) {
    char p[512];
    int16_t s[2];
    long n = 0;
    FILE* f;
    *loudest = 0;
    snprintf(p, sizeof(p), "%s/card%d.raw", s_dir, card);
    f = fopen(p, "rb");
    if (!f) return 0;
    while (fread(s, sizeof(s), 1, f) == 1) {
        if (abs(s[0]) > *loudest) *loudest = abs(s[0]);
        n++;
    }
    fclose(f);
    return n;
}

/* Writes FRAMES frames of a level of 0.25; 0 or alsa-lib's error. */
static int play(snd_pcm_t* pcm, int is_float, int wait_first) {
    static float f[CHUNK * 2];
    static int16_t s[CHUNK * 2];
    long done = 0;
    int i;
    for (i = 0; i < CHUNK * 2; i++) {
        f[i] = 0.25f;
        s[i] = 8192;
    }
    while (done < FRAMES) {
        const char* at = is_float ? (const char*)f : (const char*)s;
        snd_pcm_sframes_t left = CHUNK;
        while (left > 0) {
            snd_pcm_sframes_t n;
            if (wait_first) {
                int rc = snd_pcm_wait(pcm, 2000);
                if (rc <= 0) return rc < 0 ? rc : -ETIMEDOUT;
            }
            n = snd_pcm_writei(pcm, at, (snd_pcm_uframes_t)left);
            if (n == -EAGAIN) continue;
            if (n < 0) return (int)n;
            at += (size_t)n * (is_float ? sizeof(float) : sizeof(int16_t)) * 2;
            left -= n;
        }
        done += CHUNK;
    }
    return 0;
}

/* alsa_init_pcm of RetroArch's audio/common/alsa.c, in its order. */
static int open_retroarch(snd_pcm_t** pcm, int* is_float) {
    snd_pcm_hw_params_t* hw;
    snd_pcm_sw_params_t* sw;
    snd_pcm_uframes_t buffer = 0;
    unsigned rate = 48000, latency = 64000, periods = 4;
    int err;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_sw_params_alloca(&sw);
    if ((err = snd_pcm_open(pcm, "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK)) < 0) return err;
    if ((err = snd_pcm_hw_params_any(*pcm, hw)) < 0) return err;
    *is_float = snd_pcm_hw_params_test_format(*pcm, hw, SND_PCM_FORMAT_FLOAT) == 0;
    if ((err = snd_pcm_hw_params_set_access(*pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0) return err;
    if ((err = snd_pcm_hw_params_set_format(*pcm, hw, *is_float ? SND_PCM_FORMAT_FLOAT : SND_PCM_FORMAT_S16)) < 0)
        return err;
    if ((err = snd_pcm_hw_params_set_channels(*pcm, hw, 2)) < 0) return err;
    snd_pcm_hw_params_set_rate_resample(*pcm, hw, 0);
    if ((err = snd_pcm_hw_params_set_rate_near(*pcm, hw, &rate, 0)) < 0) return err;
    if ((err = snd_pcm_hw_params_set_buffer_time_near(*pcm, hw, &latency, NULL)) < 0) return err;
    if ((err = snd_pcm_hw_params_set_periods_near(*pcm, hw, &periods, NULL)) < 0) return err;
    if ((err = snd_pcm_hw_params(*pcm, hw)) < 0) return err;
    if ((err = snd_pcm_hw_params_get_buffer_size(hw, &buffer)) < 0) return err;
    if ((err = snd_pcm_sw_params_current(*pcm, sw)) < 0) return err;
    if ((err = snd_pcm_sw_params_set_start_threshold(*pcm, sw, buffer / 2)) < 0) return err;
    return snd_pcm_sw_params(*pcm, sw);
}

/* nano/platform/linux/AudioAlsa.cpp's AlsaSink::open. */
static int open_nano(snd_pcm_t** pcm, unsigned rate, unsigned latency_us) {
    int err = snd_pcm_open(pcm, "default", SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) return err;
    return snd_pcm_set_params(*pcm, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 2, rate, 1, latency_us);
}

static void one(const char* route, const char* eq, const char* who, unsigned rate, unsigned latency_us) {
    snd_pcm_t* pcm = NULL;
    int is_float = 0, loudest = 0, err;
    long frames, want = (long)((long long)FRAMES * 48000 / rate);
    char p[512];

    snprintf(p, sizeof(p), "%s/card1.raw", s_dir);
    unlink(p);
    setenv("THIMSY_AUDIO_ROUTE", route, 1);
    setenv("THIMSY_AUDIO_EQ", eq, 1);
    snd_config_update_free_global(); /* the conf reads the environment as it is opened */

    if (strcmp(who, "RetroArch") == 0) {
        err = open_retroarch(&pcm, &is_float);
    } else {
        err = open_nano(&pcm, rate, latency_us);
    }
    CHECK(err >= 0, "%s at %u Hz, route %s, eq %s: does not open: %s", who, rate, route, eq, snd_strerror(err));
    if (err >= 0) {
        err = play(pcm, is_float, strcmp(who, "RetroArch") == 0);
        CHECK(err >= 0, "%s at %u Hz, route %s, eq %s: %s", who, rate, route, eq, snd_strerror(err));
        snd_pcm_nonblock(pcm, 0);
        snd_pcm_drain(pcm);
    }
    if (pcm) snd_pcm_close(pcm);

    /* The converter may hold a few frames at the end; most of a period is not lost. */
    frames = frames_on(1, &loudest);
    CHECK(frames >= want - 512 && frames <= want + 512, "%s at %u Hz, route %s, eq %s: %ld of %ld frames on card 1",
          who, rate, route, eq, frames, want);
    CHECK(loudest > 7500 && loudest < 9000, "%s at %u Hz, route %s, eq %s: the level is %d, not about 8192", who,
          rate, route, eq, loudest);
}

int main(void) {
    static const char* const routes[] = {"live", "launch"};
    static const char* const eqs[] = {"plugin", "plain"};
    const char* tmpdir = getenv("TMPDIR");
    char p[512], cmd[600];
    size_t r, e;

    snprintf(s_dir, sizeof(s_dir), "%s/thimsy-chain-test-XXXXXX", tmpdir && *tmpdir ? tmpdir : "/tmp");
    if (!mkdtemp(s_dir)) {
        perror("mkdtemp");
        return 2;
    }
    snprintf(p, sizeof(p), "%s/props", s_dir);
    mkdir(p, 0755);
    setenv("THIMSY_RUN_DIR", p, 1);
    snprintf(p, sizeof(p), "%s/persist.props", s_dir);
    setenv("THIMSY_PERSIST_FILE", p, 1);
    /* As on the ARC: the codec is card 1, by the session's key and by the environment. */
    write_file("props/sys.thimsy.audio.card", "1");
    setenv("ALSA_CARD", "1", 1);
    write_conf();
    snprintf(p, sizeof(p), "%s/asound.conf", s_dir);
    setenv("ALSA_CONFIG_PATH", p, 1);

    for (r = 0; r < 2; r++) {
        for (e = 0; e < 2; e++) {
            one(routes[r], eqs[e], "RetroArch", 48000, 0);
            one(routes[r], eqs[e], "Nano", 48000, 100000);
            one(routes[r], eqs[e], "Nano", 44100, 20000);
        }
    }
    snd_config_update_free_global();

    printf("%d tests, %d failed\n", s_tests, s_failed);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", s_dir);
    if (!s_failed && system(cmd) != 0) fprintf(stderr, "could not remove %s\n", s_dir);
    return s_failed ? 1 : 0;
}
