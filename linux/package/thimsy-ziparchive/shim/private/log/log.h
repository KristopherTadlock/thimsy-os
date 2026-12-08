// SPDX-License-Identifier: MIT
//
// Thimsy's stand-in for liblog's log/log.h, for building AOSP libziparchive outside Android
// (thimsy-ziparchive; docs/linux/DECISIONS.md CU-ARCHIVE-2). Written from liblog's documented
// macros, not copied from it: ALOGV to ALOGE and the fatal forms write one line on stderr
// ("W ziparchive: ..."), warnings and above only; ALOGV compiles to nothing that runs when
// LOG_NDEBUG is set (as NDEBUG sets it); android_errorWriteLog, Android's security event log,
// becomes a warning line. errno is kept across every call. Defined in ../../zipshim.cpp.

#pragma once

#include <stddef.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

// prio: Android's numbers (2 verbose, 3 debug, 4 info, 5 warn, 6 error, 7 fatal).
void thimsy_zipshim_log(int prio, const char* tag, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
int thimsy_zipshim_error_write_log(int tag, const char* sub_tag);

#ifdef __cplusplus
}
#endif

#ifndef LOG_TAG
#define LOG_TAG NULL
#endif

#ifndef LOG_NDEBUG
#ifdef NDEBUG
#define LOG_NDEBUG 1
#else
#define LOG_NDEBUG 0
#endif
#endif

#define THIMSY_ZIPSHIM_ALOG(prio, ...) thimsy_zipshim_log((prio), LOG_TAG, __VA_ARGS__)

#if LOG_NDEBUG
#define ALOGV(...)                                \
    do {                                          \
        if (0) THIMSY_ZIPSHIM_ALOG(2, __VA_ARGS__); \
    } while (0)
#else
#define ALOGV(...) THIMSY_ZIPSHIM_ALOG(2, __VA_ARGS__)
#endif
#define ALOGD(...) THIMSY_ZIPSHIM_ALOG(3, __VA_ARGS__)
#define ALOGI(...) THIMSY_ZIPSHIM_ALOG(4, __VA_ARGS__)
#define ALOGW(...) THIMSY_ZIPSHIM_ALOG(5, __VA_ARGS__)
#define ALOGE(...) THIMSY_ZIPSHIM_ALOG(6, __VA_ARGS__)

#define LOG_ALWAYS_FATAL(...) (THIMSY_ZIPSHIM_ALOG(7, __VA_ARGS__), abort())
#define LOG_ALWAYS_FATAL_IF(cond, ...) \
    ((__builtin_expect((cond) != 0, 0)) ? (THIMSY_ZIPSHIM_ALOG(7, __VA_ARGS__), abort()) : (void)0)
#if LOG_NDEBUG
#define LOG_FATAL_IF(cond, ...) ((void)0)
#define ALOG_ASSERT(cond, ...) ((void)0)
#else
#define LOG_FATAL_IF(cond, ...) LOG_ALWAYS_FATAL_IF(cond, __VA_ARGS__)
#define ALOG_ASSERT(cond, ...) LOG_FATAL_IF(!(cond), __VA_ARGS__)
#endif

#define android_errorWriteLog(tag, subTag) thimsy_zipshim_error_write_log((tag), (subTag))
#define android_errorWriteWithInfoLog(tag, subTag, uid, data, dataLen) \
    thimsy_zipshim_error_write_log((tag), (subTag))
