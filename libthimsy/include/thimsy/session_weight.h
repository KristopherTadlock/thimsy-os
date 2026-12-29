// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// How much processor time a session gets against the other sessions. The kernel shares a core between
// sessions (setsid) first, CONFIG_SCHED_AUTOGROUP, and looks at nice and SCHED_IDLE only inside one: a
// program that is niced and has a session of its own still gets a whole session's share. The session's
// own nice value is in /proc/<pid>/autogroup of any process in it.
//
// - A new session starts at nice 0, whatever its parent's had: each setsid needs its own write.
// - Threads of one process are in one session, so a niced thread cannot be told apart this way.
// - The kernel takes one write in 100 ms, over the whole system, from a program without CAP_SYS_ADMIN
//   (EAGAIN for the rest): write it before the rights are dropped.
// - A process in a cgroup with the cpu controller is shared out by that instead; nothing here turns it on.
//
// Inline functions of C's library alone (tools/thimsy-readahead.cpp links nothing else).
#pragma once

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace thimsy {

constexpr const char* kOwnSessionWeight = "/proc/self/autogroup";
constexpr int kLeastSessionNice = 19;   // a weight of 15 against the usual 1024

// Writes nice (a number as text) into path, an autogroup file. For between fork and exec too: open, write
// and close only. False when there is no such file, and when the kernel refused.
inline bool writeSessionNice(const char* path, const char* nice) {
    const int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const size_t length = strlen(nice);
    const bool ok = write(fd, nice, length) == static_cast<ssize_t>(length);
    close(fd);
    return ok;
}

// The same for the session of the process pid ("self" or a number). root is put before /proc (the tests').
inline bool setSessionNice(const char* root, const char* pid, int nice) {
    char path[4096], text[16];
    const int n = snprintf(path, sizeof path, "%s/proc/%s/autogroup", root, pid);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof path) return false;
    snprintf(text, sizeof text, "%d", nice);
    return writeSessionNice(path, text);
}

}  // namespace thimsy
