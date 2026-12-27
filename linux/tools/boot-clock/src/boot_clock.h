/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * boot-clock's core: which reading to keep, and the text of it. No hardware.
 */
#ifndef THIMSY_BOOT_CLOCK_H
#define THIMSY_BOOT_CLOCK_H

#include <stddef.h>
#include <stdint.h>

/* The counter read before and after CLOCK_BOOTTIME. */
struct bc_reading {
    uint64_t before;
    uint64_t after;
    uint64_t boottime_ns;
};

/* The reading whose two counter values are closest: the one nothing interrupted. -1 when none is
 * usable (the counter must not go back). */
int bc_best(const struct bc_reading* r, int n);

/* "counter=...\nfrequency=...\nboottime_ns=...\n" for tools/boot_times.py; the counter value is the
 * middle of the two. The length, or -1 when it does not fit or the frequency is 0. */
int bc_format(char* out, size_t size, const struct bc_reading* r, uint64_t frequency);

#endif
