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
 * The new lease may be of another screen: a TV unplugged or plugged in while the game was parked. The
 * game keeps drawing at its own size for the CRTC, connector and mode it knows; from then on (tp_g.moved)
 * the interposers give the kernel the new screen's instead, and every frame goes out as the hook's turned
 * copy does (shade_pass.c), fitted into the new screen's mode and turned for it. That is one GPU pass a
 * frame, for as long as the game stays there; back on its own screen nothing of it runs. The stage is
 * told once the game shows there (`lease shown`); when it cannot (`lease refused`: no copy, or no mode the
 * screen takes), the stage closes the game, which saves, rather than leave a black screen.
 *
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
/* The last mode looked up on the game's own screen, and the last one that screen did not list (RetroArch's
 * CRT modes; tp_retarget_note_listed_locked). */
static struct {
    drmModeModeInfo mode;
    int used;
} s_looked, s_unlisted;
/* An atomic game's connector and CRTC (tp_retarget_note_screen); a legacy game's mode set names its own. */
static uint32_t s_lease_conn, s_lease_crtc;
/* What the stage is still to hear of the last re-target (atomic; written under tp_g.lock). */
enum { TELL_NOTHING = 0, TELL_SHOWN, TELL_REFUSED };
static int s_tell;
static int s_refused; /* it heard TELL_REFUSED, or is about to */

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

static int same_mode(const drmModeModeInfo* a, const drmModeModeInfo* b) {
    return a->hdisplay == b->hdisplay && a->vdisplay == b->vdisplay && a->vrefresh == b->vrefresh;
}

static int lists_mode(const drmModeConnector* c, const drmModeModeInfo* m) {
    int i;
    for (i = 0; i < c->count_modes; i++)
        if (same_mode(&c->modes[i], m)) return 1;
    return 0;
}

