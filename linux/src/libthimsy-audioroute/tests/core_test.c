/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-audioroute's core tests (make check): the key's card, the slave's name, the mirrored
 * hardware pointer, the boundary, the poll's events, the restart level, the rate limit and the retries.
 * No alsa-lib.
 */
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>

#include "route_core.h"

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

static int parse(const char* s) { return tr_card_parse(s, strlen(s)); }

static void test_card_parse(void) {
    CHECK(parse("0") == 0, "0");
    CHECK(parse("1") == 1, "1");
    CHECK(parse("7") == TR_CARD_MAX, "7");
    /* The store keeps the value without a newline; a hand-written file may have one. */
    CHECK(parse("1\n") == 1 && parse(" 0 \r\n") == 0, "blanks around it");
    CHECK(parse("") == -1, "unset");
    CHECK(parse("8") == -1 && parse("10") == -1, "past card 7: 20-route.conf has no dmix key for it");
    CHECK(parse("-1") == -1 && parse("hdmisound") == -1 && parse("1 2") == -1, "not a card index");
    CHECK(tr_card_parse(NULL, 0) == -1, "null");
    CHECK(tr_card_parse("12", 1) == 1, "only len bytes count");
}

static void test_slave_name(void) {
    char out[32];
    CHECK(tr_slave_name(out, sizeof(out), TR_DEFAULT_PREFIX, 1) == 0 && strcmp(out, "thimsy_card:CARD=1") == 0,
          "the per-card dmix: '%s'", out);
    CHECK(tr_slave_name(out, sizeof(out), "hw:", 0) == 0 && strcmp(out, "hw:0") == 0, "another prefix");
    CHECK(tr_slave_name(out, 8, TR_DEFAULT_PREFIX, 1) == -1 && out[0] == '\0', "too long");
    CHECK(tr_slave_name(out, sizeof(out), TR_DEFAULT_PREFIX, -1) == -1, "no card");
}

static void test_queued(void) {
    CHECK(tr_queued(2048, 2048) == 0, "empty");
    CHECK(tr_queued(2048, 512) == 1536, "three periods queued");
    CHECK(tr_queued(2048, 0) == 2048, "full");
    CHECK(tr_queued(2048, 4096) == 0, "more room than the buffer (after an underrun)");
    CHECK(tr_queued(2048, -32) == 0, "an error");
}

static void test_hw_pointer(void) {
    const unsigned long buffer = 2048;
    const unsigned long boundary = tr_boundary(buffer);
    /* Nothing written: the pointer is the application's. */
    CHECK(tr_hw_pointer(0, 0, buffer, boundary) == 0, "start");
    /* Written 1536, all still queued: the hardware has played nothing. */
    CHECK(tr_hw_pointer(1536, 1536, buffer, boundary) == 0, "queued");
    /* Written 5000 frames, 1000 queued: 4000 played. */
    CHECK(tr_hw_pointer(5000, 1000, buffer, boundary) == 4000, "played");
    /* The slave holds more than the plugin's buffer: only the buffer counts. */
    CHECK(tr_hw_pointer(5000, 3000, buffer, boundary) == 5000 - buffer, "clamped to the buffer");
    /* Near the boundary the pointer wraps with the application's. */
    CHECK(tr_hw_pointer(100, 300, buffer, boundary) == boundary - 200, "wraps at the boundary");
    /* Reported against the buffer (an alsa-lib without SND_PCM_IOPLUG_FLAG_BOUNDARY_WA). */
    CHECK(tr_hw_pointer(5000, 1000, buffer, buffer) == 4000 % buffer, "buffer wrap");
    CHECK(tr_hw_pointer(2049, 2, buffer, buffer) == 2047, "buffer wrap, below the application's");
    /* A card change: the new slave holds nothing, so the pointer jumps to the application's; the
     * step is at most one buffer, which ioplug's delta takes. */
    {
        unsigned long before = tr_hw_pointer(9000, 2048, buffer, boundary);
        unsigned long after = tr_hw_pointer(9000, 0, buffer, boundary);
        CHECK(after - before == buffer, "a switch moves the pointer by what the old slave held");
    }
    CHECK(tr_hw_pointer(5, 0, buffer, 0) == 0, "no wrap");
}

static void test_boundary(void) {
    unsigned long b = tr_boundary(2048);
    CHECK(b % 2048 == 0, "a multiple of the buffer");
    CHECK(b * 2 > (unsigned long)LONG_MAX - 2048 && b <= (unsigned long)LONG_MAX - 2048, "the largest doubling");
    CHECK(tr_boundary(0) == 0, "no buffer");
}

