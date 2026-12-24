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

void tb_sinks_add(tb_sinks* set, const char* name, unsigned int idx) {
    char id[TB_SINK_ID];
    const char* end = NULL;
    const char* p;
    int i, n;
    if (!tb_is_a2dp_element(name)) return;
    /* The last one: a device's own name may hold "A2DP" too. */
    for (p = strstr(name, "A2DP"); p; p = strstr(p + 1, "A2DP")) end = p;
    n = snprintf(id, sizeof(id), "%u:%.*s", idx, (int)(end - name), name);
    if (n < 0 || (size_t)n >= sizeof(id)) return;   /* a control's name is under 44 bytes */
    for (i = 0; i < set->count; i++) {
        if (strcmp(set->id[i], id) == 0) return;
    }
    if (set->count < TB_MAX_SINKS) memcpy(set->id[set->count++], id, sizeof(id));
}

int tb_sinks_fresh(const tb_sinks* was, const tb_sinks* now) {
    int i, k;
    for (i = 0; i < now->count; i++) {
        for (k = 0; k < was->count; k++) {
            if (strcmp(now->id[i], was->id[k]) == 0) break;
        }
        if (k == was->count) return 1;
    }
    return 0;
}

int tb_sinks_changed(const tb_sinks* was, const tb_sinks* now) {
    return tb_sinks_fresh(was, now) || tb_sinks_fresh(now, was);
}

void tb_link_init(tb_link* l) {
    memset(l, 0, sizeof(*l));
    l->failing_since = -1;
}

void tb_link_connected(tb_link* l, long long now) {
    l->connected = 1;
    l->up = 0;
    l->failing_since = -1;
    l->retry_at = now;
}

void tb_link_gone(tb_link* l) { tb_link_init(l); }

void tb_link_opened(tb_link* l, long long now) {
    l->up = 1;
    l->up_since = now;
}

void tb_link_failed(tb_link* l, long long now) {
    l->up = 0;
    if (l->failing_since < 0) l->failing_since = now;
    l->retry_at = now + (now - l->failing_since < TB_LOST_MS ? TB_REOPEN_MS : TB_RETRY_MS);
}

void tb_link_stalled(tb_link* l, long long now) {
    if (l->failing_since < 0) l->failing_since = now;
    l->up_since = now;
}

int tb_link_open_due(const tb_link* l, long long now) { return l->connected && !l->up && now >= l->retry_at; }

int tb_link_route(tb_link* l, long long now) {
    if (!l->connected) {
        l->routed = 0;
    } else if (l->up && (l->failing_since < 0 || now - l->up_since >= TB_SETTLE_MS)) {
        l->failing_since = -1;
        l->routed = 1;
    } else if (l->failing_since >= 0 && now - l->failing_since >= TB_LOST_MS) {
        l->routed = 0;
    }
    return l->routed;
}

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