void tp_retarget_note_listed_locked(int fd, const drmModeModeInfo* mode) {
    drmModeResPtr res;
    int i, read = 0, listed = 0;
    if (mode == NULL || tp_g.forked || tp_g.moved.on || !tp_retarget_possible()) return;
    if (s_looked.used && memcmp(&s_looked.mode, mode, sizeof(*mode)) == 0) return; /* set on every frame */
    if (tp_real.drmModeGetResources == NULL || tp_real.drmModeGetConnectorCurrent == NULL) return;
    if ((res = tp_real.drmModeGetResources(fd)) == NULL) return;
    for (i = 0; i < res->count_connectors && !listed; i++) { /* the lease's: the game's screen */
        drmModeConnectorPtr c = tp_real.drmModeGetConnectorCurrent(fd, res->connectors[i]);
        if (c == NULL) continue;
        if (c->count_modes > 0) {
            read = 1;
            listed = lists_mode(c, mode);
        }
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(res);
    if (!read) return; /* no list yet: asked again at the next new mode */
    s_looked.mode = *mode;
    s_looked.used = 1;
    if (!listed) {
        s_unlisted.mode = *mode;
        s_unlisted.used = 1;
    } else if (s_unlisted.used && same_mode(&s_unlisted.mode, mode)) {
        s_unlisted.used = 0;
    }
}

void tp_retarget_note_screen(int fd) {
    drmModeResPtr res;
    if (tp_g.forked || !tp_retarget_possible() || tp_real.drmModeGetResources == NULL) return;
    pthread_mutex_lock(&tp_g.lock);
    if (s_lease_conn == 0 && !tp_g.moved.on && (res = tp_real.drmModeGetResources(fd)) != NULL) {
        if (res->count_connectors == 1 && res->count_crtcs == 1) {
            s_lease_conn = res->connectors[0];
            s_lease_crtc = res->crtcs[0];
        }
        drmModeFreeResources(res);
    }
    pthread_mutex_unlock(&tp_g.lock);
}

int tp_retarget_moved(void) { return __atomic_load_n(&tp_g.moved.on, __ATOMIC_ACQUIRE); }

uint32_t tp_retarget_crtc(uint32_t crtc) {
    uint32_t real = crtc;
    if (!tp_retarget_moved() || tp_g.forked) return crtc;
    pthread_mutex_lock(&tp_g.lock);
    if (tp_g.moved.on && crtc == tp_g.moved.game_crtc) real = tp_g.moved.crtc;
    pthread_mutex_unlock(&tp_g.lock);
    return real;
}

/* One line to stage.sock; its answer is not waited for. 1 when it was sent. */
static int tell_stage(const char* line) {
    const int fd = tp_seq_connect(getenv(TP_STAGE_SOCK_ENV), "stage.sock");
    int sent;
    if (fd < 0) return 0;
    sent = tp_seq_send(fd, line, NULL, 0, "stage.sock");
    close(fd);
    return sent;
}

/* The lock is not held: the stage is another process. Not sent, it is tried at the game's next call. */
static void tell_now(int ok) {
    const int what = __atomic_load_n(&s_tell, __ATOMIC_ACQUIRE);
    if (what == TELL_NOTHING || (what == TELL_SHOWN && !ok)) return;
    if (tell_stage(what == TELL_SHOWN ? TP_RETARGET_SHOWN : TP_RETARGET_REFUSED))
        __atomic_store_n(&s_tell, TELL_NOTHING, __ATOMIC_RELEASE);
}

void tp_retarget_called(int ok) {
    if (tp_g.forked) return;
    if (tp_retarget_moved()) {
        pthread_mutex_lock(&tp_g.lock);
        if (tp_g.moved.on && tp_g.turn_failed && !s_refused) { /* the copy worked, and does no more */
            s_refused = 1;
            __atomic_store_n(&s_tell, TELL_REFUSED, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&tp_g.lock);
    }
    tell_now(ok);
}

/* Step 1: the new lease from the stage, or -1. Blocks at most TP_RETARGET_WAIT_MS. *rotation: its
 * screen's, when the session named one (tp_retarget_answer_ok). */
static int fetch_lease(int* rotation) {
    const char* path = getenv(TP_STAGE_SOCK_ENV);
    char buf[64];
    int fds[TP_PROTO_MAX_FDS];
    int nfds = 0, cut = 0, i, fd, r, lease = -1;
    ssize_t n;
    struct pollfd p;
    *rotation = -1;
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
    if (n > 0 && !cut && nfds >= 1 && tp_retarget_answer_ok(buf, (long)n, rotation)) lease = fds[0];
    for (i = 0; i < nfds; i++)
        if (fds[i] != lease) close(fds[i]);
    return lease;
}

/* A program that starts its video afresh after a resume, or a new process of the same launch, copies the
 * inherited descriptor, which tp_retarget leaves alone. A revoked lease lists no screen there, so such a
 * program would end before any call that could fail and be re-targeted. */
void tp_retarget_reopen(int fd) {
    drmModeResPtr res;
    int gone, lease, flags, rotation;
    if (tp_g.forked || !tp_retarget_possible()) return;
    tp_real_resolve();
    if (tp_real.drmModeGetResources == NULL || (res = tp_real.drmModeGetResources(fd)) == NULL) return;
    gone = res->count_crtcs <= 0 && res->count_connectors <= 0;
    drmModeFreeResources(res);
    if (!gone) return;
    lease = fetch_lease(&rotation);
    if (lease < 0) {
        tp_log("the card opened again: its lease is gone, and the stage has no new one");
        return;
    }
    flags = fcntl(fd, F_GETFD);
    if (dup3(lease, fd, (flags >= 0 && (flags & FD_CLOEXEC)) ? O_CLOEXEC : 0) < 0) {
        tp_log("the card opened again: dup3 onto descriptor %d failed: %s", fd, strerror(errno));
    } else {
        tp_log("the card opened again: on the new lease");
        /* The program finds that screen by itself, as at a launch, so no flip fails that tp_retarget would
         * tell of: unheard, the stage would take a move to another screen for failed and close it. */
        if (rotation >= 0 && !tell_stage(TP_RETARGET_SHOWN)) tp_log("the card opened again: the stage was not told");
    }
    close(lease);
}

/* What the game last showed, kept across the teardown. */
typedef struct {
    uint32_t crtc;
    uint32_t fb;
    int have_setcrtc;
    uint32_t conns[8];
    int conn_count;
    drmModeModeInfo mode;
    uint32_t plane;        /* its frames' plane (atomic); 0: not known */
    int plane_turn;        /* and the turn that plane made, clockwise */
    uint32_t pic_w, pic_h; /* the size it showed the frame at; 0: not known */
} last_state;

static last_state s_home; /* the game's own screen, kept while it is on another */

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

/* tp_g.lock held: whether the lease on fd is of another screen than the game's own (st), or of another TV
 * on the same connector that does not list the game's mode, which the game's own did (a mode that one did
 * not list either says nothing: tp_retarget_note_listed_locked). Then tp_g.moved names its connector, its CRTC
 * and its preferred mode (hdisplay 0 when it lists none). */
static int other_screen(int fd, const last_state* st) {
    const uint32_t conn = st->conn_count > 0 ? st->conns[0] : s_lease_conn;
    const uint32_t crtc = st->crtc != 0 ? st->crtc : s_lease_crtc;
    const drmModeModeInfo* mode = NULL;
    drmModeResPtr res = tp_real.drmModeGetResources != NULL ? tp_real.drmModeGetResources(fd) : NULL;
    drmModeConnectorPtr c = NULL;
    uint32_t to_conn, to_crtc;
    int same, i, moved;
    if (res == NULL) return 0;
    if (res->count_connectors <= 0 || res->count_crtcs <= 0) {
        drmModeFreeResources(res);
        return 0;
    }
    same = tp_retarget_same_screen(conn, crtc, res->connectors, res->count_connectors, res->crtcs, res->count_crtcs);
    to_conn = same && conn != 0 ? conn : res->connectors[0];
    to_crtc = same && crtc != 0 ? crtc : res->crtcs[0];
    drmModeFreeResources(res);
    if (st->have_setcrtc) mode = &st->mode;
    else if (s_mode_last >= 0 && s_modes[s_mode_last].used) mode = &s_modes[s_mode_last].mode;
    if (mode != NULL && s_unlisted.used && same_mode(mode, &s_unlisted.mode)) mode = NULL;
    if (tp_real.drmModeGetConnectorCurrent != NULL) c = tp_real.drmModeGetConnectorCurrent(fd, to_conn);
    if (c != NULL && c->count_modes <= 0 && tp_real.drmModeGetConnector != NULL) { /* not probed yet */
        drmModeFreeConnector(c);
        c = tp_real.drmModeGetConnector(fd, to_conn);
    }
    moved = !same || (c != NULL && c->count_modes > 0 && mode != NULL && !lists_mode(c, mode));
    if (moved) {
        tp_g.moved.game_crtc = crtc;
        tp_g.moved.crtc = to_crtc;
        tp_g.moved.conn = to_conn;
        memset(&tp_g.moved.mode, 0, sizeof(tp_g.moved.mode));
        for (i = 0; c != NULL && i < c->count_modes; i++) {
            if (i == 0) tp_g.moved.mode = c->modes[0];
            if (!(c->modes[i].type & DRM_MODE_TYPE_PREFERRED)) continue;
            tp_g.moved.mode = c->modes[i];
            break;
        }
    }
    if (c != NULL) drmModeFreeConnector(c);
    return moved;
}

/* tp_g.lock held: the copy's turn for the screen the stage named, whose rotation is session degrees
 * (counter-clockwise). The picture in the game's frames keeps the turn it had: the launch's, the hook's
 * own copy's undone, or the one its SDL last made by itself, which it no longer changes (launch.json's
 * sdl_program is 0 after a move); on another screen the plane's rotation, which went with the old plane, is
 * the copy's to make too. A program whose turn the hook owns takes it there (turn_kms.c). */
static void turn_for_screen(int rotation, int moved, int plane_turn) {
    if (tp_turn_live_locked(rotation, 0)) return;
    tp_retarget_turn(tp_panel_rotation(getenv("THIMSY_PANEL_ROTATION")), tp_g.panel_rotation,
                     moved ? plane_turn : 0, tp_turn_clockwise(rotation), &tp_g.turn_base,
                     &tp_g.live_turn_delta);
    tp_g.turn_frames = 0; /* log the copy's new angle once */
}

static void note_refresh(const drmModeModeInfo* m) {
    if (m->vrefresh == 0) return;
    tp_g.shade.frame_period_ns = 1000000000LL / m->vrefresh;
    tp_g.menu.frame_period_ns = tp_g.shade.frame_period_ns;
}

/* Step 5 on another screen, tp_g.lock held: the game's last frame, copied, with the screen's own mode.
 * 1 when lit. */
static int light_moved(int fd, uint32_t fb) {
    uint32_t conn = tp_g.moved.conn, shown;
    drmModeModeInfo mode = tp_g.moved.mode;
    if (fb == 0 || tp_real.drmModeSetCrtc == NULL) return 0;
    shown = tp_turn_frame_locked(fd, fb);
    if (shown == 0) return 0;
    if (tp_real.drmModeSetCrtc(fd, tp_g.moved.crtc, shown, 0, 0, &conn, 1, &mode) != 0) {
        tp_turn_refused_locked("the other screen refused its mode or the copy's buffer");
        return 0;
    }
    tp_g.last_shown_fb = shown;
    return 1;
}

int tp_retarget(int fd, int err) {
    tp_fb snaps[TP_FB_MAX];
    int dmabuf[TP_FB_MAX][4];
    last_state st;
    tp_idmap old_fbs;       /* the game's ids before this re-target (none before the first) */
    uint32_t last_fb = 0;   /* the framebuffer last shown, on the new lease */
    struct stat old_file;   /* the old lease's */
    int n = 0, made = 0, i, k, flags, lease, lit, have_old, rotation, moved, refused, own;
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

    lease = fetch_lease(&rotation);   /* outside the lock: the hook's thread goes on meanwhile */
    if (lease < 0) {
        tp_log("re-target: no new lease from the stage (%s)", strerror(err));
        return 0;
    }

    pthread_mutex_lock(&tp_g.lock);
    /* Step 2. */
    if (tp_g.moved.on) {
        st = s_home;
    } else {
        memset(&st, 0, sizeof(st));
        st.crtc = tp_g.crtc_id;
        st.have_setcrtc = tp_g.have_setcrtc;
        st.conn_count = tp_g.setcrtc_conn_count > 8 ? 8 : tp_g.setcrtc_conn_count;
        for (i = 0; i < st.conn_count; i++) st.conns[i] = tp_g.setcrtc_conn[i];
        st.mode = tp_g.setcrtc_mode;
        st.plane = tp_turn_registered_locked(fd) ? tp_turn_prog_plane_locked() : 0;
        if (st.plane == 0) st.plane = tp_g.show_plane;
        st.plane_turn = tp_g.plane_rotation;
        if ((tp_g.plane_rect_mask & 0xffu) == 0xffu && tp_g.plane_rect[6] <= 0xffffu && tp_g.plane_rect[7] <= 0xffffu &&
            tp_g.plane_rect[7] != 0) {
            /* The frame's shape, before a turn the plane made. */
            const int swaps = tp_turn_swaps(st.plane_turn);
            st.pic_w = (uint32_t)tp_g.plane_rect[swaps ? 7 : 6];
            st.pic_h = (uint32_t)tp_g.plane_rect[swaps ? 6 : 7];
        }
    }
    st.fb = tp_g.last_game_fb;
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
    moved = other_screen(fd, &st);
    own = tp_turn_any() && tp_turn_registered_locked(fd);
    if (tp_g.moved.on && !moved) { /* on its own screen again */
        memcpy(tp_g.setcrtc_conn, st.conns, sizeof(tp_g.setcrtc_conn));
        tp_g.setcrtc_conn_count = st.conn_count;
        tp_g.setcrtc_mode = st.mode;
        note_refresh(&st.mode);
        tp_display_moved_locked(fd, 0);
        if (own) tp_g.turn_deg = tp_g.live_turn_delta = 0; /* set again with each turned commit */
        else tp_shade_own_end_locked(); /* allowed for the other screen */
    }
    if (rotation >= 0) turn_for_screen(rotation, moved, st.plane_turn);
    __atomic_store_n(&tp_g.moved.on, moved, __ATOMIC_RELEASE);
    refused = 0;
    if (moved) {
        s_home = st;
        tp_g.moved.game_plane = st.plane;
        tp_g.turn_fence = -1;
        tp_g.plane_rotation = own ? 0 : st.plane_turn; /* the picture is drawn for it still (the shader) */
        tp_shade_own_allow_locked(); /* a Vulkan game has no display, and no game's GBM device serves here */
        if (tp_turn_any()) tp_turn_select_locked(fd);
        tp_g.moved.rotation = rotation >= 0 ? tp_turn_clockwise(rotation) : tp_g.panel_rotation;
        tp_g.moved.pic_w = st.pic_w;
        tp_g.moved.pic_h = st.pic_h;
        tp_g.crtc_id = tp_g.moved.crtc;
        tp_g.setcrtc_conn[0] = tp_g.moved.conn;
        tp_g.setcrtc_conn_count = 1;
        tp_g.setcrtc_mode = tp_g.moved.mode;
        tp_g.have_setcrtc = 1;
        note_refresh(&tp_g.moved.mode);
        refused = !tp_display_moved_locked(fd, tp_g.moved.conn) || tp_g.moved.mode.hdisplay == 0;
        lit = !refused && light_moved(fd, last_fb);
        if (tp_g.turn_failed) refused = 1;
    } else {
        lit = light(fd, &st, last_fb);
    }
    if (lit) tp_display_lit_locked(fd, tp_g.crtc_id);
    s_refused = refused;
    __atomic_store_n(&s_tell, refused ? TELL_REFUSED : rotation >= 0 ? TELL_SHOWN : TELL_NOTHING, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&tp_g.lock);
    tell_now(lit);
    if (moved)
        tp_log("re-target: another screen, connector %u at %ux%u: %s", (unsigned)tp_g.moved.conn,
               (unsigned)tp_g.moved.mode.hdisplay, (unsigned)tp_g.moved.mode.vdisplay,
               refused ? "the game cannot be shown there" : "the game's frames are fitted into it");
    tp_log("re-target: the game is on its new lease (descriptor %d): %d of %d framebuffers made again, %s", fd,
           made, n, lit ? "the screen lit" : "the screen left to its next mode set");
    return !refused;
}
