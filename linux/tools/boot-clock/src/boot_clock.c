/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * boot-clock: prints the ARM counter and the kernel's clock, read at the same moment.
 *
 * U-Boot stamps its stages with the counter, which runs from the loader's first part on; the
 * kernel's log, the scripts and Nano count from a zero the kernel sets later. The difference of the
 * two is what tools/boot_times.py needs to put all of them into one table. S00devlog runs it once
 * per start (development images only). Both clocks run on, so when it runs does not matter, as long
 * as the device has not slept.
 */
#include <stdio.h>
#include <time.h>

#include "boot_clock.h"

#if defined(__aarch64__)
static uint64_t counter(void) {
    uint64_t v;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0\n\tisb" : "=r"(v)::"memory");
    return v;
}
static uint64_t frequency(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v;
}
#else
/* No ARM counter here: main says so and prints nothing. */
static uint64_t counter(void) { return 0; }
static uint64_t frequency(void) { return 0; }
#endif

int main(void) {
    struct bc_reading r[8];
    const int n = (int)(sizeof r / sizeof r[0]);
    for (int i = 0; i < n; i++) {
        struct timespec ts;
        r[i].before = counter();
        if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) {
            perror("boot-clock: CLOCK_BOOTTIME");
            return 1;
        }
        r[i].after = counter();
        r[i].boottime_ns = (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
    }
    int best = bc_best(r, n);
    char text[128];
    if (best < 0 || bc_format(text, sizeof text, &r[best], frequency()) < 0) {
        fputs("boot-clock: no ARM counter on this machine\n", stderr);
        return 1;
    }
    return fputs(text, stdout) < 0 || fflush(stdout) != 0;
}
