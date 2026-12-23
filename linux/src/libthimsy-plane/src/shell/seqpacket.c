/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The plane hook's two links, overlay.sock (overlay_link.c) and rescue.sock (rescue_link.c), share
 * their transport: an AF_UNIX SOCK_SEQPACKET client, one ASCII line per packet, dma-buf fds as
 * SCM_RIGHTS, never blocking. The peer must run as Nano's user, this process's own or root (SO_PEERCRED):
 * a game is not Nano's user (ROOT-ORDERS-1), and its overlay is.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "shell/hook.h"

int tp_seq_connect(const char* path, const char* name) {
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
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &cl) != 0 || !tp_server_ok(cred.uid, getuid())) {
        tp_log("%s's server is not Nano's, this user's or root's: refused", name);
        close(fd);
        return -1;
    }
    return fd;
}

int tp_seq_send(int fd, const char* line, const int* fds, int n, const char* name) {
    struct msghdr msg;
    struct iovec iov;
    union {
        char buf[CMSG_SPACE(sizeof(int) * TP_PROTO_MAX_FDS)];
        struct cmsghdr align;
    } u;
    size_t len = line ? strlen(line) : 0;
    if (fd < 0 || len == 0) return 0;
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
    if (sendmsg(fd, &msg, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) {
        /* EAGAIN: the peer is not reading (a full queue); anything else: it went away, and the
         * hook's thread sees the hang-up in its poll and handles the loss. */
        tp_log("%s: dropped '%.*s' (%s)", name, (int)(line[len - 1] == '\n' ? len - 1 : len), line,
               errno == EAGAIN || errno == EWOULDBLOCK ? "full" : "gone");
        return 0;
    }
    return 1;
}

ssize_t tp_seq_recv(int fd, char* buf, size_t cap, int* fds, int* nfds, int* cut) {
    union {
        char b[CMSG_SPACE(sizeof(int) * TP_PROTO_MAX_FDS)];
        struct cmsghdr align;
    } u;
    struct msghdr msg;
    struct iovec iov;
    struct cmsghdr* c;
    ssize_t n;
    int i;
    *nfds = 0;
    *cut = 0;
    if (fd < 0) return -1;
    do {
        memset(&msg, 0, sizeof(msg));
        iov.iov_base = buf;
        iov.iov_len = cap;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = u.b;
        msg.msg_controllen = sizeof(u.b);
        n = recvmsg(fd, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    } while (n < 0 && errno == EINTR);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return -1;
    for (c = CMSG_FIRSTHDR(&msg); n >= 0 && c != NULL; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
            const int count = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            for (i = 0; i < count; i++) {
                int got;
                memcpy(&got, CMSG_DATA(c) + sizeof(int) * (size_t)i, sizeof(int));
                if (*nfds < TP_PROTO_MAX_FDS)
                    fds[(*nfds)++] = got;
                else
                    close(got);
            }
        }
    }
    if (n <= 0) { /* 0: the peer closed its end; < 0: the socket failed */
        for (i = 0; i < *nfds; i++) close(fds[i]);
        *nfds = 0;
        return 0;
    }
    *cut = (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) != 0;
    return n;
}
