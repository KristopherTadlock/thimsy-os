/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The hook's side of overlay.sock (docs/linux/overlay.md 2A.3; the lines are core/menu_proto.h's).
 *
 * The hook is the client; `nano --overlay` serves the socket. Only the hook's thread connects,
 * retrying once a second while the overlay is absent and the game has attached (2A.2: off the
 * game's thread), and only it reads. Any thread may send (the frame path's `shader` line, the
 * pixel grid's worker's `grid` line, the watch thread's `target` line, the menu's lines): a send
 * never blocks, and a line the overlay
 * is not there to take is dropped, except the last `shader`, `grid`, `target` and `path` lines,
 * which are kept and sent again after every connect so a respawned overlay learns them.
 *
 * The server must run as this process's user or as root (SO_PEERCRED); anything else is refused.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "shell/hook.h"

#define RETRY_NS (1000LL * 1000 * 1000)

static pthread_mutex_t s_link_lock = PTHREAD_MUTEX_INITIALIZER; /* s_fd and the kept lines */
static int s_fd = -1;
static int64_t s_next_try_ns;

static const char* const kKeptVerbs[] = {"shader", "grid", "target", "path"};
#define KEPT (sizeof(kKeptVerbs) / sizeof(kKeptVerbs[0]))
static char s_kept[KEPT][TP_PROTO_LINE_MAX];

int tp_overlay_wanted(void) {
    const char* path = getenv("THIMSY_OVERLAY_SOCK");
    return path != NULL && path[0] != '\0';
}

int tp_overlay_fd(void) {
    int fd;
    pthread_mutex_lock(&s_link_lock);
    fd = s_fd;
    pthread_mutex_unlock(&s_link_lock);
    return fd;
}

int64_t tp_overlay_next_try(void) {
    int64_t t;
    pthread_mutex_lock(&s_link_lock);
    t = (s_fd >= 0 || !tp_overlay_wanted()) ? 0 : (s_next_try_ns > 0 ? s_next_try_ns : 1); /* 1: due now */
    pthread_mutex_unlock(&s_link_lock);
    return t;
}

/* With s_link_lock held. */
static int send_locked(const char* line, const int* fds, int n) {
    struct msghdr msg;
    struct iovec iov;
    union {
        char buf[CMSG_SPACE(sizeof(int) * TP_PROTO_MAX_FDS)];
        struct cmsghdr align;
    } u;
    size_t len = strlen(line);
    if (s_fd < 0 || len == 0) return 0;
    if (len >= TP_PROTO_LINE_MAX) len = TP_PROTO_LINE_MAX - 1;
    memset(&msg, 0, sizeof(msg));
    iov.iov_base = (void*)line;
    iov.iov_len = len;
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    if (n > 0) {
        struct cmsghdr* c;
        if (n > TP_PROTO_MAX_FDS) return 0;
        memset(&u, 0, sizeof(u));
        msg.msg_control = u.buf;
        msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)n);
        c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)n);
        memcpy(CMSG_DATA(c), fds, sizeof(int) * (size_t)n);
    }
    if (sendmsg(s_fd, &msg, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) {
        /* EAGAIN: the overlay is not reading (a full queue); anything else: it went away, and the
         * hook's thread sees the hang-up in its poll and handles the loss. */
        tp_log("overlay.sock: dropped '%.*s' (%s)", (int)(line[len - 1] == '\n' ? len - 1 : len), line,
               errno == EAGAIN || errno == EWOULDBLOCK ? "full" : "gone");
        return 0;
    }
    return 1;
}

static void keep_locked(const char* line) {
    char verb[16];
    size_t i;
    tp_proto_verb(line, verb, sizeof(verb));
    for (i = 0; i < KEPT; i++) {
        if (strcmp(verb, kKeptVerbs[i]) == 0) {
            size_t n = strlen(line);
            if (n >= sizeof(s_kept[i])) n = sizeof(s_kept[i]) - 1;
            memcpy(s_kept[i], line, n);
            s_kept[i][n] = '\0';
            return;
        }
    }
}

void tp_overlay_send(const char* line) {
    if (line == NULL) return;
    pthread_mutex_lock(&s_link_lock);
    keep_locked(line);
    send_locked(line, NULL, 0);
    pthread_mutex_unlock(&s_link_lock);
}

/* The pixel grid's worker sends `grid` on each lock change while crop.debug is on, the watch thread
 * `target` when a custom preset's resolved target changes (PLANE-DISPLAY). Both are kept lines, so
 * an overlay that connects later, or comes back, still learns the last of each. */
void tp_overlay_send_grid(const char* state) {
    char line[TP_PROTO_LINE_MAX];
    if (state == NULL) return;
    if (tp_proto_grid(line, sizeof(line), state) <= 0) return;
    tp_overlay_send(line);
}

