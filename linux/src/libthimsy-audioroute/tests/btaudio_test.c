/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * thimsy-btaudio's core tests (make check): which controls mean a connected sink and which one is
 * new, where the sound goes when a sink comes, fails or stalls, silence, the clock keeping, and the
 * store key it writes (into a temporary directory). No alsa-lib. With THIMSY_BTAUDIO, the program
 * itself too: its start over a key a killed one left, and its end.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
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

static void test_sinks(void) {
    tb_sinks none, one, two;
    memset(&none, 0, sizeof(none));
    memset(&one, 0, sizeof(one));
    memset(&two, 0, sizeof(two));
    tb_sinks_add(&one, "WH-1000XM4 A2DP Playback Volume", 0);
    tb_sinks_add(&one, "WH-1000XM4 A2DP Playback Switch", 0);
    tb_sinks_add(&one, "WH-1000XM4 | Battery Playback Volume", 0);
    CHECK(one.count == 1, "a device's volume and switch are one sink, its battery is none: %d", one.count);
    CHECK(tb_sinks_fresh(&none, &one), "the first sink is new");
    CHECK(!tb_sinks_fresh(&one, &one) && !tb_sinks_changed(&one, &one), "a volume change: the same sink");
    two = one;
    tb_sinks_add(&two, "Buds A2DP Playback Volume", 0);
    CHECK(two.count == 2 && tb_sinks_fresh(&one, &two), "a second pair is new though one was there");
    CHECK(tb_sinks_changed(&one, &two), "a second pair takes the sound");
    CHECK(!tb_sinks_fresh(&two, &one), "one of two leaving brings no new one");
    CHECK(tb_sinks_changed(&two, &one), "one of two leaving: the other has the sound, and its volume is set");
    /* Two pairs of the same model: bluez-alsa numbers the second one's controls. */
    two = one;
    tb_sinks_add(&two, "WH-1000XM4 A2DP Playback Volume", 1);
    CHECK(two.count == 2 && tb_sinks_fresh(&one, &two), "a second pair of the same model");
    CHECK(tb_sinks_changed(&two, &one), "one of two of the same model leaving");
    /* One pair replaced by another between two looks: still one sink, but a new one. */
    memset(&two, 0, sizeof(two));
    tb_sinks_add(&two, "Buds A2DP Playback Volume", 0);
    CHECK(tb_sinks_fresh(&one, &two) && tb_sinks_changed(&one, &two), "a replacement");
    /* A device with A2DP in its own name. */
    memset(&two, 0, sizeof(two));
    tb_sinks_add(&two, "My A2DP box A2DP Playback Volume", 0);
    tb_sinks_add(&two, "My A2DP car A2DP Playback Volume", 0);
    CHECK(two.count == 2, "the name ends at the last A2DP: %d", two.count);
}

/* A sink connects and opens: the sound goes there at once, and back when it goes. */
static void test_link_connect(void) {
    tb_link l;
    tb_link_init(&l);
    CHECK(!tb_link_open_due(&l, 1000) && !tb_link_route(&l, 1000), "no sink: nothing to open");
    tb_link_connected(&l, 1000);
    CHECK(tb_link_open_due(&l, 1000) && !tb_link_route(&l, 1000), "connected, not open yet");
    tb_link_opened(&l, 1100);
    CHECK(tb_link_route(&l, 1100) == 1, "open: the sound goes to it at once");
    CHECK(!tb_link_open_due(&l, 9000), "nothing more to open");
    CHECK(tb_link_route(&l, 90000) == 1, "closed for silence it is still up: the key stays");
    tb_link_gone(&l);
    CHECK(tb_link_route(&l, 90001) == 0 && !tb_link_open_due(&l, 99999), "the sink went");
}

/* A sink that does not open at first (the link is still being made): soon again, then every 2 s. */
static void test_link_first_open_fails(void) {
    tb_link l;
    tb_link_init(&l);
    tb_link_connected(&l, 1000);
    tb_link_failed(&l, 1000);
    CHECK(l.retry_at == 1000 + TB_REOPEN_MS, "again soon");
    CHECK(!tb_link_open_due(&l, l.retry_at - 1) && tb_link_open_due(&l, l.retry_at), "on the timer");
    CHECK(tb_link_route(&l, 1100) == 0, "never open: no key");
    tb_link_failed(&l, 1000 + TB_LOST_MS);
    CHECK(l.retry_at == 1000 + TB_LOST_MS + TB_RETRY_MS, "then every 2 s, with sound or without");
}

