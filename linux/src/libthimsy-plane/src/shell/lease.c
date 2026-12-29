/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The game's display lease (DUAL-1; core/lease.h): open() and its relatives give a copy of the lease
 * for the card it was made on, and are the real functions for everything else. They are reached only
 * where the hook comes before libc in the search order: preloaded, or linked ahead of libc (RetroArch's
 * patch 0001). Thimsy's SDL links it behind libc, so SDL and RetroArch ask thimsy_plane_open_card
 * (thimsy/plane.h) by name before their own open (DUAL-1b1, docs/linux/DECISIONS.md CU-DUAL-8).
 *
 * Every other path costs one compare of its first bytes and the real call. The real functions are
 * resolved with the rest (real.c); before that, or where one is missing, the openat system call
 * stands in, which is what libc's open is on Linux.
 */
#undef _FORTIFY_SOURCE /* the interposers define open itself, which fortify makes an inline wrapper */
#undef _FILE_OFFSET_BITS /* open must stay open (not open64) on 32-bit, where these redirect it */
#undef _TIME_BITS
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "core/lease.h"
#include "shell/hook.h"

#ifndef O_TMPFILE
#define O_TMPFILE 0
#endif
#ifndef O_LARGEFILE
#define O_LARGEFILE 0
#endif

/* A copy of the lease, or -1 when there is none to give (not the card, no lease, or the lease's
 * descriptor is not open: the game then opens the card itself, as on one screen). */
static int lease_copy(const char* path, int flags) {
    int fd;
    if (!tp_lease_wants(path, flags)) return -1;
    fd = tp_lease_parse_fd(getenv(TP_LEASE_ENV));
    if (fd < 0) return -1;
    tp_retarget_reopen(fd);
    return fcntl(fd, (flags & O_CLOEXEC) ? F_DUPFD_CLOEXEC : F_DUPFD, 0);
}

static mode_t mode_arg(int flags, va_list ap) {
    if ((flags & O_CREAT) || (O_TMPFILE != 0 && (flags & O_TMPFILE) == O_TMPFILE)) return (mode_t)va_arg(ap, int);
    return 0;
}

static int sys_openat(int dirfd, const char* path, int flags, mode_t mode) {
    return (int)syscall(SYS_openat, dirfd, path, flags, mode);
}

TP_EXPORT int thimsy_plane_open_card(const char* path, int flags) {
    int fd = lease_copy(path, flags);
    if (fd < 0) errno = ENOENT;
    return fd;
}

TP_EXPORT int open(const char* path, int flags, ...) {
    va_list ap;
    mode_t mode;
    int fd = lease_copy(path, flags);
    if (fd >= 0) return fd;
    va_start(ap, flags);
    mode = mode_arg(flags, ap);
    va_end(ap);
    tp_real_resolve();
    return tp_real.open ? tp_real.open(path, flags, mode) : sys_openat(AT_FDCWD, path, flags, mode);
}

TP_EXPORT int open64(const char* path, int flags, ...) {
    va_list ap;
    mode_t mode;
    int fd = lease_copy(path, flags);
    if (fd >= 0) return fd;
    va_start(ap, flags);
    mode = mode_arg(flags, ap);
    va_end(ap);
    tp_real_resolve();
    return tp_real.open64 ? tp_real.open64(path, flags, mode) : sys_openat(AT_FDCWD, path, flags | O_LARGEFILE, mode);
}

TP_EXPORT int openat(int dirfd, const char* path, int flags, ...) {
    va_list ap;
    mode_t mode;
    int fd = lease_copy(path, flags);
    if (fd >= 0) return fd;
    va_start(ap, flags);
    mode = mode_arg(flags, ap);
    va_end(ap);
    tp_real_resolve();
    return tp_real.openat ? tp_real.openat(dirfd, path, flags, mode) : sys_openat(dirfd, path, flags, mode);
}

TP_EXPORT int openat64(int dirfd, const char* path, int flags, ...) {
    va_list ap;
    mode_t mode;
    int fd = lease_copy(path, flags);
    if (fd >= 0) return fd;
    va_start(ap, flags);
    mode = mode_arg(flags, ap);
    va_end(ap);
    tp_real_resolve();
    return tp_real.openat64 ? tp_real.openat64(dirfd, path, flags, mode)
                            : sys_openat(dirfd, path, flags | O_LARGEFILE, mode);
}

/* The fortified callers' entries (_FORTIFY_SOURCE turns an open without O_CREAT into these). */
TP_EXPORT int __open_2(const char* path, int flags);
TP_EXPORT int __open_2(const char* path, int flags) {
    int fd = lease_copy(path, flags);
    if (fd >= 0) return fd;
    tp_real_resolve();
    return tp_real.open_2 ? tp_real.open_2(path, flags) : sys_openat(AT_FDCWD, path, flags, 0);
}

TP_EXPORT int __open64_2(const char* path, int flags);
TP_EXPORT int __open64_2(const char* path, int flags) {
    int fd = lease_copy(path, flags);
    if (fd >= 0) return fd;
    tp_real_resolve();
    return tp_real.open64_2 ? tp_real.open64_2(path, flags) : sys_openat(AT_FDCWD, path, flags | O_LARGEFILE, 0);
}
