/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Follow Screen over a game (W40-D12b; docs/linux/DECISIONS.md CU-W40-D12b-1). `nano --overlay`
 * runs nano-144's own sampler (nano/NanoRgbFollow.h) on the game's picture; this is the part only
 * the hook can do: it holds the game's framebuffers. While the overlay asks (`sample <n> <fps>
 * <prefx>`), the hook's thread draws the game's last frame, or what the panel shows (the shaded or
 * turned copy) when prefx is 0, into an n x n picture with one texel a pixel (the same points the
 * sampler's strided walk of a full frame reads) and puts it in the shared samples (core/menu_proto.h),
 * fps times a second. The colour itself is Nano's to work out, so both builds stay one rule.
 *
 * All of it under tp_g.lock, on the hook's thread: the GPU work is shade_pass.c's, in the hook's
 * frame context, whose small n x n target is freed with the shader's objects (tp_shade_free_locked,
 * which the 10 s free does not run while the overlay samples).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "shell/hook.h"

static struct {
    int want;          /* the overlay asked and has not said off */
    int n, fps, prefx;
    int fd;            /* the memfd, or -1 */
    void* map;
    size_t bytes;
    int map_n;
    int told;          /* `samples` went to this connection */
    int64_t next_ns;
    int samples;       /* written, for the log */
    int failed_logged;
} s = {0, 0, 0, 1, -1, NULL, 0, 0, 0, 0, 0, 0};

static void free_map(void) {
    if (s.map != NULL) munmap(s.map, s.bytes);
    if (s.fd >= 0) close(s.fd);
    s.map = NULL;
    s.fd = -1;
    s.bytes = 0;
    s.map_n = 0;
    s.told = 0;
}

static int make_map(int n) {
    const size_t bytes = tp_sample_bytes(n);
    int fd;
    void* map;
    if (bytes == 0) return 0;
    fd = memfd_create("thimsy-samples", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) {
        tp_log("follow: memfd_create: %s", strerror(errno));
        return 0;
    }
    if (ftruncate(fd, (off_t)bytes) != 0) {
        tp_log("follow: ftruncate: %s", strerror(errno));
        close(fd);
        return 0;
    }
    /* The overlay may trust the size it maps: neither end can change it now. */
    if (fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) != 0) tp_log("follow: cannot seal the samples");
    map = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        tp_log("follow: mmap: %s", strerror(errno));
        close(fd);
        return 0;
    }
    tp_sample_init(map, n);
    s.fd = fd;
    s.map = map;
    s.bytes = bytes;
    s.map_n = n;
    s.told = 0;
    return 1;
}

void tp_sample_on_message_locked(const tp_msg* m, int64_t now) {
    char line[64];
    if (m->sample_n == 0) {
        if (s.want) tp_log("follow: off (%d samples)", s.samples);
        s.want = 0;
        return;
    }
    if (!s.want) tp_log("follow: %dx%d at %d a second, %s", m->sample_n, m->sample_n, m->sample_fps,
                        m->sample_prefx ? "before the shader" : "as shown");
    s.want = 1;
    s.n = m->sample_n;
    s.fps = m->sample_fps;
    s.prefx = m->sample_prefx;
    s.next_ns = now;
    if (s.map == NULL || s.map_n != s.n) {
        free_map();
        if (!make_map(s.n)) {
            s.want = 0;
            return;
        }
    }
    if (!s.told) {
        tp_proto_samples(line, sizeof(line), s.n);
        s.told = tp_overlay_send_fds(line, &s.fd, 1);
    }
}

void tp_sample_on_lost_locked(void) {
    s.want = 0;
    free_map();
}

int tp_sample_active_locked(void) { return s.want && s.map != NULL; }

int64_t tp_sample_due_locked(void) { return tp_sample_active_locked() ? s.next_ns : 0; }

void tp_sample_run_locked(int64_t now) {
    uint32_t fb;
    if (!tp_sample_active_locked() || now < s.next_ns) return;
    s.next_ns = now + 1000000000LL / (s.fps > 0 ? s.fps : 1);
    if (!tp_g.attached || tp_g.forked || tp_g.drm_fd < 0) return;
    /* Before the shader: the game's own frame. As shown: what the game's last commit put on its
     * plane, the shaded or turned copy (the menu's own plane is never in it). */
    fb = tp_g.last_game_fb;
    if (!s.prefx && tp_g.last_shown_fb != 0) fb = tp_g.last_shown_fb;
    if (fb == 0) return;
    if (tp_shade_sample_locked(tp_g.drm_fd, fb, s.n, tp_sample_next_slot(s.map))) {
        tp_sample_commit(s.map);
        if (s.samples++ == 0) tp_log("follow: first sample of framebuffer %u", (unsigned)fb);
        s.failed_logged = 0;
    } else if (!s.failed_logged) {
        s.failed_logged = 1;
        tp_log("follow: framebuffer %u cannot be sampled; the LEDs keep their colour", (unsigned)fb);
    }
}
