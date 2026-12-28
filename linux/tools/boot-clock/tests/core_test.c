/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * boot-clock's core tests (make check): the reading that is kept and the text of it.
 */
#include <stdio.h>
#include <string.h>

#include "boot_clock.h"

static int s_tests, s_failed;

#define CHECK(cond)                                                         \
    do {                                                                    \
        s_tests++;                                                          \
        if (!(cond)) {                                                      \
            s_failed++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static void test_best(void) {
    /* The second was interrupted, the third is the closest, the fourth ties with it. */
    const struct bc_reading r[] = {{100, 110, 1}, {200, 900, 2}, {1000, 1004, 3}, {1100, 1104, 4}};
    CHECK(bc_best(r, 4) == 2);
    CHECK(bc_best(r, 1) == 0);
    CHECK(bc_best(r, 0) == -1);
    /* A counter that goes back is no reading. */
    const struct bc_reading back[] = {{100, 90, 1}, {100, 5000, 2}};
    CHECK(bc_best(back, 1) == -1);
    CHECK(bc_best(back, 2) == 1);
}

static void test_format(void) {
    char out[128];
    const struct bc_reading r = {48000000, 48000010, 1500000000};
    int len = bc_format(out, sizeof out, &r, 24000000);
    CHECK(strcmp(out, "counter=48000005\nfrequency=24000000\nboottime_ns=1500000000\n") == 0);
    CHECK(len == (int)strlen(out));
    CHECK(bc_format(out, sizeof out, &r, 0) == -1);
    CHECK(bc_format(out, 20, &r, 24000000) == -1);
    /* Values over 32 bits, and a middle that would overflow as a sum. */
    const struct bc_reading big = {UINT64_MAX - 3, UINT64_MAX - 1, 5000000000000};
    CHECK(bc_format(out, sizeof out, &big, 24000000) > 0);
    CHECK(strncmp(out, "counter=18446744073709551613\n", 29) == 0);
    CHECK(strstr(out, "boottime_ns=5000000000000\n") != NULL);
}

int main(void) {
    test_best();
    test_format();
    printf("boot-clock: %d checks, %d failed\n", s_tests, s_failed);
    return s_failed != 0;
}
