/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The game's display lease: the pure decisions (core/lease.h).
 */
#define _GNU_SOURCE

#include "core/lease.h"

#include <fcntl.h>
#include <limits.h>
#include <string.h>

int tp_lease_parse_fd(const char* value) {
    long n = 0;
    const char* p;
    if (value == NULL || *value == '\0') return -1;
    for (p = value; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') return -1;
        n = n * 10 + (*p - '0');
        if (n > INT_MAX) return -1;
    }
    return (int)n;
}

int tp_lease_wants(const char* path, int flags) {
    if (path == NULL || path[0] != '/') return 0;
#ifdef O_PATH
    if ((flags & O_PATH) == O_PATH) return 0;
#else
    (void)flags;
#endif
    return strcmp(path, TP_LEASE_CARD) == 0;
}