/* The sink fails while a game plays. */
static void test_link_fails_while_playing(void) {
    const long long t = 50000;
    tb_link l;
    tb_link_init(&l);
    tb_link_connected(&l, 1000);
    tb_link_opened(&l, 1000);
    CHECK(tb_link_route(&l, 1000) == 1, "playing");
    /* A gap: it opens again in time, and nothing moves. */
    tb_link_failed(&l, t);
    CHECK(tb_link_route(&l, t) == 1, "a failure alone moves nothing");
    tb_link_opened(&l, t + 300);
    CHECK(tb_link_route(&l, t + 300) == 1 && l.failing_since == t, "open again, not trusted yet");
    CHECK(tb_link_route(&l, t + 300 + TB_SETTLE_MS) == 1 && l.failing_since == -1, "it works again");
    /* It stays broken: the wired card gets the sound. */
    tb_link_failed(&l, 2 * t);
    CHECK(tb_link_route(&l, 2 * t + TB_LOST_MS - 1) == 1, "not before the time is over");
    CHECK(tb_link_route(&l, 2 * t + TB_LOST_MS) == 0, "the wired card plays");
    CHECK(l.connected, "and the sink is still tried");
    /* It opens, but must take sound for a while first. */
    tb_link_opened(&l, 2 * t + 10000);
    CHECK(tb_link_route(&l, 2 * t + 10000) == 0, "open alone does not take the sound back");
    CHECK(tb_link_route(&l, 2 * t + 10000 + TB_SETTLE_MS) == 1, "working, it does");
}

/* A sink that opens each time and fails at its first write: the sound must not go back and forth. */
static void test_link_opens_and_fails(void) {
    long long now = 1000;
    int i, on = 0;
    tb_link l;
    tb_link_init(&l);
    tb_link_connected(&l, now);
    tb_link_opened(&l, now);
    tb_link_route(&l, now);
    for (i = 0; i < 40; i++) {
        tb_link_failed(&l, now + 100);
        if (now + 100 - 1100 >= TB_LOST_MS && tb_link_route(&l, now + 100)) on++;
        now = l.retry_at;
        tb_link_opened(&l, now);
        if (now - 1100 >= TB_LOST_MS && tb_link_route(&l, now)) on++;
    }
    CHECK(on == 0, "it stays on the wired card: %d", on);
}

/* Out of range: the sink stays open and takes nothing until the link is given up, or comes back. */
static void test_link_stalls(void) {
    long long now;
    tb_link l;
    tb_link_init(&l);
    tb_link_connected(&l, 1000);
    tb_link_opened(&l, 1000);
    tb_link_route(&l, 1000);
    tb_link_stalled(&l, 20000);
    CHECK(tb_link_route(&l, 20000) == 1, "one stall moves nothing");
    for (now = 21020; now < 30000; now += 1020) {
        tb_link_stalled(&l, now);
        CHECK(tb_link_route(&l, now) == (now - 20000 < TB_LOST_MS), "at %lld", now);
    }
    CHECK(l.up && !tb_link_open_due(&l, now), "the sink stays open: nothing to open again");
    CHECK(tb_link_route(&l, l.up_since + TB_SETTLE_MS) == 1, "back in range");
}

/* Another pair connects while the first one plays, or while the first one is in trouble. */
static void test_link_second_sink(void) {
    tb_link l;
    tb_link_init(&l);
    tb_link_connected(&l, 1000);
    tb_link_opened(&l, 1000);
    tb_link_route(&l, 1000);
    tb_link_connected(&l, 5000);
    CHECK(tb_link_open_due(&l, 5000) && tb_link_route(&l, 5000) == 1, "opened again, the key stays");
    tb_link_failed(&l, 5000);
    CHECK(tb_link_route(&l, 5000 + TB_LOST_MS) == 0, "the new one does not open: the wired card");
    tb_link_connected(&l, 20000);
    tb_link_opened(&l, 20100);
    CHECK(tb_link_route(&l, 20100) == 1, "a new one starts afresh");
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
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0660, "mode 0660");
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

/* Review fix (round 2) for #58. thimsy-btaudio is root's and the run dir is group nano's: a link
 * nano put under the temporary name (which says the writer's id) is removed, never written through. */