void tp_overlay_send_target(const char* target) {
    char line[TP_PROTO_LINE_MAX];
    if (target == NULL) return;
    if (tp_proto_target(line, sizeof(line), target) <= 0) return;
    tp_overlay_send(line);
}

int tp_overlay_send_fds(const char* line, const int* fds, int n) {
    int ok;
    if (line == NULL) return 0;
    pthread_mutex_lock(&s_link_lock);
    ok = send_locked(line, fds, n);
    pthread_mutex_unlock(&s_link_lock);
    return ok;
}

static int connect_overlay(void) {
    const char* path = getenv("THIMSY_OVERLAY_SOCK");
    struct sockaddr_un addr;
    struct ucred cred;
    socklen_t cl = sizeof(cred);
    int fd;
    if (path == NULL || path[0] == '\0' || strlen(path) >= sizeof(addr.sun_path)) return -1;
    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path, strlen(path) + 1);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &cl) != 0 || (cred.uid != getuid() && cred.uid != 0)) {
        tp_log("overlay.sock's server is not this user's or root's: refused");
        close(fd);
        return -1;
    }
    return fd;
}

int tp_overlay_try_connect(int64_t now) {
    int fd;
    size_t i;
    char hello[64];
    pthread_mutex_lock(&s_link_lock);
    if (s_fd >= 0) {
        pthread_mutex_unlock(&s_link_lock);
        return 1;
    }
    if (now < s_next_try_ns || !tp_overlay_wanted()) {
        pthread_mutex_unlock(&s_link_lock);
        return 0;
    }
    s_next_try_ns = now + RETRY_NS;
    fd = connect_overlay();
    if (fd < 0) {
        pthread_mutex_unlock(&s_link_lock);
        return 0;
    }
    s_fd = fd;
    tp_proto_hello(hello, sizeof(hello), (int)getpid());
    send_locked(hello, NULL, 0);
    for (i = 0; i < KEPT; i++)
        if (s_kept[i][0]) send_locked(s_kept[i], NULL, 0);
    pthread_mutex_unlock(&s_link_lock);
    tp_log("overlay.sock connected");
    pthread_mutex_lock(&tp_g.lock);
    tp_menu_on_connect_locked(now);
    pthread_mutex_unlock(&tp_g.lock);
    return 1;
}

static void close_link(int64_t now) {
    pthread_mutex_lock(&s_link_lock);
    if (s_fd >= 0) close(s_fd);
    s_fd = -1;
    s_next_try_ns = now + RETRY_NS; /* a respawned overlay comes back after 1 s at the earliest */
    pthread_mutex_unlock(&s_link_lock);
    tp_log("overlay.sock closed");
    pthread_mutex_lock(&tp_g.lock);
    tp_menu_on_lost_locked();
    pthread_mutex_unlock(&tp_g.lock);
}

void tp_overlay_read(int64_t now) {
    for (;;) {
        char buf[TP_PROTO_LINE_MAX];
        union {
            char b[CMSG_SPACE(sizeof(int) * TP_PROTO_MAX_FDS)];
            struct cmsghdr align;
        } u;
        struct msghdr msg;
        struct iovec iov;
        struct cmsghdr* c;
        int fds[TP_PROTO_MAX_FDS];
        int nfds = 0, fd = tp_overlay_fd(), i;
        ssize_t n;
        tp_msg m;
        if (fd < 0) return;
        memset(&msg, 0, sizeof(msg));
        iov.iov_base = buf;
        iov.iov_len = sizeof(buf);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = u.b;
        msg.msg_controllen = sizeof(u.b);
        n = recvmsg(fd, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        if (n < 0 && errno == EINTR) continue;
        for (c = CMSG_FIRSTHDR(&msg); c != NULL; c = CMSG_NXTHDR(&msg, c)) {
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
                const int count = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
                for (i = 0; i < count; i++) {
                    int got;
                    memcpy(&got, CMSG_DATA(c) + sizeof(int) * (size_t)i, sizeof(int));
                    if (nfds < TP_PROTO_MAX_FDS)
                        fds[nfds++] = got;
                    else
                        close(got);
                }
            }
        }
        if (n <= 0) { /* 0: the overlay closed its end; < 0: the socket failed */
            for (i = 0; i < nfds; i++) close(fds[i]);
            close_link(now);
            return;
        }
        if ((msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) || !tp_proto_parse(buf, (size_t)n, &m)) {
            tp_log("overlay.sock: ignored a line it cannot read (%zd bytes)", n);
            for (i = 0; i < nfds; i++) close(fds[i]);
            /* Still a sign of life: the watchdog guards a hung overlay, not a confused one. */
            pthread_mutex_lock(&tp_g.lock);
            tp_menu_heartbeat(&tp_g.menu, now);
            pthread_mutex_unlock(&tp_g.lock);
            continue;
        }
        pthread_mutex_lock(&tp_g.lock);
        tp_menu_on_message_locked(&m, fds, nfds, now);
        pthread_mutex_unlock(&tp_g.lock);
    }
}
