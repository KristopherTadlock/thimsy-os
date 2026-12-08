/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * thimsy-btaudio's core tests (make check): which controls mean a connected sink, silence, the
 * clock keeping, and the store key it writes (into a temporary directory). No alsa-lib.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "btaudio_core.h"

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

static void test_a2dp_elements(void) {
    /* bluez-alsa's names: "<alias> A2DP Playback Volume" and its switch. */
    CHECK(tb_is_a2dp_element("WH-1000XM4 A2DP Playback Volume"), "a sink's volume");
    CHECK(tb_is_a2dp_element("WH-1000XM4 A2DP Playback Switch"), "a sink's switch");
    CHECK(tb_is_a2dp_element("A2DP"), "single-device mode names the control by its profile");
    CHECK(!tb_is_a2dp_element("WH-1000XM4 SCO Playback Volume"), "a headset profile is not A2DP");
    CHECK(!tb_is_a2dp_element("WH-1000XM4 Battery Playback Volume"), "the battery");
    CHECK(!tb_is_a2dp_element("a2dp"), "the profile is upper case");
    CHECK(!tb_is_a2dp_element(""), "empty");
    CHECK(!tb_is_a2dp_element(NULL), "null");
}

static void test_silence(void) {
    int16_t zero[8] = {0};
    int16_t sound[8] = {0, 0, 0, 0, 0, 0, 1, 0};
    CHECK(tb_is_silent(zero, 8), "zeros");
    CHECK(!tb_is_silent(sound, 8), "one sample");
    CHECK(tb_is_silent(sound, 6), "only count samples are looked at");
    CHECK(tb_is_silent(zero, 0), "nothing read");
    CHECK(tb_is_silent(NULL, 4), "null");
}

static void test_drift(void) {
    const long period = 960, buffer = 4800;
    CHECK(tb_drift(period, period, buffer / 2, buffer) == 0, "in step");
    CHECK(tb_drift(2 * period, period, buffer / 2, buffer) == 0, "two periods waiting is still in step");
    CHECK(tb_drift(2 * period + 1, period, buffer / 2, buffer) == -1, "behind the capture side: drop a frame");
    CHECK(tb_drift(period, period, buffer / 4 - 1, buffer) == 1, "the sink runs low: repeat a frame");
    CHECK(tb_drift(period, period, buffer / 4, buffer) == 0, "a quarter queued is enough");
    CHECK(tb_drift(3 * period, period, 0, buffer) == -1, "behind wins: a frame more would make it worse");
    CHECK(tb_drift(-1, period, -1, buffer) == 0, "unknown: nothing");
    CHECK(tb_drift(period, 0, buffer, 0) == 0, "no buffer known");
}

static void test_keys(void) {
    char path[64], tmp[64];
    CHECK(tb_valid_key(TB_DEFAULT_KEY), "the default key");
    CHECK(!tb_valid_key("") && !tb_valid_key(NULL), "empty");
    CHECK(!tb_valid_key("a/b") && !tb_valid_key(".hidden"), "a path or a temporary name");
    CHECK(tb_key_paths(path, sizeof(path), tmp, sizeof(tmp), "/run/thimsy/props", "sys.thimsy.audio.a2dp", 42) == 0,
          "paths");
    CHECK(strcmp(path, "/run/thimsy/props/sys.thimsy.audio.a2dp") == 0, "path '%s'", path);
    CHECK(strcmp(tmp, "/run/thimsy/props/.sys.thimsy.audio.a2dp.tmp.42") == 0, "tmp '%s'", tmp);
    CHECK(tb_key_paths(path, 16, tmp, sizeof(tmp), "/run/thimsy/props", "sys.thimsy.audio.a2dp", 42) == -1 &&
              path[0] == '\0' && tmp[0] == '\0',
          "too long");
    CHECK(tb_key_paths(path, sizeof(path), tmp, sizeof(tmp), "", "k", 1) == -1, "no directory");
}

static int read_text(const char* path, char* out, size_t size) {
    FILE* f = fopen(path, "rb");
    size_t n;
    if (!f) return -1;
    n = fread(out, 1, size - 1, f);
    out[n] = '\0';
    fclose(f);
    return (int)n;
}

static void test_write_key(void) {
    char dir[] = "/tmp/thimsy-btaudio-test-XXXXXX";
    char path[256], text[16];
    struct stat st;
    const char* t = getenv("TMPDIR");
    char tdir[256];
    char* made;
    if (t && *t && strlen(t) < sizeof(tdir) - 32) {
        snprintf(tdir, sizeof(tdir), "%s/thimsy-btaudio-test-XXXXXX", t);
        made = mkdtemp(tdir);
    } else {
        made = mkdtemp(dir);
    }
    CHECK(made != NULL, "mkdtemp");
    if (!made) return;
    snprintf(path, sizeof(path), "%s/%s", made, TB_DEFAULT_KEY);
    CHECK(tb_write_key(made, TB_DEFAULT_KEY, "1") == 0, "write");
    CHECK(read_text(path, text, sizeof(text)) == 1 && strcmp(text, "1") == 0, "the value alone, no newline");
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0644, "mode 0644");
    CHECK(tb_write_key(made, TB_DEFAULT_KEY, "") == 0 && stat(path, &st) != 0 && errno == ENOENT,
          "an empty value removes the key");
    CHECK(tb_write_key(made, TB_DEFAULT_KEY, NULL) == 0, "removing a key that is not there");
    CHECK(tb_write_key(made, "a/b", "1") == -EINVAL, "not a key");
    {
        char sub[300];
        snprintf(sub, sizeof(sub), "%s/missing", made);
        CHECK(tb_write_key(sub, TB_DEFAULT_KEY, "1") == -ENOENT, "no directory");
    }
    rmdir(made);
}

int main(void) {
    test_a2dp_elements();
    test_silence();
    test_drift();
    test_keys();
    test_write_key();
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
