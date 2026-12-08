/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The bundle's in-memory form, shared by bundle_io.c and the GL runner.
 */
#ifndef THIMSY_SHADE_BUNDLE_INTERNAL_H
#define THIMSY_SHADE_BUNDLE_INTERNAL_H

#include <stddef.h>

#include "thimsy/shade_core.h"

/* The source slots per pass (nano/shade/gl/ShadeGlRunner.h's SGR_SOURCE_SLOTS): es100 (and format
 * 1's one file), es300, es310. */
#define TS_SOURCE_SLOTS 3

struct ts_bundle {
    char dir[512];
    ts_manifest manifest;
    /* Each pass's text per slot (pass * TS_SOURCE_SLOTS + slot), NUL-terminated; NULL where the
     * bundle has no such variant. Format 2 loads every GLSL ES variant its pass line lists (each is
     * small), so the runner picks by the context it meets (slang-global-shaders.md 4.7). */
    char* sources[TS_MAX_PASSES * TS_SOURCE_SLOTS];
    unsigned char* luts[TS_MAX_LUTS]; /* raw RGBA8, width * height * 4 bytes */
};

/* The whole file (at most max_bytes) with a NUL after it; NULL when it cannot be read. */
char* ts_read_file(const char* path, long max_bytes, size_t* len_out);

#endif /* THIMSY_SHADE_BUNDLE_INTERNAL_H */
