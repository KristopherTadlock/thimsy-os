/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The bundle's in-memory form, shared by bundle_io.c and the GL runner.
 */
#ifndef THIMSY_SHADE_BUNDLE_INTERNAL_H
#define THIMSY_SHADE_BUNDLE_INTERNAL_H

#include <stddef.h>

#include "thimsy/shade_core.h"

struct ts_bundle {
    char dir[512];
    ts_manifest manifest;
    char* sources[TS_MAX_PASSES]; /* each pass's file, NUL-terminated */
    char* luts[TS_MAX_LUTS];      /* raw RGBA8, width * height * 4 bytes */
};

/* The whole file (at most max_bytes) with a NUL after it; NULL when it cannot be read. */
char* ts_read_file(const char* path, long max_bytes, size_t* len_out);

#endif /* THIMSY_SHADE_BUNDLE_INTERNAL_H */
