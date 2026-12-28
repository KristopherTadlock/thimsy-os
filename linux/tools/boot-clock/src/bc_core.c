/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#include "boot_clock.h"

#include <inttypes.h>
#include <stdio.h>

int bc_best(const struct bc_reading* r, int n) {
    int best = -1;
    for (int i = 0; i < n; i++) {
        if (r[i].after < r[i].before) continue;
        if (best < 0 || r[i].after - r[i].before < r[best].after - r[best].before) best = i;
    }
    return best;
}

int bc_format(char* out, size_t size, const struct bc_reading* r, uint64_t frequency) {
    if (frequency == 0) return -1;
    uint64_t counter = r->before + (r->after - r->before) / 2;
    int len = snprintf(out, size, "counter=%" PRIu64 "\nfrequency=%" PRIu64 "\nboottime_ns=%" PRIu64 "\n", counter,
                       frequency, r->boottime_ns);
    return len < 0 || (size_t)len >= size ? -1 : len;
}