/* Found with the RG ARC-D's silent start: a waiting stream ended with an I/O error at the slave's
 * first underrun. */
static void test_poll_events(void) {
    CHECK(tr_poll_events(POLLOUT, 0) == POLLOUT, "a period was played");
    CHECK(tr_poll_events(0, 0) == 0, "nothing yet");
    CHECK(tr_poll_events(POLLERR, 1) == POLLOUT, "the slave underran: write again");
    CHECK(tr_poll_events(POLLOUT | POLLERR, 1) == POLLOUT, "underran with room: no error left");
    CHECK(tr_poll_events(POLLNVAL, 1) == POLLOUT && tr_poll_events(POLLERR | POLLHUP, 1) == POLLOUT,
          "the slave is gone: the next write replaces it");
    CHECK(tr_poll_events(POLLERR, 0) == POLLERR, "an error of a slave that plays is an error");
    CHECK(tr_poll_events(0, 1) == 0, "nothing to tell yet");
}

static void test_restart_level(void) {
    unsigned long avail_min;
    CHECK(tr_restart_level(1024, 512, 2048) == 1024, "RetroArch: half its buffer");
    CHECK(tr_restart_level(2048, 512, 2048) == 1024, "snd_pcm_set_params asks for a full buffer: half");
    CHECK(tr_restart_level(1UL << 62, 512, 2048) == 1024, "a program that starts by itself");
    CHECK(tr_restart_level(1, 512, 2048) == 1, "start on the first frame");
    CHECK(tr_restart_level(0, 512, 2048) == 1, "no threshold");
    CHECK(tr_restart_level(1024, 1536, 2048) == 512, "waits for three periods of room");
    CHECK(tr_restart_level(1024, 2048, 2048) == 1 && tr_restart_level(1024, 9999, 2048) == 1, "waits for an empty buffer");
    CHECK(tr_restart_level(0, 0, 0) == 1, "no buffer");
    /* One frame below the level there is still the room a waiting program asked for. */
    for (avail_min = 1; avail_min < 2048; avail_min++) {
        if (2048 - (tr_restart_level(2048, avail_min, 2048) - 1) < avail_min) break;
    }
    CHECK(avail_min == 2048, "no wait on a stopped slave (avail_min %lu)", avail_min);
}

static void test_due(void) {
    long long next = 0;
    CHECK(tr_due(1000, &next, TR_CHECK_MS) && next == 1000 + TR_CHECK_MS, "first look");
    CHECK(!tr_due(1050, &next, TR_CHECK_MS), "within the interval");
    CHECK(tr_due(1100, &next, TR_CHECK_MS) && next == 1200, "due again");
}

static void test_retry(void) {
    static const long long after[] = {1000, 2000, 4000, 8000, 16000};
    tr_retry t = {0, 0, 0};
    long long now = 5000;
    size_t i;
    CHECK(!tr_retry_due(&t, now) && tr_retry_may(&t, 0, now), "nothing failed");
    for (i = 0; i < sizeof(after) / sizeof(after[0]); i++) {
        tr_retry_failed(&t, 1, now);
        CHECK(!tr_retry_due(&t, now + after[i] - 1) && !tr_retry_may(&t, 1, now + after[i] - 1), "wait %zu", i);
        CHECK(tr_retry_may(&t, 2, now), "another card is tried at once (%zu)", i);
        now += after[i];
        CHECK(tr_retry_due(&t, now) && tr_retry_may(&t, 1, now), "tried again (%zu)", i);
    }
    /* A card that never opens is not tried for ever, however often the application prepares. */
    tr_retry_failed(&t, 1, now);
    CHECK(!tr_retry_due(&t, now + 3600000) && !tr_retry_may(&t, 1, now + 3600000), "given up");
    tr_retry_failed(&t, 1, now);
    CHECK(!tr_retry_due(&t, now + 3600000), "still given up");
    tr_retry_failed(&t, 2, now);
    CHECK(tr_retry_due(&t, now + 1000), "another card starts from 1 s");
}

int main(void) {
    test_card_parse();
    test_slave_name();
    test_queued();
    test_hw_pointer();
    test_boundary();
    test_poll_events();
    test_restart_level();
    test_due();
    test_retry();
    printf("%d tests, %d failed\n", s_tests, s_failed);
    return s_failed ? 1 : 0;
}
