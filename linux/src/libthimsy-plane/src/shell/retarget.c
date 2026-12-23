/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Keep Running's re-target (core/retarget.h; DECISIONS KEEPRUN-3): a kept game whose lease was revoked
 * while it was parked is moved onto the new lease thimsy-stage holds for it. Nothing here runs per
 * frame: the interposers call tp_retarget only when a KMS call of the game's failed, and read the id
 * maps with one branch while no re-target has happened.
 *
 * The steps, on the game's thread, at its first failing flip, mode set or commit after the resume:
 *   1. ask stage.sock (THIMSY_STAGE_SOCK) for `lease`; the answer carries the new lease's descriptor;
 *   2. export each framebuffer the hook recorded (the game's, by its GEM handles) as a dma-buf while the
 *      old file still holds them; let the shader and the menu plane forget what they made on it;
 *   3. put the new lease at the old descriptor's number (dup3), so every copy of the number the game,
 *      its EGL and its GBM keep now names the new file, and set the client caps it had there again (they
 *      belong to the open file: without them an atomic program's every commit is refused);
 *   4. import the dma-bufs there, make the framebuffers again, and make the game's mode blobs again;
 *      the game's old ids map to the new ones in every interposer from then on;
 *   5. light the screen once with the game's last mode and framebuffer (its last SetCrtc, or its last
 *      mode blob for an atomic game, on the lease's connector), since Nano's exit left the CRTC off;
 *   6. the interposer makes the failed call again.
 * Buffers the game made but never put in a framebuffer before the park are not known here and keep
 * their old handles: such a game is the device test's to find (Q7).
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/lease.h"
#include "core/retarget.h"
#include "shell/hook.h"

#define MODES 4

static tp_idmap s_fbs;    /* the game's framebuffer ids; written under tp_g.lock before s_mapped */
static tp_idmap s_blobs;  /* the game's mode blobs */
static uint32_t s_own_fb, s_own_blob; /* the last ids of the hook's own (tp_idmap_give) */
static int s_mapped;      /* a re-target happened: the maps apply (atomic) */
static int64_t s_last_try_ns;
static struct {
    uint32_t id;
    drmModeModeInfo mode; /* as the kernel got it (a turned view's real mode) */
    int used;
} s_modes[MODES];
static int s_mode_last = -1;

int tp_retarget_active(void) { return __atomic_load_n(&s_mapped, __ATOMIC_ACQUIRE); }

uint32_t tp_retarget_fb(uint32_t id) {
    if (!tp_retarget_active()) return id;
    return (uint32_t)tp_idmap_get(&s_fbs, id);
}

uint64_t tp_retarget_blob(uint64_t id) {
    if (!tp_retarget_active()) return id;
    return tp_idmap_get(&s_blobs, id);
}

uint32_t tp_retarget_give_fb(uint32_t real) {
    uint32_t id;
    if (!tp_retarget_active() || tp_g.forked) return real;
    pthread_mutex_lock(&tp_g.lock);
    id = tp_idmap_give(&s_fbs, real, &s_own_fb);
    pthread_mutex_unlock(&tp_g.lock);
    return id;
}

uint32_t tp_retarget_give_blob(uint32_t real) {
    uint32_t id;
    if (!tp_retarget_active() || tp_g.forked) return real;
    pthread_mutex_lock(&tp_g.lock);
    id = tp_idmap_give(&s_blobs, real, &s_own_blob);
    pthread_mutex_unlock(&tp_g.lock);
    return id;
}

uint32_t tp_retarget_take_fb(uint32_t id) {
    uint32_t real;
    if (!tp_retarget_active() || tp_g.forked) return id;
    pthread_mutex_lock(&tp_g.lock);
    real = (uint32_t)tp_idmap_get(&s_fbs, id);
    tp_idmap_drop(&s_fbs, id);
    pthread_mutex_unlock(&tp_g.lock);
    return real;
}

int tp_retarget_possible(void) {
    static int s_possible = -1; /* the launch's environment does not change (atomic: any thread asks) */
    int p = __atomic_load_n(&s_possible, __ATOMIC_RELAXED);
    if (p < 0) {
        p = tp_lease_parse_fd(getenv(TP_LEASE_ENV)) >= 0 && getenv(TP_STAGE_SOCK_ENV) != NULL;
        __atomic_store_n(&s_possible, p, __ATOMIC_RELAXED);
    }
    return p;
}

void tp_retarget_note_mode(uint32_t blob_id, const drmModeModeInfo* mode) {
    if (blob_id == 0 || mode == NULL || tp_g.forked) return;
    pthread_mutex_lock(&tp_g.lock);
    s_mode_last = (s_mode_last + 1) % MODES;
    s_modes[s_mode_last].id = blob_id;
    s_modes[s_mode_last].mode = *mode;
    s_modes[s_mode_last].used = 1;
    pthread_mutex_unlock(&tp_g.lock);
}

/* Step 1: the new lease from the stage, or -1. Blocks at most TP_RETARGET_WAIT_MS. */
static int fetch_lease(void) {
    const char* path = getenv(TP_STAGE_SOCK_ENV);
    char buf[64];
    int fds[TP_PROTO_MAX_FDS];
    int nfds = 0, cut = 0, i, fd, r, lease = -1;
    ssize_t n;
    struct pollfd p;
    if (path == NULL || path[0] == '\0') return -1;
    fd = tp_seq_connect(path, "stage.sock");
    if (fd < 0) return -1;
    if (!tp_seq_send(fd, TP_RETARGET_REQUEST, NULL, 0, "stage.sock")) {
        close(fd);
        return -1;
    }
    p.fd = fd;
    p.events = POLLIN;
    p.revents = 0;
    do {
        r = poll(&p, 1, TP_RETARGET_WAIT_MS);
    } while (r < 0 && errno == EINTR);
    if (r <= 0) {
        close(fd);
        return -1;
    }
    n = tp_seq_recv(fd, buf, sizeof(buf), fds, &nfds, &cut);
    close(fd);
    if (n > 0 && !cut && nfds >= 1 && tp_retarget_answer_ok(buf, (long)n)) lease = fds[0];
    for (i = 0; i < nfds; i++)
        if (fds[i] != lease) close(fds[i]);
    return lease;
}

/* What the game last showed, kept across the teardown. */
typedef struct {
    uint32_t crtc;
    uint32_t fb;
    int have_setcrtc;
    uint32_t conns[8];
    int conn_count;
    drmModeModeInfo mode;
} last_state;

/* Step 5, tp_g.lock held: the game's last mode and frame on its CRTC, once. 1 when lit. */
static int light(int fd, const last_state* st, uint32_t fb) {
    drmModeModeInfo mode;
    uint32_t conns[8];
    int count = 0, i;
    if (st->crtc == 0 || fb == 0 || tp_real.drmModeSetCrtc == NULL) return 0;
    if (st->have_setcrtc) {
        mode = st->mode;
        count = st->conn_count > 8 ? 8 : st->conn_count;
        for (i = 0; i < count; i++) conns[i] = st->conns[i];
    } else if (s_mode_last >= 0 && s_modes[s_mode_last].used) {
        mode = s_modes[s_mode_last].mode;
    } else {
        return 0;
    }
    if (count == 0 && tp_real.drmModeGetResources != NULL) {
        /* The lease holds one connector: the panel's. */
        drmModeResPtr res = tp_real.drmModeGetResources(fd);
        if (res != NULL && res->count_connectors > 0) conns[count++] = res->connectors[0];
        if (res != NULL) drmModeFreeResources(res);
    }
    if (count == 0) return 0;
    if (tp_turn_owns_locked(fd)) /* an atomic program's image may have another size than the mode */
        return tp_turned_set_crtc_locked(fd, st->crtc, fb, 0, 0, conns, count, &mode, !st->have_setcrtc) == 0;
    return tp_real.drmModeSetCrtc(fd, st->crtc, fb, 0, 0, conns, count, &mode) == 0;
}

int tp_retarget(int fd, int err) {
    tp_fb snaps[TP_FB_MAX];
    int dmabuf[TP_FB_MAX][4];
    last_state st;
    tp_idmap old_fbs;       /* the game's ids before this re-target (none before the first) */
    uint32_t last_fb = 0;   /* the framebuffer last shown, on the new lease */
    struct stat old_file;   /* the old lease's */
    int n = 0, made = 0, i, k, flags, lease, lit, have_old;
    int64_t now;
    if (fd < 0 || tp_g.forked || !tp_retarget_lost(err)) return 0;
    if (!tp_retarget_possible()) return 0;   /* not a kept game on a lease */
    now = tp_now_ns();
    pthread_mutex_lock(&tp_g.lock);
    if (s_last_try_ns != 0 && now - s_last_try_ns < TP_RETARGET_RETRY_NS) {
        pthread_mutex_unlock(&tp_g.lock);
        return 0;
    }
    s_last_try_ns = now;
    pthread_mutex_unlock(&tp_g.lock);

    lease = fetch_lease();   /* outside the lock: the hook's thread goes on meanwhile */
    if (lease < 0) {
        tp_log("re-target: no new lease from the stage (%s)", strerror(err));
        return 0;
    }

    pthread_mutex_lock(&tp_g.lock);
    /* Step 2. */
    memset(&st, 0, sizeof(st));
    st.crtc = tp_g.crtc_id;
    st.fb = tp_g.last_game_fb;
    st.have_setcrtc = tp_g.have_setcrtc;
    st.conn_count = tp_g.setcrtc_conn_count > 8 ? 8 : tp_g.setcrtc_conn_count;
    for (i = 0; i < st.conn_count; i++) st.conns[i] = tp_g.setcrtc_conn[i];
    st.mode = tp_g.setcrtc_mode;
    for (i = 0; i < TP_FB_MAX; i++) {
        const tp_fb* f = &tp_g.fbs.fbs[i];
        if (!f->in_use) continue;
        snaps[n] = *f;
        for (k = 0; k < 4; k++) {
            int j, same = -1;
            dmabuf[n][k] = -1;
            if (f->handles[k] == 0) continue;
            for (j = 0; j < k; j++)
                if (f->handles[j] == f->handles[k]) same = j;
            if (same >= 0) {
                dmabuf[n][k] = -2 - same;   /* the plane shares an earlier plane's buffer */
                continue;
            }
            if (drmPrimeHandleToFD(fd, f->handles[k], DRM_CLOEXEC, &dmabuf[n][k]) != 0) dmabuf[n][k] = -1;
        }
        n++;
    }
    /* The old file is still open here, though its lease is gone: what the hook made on it is freed first.
     * BFI holds nothing over it (its next flip goes to the kernel as asked, bfi_kms.c). */
    tp_bfi_teardown_locked();
    if (tp_turn_any()) tp_turn_forget_locked(); /* the registration stays: the number does */
    tp_display_forget_locked();
    tp_menu_teardown_locked("the display lease was re-targeted");
    tp_shade_teardown_locked("the display lease was re-targeted");

    /* Step 3. */
    have_old = fstat(fd, &old_file) == 0;
    flags = fcntl(fd, F_GETFD);
    if (dup3(lease, fd, (flags >= 0 && (flags & FD_CLOEXEC)) ? O_CLOEXEC : 0) < 0) {
        const int e = errno;
        close(lease);
        for (i = 0; i < n; i++)
            for (k = 0; k < 4; k++)
                if (dmabuf[i][k] >= 0) close(dmabuf[i][k]);
        pthread_mutex_unlock(&tp_g.lock);
        tp_log("re-target: dup3 onto descriptor %d failed: %s", fd, strerror(e));
        return 0;
    }
    /* The new file has none of the old one's client caps, and without them an atomic program's commits are
     * refused, and the hook's own for a turned program. The other numbers of the old lease that a program
     * registered (turn_kms.c) go to the new one too. */
    if (!tp_real_caps_again(fd)) tp_log("re-target: the new lease refused a client cap");
    if (tp_turn_any() && have_old) tp_turn_moved_locked(&old_file, lease);
    close(lease);

    /* Step 4. */
    __atomic_store_n(&s_mapped, 0, __ATOMIC_RELEASE);
    old_fbs = s_fbs;
    tp_idmap_clear(&s_fbs);
    tp_idmap_clear(&s_blobs);
    for (i = 0; i < n; i++) {
        tp_fb rec = snaps[i];
        tp_fb dropped;
        uint32_t handles[4] = {0, 0, 0, 0};
        uint64_t mods[4] = {0, 0, 0, 0};
        uint32_t id = 0;
        int good = 1, r = -1;
        for (k = 0; k < 4; k++) {
            if (snaps[i].handles[k] == 0) continue;
            if (dmabuf[i][k] <= -2) {
                handles[k] = handles[-2 - dmabuf[i][k]];
                continue;
            }
            if (dmabuf[i][k] < 0 || drmPrimeFDToHandle(fd, dmabuf[i][k], &handles[k]) != 0) good = 0;
        }
        for (k = 0; k < 4; k++)
            if (dmabuf[i][k] >= 0) close(dmabuf[i][k]);
        if (!good) continue;
        for (k = 0; k < 4; k++)
            if (handles[k] != 0) mods[k] = snaps[i].modifier;
        if (snaps[i].has_modifier && tp_real.drmModeAddFB2WithModifiers != NULL) {
            r = tp_real.drmModeAddFB2WithModifiers(fd, snaps[i].width, snaps[i].height, snaps[i].format, handles,
                                                   snaps[i].pitches, snaps[i].offsets, mods, &id,
                                                   DRM_MODE_FB_MODIFIERS);
        } else if (tp_real.drmModeAddFB2 != NULL) {
            r = tp_real.drmModeAddFB2(fd, snaps[i].width, snaps[i].height, snaps[i].format, handles,
                                      snaps[i].pitches, snaps[i].offsets, &id, 0);
        }
        if (r != 0 || id == 0) continue;
        tp_idmap_moved(&s_fbs, &old_fbs, snaps[i].fb_id, id);
        if (snaps[i].fb_id == st.fb) last_fb = id;
        rec.fb_id = id;
        memcpy(rec.handles, handles, sizeof(handles));
        rec.own_handles = 1;   /* imported here: the hook's to close at a teardown */
        rec.cookie = 0;
        tp_fbtable_add(&tp_g.fbs, &rec, &dropped);
        made++;
    }
    for (i = 0; i < MODES; i++) {
        uint32_t blob = 0;
        if (!s_modes[i].used) continue;
        if (tp_real_create_blob(fd, &s_modes[i].mode, sizeof(drmModeModeInfo), &blob) == 0 && blob != 0)
            tp_idmap_put(&s_blobs, s_modes[i].id, blob);
    }
    __atomic_store_n(&s_mapped, 1, __ATOMIC_RELEASE);

    /* What the teardown forgot, on the new file. */
    tp_g.drm_fd = fd;
    tp_g.crtc_id = st.crtc;
    tp_g.last_game_fb = last_fb;
    tp_g.have_setcrtc = st.have_setcrtc;

    /* Step 5. */
    lit = light(fd, &st, last_fb);
    if (lit) tp_display_lit_locked(fd, st.crtc);
    pthread_mutex_unlock(&tp_g.lock);
    tp_log("re-target: the game is on its new lease (descriptor %d): %d of %d framebuffers made again, %s", fd,
           made, n, lit ? "the screen lit with its last mode" : "the screen left to its next mode set");
    return 1;
}
