/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The hook's side of overlay.sock, for the `shader <status> <reason>` message (docs/linux/overlay.md
 * 2A.3; global-shaders.md 6.2): the overlay mirrors it into sys.gammaos.shader.status and
 * sys.thimsy.shader.reason. Phase O2 brings the rest of the protocol (buffers, show, hide, frame,
 * release, pause, heartbeat) and the retry-every-second connection off the game's thread; until
 * then this connects when there is something to say, never blocks, and drops a line the overlay
 * is not there to take.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "shell/hook.h"

static int s_fd = -1;

static int connect_overlay(void) {
    const char* path = getenv("THIMSY_OVERLAY_SOCK");
    struct sockaddr_un addr;
    int fd;
    if (path == NULL || path[0] == '\0' || strlen(path) >= sizeof(addr.sun_path)) return -1;
    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path, strlen(path) + 1);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    return fd;
}

void tp_overlay_send(const char* line) {
    size_t n = strlen(line);
    if (s_fd < 0) s_fd = connect_overlay();
    if (s_fd < 0) return;
    if (send(s_fd, line, n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) {
        close(s_fd); /* the overlay went away: reconnect at the next line */
        s_fd = -1;
    }
}
