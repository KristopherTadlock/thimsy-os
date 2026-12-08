// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for libbase's android-base/macros.h, for building AOSP libziparchive outside
// Android (thimsy-ziparchive; docs/linux/DECISIONS.md CU-ARCHIVE-2). Written from the documented
// behaviour of the macros libziparchive uses, not copied from libbase. Installed with
// libziparchive's public headers, which include it, so it is on Nano's include path too: it only
// defines a macro that nothing else defined first.

#pragma once

#include <errno.h>
#include <stddef.h>
#include <unistd.h>

// Retries an expression while it fails with EINTR (glibc's <unistd.h> has it under _GNU_SOURCE).
#ifndef TEMP_FAILURE_RETRY
#define TEMP_FAILURE_RETRY(exp)                \
    ({                                         \
        __typeof__(exp) _thimsy_rc;            \
        do {                                   \
            _thimsy_rc = (exp);                \
        } while (_thimsy_rc == -1 && errno == EINTR); \
        _thimsy_rc;                            \
    })
#endif

// A class that may not be copied or assigned.
#ifndef DISALLOW_COPY_AND_ASSIGN
#define DISALLOW_COPY_AND_ASSIGN(TypeName) \
    TypeName(const TypeName&) = delete;    \
    void operator=(const TypeName&) = delete
#endif

// A class that may not be made at all (static members only).
#ifndef DISALLOW_IMPLICIT_CONSTRUCTORS
#define DISALLOW_IMPLICIT_CONSTRUCTORS(TypeName) \
    TypeName() = delete;                         \
    DISALLOW_COPY_AND_ASSIGN(TypeName)
#endif

// The number of elements of an array, as a constant expression; a pointer does not compile.
#ifndef arraysize
#ifdef __cplusplus
template <typename T, size_t N>
char (&ThimsyZipshimArraySizeHelper(T (&array)[N]))[N];
#define arraysize(array) (sizeof(ThimsyZipshimArraySizeHelper(array)))
#endif
#endif

#ifndef LIKELY
#define LIKELY(exp) (__builtin_expect((exp) != 0, true))
#endif
#ifndef UNLIKELY
#define UNLIKELY(exp) (__builtin_expect((exp) != 0, false))
#endif
#ifndef WARN_UNUSED
#define WARN_UNUSED __attribute__((warn_unused_result))
#endif
#ifndef ATTRIBUTE_UNUSED
#define ATTRIBUTE_UNUSED __attribute__((__unused__))
#endif
#ifndef FALLTHROUGH_INTENDED
#define FALLTHROUGH_INTENDED [[fallthrough]]  // NOLINT
#endif
