/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The Control Center Screenshot tile's capture (parity-09): the overlay asks `shot <n>` and the
 * hook answers with the picture the game's panel shows, upright, in a sealed memfd of RGBA8888
 * rows -- the panel's mode, black around the plane's rectangle, which holds the shaded or turned
 * copy when there is one, else the game's last framebuffer, imported as shade_pass.c imports it,
 * so AFBC is decoded by the GPU. The menu plane is not drawn (it is on
 * the other panel anyway). One readback of a full frame, on the hook's thread under tp_g.lock,
 * never in the game's flip; the target is freed right after (shade_pass.c).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "shell/hook.h"

static void shot_fail(int id, const char* why) {
    char line[64];
    tp_proto_shot_fail(line, sizeof(line), id, why);
    tp_overlay_send(line);
    tp_log("shot %d: %s", id, why);
}

void tp_shot_on_message_locked(const tp_msg* m) {
    const char* why = "no-frame";
    uint32_t w = 0, h = 0, stride;
    size_t bytes;
    int fd;
    uint8_t* map;
    char line[64];
    if (!tp_g.attached || tp_g.forked || tp_g.drm_fd < 0) {
        shot_fail(m->shot_id, "no-frame");
        return;
    }
    if (!tp_shade_shot_size_locked(tp_g.drm_fd, &w, &h, &why)) {
        shot_fail(m->shot_id, why);
        return;
    }
    stride = w * 4u;
    bytes = (size_t)stride * h;
    fd = memfd_create("thimsy-shot", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0 || ftruncate(fd, (off_t)bytes) != 0) {
        tp_log("shot %d: memfd: %s", m->shot_id, strerror(errno));
        if (fd >= 0) close(fd);
        shot_fail(m->shot_id, "memfd");
        return;
    }
    map = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        tp_log("shot %d: mmap: %s", m->shot_id, strerror(errno));
        close(fd);
        shot_fail(m->shot_id, "memfd");
        return;
    }
    if (!tp_shade_shot_locked(tp_g.drm_fd, map, w, h, stride, &why)) {
        munmap(map, bytes);
        close(fd);
        shot_fail(m->shot_id, why);
        return;
    }
    munmap(map, bytes);
    /* The overlay may trust the size it maps: neither end can change it now. */
    if (fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL) != 0)
        tp_log("shot %d: cannot seal the picture", m->shot_id);
    tp_proto_shot_answer(line, sizeof(line), m->shot_id, w, h, stride);
    if (!tp_overlay_send_fds(line, &fd, 1)) tp_log("shot %d: the answer did not go out", m->shot_id);
    close(fd);
}
