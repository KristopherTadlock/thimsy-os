// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for libbase's android-base/off64_t.h (thimsy-ziparchive; docs/linux/DECISIONS.md
// CU-ARCHIVE-2). glibc and musl have off64_t (glibc's <sys/types.h> under _GNU_SOURCE, which g++
// defines); only macOS lacks it, where off_t is always 64 bits.

#pragma once

#include <sys/types.h>

#if defined(__APPLE__)
typedef off_t off64_t;
#endif
