/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#define _GNU_SOURCE

#include "btaudio_core.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int tb_is_a2dp_element(const char* name) { return name != NULL && strstr(name, "A2DP") != NULL; }

int tb_is_silent(const int16_t* samples, size_t count) {
    size_t i;
    if (!samples) return 1;
    for (i = 0; i < count; i++) {
        if (samples[i] != 0) return 0;
    }
    return 1;
}

int tb_drift(long capture_avail, long capture_period, long sink_queued, long sink_buffer) {
    if (capture_period > 0 && capture_avail > 2 * capture_period) return -1;
    if (sink_buffer > 0 && sink_queued >= 0 && sink_queued < sink_buffer / 4) return 1;
    return 0;
}

int tb_valid_key(const char* key) {
    size_t n;
    if (!key) return 0;
    n = strlen(key);
    if (n == 0 || n >= 128 || key[0] == '.') return 0;
    return strchr(key, '/') == NULL;
}

int tb_key_paths(char* path, size_t path_size, char* tmp, size_t tmp_size, const char* dir, const char* key,
                 long pid) {
    int n;
    if (!path || !tmp || path_size == 0 || tmp_size == 0) return -1;
    path[0] = '\0';
    tmp[0] = '\0';
    if (!dir || !*dir || !tb_valid_key(key)) return -1;
    n = snprintf(path, path_size, "%s/%s", dir, key);
    if (n < 0 || (size_t)n >= path_size) {
        path[0] = '\0';
        return -1;
    }
    n = snprintf(tmp, tmp_size, "%s/.%s.tmp.%ld", dir, key, pid);
    if (n < 0 || (size_t)n >= tmp_size) {
        path[0] = '\0';
        tmp[0] = '\0';
        return -1;
    }
    return 0;
}

int tb_write_key(const char* dir, const char* key, const char* value) {
    char path[512], tmp[512];
    size_t len, done = 0;
    int fd;
    if (tb_key_paths(path, sizeof(path), tmp, sizeof(tmp), dir, key, (long)getpid()) < 0) return -EINVAL;
    if (!value || !*value) {
        if (unlink(path) < 0 && errno != ENOENT) return -errno;
        return 0;
    }
    len = strlen(value);
    /* The run dir is root:nano 2770 and this runs as root: nano can put a link under the temporary
     * name, which says this process's id. So a name left there is removed, and the file is made new
     * and never opened through a link (as libthimsy's writeFileAtomic makes its own): O_EXCL fails
     * with EEXIST when the name was put back meanwhile, and the key is then not written. */
    if (unlink(tmp) < 0 && errno != ENOENT) return -errno;
    fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0660);
    if (fd < 0) return -errno;
    while (done < len) {
        ssize_t w = write(fd, value + done, len - done);
        if (w < 0) {
            int e = errno;
            if (e == EINTR) continue;
            close(fd);
            unlink(tmp);
            return -e;
        }
        done += (size_t)w;
    }
    /* libthimsy's runtime mode (runKeyMode, OA-27): the run dir is root:nano 2770, so the file takes
     * group nano, which Nano runs in. The umask must not narrow it. A failure leaves the open's
     * mode, which the umask narrowed at most. */
    if (fchmod(fd, 0660) < 0) {
        errno = 0;
    }
    if (close(fd) < 0) {
        int e = errno;
        unlink(tmp);
        return -e;
    }
    if (rename(tmp, path) < 0) {
        int e = errno;
        unlink(tmp);
        return -e;
    }
    return 0;
}
