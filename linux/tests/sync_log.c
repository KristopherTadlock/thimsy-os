// SPDX-License-Identifier: MIT
//
// For LD_PRELOAD (rust_programs.py): notes each sync that a program makes in THIMSY_FAKE_LOG, as the fake tools of
// test_rcs.py note their calls ("fsync<TAB><TAB>PATH"). With THIMSY_FAKE_FAIL=fsync those of one file or folder fail.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void note(const char *tool, const char *path) {
    const char *log = getenv("THIMSY_FAKE_LOG");
    const int fd = log ? open(log, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644) : -1;
    if (fd < 0) return;
    char line[4300];
    const int n = snprintf(line, sizeof line, path ? "%s\t\t%s\n" : "%s\t\n", tool, path);
    if (write(fd, line, (size_t)n) != n) abort();
    close(fd);
}

static int one(int fd) {
    char link[64], path[4096] = "";
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    if (readlink(link, path, sizeof path - 1) < 0) return -1;
    note("fsync", path);
    const char *fail = getenv("THIMSY_FAKE_FAIL");
    if (!fail || !strstr(fail, "fsync")) return 0;
    errno = EIO;
    return -1;
}

int fsync(int fd) { return one(fd); }
int fdatasync(int fd) { return one(fd); }

int syncfs(int fd) {
    (void)fd;
    note("sync", NULL);
    return 0;
}

void sync(void) { note("sync", NULL); }