static void test_write_key_does_not_follow_a_planted_link(void) {
    char dir[] = "/tmp/thimsy-btaudio-test-XXXXXX";
    char path[256], tmp[256], victim[256], absent[256], text[16];
    struct stat st;
    char* made = mkdtemp(dir);
    FILE* f;
    CHECK(made != NULL, "mkdtemp");
    if (!made) return;
    CHECK(tb_key_paths(path, sizeof(path), tmp, sizeof(tmp), made, TB_DEFAULT_KEY, (long)getpid()) == 0, "paths");
    snprintf(victim, sizeof(victim), "%s/victim", made);
    snprintf(absent, sizeof(absent), "%s/absent", made);
    f = fopen(victim, "wb");
    CHECK(f != NULL, "the other file");
    if (f) {
        fputs("keep", f);
        fclose(f);
    }
    /* A link to a file that is there: it kept its text, and the key is a file of its own. */
    CHECK(symlink(victim, tmp) == 0, "plant a link");
    CHECK(tb_write_key(made, TB_DEFAULT_KEY, "1") == 0, "write over a planted link");
    CHECK(read_text(victim, text, sizeof(text)) == 4 && strcmp(text, "keep") == 0, "the link's file is as it was: '%s'", text);
    CHECK(lstat(path, &st) == 0 && S_ISREG(st.st_mode), "the key is a regular file, not the link");
    CHECK(read_text(path, text, sizeof(text)) == 1 && strcmp(text, "1") == 0, "the key's value");
    CHECK(lstat(tmp, &st) != 0 && errno == ENOENT, "no temporary name left");
    /* A link to a file that is not there: it is not made. */
    CHECK(symlink(absent, tmp) == 0, "plant a dangling link");
    CHECK(tb_write_key(made, TB_DEFAULT_KEY, "0") == 0, "write over a dangling link");
    CHECK(lstat(absent, &st) != 0 && errno == ENOENT, "the link's file was not made");
    CHECK(read_text(path, text, sizeof(text)) == 1 && strcmp(text, "0") == 0, "the key's new value");
    unlink(path);
    unlink(victim);
    rmdir(made);
}

/* The program with no bluealsa on this machine: a key a killed forwarder left is removed at the start
 * (the session would believe it), and SIGTERM ends it cleanly at once. */
static void test_program(const char* program) {
    char dir[] = "/tmp/thimsy-btaudio-run-XXXXXX";
    char path[256];
    struct stat st;
    char* made = mkdtemp(dir);
    pid_t pid, got = 0;
    int i, status = 0;
    CHECK(made != NULL, "mkdtemp");
    if (!made) return;
    snprintf(path, sizeof(path), "%s/%s", made, TB_DEFAULT_KEY);
    CHECK(tb_write_key(made, TB_DEFAULT_KEY, "1") == 0, "the key left");
    pid = fork();
    if (pid == 0) {
        execl(program, program, "--run-dir", made, "--ctl", "thimsy_no_such_ctl", (char*)NULL);
        _exit(127);
    }
    CHECK(pid > 0, "fork");
    if (pid > 0) {
        for (i = 0; i < 500 && stat(path, &st) == 0; i++) usleep(20000);
        CHECK(stat(path, &st) != 0 && errno == ENOENT, "the key left is removed");
        kill(pid, SIGTERM);
        for (i = 0; i < 500 && (got = waitpid(pid, &status, WNOHANG)) == 0; i++) usleep(20000);
        CHECK(got == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0, "SIGTERM: exit 0 (status %d)",
              status);
        if (got == 0) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
        }
    }
    unlink(path);
    rmdir(made);
}

int main(void) {
    const char* program = getenv("THIMSY_BTAUDIO");
    test_a2dp_elements();
    test_sinks();
    test_link_connect();
    test_link_first_open_fails();
    test_link_fails_while_playing();
    test_link_opens_and_fails();
    test_link_stalls();
    test_link_second_sink();
    test_silence();
    test_drift();
    test_keys();
    test_write_key();
    test_write_key_does_not_follow_a_planted_link();
    if (program && *program) {
        test_program(program);
    } else {
        fprintf(stderr, "btaudio_test: no THIMSY_BTAUDIO: the program itself is not run\n");
    }
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
