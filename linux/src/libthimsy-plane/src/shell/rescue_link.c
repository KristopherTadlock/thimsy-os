/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The hook's side of rescue.sock (docs/linux/overlay.md 8.1; the lines are core/menu_proto.h's):
 * the CPU Quick Menu's link to thimsy-rescue (W40-D13). The hook is the client, as on overlay.sock,
 * and only the hook's thread connects and reads: once the game has attached and its mode is known,
 * retrying once a second while the rescue is absent. A mode change or the display going hangs the
 * link up (tp_menu_kms.rescue_hang_up), so the rescue hears a new `hello` and asks for new buffers,
 * and so do buffers that could not be made, a second later (the rescue asks once per connection);
 * a new link waits until the last link's buffers are off screen and freed.
 *
 * The transport is seqpacket.c's; nothing is kept for a reconnect. Lock order as overlay_link.c:
 * tp_g.lock, then s_link_lock, which is never held while taking tp_g.lock.
 */
#define _GNU_SOURCE

#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

#include "shell/hook.h"

#define RETRY_NS (1000LL * 1000 * 1000)

static pthread_mutex_t s_link_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_fd = -1;
static int64_t s_next_try_ns;

static const char* sock_path(void) { return getenv("THIMSY_RESCUE_SOCK"); }

int tp_rescue_wanted(void) {
    const char* path = sock_path();
    return path != NULL && path[0] != '\0';
}

int tp_rescue_fd(void) {
    int fd;
    pthread_mutex_lock(&s_link_lock);
    fd = s_fd;
    pthread_mutex_unlock(&s_link_lock);
    return fd;
}

int64_t tp_rescue_next_try(void) {
    int64_t t;
    pthread_mutex_lock(&s_link_lock);
    t = (s_fd >= 0 || !tp_rescue_wanted()) ? 0 : (s_next_try_ns > 0 ? s_next_try_ns : 1);
    pthread_mutex_unlock(&s_link_lock);
    return t;
}

int tp_rescue_send(const char* line, const int* fds, int n) {
    int ok;
    pthread_mutex_lock(&s_link_lock);
    ok = tp_seq_send(s_fd, line, fds, n, "rescue.sock");
    pthread_mutex_unlock(&s_link_lock);
    return ok;
}

int tp_rescue_try_connect(int64_t now) {
    int fd;
    pthread_mutex_lock(&s_link_lock);
    if (s_fd >= 0) {
        pthread_mutex_unlock(&s_link_lock);
        return 1;
    }
    if (now < s_next_try_ns || !tp_rescue_wanted()) {
        pthread_mutex_unlock(&s_link_lock);
        return 0;
    }
    s_next_try_ns = now + RETRY_NS;
    fd = tp_seq_connect(sock_path(), "rescue.sock");
    s_fd = fd;
    pthread_mutex_unlock(&s_link_lock);
    if (fd < 0) return 0;
    tp_log("rescue.sock connected");
    pthread_mutex_lock(&tp_g.lock);
    tp_menu_rescue_on_connect_locked(now);
    pthread_mutex_unlock(&tp_g.lock);
    return 1;
}

static void close_link(int64_t now, int64_t retry_ns, const char* why) {
    pthread_mutex_lock(&s_link_lock);
    if (s_fd < 0) {
        pthread_mutex_unlock(&s_link_lock);
        return;
    }
    close(s_fd);
    s_fd = -1;
    s_next_try_ns = now + retry_ns;
    pthread_mutex_unlock(&s_link_lock);
    tp_log("rescue.sock closed (%s)", why);
    pthread_mutex_lock(&tp_g.lock);
    tp_menu_rescue_on_lost_locked(now);
    pthread_mutex_unlock(&tp_g.lock);
}

void tp_rescue_hang_up(int64_t now, int later) {
    if (later)
        close_link(now, RETRY_NS, "no buffers for it");
    else
        close_link(now, 0, "the display changed");
}

void tp_rescue_read(int64_t now) {
    int left = TP_READ_MAX;
    while (left-- > 0) {
        char buf[TP_PROTO_LINE_MAX];
        int fds[TP_PROTO_MAX_FDS];
        int nfds, cut, i;
        tp_rmsg m;
        const ssize_t n = tp_seq_recv(tp_rescue_fd(), buf, sizeof(buf), fds, &nfds, &cut);
        if (n < 0) return;
        if (n == 0) {
            close_link(now, RETRY_NS, "the rescue went away");
            return;
        }
        if (cut || !tp_rescue_parse(buf, (size_t)n, &m)) {
            tp_log("rescue.sock: ignored a line it cannot read (%zd bytes)", n);
            for (i = 0; i < nfds; i++) close(fds[i]);
            continue;
        }
        pthread_mutex_lock(&tp_g.lock);
        tp_menu_rescue_on_message_locked(&m, fds, nfds, now);
        pthread_mutex_unlock(&tp_g.lock);
    }
}
