/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The menu plane's KMS side inside the game (docs/linux/overlay.md 2A.3 to 2A.6, 4.3, 4.4): the
 * menu buffers (dumb buffers with ADDFB2 on the game's fd, VOP2's linear set, Nano's AFBC buffers
 * imported), the planes read lazily at the first summon with the universal-planes cap (and the
 * atomic cap unless the menu takes RK3326's cursor plane), the legacy flip turned into an atomic
 * commit while the menu changes, the menu added to an atomic game's own commit, the hook's blocking
 * solo commits with no event, path (b)'s drmModeSetPlane and its vblank, path (d)'s takeover of the
 * primary and its put-back, the frozen frame, the mode set, the pause gate, and the core's events
 * sent as overlay.sock lines; and the CPU Quick Menu's two XBGR8888 dumb buffers for thimsy-rescue,
 * with its lines on rescue.sock (overlay.md 8.1, W40-D13b). The decisions are core/menu.c's; this
 * file only carries them out.
 *
 * Nothing here runs per frame while the menu is hidden: the interposers call in only while
 * tp_menu_live(), an atomic flag, is set (Z6).
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>

#include <drm_fourcc.h>

#include "shell/hook.h"

#define PROBE_MAX 32
#define RETRY_SOLO_NS (100LL * 1000 * 1000)
#define RETRY_SETS_NS (1000LL * 1000 * 1000)
#define KEEP_TRIES 20 /* 2 s of RETRY_SOLO_NS */
#define NANO_ANSWER_NS (3LL * 1000 * 1000 * 1000) /* its GPU starts with the first menu */

static int s_live; /* atomic: tp_menu_busy */
static int s_gate; /* atomic: the gate holds */
static pthread_mutex_t s_gate_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_gate_cond = PTHREAD_COND_INITIALIZER;
static char s_last_path[TP_PROTO_LINE_MAX];

#define M (&tp_g.menu)
#define MK (&tp_g.mk)

/* ---- The gate and the live flag --------------------------------------------------------------- */

int tp_menu_live(void) { return __atomic_load_n(&s_live, __ATOMIC_ACQUIRE); }

TP_EXPORT int thimsy_plane_rotation(void) {
    return __atomic_load_n(&tp_g.live_rotation, __ATOMIC_ACQUIRE);
}

TP_EXPORT void thimsy_plane_turn_copy(int clockwise) {
    const int delta = clockwise == 90 || clockwise == 180 || clockwise == 270 ? clockwise : 0;
    tp_hook_start();
    pthread_mutex_lock(&tp_g.lock);
    /* SDL's frames keep the picture at its launch turn (its renderer turned it so), whatever
     * `rotation` said: the shader goes back to that turn, and the copy turns the rest. */
    tp_g.panel_rotation = tp_panel_rotation(getenv("THIMSY_PANEL_ROTATION"));
    if (tp_g.live_turn_delta != delta) {
        tp_g.live_turn_delta = delta;
        tp_g.turn_frames = 0; /* log the copy's new angle once */
        tp_log("live turn: %d degrees clockwise, asked by Thimsy's SDL (launch turn %d)", delta, tp_g.turn_deg);
    }
    pthread_mutex_unlock(&tp_g.lock);
}

void tp_menu_gate_wait(void) {
    if (!__atomic_load_n(&s_gate, __ATOMIC_ACQUIRE) || tp_g.forked) return;
    if (tp_g.thread_started && pthread_equal(pthread_self(), tp_g.thread)) return;
    pthread_mutex_lock(&s_gate_lock);
    while (__atomic_load_n(&s_gate, __ATOMIC_ACQUIRE)) pthread_cond_wait(&s_gate_cond, &s_gate_lock);
    pthread_mutex_unlock(&s_gate_lock);
}

static void wake_thread(void) {
    uint64_t one = 1;
    if (tp_g.wake_fd >= 0 && write(tp_g.wake_fd, &one, sizeof(one)) < 0) {
    }
}

/* Thimsy's SDL's listener (thimsy_plane_gate_listener, plane.h), under s_gate_lock: told each change
 * of the gate, by the hook's thread after it released tp_g.lock (tp_menu_gate_notify). s_gate_told
 * is the state it was last told; a new listener starts from "lifted". */
static void (*s_gate_fn)(int held, void* user);
static void* s_gate_user;
static int s_gate_told;
static int s_gate_in_call; /* the hook's thread is in the listener */
static int s_gate_listening; /* atomic: a listener is set (the hook thread's check per wake-up) */

/* tp_g.lock held (tp_menu_drain_locked), on the hook's thread or on the game's render thread. */
static void gate_set(int on) {
    int was;
    pthread_mutex_lock(&s_gate_lock);
    was = __atomic_load_n(&s_gate, __ATOMIC_ACQUIRE);
    __atomic_store_n(&s_gate, on ? 1 : 0, __ATOMIC_RELEASE);
    if (!on) pthread_cond_broadcast(&s_gate_cond);
    pthread_mutex_unlock(&s_gate_lock);
    tp_log("pause gate %s", on ? "closed" : "lifted");
    /* The listener is not called here: it takes SDL's audio locks, and this thread holds tp_g.lock,
     * which the game's render thread waits for in its swap (a lock-order cycle through the game's
     * own mutexes). The hook's thread tells it once tp_g.lock is released; wake it for a change made
     * on the game's thread. */
    if (was != (on ? 1 : 0)) wake_thread();
}

void tp_menu_gate_notify(void) {
    void (*fn)(int, void*);
    void* user;
    int held;
    if (!__atomic_load_n(&s_gate_listening, __ATOMIC_ACQUIRE)) return; /* no listener: one load */
    pthread_mutex_lock(&s_gate_lock);
    fn = s_gate_fn;
    user = s_gate_user;
    held = __atomic_load_n(&s_gate, __ATOMIC_ACQUIRE);
    if (fn == NULL || held == s_gate_told) {
        pthread_mutex_unlock(&s_gate_lock);
        return;
    }
    s_gate_told = held;
    s_gate_in_call = 1;
    pthread_mutex_unlock(&s_gate_lock);
    /* Outside every hook lock; only the hook's thread calls this, so the calls keep their order. */
    fn(held, user);
    pthread_mutex_lock(&s_gate_lock);
    s_gate_in_call = 0;
    pthread_cond_broadcast(&s_gate_cond); /* a removal waiting below; gated threads re-check s_gate */
    pthread_mutex_unlock(&s_gate_lock);
}

TP_EXPORT void thimsy_plane_gate_listener(void (*fn)(int held, void* user), void* user) {
    const int on_hook_thread = tp_g.thread_started && pthread_equal(pthread_self(), tp_g.thread);
    pthread_mutex_lock(&s_gate_lock);
    /* A listener being replaced or removed is not running when this returns (SDL frees what it
     * reaches next), unless the listener itself is the caller. */
    while (s_gate_in_call && !on_hook_thread) pthread_cond_wait(&s_gate_cond, &s_gate_lock);
    s_gate_fn = fn;
    s_gate_user = user;
    s_gate_told = 0;
    __atomic_store_n(&s_gate_listening, fn != NULL, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&s_gate_lock);
    if (fn != NULL && __atomic_load_n(&s_gate, __ATOMIC_ACQUIRE)) wake_thread(); /* held already: tell it */
}

/* ---- Buffers ---------------------------------------------------------------------------------- */

static int fd_ok(void) { return tp_g.drm_fd >= 0; }

static void free_buf(int idx) {
    tp_menu_buf* b = &MK->bufs[idx];
    const uint32_t gen = b->gen;
    if (b->fb_id == 0 && b->handle == 0) return;
    tp_menu_quad_drop_locked(idx);
    if (fd_ok()) {
        if (b->fb_opaque && b->fb_opaque != b->fb_id && tp_real.drmModeRmFB) tp_real.drmModeRmFB(tp_g.drm_fd, b->fb_opaque);
        if (b->fb_id && b->given == TP_FB_OWN && tp_real.drmModeRmFB) tp_real.drmModeRmFB(tp_g.drm_fd, b->fb_id);
        if (b->handle && b->dumb) {
            struct drm_mode_destroy_dumb dd;
            memset(&dd, 0, sizeof(dd));
            dd.handle = b->handle;
            drmIoctl(tp_g.drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
        } else if (b->handle) {
            struct drm_gem_close gc;
            memset(&gc, 0, sizeof(gc));
            gc.handle = b->handle;
            drmIoctl(tp_g.drm_fd, DRM_IOCTL_GEM_CLOSE, &gc);
        }
    }
    memset(b, 0, sizeof(*b));
    b->image = EGL_NO_IMAGE_KHR;
    b->gen = gen + 1;
}

static void drop_set(int first) {
    int i;
    for (i = first; i < first + TP_MENU_SET_SIZE; i++) free_buf(i);
    tp_menu_set_dropped(M, first);
}

/* A framebuffer in format on b's memory. 0, or libdrm's error with *id 0. */
static int add_fb(const tp_menu_buf* b, uint32_t format, uint32_t* id) {
    const uint32_t handles[4] = {b->handle, 0, 0, 0}, pitches[4] = {b->pitch, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
    const uint64_t mods[4] = {b->modifier, 0, 0, 0};
    int r = -ENOSYS;
    if (b->modifier != DRM_FORMAT_MOD_LINEAR) {
        if (tp_real.drmModeAddFB2WithModifiers)
            r = tp_real.drmModeAddFB2WithModifiers(tp_g.drm_fd, b->w, b->h, format, handles, pitches, offsets, mods, id,
                                                   DRM_MODE_FB_MODIFIERS);
    } else if (tp_real.drmModeAddFB2) {
        r = tp_real.drmModeAddFB2(tp_g.drm_fd, b->w, b->h, format, handles, pitches, offsets, id, 0);
    }
    if (r != 0) *id = 0;
    return r;
}

/* Buffer idx can be named in a commit: its framebuffer, made again where the last one was given up. */
static int ensure_fb(int idx) {
    tp_menu_buf* b = &MK->bufs[idx];
    uint32_t id = 0;
    if (b->fb_id == 0) return 0;
    if (b->given != TP_FB_GONE) return 1;
    if (add_fb(b, b->format, &id) != 0) return 0;
    b->fb_id = id;
    b->given = TP_FB_OWN;
    return 1;
}

/* A linear 32-bit dumb buffer of w x h on the game's fd (overlay.md 2A.3: needs no master), with a
 * framebuffer in format: the overlay's ARGB8888, or the CPU menu's XBGR8888 (its RGBX bytes). */
static int make_dumb(int idx, uint32_t w, uint32_t h, uint32_t format) {
    tp_menu_buf* b = &MK->bufs[idx];
    struct drm_mode_create_dumb cd;
    free_buf(idx);
    memset(&cd, 0, sizeof(cd));
    cd.width = w;
    cd.height = h;
    cd.bpp = 32;
    if (drmIoctl(tp_g.drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) != 0) return 0;
    b->handle = cd.handle;
    b->dumb = 1;
    b->w = w;
    b->h = h;
    b->pitch = cd.pitch;
    b->format = format;
    b->modifier = DRM_FORMAT_MOD_LINEAR;
    if (add_fb(b, format, &b->fb_id) != 0) {
        free_buf(idx);
        return 0;
    }
    return 1;
}

/* Path (d) puts the buffer on the primary as an opaque frame: XRGB8888 on the same memory. The CPU
 * menu's XBGR8888 has no alpha: its own framebuffer is the opaque one. */
static int ensure_opaque(int idx) {
    tp_menu_buf* b = &MK->bufs[idx];
    if (b->fb_opaque) return 1;
    if (b->handle == 0) return 0;
    if (b->format != DRM_FORMAT_ARGB8888 && b->modifier == DRM_FORMAT_MOD_LINEAR) {
        b->fb_opaque = b->fb_id;
        return b->fb_opaque != 0;
    }
    return add_fb(b, DRM_FORMAT_XRGB8888, &b->fb_opaque) == 0;
}

static int export_fd(uint32_t handle) {
    int fd = -1;
    if (drmPrimeHandleToFD(tp_g.drm_fd, handle, DRM_CLOEXEC | DRM_RDWR, &fd) != 0) return -1;
    return fd;
}

/* Makes three dumb buffers at the mode's size into the set at first and sends them. */
static int make_dumb_set(int first, tp_alpha_form alpha) {
    char line[TP_PROTO_LINE_MAX];
    int fds[TP_MENU_SET_SIZE] = {-1, -1, -1};
    int i, ok = 1;
    if (!fd_ok() || MK->mode_w == 0 || MK->mode_h == 0) return 0;
    for (i = 0; i < TP_MENU_SET_SIZE && ok; i++) {
        ok = make_dumb(first + i, MK->mode_w, MK->mode_h, DRM_FORMAT_ARGB8888);
        if (ok) fds[i] = export_fd(MK->bufs[first + i].handle);
        if (fds[i] < 0) ok = 0;
    }
    if (ok) {
        const tp_menu_buf* b = &MK->bufs[first];
        tp_proto_buffers(line, sizeof(line), first, TP_MENU_SET_SIZE, b->format, b->modifier, b->w, b->h, b->pitch, alpha);
        ok = tp_overlay_send_fds(line, fds, TP_MENU_SET_SIZE);
    }
    for (i = 0; i < TP_MENU_SET_SIZE; i++)
        if (fds[i] >= 0) close(fds[i]);
    if (!ok) {
        drop_set(first);
        tp_log("could not make or send the menu buffers at %d", first);
        return 0;
    }
    tp_menu_set_made(M, first, TP_MENU_SET_SIZE);
    return 1;
}

/* The mode's size set 0 was made at, or asked of Nano at with `alloc` (while MK->set0_sent). */
static uint32_t s_set0_w, s_set0_h;

/* Set 0 to this connection: the hook's dumb buffers, or `alloc` for Nano's AFBC ones. What could not
 * be made or sent (no memory, a full socket) leaves set0_sent 0, and tp_menu_thread_locked tries again. */
static void send_set0(void) {
    char line[TP_PROTO_LINE_MAX];
    MK->set0_sent = 0;
    MK->sets_retry_ns = tp_now_ns() + RETRY_SETS_NS;
    if (!fd_ok() || MK->mode_w == 0 || MK->mode_h == 0 || tp_overlay_fd() < 0) return;
    s_set0_w = MK->mode_w;
    s_set0_h = MK->mode_h;
    if (MK->set0_nano) {
        drop_set(0); /* a new overlay draws into buffers of its own */
        tp_proto_alloc(line, sizeof(line), 0, TP_MENU_SET_SIZE, DRM_FORMAT_ARGB8888, MK->mode_w, MK->mode_h,
                       TP_ALPHA_PREMULT, MK->afbc_mods, MK->afbc_count);
        MK->set0_sent = tp_overlay_send_fds(line, NULL, 0);
    } else {
        MK->set0_sent = make_dumb_set(0, MK->alpha);
    }
}

static void set_facts(void);

/* The AFBC plane cannot be used without Nano's buffers: the hook's own linear ones instead, and a
 * path that takes them (set_facts), until another overlay connects. */
static void without_nano_set(const char* why) {
    tp_log("%s: the menu goes on in the hook's own buffers, not on its AFBC plane", why);
    MK->nano_failed = 1;
    MK->set0_nano = 0;
    MK->alpha = TP_ALPHA_PREMULT;
    drop_set(0);
    send_set0();
    set_facts();
}

/* Nano's answer to `alloc`: its AFBC buffers, imported on the game's fd. */
static void take_nano_buffers(const tp_msg* m, const int* fds, int nfds) {
    int i;
    if (!MK->set0_nano || m->first != 0 || nfds != m->n || !fd_ok()) {
        tp_log("ignored a `buffers` line the hook did not ask for");
        return;
    }
    if (m->w != s_set0_w || m->h != s_set0_h) {
        tp_log("ignored buffers for the mode before this one"); /* the answer to the last `alloc` follows */
        return;
    }
    if (M->plane >= 0 && M->plane < TP_MENU_SET_SIZE) {
        tp_log("ignored new buffers while the old ones are on screen");
        return;
    }
    drop_set(0);
    for (i = 0; i < m->n; i++) {
        tp_menu_buf* b = &MK->bufs[i];
        if (drmPrimeFDToHandle(tp_g.drm_fd, fds[i], &b->handle) != 0) break;
        b->w = m->w;
        b->h = m->h;
        b->pitch = m->pitch;
        b->format = m->format;
        b->modifier = m->modifier;
        if (add_fb(b, m->format, &b->fb_id) != 0) break;
    }
    if (i < m->n) {
        tp_log("Nano's buffer %d cannot be imported or added", i);
        without_nano_set("Nano's buffers are refused");
        return;
    }
    MK->alpha = m->alpha;
    tp_menu_set_made(M, 0, m->n);
}

/* The CPU menu's two buffers (W40-D13b): XBGR8888 dumb buffers at the mode's size, sent to
 * thimsy-rescue as its answer to `alloc`. Never made over ones still on screen. */
static void free_rescue(void) {
    int i;
    for (i = TP_MENU_RESCUE_FIRST; i < TP_MENU_SLOTS; i++) free_buf(i);
    tp_menu_rescue_dropped(M);
}

static int rescue_made(void) { return MK->bufs[TP_MENU_RESCUE_FIRST].fb_id != 0; }

/* The rescue's link was told the mode at its `hello`: another size starts it again. */
static void rescue_check_mode(void) {
    if (!M->rescue_connected || MK->rescue_hang_up) return;
    if (MK->rescue_w == MK->mode_w && MK->rescue_h == MK->mode_h) return;
    MK->rescue_hang_up = 1;
    wake_thread();
}

static void make_rescue_set(void) {
    char line[TP_PROTO_LINE_MAX];
    int fds[TP_RESCUE_BUFS], i, ok = 1;
    if (!fd_ok() || MK->mode_w == 0 || MK->mode_h == 0 || tp_menu_rescue_on_screen(M)) return;
    for (i = 0; i < TP_RESCUE_BUFS; i++) fds[i] = -1;
    for (i = 0; i < TP_RESCUE_BUFS && ok; i++) {
        ok = make_dumb(TP_MENU_RESCUE_FIRST + i, MK->mode_w, MK->mode_h, TP_RESCUE_FORMAT);
        if (ok) fds[i] = export_fd(MK->bufs[TP_MENU_RESCUE_FIRST + i].handle);
        if (fds[i] < 0) ok = 0;
    }
    if (ok) {
        const tp_menu_buf* b = &MK->bufs[TP_MENU_RESCUE_FIRST];
        tp_rescue_buffers(line, sizeof(line), b->w, b->h, b->pitch);
        ok = tp_rescue_send(line, fds, TP_RESCUE_BUFS);
    }
    for (i = 0; i < TP_RESCUE_BUFS; i++)
        if (fds[i] >= 0) close(fds[i]);
    if (!ok) {
        free_rescue();
        tp_log("could not make or send the CPU menu's buffers");
        MK->rescue_hang_up = 2; /* it asks once per connection */
        wake_thread();
        return;
    }
    tp_menu_rescue_made(M);
}

/* ---- Reading the planes ----------------------------------------------------------------------- */

typedef struct {
    tp_plane_info info;
    tp_plane_props props;
} probed_plane;

static void read_driver(void) {
    drmVersionPtr v;
    if (MK->driver[0] || !fd_ok()) return;
    v = drmGetVersion(tp_g.drm_fd);
    if (v == NULL) return;
    if (v->name) snprintf(MK->driver, sizeof(MK->driver), "%s", v->name);
    drmFreeVersion(v);
}

/* The CRTC the menu is on, or will be. */
static uint32_t menu_crtc(void) { return MK->crtc ? MK->crtc : tp_g.crtc_id; }

/* The plane an atomic game's frames are on, while they are on the menu's CRTC: a game on two screens shows
 * one on each in turn. 0 for none, or a legacy game's. */
static uint32_t game_shown(void) { return tp_g.crtc_id == menu_crtc() ? tp_g.show_plane : 0; }

/* The game went on to another CRTC and the menu's is dark. While both are lit (a game on two screens)
 * the menu stays where it is, whichever the game named last. */
static int crtc_moved(void) {
    drmModeCrtcPtr c;
    int lit;
    if (MK->crtc == 0 || tp_g.crtc_id == 0 || MK->crtc == tp_g.crtc_id || !fd_ok()) return 0;
    c = tp_real_get_crtc(tp_g.drm_fd, MK->crtc);
    if (c == NULL) return 1;
    lit = c->mode_valid;
    drmModeFreeCrtc(c);
    return !lit;
}

/* The CRTC's mode size; 1 when it changed. */
static int read_mode(void) {
    uint32_t w = 0, h = 0;
    drmModeCrtcPtr c;
    int changed;
    if (!fd_ok() || menu_crtc() == 0) return 0;
    c = tp_real_get_crtc(tp_g.drm_fd, menu_crtc());
    if (c != NULL) {
        if (c->mode_valid) {
            w = c->mode.hdisplay;
            h = c->mode.vdisplay;
            if (c->mode.vrefresh > 0) tp_g.menu.frame_period_ns = 1000000000LL / c->mode.vrefresh;
        }
        drmModeFreeCrtc(c);
    }
    if ((w == 0 || h == 0) && tp_g.have_setcrtc) {
        w = tp_g.setcrtc_mode.hdisplay;
        h = tp_g.setcrtc_mode.vdisplay;
    }
    if (w == 0 || h == 0) return 0;
    changed = MK->mode_w != 0 && (MK->mode_w != w || MK->mode_h != h);
    MK->mode_w = w;
    MK->mode_h = h;
    return changed;
}

/* Reads the mode again and says whether set 0 was made at another size. Asked of the size set 0
 * was sent at, not of read_mode()'s own answer: that answer goes to whoever reads first after a
 * change, and with the CPU menu connected tp_menu_mode_changed_locked reads before
 * tp_menu_after_modeset_locked and long before the next summon (as probe() does at the first
 * summon), so the overlay's buffers stayed at the old mode's size. */
static int set0_outgrown(void) {
    read_mode();
    return MK->set0_sent && (s_set0_w != MK->mode_w || s_set0_h != MK->mode_h);
}

static int crtc_index_of(uint32_t crtc_id) {
    drmModeResPtr res;
    int i, idx = -1;
    if (!fd_ok() || crtc_id == 0) return -1;
    res = drmModeGetResources(tp_g.drm_fd);
    if (res == NULL) return -1;
    for (i = 0; i < res->count_crtcs; i++)
        if (res->crtcs[i] == crtc_id) idx = i;
    drmModeFreeResources(res);
    return idx;
}

static int is_ours(uint32_t fb) {
    int i;
    if (fb == 0) return 0;
    for (i = 0; i < TP_MENU_SLOTS; i++) {
        const tp_menu_buf* b = &MK->bufs[i];
        if ((b->fb_id == fb && b->given != TP_FB_GONE) || b->fb_opaque == fb) return 1;
    }
    return 0;
}

int tp_menu_is_ours_locked(uint32_t fb) { return is_ours(fb); }

static void read_props(uint32_t id, probed_plane* pp) {
    drmModeObjectPropertiesPtr props = drmModeObjectGetProperties(tp_g.drm_fd, id, DRM_MODE_OBJECT_PLANE);
    uint32_t i;
    int k;
    if (props == NULL) return;
    for (i = 0; i < props->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(tp_g.drm_fd, props->props[i]);
        const uint64_t value = props->prop_values[i];
        if (p == NULL) continue;
        if (strcmp(p->name, "type") == 0) {
            pp->info.type = (int)value;
        } else if (strcmp(p->name, "FB_ID") == 0) {
            pp->props.fb_id = p->prop_id;
        } else if (strcmp(p->name, "CRTC_ID") == 0) {
            pp->props.crtc_id = p->prop_id;
        } else if (strcmp(p->name, "SRC_X") == 0) {
            pp->props.src_x = p->prop_id;
        } else if (strcmp(p->name, "SRC_Y") == 0) {
            pp->props.src_y = p->prop_id;
        } else if (strcmp(p->name, "SRC_W") == 0) {
            pp->props.src_w = p->prop_id;
        } else if (strcmp(p->name, "SRC_H") == 0) {
            pp->props.src_h = p->prop_id;
        } else if (strcmp(p->name, "CRTC_X") == 0) {
            pp->props.crtc_x = p->prop_id;
        } else if (strcmp(p->name, "CRTC_Y") == 0) {
            pp->props.crtc_y = p->prop_id;
        } else if (strcmp(p->name, "CRTC_W") == 0) {
            pp->props.crtc_w = p->prop_id;
        } else if (strcmp(p->name, "CRTC_H") == 0) {
            pp->props.crtc_h = p->prop_id;
        } else if (strcmp(p->name, "zpos") == 0) {
            pp->props.zpos = p->prop_id;
            pp->info.has_zpos = 1;
            pp->info.zpos_immutable = (p->flags & DRM_MODE_PROP_IMMUTABLE) != 0;
            pp->info.zpos_value = value;
            if ((p->flags & DRM_MODE_PROP_RANGE) && p->count_values >= 2) {
                pp->info.zpos_min = p->values[0];
                pp->info.zpos_max = p->values[1];
            } else {
                pp->info.zpos_min = pp->info.zpos_max = value;
            }
        } else if (strcmp(p->name, "rotation") == 0) {
            pp->props.rotation = p->prop_id;
        } else if (strcmp(p->name, "alpha") == 0) {
            pp->props.alpha = p->prop_id;
            pp->info.has_alpha = 1;
            pp->info.alpha_max = p->count_values >= 2 ? p->values[1] : 0xffff;
        } else if (strcmp(p->name, "pixel blend mode") == 0) {
            pp->props.blend = p->prop_id;
            pp->info.has_blend = 1;
            for (k = 0; k < p->count_enums; k++) {
                if (strcmp(p->enums[k].name, "Pre-multiplied") == 0) {
                    pp->info.blend_premult = p->enums[k].value;
                    pp->info.blend_premult_ok = 1;
                }
            }
        } else if (strcmp(p->name, "IN_FORMATS") == 0) {
            drmModePropertyBlobPtr blob = tp_real.drmModeGetPropertyBlob(tp_g.drm_fd, (uint32_t)value);
            if (blob != NULL) {
                tp_plane_read_in_formats(blob->data, blob->length, DRM_FORMAT_ARGB8888, &pp->info);
                tp_plane_read_in_formats_xrgb(blob->data, blob->length, &pp->info);
                drmModeFreePropertyBlob(blob);
            }
        }
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
}

/* Every plane this fd lists (overlay planes only before the universal-planes cap). */
static int read_planes(probed_plane* out, int max) {
    drmModePlaneResPtr res;
    uint32_t i, f;
    int n = 0;
    if (!fd_ok()) return 0;
    res = drmModeGetPlaneResources(tp_g.drm_fd);
    if (res == NULL) return 0;
    for (i = 0; i < res->count_planes && n < max; i++) {
        drmModePlanePtr pl = drmModeGetPlane(tp_g.drm_fd, res->planes[i]);
        probed_plane* pp = &out[n];
        if (pl == NULL) continue;
        memset(pp, 0, sizeof(*pp));
        pp->info.id = pl->plane_id;
        pp->info.type = TP_PLANE_OVERLAY;
        pp->info.possible_crtcs = pl->possible_crtcs;
        pp->info.crtc_id = pl->crtc_id;
        pp->info.fb_id = pl->fb_id;
        /* Without IN_FORMATS a listed format is taken as linear. */
        for (f = 0; f < pl->count_formats; f++) {
            if (pl->formats[f] == DRM_FORMAT_ARGB8888) pp->info.argb_linear = 1;
            if (pl->formats[f] == DRM_FORMAT_XRGB8888) pp->info.xrgb_linear = 1;
        }
        drmModeFreePlane(pl);
        read_props(pp->info.id, pp);
        n++;
    }
    drmModeFreePlaneResources(res);
    /* An atomic game's CRTC: the one its last frame is on. */
    if (tp_g.crtc_id == 0) {
        int j;
        for (j = 0; j < n; j++) {
            const uint32_t fb = out[j].info.fb_id;
            if (fb != 0 && (fb == tp_g.last_game_fb || fb == tp_g.last_shown_fb)) tp_g.crtc_id = out[j].info.crtc_id;
        }
    }
    /* The game's planes: those on its CRTC showing a framebuffer that is not the menu's. */
    {
        int j;
        for (j = 0; j < n; j++) {
            if (MK->left_fb != 0 && out[j].info.id == MK->left_plane && out[j].info.fb_id != MK->left_fb)
                MK->left_fb = 0; /* another picture is there now */
            out[j].info.game_uses = (game_shown() != 0 && out[j].info.id == game_shown()) ||
                                    (menu_crtc() != 0 && out[j].info.crtc_id == menu_crtc() &&
                                     out[j].info.fb_id != 0 && !is_ours(out[j].info.fb_id) &&
                                     !(MK->left_fb != 0 && out[j].info.id == MK->left_plane));
        }
    }
    return n;
}

static tp_alpha_form alpha_guess(const tp_plane_info* p) {
    if (p->has_blend && p->blend_premult_ok) return TP_ALPHA_PREMULT;
    if (strcmp(MK->driver, "sun4i-drm") == 0) return TP_ALPHA_STRAIGHT; /* TODO(Z1): confirmed on an H700 */
    return TP_ALPHA_PREMULT;
}

/* Set 0 is Nano's to make for this plane: AFBC, the only form an AFBC-only plane takes. */
static int wants_nano_set(const tp_plane_pick* k) {
    return k->kind == TP_PICK_PLANE && k->nano_allocates && !k->menu_on_primary && !MK->nano_failed;
}

static void keep_pick(const probed_plane* pl, int n, const tp_plane_pick* k) {
    MK->pick = *k;
    MK->menu_plane = k->menu >= 0 && k->menu < n ? pl[k->menu].info.id : 0;
    memset(&MK->menu_props, 0, sizeof(MK->menu_props));
    if (MK->menu_plane) MK->menu_props = pl[k->menu].props;
    MK->primary = k->primary >= 0 && k->primary < n ? pl[k->primary].info.id : 0;
    memset(&MK->primary_props, 0, sizeof(MK->primary_props));
    if (MK->primary) MK->primary_props = pl[k->primary].props;
    MK->primary_ok = MK->primary ? pl[k->primary].info.xrgb_linear : 0;
    MK->game_plane = k->game >= 0 && k->game < n ? pl[k->game].info.id : 0;
    MK->game_zpos_prop = MK->game_plane ? pl[k->game].props.zpos : 0;
    MK->game_zpos = MK->game_plane ? pl[k->game].info.zpos_value : 0;
    MK->afbc_count = 0;
    if (MK->menu_plane && pl[k->menu].info.afbc_count > 0) {
        MK->afbc_count = pl[k->menu].info.afbc_count;
        memcpy(MK->afbc_mods, pl[k->menu].info.afbc_mods, sizeof(uint64_t) * (size_t)MK->afbc_count);
    }
}

/* At connect: what this fd shows without new caps decides set 0's kind and the tentative path. */
static void pre_probe(void) {
    probed_plane pl[PROBE_MAX];
    tp_plane_info info[PROBE_MAX];
    tp_plane_pick k;
    int n, i;
    read_driver();
    if (crtc_moved()) MK->crtc = 0;
    n = read_planes(pl, PROBE_MAX);
    MK->crtc = menu_crtc();
    read_mode();
    MK->crtc_index = crtc_index_of(MK->crtc);
    for (i = 0; i < n; i++) info[i] = pl[i].info;
    tp_plane_pick_menu(info, n, MK->crtc_index, MK->crtc, MK->driver, &k);
    if (k.kind == TP_PICK_NONE && k.primary < 0 && MK->crtc_index >= 0) {
        /* A legacy game: only overlay planes are listed. The first that takes ARGB8888 linearly,
         * else one that takes only AFBC (VOP2's Cluster0). */
        int lin = -1, afbc = -1;
        for (i = 0; i < n; i++) {
            if (!(info[i].possible_crtcs & (1u << MK->crtc_index)) || info[i].game_uses ||
                tp_plane_busy_elsewhere(&info[i], MK->crtc))
                continue;
            if (info[i].argb_linear && lin < 0) lin = i;
            if (!info[i].argb_linear && info[i].argb_afbc && afbc < 0) afbc = i;
        }
        i = lin >= 0 ? lin : afbc;
        if (i >= 0) {
            k.kind = TP_PICK_PLANE;
            k.menu = i;
            k.nano_allocates = lin < 0;
            k.alpha = alpha_guess(&info[i]);
            snprintf(k.reason, sizeof(k.reason), "overlay plane %u%s (until the first summon reads the rest)",
                     (unsigned)info[i].id, k.nano_allocates ? " (AFBC)" : "");
        }
    }
    keep_pick(pl, n, &k);
    MK->set0_nano = wants_nano_set(&k);
    MK->alpha = MK->set0_nano ? TP_ALPHA_PREMULT : k.alpha;
}

static void set_facts(void) {
    tp_menu_facts f;
    memset(&f, 0, sizeof(f));
    f.menu_plane = MK->pick.kind == TP_PICK_PLANE && !(MK->nano_failed && MK->pick.nano_allocates);
    f.cursor_plane = MK->pick.kind == TP_PICK_CURSOR;
    f.atomic_ok = MK->caps_atomic == 1 || (MK->caps_atomic < 0 && !MK->x_name);
    f.universal_ok = MK->caps_universal != 0;
    f.legacy_solo = tp_g.have_setcrtc;
    f.primary_ok = MK->probed ? MK->primary_ok : 1; /* not read yet: assumed */
    f.have_display = tp_g.dpy != EGL_NO_DISPLAY;
    f.set0_linear = !MK->set0_nano;
    f.want_linear_set = MK->pick.menu_on_primary && MK->set0_nano;
    f.forced = MK->forced;
    snprintf(f.plane_reason, sizeof(f.plane_reason), "%s",
             MK->nano_failed ? "no AFBC buffers from Nano" : MK->pick.reason);
    tp_menu_set_facts(M, &f);
}

/* Sets the atomic cap (unless the game set it) and reads the planes' atomic property ids. */
static int ensure_atomic(void) {
    if (MK->game_atomic) MK->caps_atomic = 1;
    if (MK->caps_atomic < 0 && fd_ok()) {
        /* The kernel refuses it to a process whose name starts with X (drm_ioctl.c): path (c). */
        MK->caps_atomic = tp_real_set_client_cap(tp_g.drm_fd, DRM_CLIENT_CAP_ATOMIC, 1) == 0;
        if (!MK->caps_atomic) tp_log("DRM_CLIENT_CAP_ATOMIC refused");
        MK->probed = 0; /* the atomic properties are listed now */
    }
    return MK->caps_atomic == 1;
}

/* At the first summon: the caps, then every plane of the game's CRTC (overlay.md 4.3). */
static void probe(void) {
    probed_plane pl[PROBE_MAX];
    tp_plane_info info[PROBE_MAX];
    tp_plane_pick k;
    int n, i, want_nano;
    tp_alpha_form alpha;
    if (!fd_ok()) return;
    read_driver();
    if (MK->game_atomic) MK->caps_atomic = MK->caps_universal = 1;
    if (MK->caps_universal < 0)
        MK->caps_universal = tp_real_set_client_cap(tp_g.drm_fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) == 0;
    if (crtc_moved()) MK->crtc = 0;
    n = read_planes(pl, PROBE_MAX);
    MK->crtc = menu_crtc();
    MK->crtc_index = crtc_index_of(MK->crtc);
    for (i = 0; i < n; i++) info[i] = pl[i].info;
    tp_plane_pick_menu(info, n, MK->crtc_index, MK->crtc, MK->driver, &k);
    /* Path (b) never sets the atomic cap; everything else wants it (a, and d's solo commits). A
     * process whose name starts with X is refused it by the kernel: it is not asked for. */
    if (k.kind != TP_PICK_CURSOR && MK->caps_atomic < 0 && !MK->x_name) {
        ensure_atomic();
        if (MK->caps_atomic == 1) {
            n = read_planes(pl, PROBE_MAX);
            for (i = 0; i < n; i++) info[i] = pl[i].info;
            tp_plane_pick_menu(info, n, MK->crtc_index, MK->crtc, MK->driver, &k);
        }
    }
    keep_pick(pl, n, &k);
    MK->probed = n > 0 && MK->crtc_index >= 0; /* a read that failed is made again at the next summon */
    read_mode();
    tp_log("menu plane: %s", k.reason);
    /* Set 0 must suit the plane picked: Nano's AFBC for an AFBC-only plane, else the hook's linear
     * buffers in the plane's alpha form. Changed only while nothing of it is on screen. */
    want_nano = wants_nano_set(&k);
    alpha = want_nano ? TP_ALPHA_PREMULT : k.alpha;
    if (MK->set0_sent && (want_nano != MK->set0_nano || (!want_nano && alpha != MK->alpha)) && M->plane < 0) {
        MK->set0_nano = want_nano;
        MK->alpha = alpha;
        drop_set(0);
        send_set0();
    } else if (!MK->set0_sent) {
        MK->set0_nano = want_nano;
        MK->alpha = alpha;
    }
}

/* A summon (the first `pause on` or `show`): the caps and the planes, lazily; the mode again. */
static void summon_prepare(void) {
    if (!fd_ok()) return;
    /* The menu sees the game's flips only while it is up: its solo timer starts from the game's
     * last flip, which the shader's state notes on every flip anyway. */
    if (tp_g.shade.last_flip_ns > M->last_game_ns) M->last_game_ns = tp_g.shade.last_flip_ns;
    if (!MK->set0_sent) MK->sets_retry_ns = 0; /* needed now: tp_menu_thread_locked, next */
    if (!M->want_shown && !M->pause_on && M->plane < 0) {
        if (!MK->probed || crtc_moved()) probe();
        if (set0_outgrown()) {
            /* The game changed its mode while the menu was hidden: new buffers at the new size. */
            drop_set(TP_MENU_LINEAR_SET);
            drop_set(0);
            send_set0();
            tp_menu_new_config(M);
        }
    }
    set_facts();
}

/* ---- Commits ---------------------------------------------------------------------------------- */

static int atomic_ready(void) { return (MK->caps_atomic == 1 || MK->game_atomic) && MK->probed; }

static int need(drmModeAtomicReqPtr req, uint32_t obj, uint32_t prop, uint64_t v) {
    if (obj == 0 || prop == 0) return -1;
    return tp_real.drmModeAtomicAddProperty(req, obj, prop, v) < 0 ? -1 : 0;
}

static int opt(drmModeAtomicReqPtr req, uint32_t obj, uint32_t prop, uint64_t v) {
    if (obj == 0 || prop == 0) return 0;
    return tp_real.drmModeAtomicAddProperty(req, obj, prop, v) < 0 ? -1 : 0;
}

static int commit(drmModeAtomicReqPtr req, uint32_t flags, void* user_data) {
    return tp_real.drmModeAtomicCommit(tp_g.drm_fd, req, flags, user_data);
}

/* A commit that put buffer idx on the menu plane returned r (libdrm's -errno). It counts toward
 * the demotion only when it says the plane cannot be used: a TEST_ONLY refusal, or a real commit
 * refused for a reason other than a commit still in flight (EBUSY, a game that does not wait for
 * its event) or a signal (EINTR). A take-down (idx -1) never counts. */
static int is_refusal(int r, int idx, int test) {
    if (r == 0 || idx < 0 || r == -EINTR) return 0;
    return test || r != -EBUSY;
}

static void count_refusal(int r, int idx, int test) {
    if (is_refusal(r, idx, test)) tp_menu_refused(M);
}

/* The menu plane's state for buffer idx, or the plane taken down (idx -1, on the plane it is on). */
static int add_plane(drmModeAtomicReqPtr req, int idx) {
    const tp_menu_buf* b;
    const tp_plane_props* pp;
    uint32_t plane;
    int r = 0;
    if (idx < 0) {
        plane = MK->on_plane ? MK->on_plane : MK->menu_plane;
        pp = MK->on_plane ? &MK->on_props : &MK->menu_props;
        r |= need(req, plane, pp->fb_id, 0);
        r |= need(req, plane, pp->crtc_id, 0);
        /* The game's plane back where the game had it: another plane of its own may lie between. */
        if (MK->pick.set_game_zpos && MK->game_zpos != MK->pick.game_zpos)
            r |= opt(req, MK->game_plane, MK->game_zpos_prop, MK->game_zpos);
        return r;
    }
    b = &MK->bufs[idx];
    plane = MK->menu_plane;
    pp = &MK->menu_props;
    if (!ensure_fb(idx)) return -1;
    r |= need(req, plane, pp->fb_id, b->fb_id);
    r |= need(req, plane, pp->crtc_id, menu_crtc());
    r |= need(req, plane, pp->src_x, 0);
    r |= need(req, plane, pp->src_y, 0);
    r |= need(req, plane, pp->src_w, (uint64_t)b->w << 16);
    r |= need(req, plane, pp->src_h, (uint64_t)b->h << 16);
    r |= need(req, plane, pp->crtc_x, 0);
    r |= need(req, plane, pp->crtc_y, 0);
    r |= need(req, plane, pp->crtc_w, MK->mode_w);
    r |= need(req, plane, pp->crtc_h, MK->mode_h);
    /* A program before may have left the plane rotated (the kernel keeps a plane's values, and Nano
     * draws the menu in the panel's own orientation). */
    r |= opt(req, plane, pp->rotation, DRM_MODE_ROTATE_0);
    if (MK->pick.set_zpos) r |= opt(req, plane, pp->zpos, MK->pick.zpos);
    if (MK->pick.set_blend) r |= opt(req, plane, pp->blend, MK->pick.blend);
    if (MK->pick.set_alpha) r |= opt(req, plane, pp->alpha, MK->pick.alpha_value);
    if (MK->pick.set_game_zpos) r |= opt(req, MK->game_plane, MK->game_zpos_prop, MK->pick.game_zpos);
    return r;
}

static int s_on_idx = -1; /* the menu's buffer on its plane, -1 with none (tp_g.lock) */

static void note_on_plane(int idx) {
    int i;
    for (i = 0; i < TP_MENU_BUFS; i++)
        if (i != idx && MK->bufs[i].given == TP_FB_KEPT) MK->bufs[i].given = TP_FB_GONE;
    s_on_idx = idx;
    if (idx < 0) return;
    MK->on_plane = MK->menu_plane;
    MK->on_props = MK->menu_props;
    if (MK->left_plane == MK->on_plane) MK->left_fb = 0;
}

/* Gives a framebuffer up: it is the descriptor's no more, so nothing removes it when the game closes that
 * or is killed, and it goes with the last plane that shows it (DRM_IOCTL_MODE_CLOSEFB, Linux 6.8). */
static int close_fb(uint32_t fb) {
    struct { uint32_t fb_id, pad; } c = {fb, 0}; /* struct drm_mode_closefb, in libdrm from 2.4.117 */
    if (tp_real.drmModeCloseFB) return tp_real.drmModeCloseFB(tp_g.drm_fd, fb);
    return drmIoctl(tp_g.drm_fd, DRM_IOWR(0xD0, c), &c) == 0 ? 0 : -errno;
}

/* `keep on` with the menu on a plane of its own: the framebuffer there is given up. At every commit, not at
 * the game's end: a killed game runs nothing of the hook's. */
static void let_go(void) {
    tp_menu_buf* b;
    int r;
    if (!MK->keep || MK->keep_failed || s_on_idx < 0 || s_on_idx >= TP_MENU_BUFS) return;
    b = &MK->bufs[s_on_idx];
    if (b->fb_id == 0 || b->given != TP_FB_OWN) return;
    r = close_fb(b->fb_id);
    if (r != 0) {
        tp_log("the launcher's picture cannot be kept (%d): the screen goes dark when the game ends", r);
        MK->keep_failed = 1;
        return;
    }
    b->given = TP_FB_KEPT;
}

/* After a commit that carried the menu's plane, path (a)'s. */
static void on_menu_plane(int idx) {
    note_on_plane(idx);
    let_go();
}

/* What (d) puts back: the game's last frame on its plane (the shaded copy while a shader is on). */
static uint32_t put_back_fb(void) { return tp_g.last_shown_fb ? tp_g.last_shown_fb : tp_g.last_game_fb; }

static void save_primary_rect(void) {
    const tp_plane_props* pp = &MK->primary_props;
    const uint32_t ids[8] = {pp->src_x, pp->src_y, pp->src_w, pp->src_h, pp->crtc_x, pp->crtc_y, pp->crtc_w, pp->crtc_h};
    drmModeObjectPropertiesPtr props = drmModeObjectGetProperties(tp_g.drm_fd, MK->primary, DRM_MODE_OBJECT_PLANE);
    uint32_t i;
    int k, found = 0;
    if (props == NULL) return;
    for (k = 0; k < 8; k++) {
        for (i = 0; i < props->count_props; i++) {
            if (props->props[i] == ids[k] && ids[k] != 0) {
                MK->primary_rect[k] = props->prop_values[i];
                found++;
            }
        }
    }
    drmModeFreeObjectProperties(props);
    MK->primary_rect_saved = found == 8;
}

/* The plane with an atomic game's frames when it is not the primary (Thimsy's SDL's rotating plane): it
 * may sit above the primary, so path (d) takes it off with the same commit that puts Nano's frame on the
 * primary, and puts it back the same way; the kernel keeps its rectangle and its rotation. 0 for none. */
static uint32_t game_other_plane(void) {
    const uint32_t plane = game_shown();
    return plane != 0 && plane != MK->primary && tp_g.show_crtc_prop != 0 ? plane : 0;
}

/* The plane with the game's frames, the primary or another, and its FB_ID property. 0 when neither is known. */
static uint32_t game_plane(uint32_t* fb_prop) {
    const uint32_t plane = game_shown();
    *fb_prop = plane != 0 ? tp_g.show_fb_prop : MK->primary_props.fb_id;
    return plane != 0 ? plane : MK->primary;
}

/* Path (d): Nano's frame on the primary, or the game's put back. */
static int primary_commit(const tp_menu_plan* p) {
    const tp_plane_props* pp = &MK->primary_props;
    const uint32_t other = game_other_plane();
    uint32_t fb;
    int r;
    /* The cap may be new here (after path (b), which does without it): the planes are then read again
     * for their atomic properties. Before the buffer is looked at, since a probe may drop it. */
    if (!MK->x_name) ensure_atomic();
    if (MK->caps_atomic == 1 && !MK->probed) probe();
    if (p->idx >= 0) {
        if (!ensure_opaque(p->idx)) return 0;
        fb = MK->bufs[p->idx].fb_opaque;
    } else {
        fb = put_back_fb();
        if (fb == 0) { /* nothing of the game's to put back: the game's next frame comes with a mode set */
            MK->primary_rect_saved = 0;
            return 1;
        }
    }
    if (atomic_ready() && MK->primary) {
        drmModeAtomicReqPtr req = drmModeAtomicAlloc();
        int bad = 0;
        if (req == NULL) return 0;
        if (p->idx >= 0 && !MK->primary_rect_saved && !other) save_primary_rect();
        if (other && p->idx < 0) {
            bad |= need(req, MK->primary, pp->fb_id, 0);
            bad |= need(req, MK->primary, pp->crtc_id, 0);
        } else {
            bad |= need(req, MK->primary, pp->fb_id, fb);
            bad |= need(req, MK->primary, pp->crtc_id, menu_crtc());
        }
        if (other) {
            bad |= need(req, other, tp_g.show_fb_prop, p->idx < 0 ? fb : 0);
            bad |= need(req, other, tp_g.show_crtc_prop, p->idx < 0 ? menu_crtc() : 0);
        }
        if (p->idx >= 0) {
            const tp_menu_buf* b = &MK->bufs[p->idx];
            bad |= need(req, MK->primary, pp->src_x, 0);
            bad |= need(req, MK->primary, pp->src_y, 0);
            bad |= need(req, MK->primary, pp->src_w, (uint64_t)b->w << 16);
            bad |= need(req, MK->primary, pp->src_h, (uint64_t)b->h << 16);
            bad |= need(req, MK->primary, pp->crtc_x, 0);
            bad |= need(req, MK->primary, pp->crtc_y, 0);
            bad |= need(req, MK->primary, pp->crtc_w, MK->mode_w);
            bad |= need(req, MK->primary, pp->crtc_h, MK->mode_h);
            bad |= opt(req, MK->primary, pp->rotation, DRM_MODE_ROTATE_0);
        } else if (MK->primary_rect_saved) {
            const uint32_t ids[8] = {pp->src_x, pp->src_y, pp->src_w, pp->src_h,
                                     pp->crtc_x, pp->crtc_y, pp->crtc_w, pp->crtc_h};
            int k;
            for (k = 0; k < 8; k++) bad |= need(req, MK->primary, ids[k], MK->primary_rect[k]);
        }
        r = -1;
        if (!bad && p->test_first && p->idx >= 0) r = commit(req, DRM_MODE_ATOMIC_TEST_ONLY, NULL);
        if (!bad && (!p->test_first || p->idx < 0 || r == 0)) r = commit(req, 0, NULL);
        tp_real.drmModeAtomicFree(req);
        if (r == 0) {
            if (p->idx < 0) MK->primary_rect_saved = 0;
            if (MK->on_plane == MK->primary) note_on_plane(-1); /* what (a) had there is replaced */
            tp_bfi_primary_replaced_locked(menu_crtc());
            return 1;
        }
        if (r == -EBUSY || r == -EINTR) return 0; /* tried again; not worth a whole mode set */
    }
    /* No atomic cap (a process name starting with X) or a refusal: the game's own mode set again,
     * as the W26 re-shade does (SH-8). */
    if (!other && tp_g.have_setcrtc && tp_real.drmModeSetCrtc) {
        r = tp_real.drmModeSetCrtc(tp_g.drm_fd, tp_g.crtc_id, fb, 0, 0, tp_g.setcrtc_conn, tp_g.setcrtc_conn_count,
                                   &tp_g.setcrtc_mode);
        if (r == 0 && p->idx < 0) MK->primary_rect_saved = 0; /* a mode set places the frame itself */
        if (r == 0) tp_bfi_primary_replaced_locked(tp_g.crtc_id);
        return r == 0;
    }
    return 0;
}

/* Path (a)'s plane alone, blocking, with no event: the game is gated or silent. */
static int plane_commit(const tp_menu_plan* p) {
    drmModeAtomicReqPtr req;
    int r = -1;
    if (!atomic_ready()) return 0;
    req = drmModeAtomicAlloc();
    if (req == NULL) return 0;
    if (add_plane(req, p->idx) == 0) {
        r = 0;
        if (p->test_first && p->idx >= 0) {
            r = commit(req, DRM_MODE_ATOMIC_TEST_ONLY, NULL);
            count_refusal(r, p->idx, 1);
        }
        if (r == 0) {
            r = commit(req, 0, NULL);
            count_refusal(r, p->idx, 0);
        }
    }
    tp_real.drmModeAtomicFree(req);
    if (r == 0) on_menu_plane(p->idx);
    return r == 0;
}

/* Path (b): RK3326's cursor plane by legacy drmModeSetPlane (no atomic cap). */
static int cursor_commit(const tp_menu_plan* p) {
    int r;
    if (p->idx >= 0) {
        const tp_menu_buf* b = &MK->bufs[p->idx];
        if (MK->menu_plane == 0 || !ensure_fb(p->idx)) return 0;
        r = drmModeSetPlane(tp_g.drm_fd, MK->menu_plane, menu_crtc(), b->fb_id, 0, 0, 0, MK->mode_w, MK->mode_h, 0, 0,
                            b->w << 16, b->h << 16);
        if (r == 0) note_on_plane(p->idx);
        count_refusal(r, p->idx, 0); /* (b) has no TEST_ONLY: the set-plane itself is the test */
    } else {
        const uint32_t plane = MK->on_plane ? MK->on_plane : MK->menu_plane;
        r = drmModeSetPlane(tp_g.drm_fd, plane, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    }
    return r == 0;
}

static int plane_off(uint32_t plane) {
    return drmModeSetPlane(tp_g.drm_fd, plane, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0) == 0;
}

/* The plane does not let go of buffer idx: its framebuffer is removed, which turns the plane off, and
 * the set it was of is made again. */
static void drop_shown(int idx) {
    if (idx < 0) return;
    /* A framebuffer that was given up is not the hook's to remove: the plane is turned off by itself. */
    if (MK->bufs[idx].given == TP_FB_KEPT && MK->on_plane != 0 && !plane_off(MK->on_plane))
        tp_log("plane %u keeps the menu's last picture", (unsigned)MK->on_plane);
    note_on_plane(-1);
    if (idx >= TP_MENU_RESCUE_FIRST) {
        free_rescue();
        if (!M->rescue_connected) return;
        MK->rescue_hang_up = 2;
        wake_thread();
        return;
    }
    drop_set(idx < TP_MENU_LINEAR_SET ? 0 : TP_MENU_LINEAR_SET);
    if (idx >= TP_MENU_LINEAR_SET) return;
    MK->set0_sent = 0;
    MK->sets_retry_ns = 0;
    wake_thread();
}

/* The launcher's picture that a teardown left behind is still on its plane. */
static int left_there(void) {
    drmModePlanePtr p;
    int there = 0;
    if (MK->left_fb == 0 || !fd_ok()) return 0;
    p = drmModeGetPlane(tp_g.drm_fd, MK->left_plane);
    if (p != NULL) {
        there = p->fb_id == MK->left_fb;
        drmModeFreePlane(p);
    }
    if (!there) MK->left_fb = 0;
    return there;
}

static int kept_shown(void) {
    return s_on_idx >= 0 && s_on_idx < TP_MENU_BUFS && MK->bufs[s_on_idx].given == TP_FB_KEPT;
}

/* The game goes on after all (`keep off`): the picture on the plane is the hook's again, on a framebuffer
 * that goes with the game, and one a teardown left is taken off. Returns when to try again, 0 for done. */
static int64_t take_back(int64_t now) {
    int failed = 0;
    if (MK->keep || (MK->left_fb == 0 && !kept_shown()) || MK->keep_tries >= KEEP_TRIES) return 0;
    if (now < MK->keep_retry_ns) return MK->keep_retry_ns;
    if (left_there()) {
        if (plane_off(MK->left_plane)) MK->left_fb = 0;
        else failed = 1;
    }
    if (kept_shown() && M->want_shown && atomic_ready()) { /* one that goes down anyway needs none */
        tp_menu_buf* b = &MK->bufs[s_on_idx];
        const uint32_t kept = b->fb_id;
        drmModeAtomicReqPtr req = drmModeAtomicAlloc();
        b->given = TP_FB_GONE;
        if (req == NULL || add_plane(req, s_on_idx) != 0 || commit(req, 0, NULL) != 0) {
            if (b->given == TP_FB_OWN && tp_real.drmModeRmFB) tp_real.drmModeRmFB(tp_g.drm_fd, b->fb_id);
            b->fb_id = kept;
            b->given = TP_FB_KEPT;
            failed = 1;
        }
        if (req != NULL) tp_real.drmModeAtomicFree(req);
    }
    if (!failed) return 0;
    MK->keep_tries++;
    MK->keep_retry_ns = now + RETRY_SOLO_NS;
    return MK->keep_retry_ns;
}

static void set_keep(int on) {
    MK->keep = on;
    MK->keep_tries = 0;
    MK->keep_retry_ns = 0;
    if (on && M->plane >= 0 && M->plane_mech == TP_MECH_PLANE) let_go(); /* the picture that is up already */
}

int tp_menu_keeps_crtc_locked(uint32_t crtc_id) {
    if (!MK->keep || crtc_id == 0) return 0;
    if (kept_shown()) return crtc_id == menu_crtc();
    return MK->left_crtc == crtc_id && left_there();
}

int tp_menu_foreign_fb_locked(uint32_t fb) {
    return fb == 0 || fb == MK->found_fb || tp_fbtable_find(&tp_g.fbs, fb) == NULL;
}

void tp_menu_found_fb_locked(uint32_t fb) {
    if (fb != 0 && tp_fbtable_find(&tp_g.fbs, fb) == NULL) MK->found_fb = fb;
}

/* A commit of the hook's own: blocking, with no event (2A.4 a), under tp_g.lock. */
static void solo(const tp_menu_plan* p, int64_t now) {
    const int shown = M->plane;
    int ok = 0;
    if (!fd_ok()) return;
    switch (p->mech) {
        case TP_MECH_CURSOR:
            ok = cursor_commit(p);
            if (ok) {
                /* Released one vblank later, on the hook's thread without the lock (2A.3). */
                MK->vblank_pending = 1;
                MK->vblank_plan = *p;
                return;
            }
            break;
        case TP_MECH_PLANE: ok = plane_commit(p); break;
        case TP_MECH_PRIMARY: ok = primary_commit(p); break;
        case TP_MECH_QUAD:
        default: return;
    }
    if (!ok) {
        /* Down, refused 3 times or for 2 s, counts as done (section 8 guard 2): the game's next flip
         * covers Nano's frame on the primary; a plane of the menu's own is turned off with its buffer. */
        if (tp_menu_solo_failed(M, p, now)) {
            if (p->put_back) {
                tp_log("the put-back on the primary kept failing: the gate lifts without it");
            } else {
                tp_log("the menu's plane would not go off: its buffers are removed");
                drop_shown(shown);
            }
            return;
        }
        MK->solo_retry_ns = now + RETRY_SOLO_NS;
        return;
    }
    tp_menu_committed(M, p, 1, 1, 0, now);
}

/* ---- The frozen frame ------------------------------------------------------------------------- */

static void send_frozen(void) {
    char line[TP_PROTO_LINE_MAX];
    const uint32_t fb = put_back_fb();
    drmModeFB2Ptr info;
    int dfd = -1, i, j;
    if (fb == 0 || !fd_ok()) return;
    info = drmModeGetFB2(tp_g.drm_fd, fb);
    if (info == NULL) return;
    if (info->handles[0] != 0 && (info->handles[1] == 0 || info->handles[1] == info->handles[0]) &&
        drmPrimeHandleToFD(tp_g.drm_fd, info->handles[0], DRM_CLOEXEC, &dfd) == 0) {
        tp_proto_frozen(line, sizeof(line), info->pixel_format,
                        (info->flags & DRM_MODE_FB_MODIFIERS) ? info->modifier : DRM_FORMAT_MOD_LINEAR, info->width,
                        info->height, info->pitches[0], info->offsets[0]);
        tp_overlay_send_fds(line, &dfd, 1);
        close(dfd);
    } else {
        tp_log("the paused frame %u cannot be handed to Nano", fb);
    }
    /* GETFB2's handles are the hook's own: closed, once each. */
    for (i = 0; i < 4; i++) {
        int dup = 0;
        if (info->handles[i] == 0) continue;
        for (j = 0; j < i; j++) dup |= info->handles[j] == info->handles[i];
        if (!dup) {
            struct drm_gem_close gc;
            memset(&gc, 0, sizeof(gc));
            gc.handle = info->handles[i];
            drmIoctl(tp_g.drm_fd, DRM_IOCTL_GEM_CLOSE, &gc);
        }
    }
    drmModeFreeFB2(info);
}

/* ---- Events to lines -------------------------------------------------------------------------- */

void tp_menu_drain_locked(void) {
    tp_menu_ev e[TP_MENU_EV_MAX];
    char line[TP_PROTO_LINE_MAX];
    int n, i, rounds = 0;
    while (rounds++ < 8 && (n = tp_menu_take_events(M, e, TP_MENU_EV_MAX)) > 0) {
        for (i = 0; i < n; i++) {
            switch (e[i].kind) {
                case TP_EV_RELEASE:
                    if (e[i].idx >= TP_MENU_BUFS) break; /* the core sends none for the rescue's */
                    tp_proto_release(line, sizeof(line), e[i].idx);
                    tp_overlay_send(line);
                    break;
                case TP_EV_SHOWN: tp_overlay_send("shown\n"); break;
                case TP_EV_HIDDEN: tp_overlay_send("hidden\n"); break;
                case TP_EV_PATH:
                    tp_proto_path(line, sizeof(line), tp_menu_path_name(M->reported), M->reported_reason);
                    if (strcmp(line, s_last_path) != 0) {
                        snprintf(s_last_path, sizeof(s_last_path), "%s", line);
                        tp_overlay_send(line);
                        tp_log("%.*s", (int)strlen(line) - 1, line);
                    }
                    /* The menu may still be up by the old path (the change can come on the game's
                     * thread): the hook's thread takes it down now, not at its next heartbeat. */
                    if (M->plane >= 0) wake_thread();
                    break;
                case TP_EV_FROZEN: send_frozen(); break;
                case TP_EV_USE:
                    tp_proto_use(line, sizeof(line), e[i].idx);
                    tp_overlay_send(line);
                    break;
                case TP_EV_GATE: gate_set(e[i].idx); break;
                case TP_EV_LINEAR:
                    if (MK->bufs[TP_MENU_LINEAR_SET].fb_id == 0 && !make_dumb_set(TP_MENU_LINEAR_SET, TP_ALPHA_PREMULT)) {
                        MK->linear_failed = 1; /* asked for again: tp_menu_thread_locked */
                        MK->sets_retry_ns = tp_now_ns() + RETRY_SETS_NS;
                    }
                    break;
                case TP_EV_PRESENTED:
                    tp_rescue_presented(line, sizeof(line), e[i].idx);
                    tp_rescue_send(line, NULL, 0);
                    break;
            }
        }
    }
    __atomic_store_n(&s_live, tp_menu_busy(M), __ATOMIC_RELEASE);
}

/* ---- Attach, connect, messages ---------------------------------------------------------------- */

void tp_menu_attach_locked(void) {
    if (tp_g.attached || tp_g.drm_fd < 0 || tp_g.forked) return;
    tp_g.attached = 1;
    tp_menu_display_back(M); /* after a teardown: a pause that still stands holds the game's next flip */
    tp_menu_drain_locked();
    if (tp_overlay_wanted() || tp_rescue_wanted()) wake_thread();
}

/* What either link (overlay.sock, rescue.sock) reads at connect: the process name (the atomic cap)
 * and the forced path. */
static void link_up(void) {
    char comm[17];
    memset(comm, 0, sizeof(comm));
    if (prctl(PR_GET_NAME, comm, 0, 0, 0) == 0) MK->x_name = comm[0] == 'X';
    MK->forced = tp_menu_forced_path(getenv("THIMSY_MENU_PATH"));
}

void tp_menu_on_connect_locked(int64_t now) {
    link_up();
    tp_menu_connected(M, now);
    set_keep(0); /* until this overlay asks */
    s_last_path[0] = '\0'; /* a new overlay hears the path again */
    if (MK->nano_failed) { /* the one before this */
        MK->nano_failed = 0;
        MK->set0_nano = wants_nano_set(&MK->pick);
    }
    if (!tp_g.attached || !fd_ok()) return;
    if (!MK->probed)
        pre_probe();
    else
        read_mode();
    send_set0();
    set_facts();
    tp_menu_drain_locked();
}

void tp_menu_on_lost_locked(void) {
    tp_menu_lost(M);
    set_keep(0);
    MK->set0_sent = 0;
    MK->drop_nano_set = 1; /* once the menu is down (tp_menu_thread_locked) */
    tp_menu_drain_locked();
}

void tp_menu_on_message_locked(const tp_msg* m, int* fds, int nfds, int64_t now) {
    int i;
    switch (m->kind) {
        case TP_MSG_BUFFERS:
            tp_menu_heartbeat(M, now);
            take_nano_buffers(m, fds, nfds);
            break;
        case TP_MSG_FRAME: tp_menu_frame(M, m->idx, now); break;
        case TP_MSG_SHOW:
            summon_prepare();
            tp_menu_show(M, now);
            break;
        case TP_MSG_HIDE:
            set_keep(0);
            tp_menu_hide(M, now);
            break;
        case TP_MSG_KEEP_ON:
        case TP_MSG_KEEP_OFF:
            tp_menu_heartbeat(M, now);
            set_keep(m->kind == TP_MSG_KEEP_ON);
            break;
        case TP_MSG_PAUSE_ON:
            summon_prepare();
            tp_menu_pause(M, 1, now);
            break;
        case TP_MSG_PAUSE_OFF: tp_menu_pause(M, 0, now); break;
        case TP_MSG_TURN:
            /* The session's counter-clockwise delta; the copy turns clockwise (parity item 20). */
            tp_menu_heartbeat(M, now);
            if (tp_turn_live_locked(m->degrees, 1)) break; /* the hook turns the frames (turn_kms.c) */
            tp_g.live_turn_delta = (tp_turn_clockwise(m->degrees) + tp_g.turn_base) % 360;
            tp_g.turn_frames = 0; /* log the copy's new angle once */
            tp_log("live turn: delta %d (%d clockwise; launch turn %d)", m->degrees, tp_g.live_turn_delta,
                   tp_g.turn_deg);
            break;
        case TP_MSG_ROTATION:
            /* The program turns itself (Thimsy's SDL reads thimsy_plane_rotation at its next swap;
             * RetroArch took THIMSY_ROTATION): the shader follows the picture's new turn, and the
             * rescue's hello names it. */
            tp_menu_heartbeat(M, now);
            __atomic_store_n(&tp_g.live_rotation, m->degrees, __ATOMIC_RELEASE);
            if (tp_turn_live_locked(m->degrees, 0)) break; /* nor does the program turn anything then */
            if (tp_g.turn_env_auto && !tp_turn_any()) {
                /* A program the launch took for one of Thimsy's SDL's, whose own SDL turns nothing: no
                 * registration said otherwise, and the hook's copy turns its frames, so the copy follows. */
                tp_g.live_delta_rotation = 1;
                tp_g.live_turn_delta = (tp_turn_clockwise(m->degrees) - tp_g.turn_env + 360) % 360;
                tp_g.turn_frames = 0; /* log the copy's new angle once */
                tp_log("live rotation: %d, by the copy (%d clockwise on top of the launch's %d)", m->degrees,
                       tp_g.live_turn_delta, tp_g.turn_env);
                break;
            }
            tp_g.panel_rotation = tp_turn_clockwise(m->degrees);
            tp_log("live rotation: %d (%d clockwise for the shader)", m->degrees, tp_g.panel_rotation);
            break;
        case TP_MSG_HEARTBEAT:
        default: tp_menu_heartbeat(M, now); break;
    }
    for (i = 0; i < nfds; i++) close(fds[i]); /* imported or not wanted: the hook keeps no fd */
    tp_menu_drain_locked();
}

/* ---- The CPU Quick Menu's link (rescue.sock, W40-D13b) ---------------------------------------- */

int tp_menu_rescue_may_connect_locked(void) {
    if (!tp_g.attached || !fd_ok() || rescue_made() || MK->rescue_hang_up) return 0;
    if (MK->mode_w == 0) read_mode();
    return MK->mode_w != 0 && MK->mode_h != 0;
}

int tp_menu_rescue_wants_hang_up_locked(void) {
    const int v = MK->rescue_hang_up;
    MK->rescue_hang_up = 0;
    return v;
}

void tp_menu_rescue_on_connect_locked(int64_t now) {
    char line[TP_PROTO_LINE_MAX];
    (void)now;
    link_up();
    if (!MK->probed) pre_probe();
    tp_menu_rescue_connected(M);
    /* The buffer's size in panel pixels (the mode) and the turn from the menu's picture to the panel. */
    MK->rescue_w = MK->mode_w;
    MK->rescue_h = MK->mode_h;
    tp_rescue_hello(line, sizeof(line), MK->mode_w, MK->mode_h,
                    tp_g.moved.on ? tp_g.moved.rotation : tp_g.panel_rotation);
    tp_rescue_send(line, NULL, 0);
}

void tp_menu_rescue_on_lost_locked(int64_t now) {
    tp_menu_rescue_lost(M, now);
    tp_menu_drain_locked(); /* its buffers go once off screen (tp_menu_thread_locked) */
}

void tp_menu_rescue_on_message_locked(const tp_rmsg* m, int* fds, int nfds, int64_t now) {
    int i;
    for (i = 0; i < nfds; i++) close(fds[i]); /* the rescue sends no fds */
    if (!M->rescue_connected) return;
    switch (m->kind) {
        case TP_RMSG_ALLOC:
            if (!rescue_made()) make_rescue_set();
            break;
        case TP_RMSG_FRAME: tp_menu_rescue_frame(M, m->idx); break;
        case TP_RMSG_SHOW:
            summon_prepare();
            rescue_check_mode(); /* a mode changed unseen: the link starts again, and shows again */
            if (!MK->rescue_hang_up) tp_menu_rescue_show(M, now);
            break;
        case TP_RMSG_HIDE: tp_menu_rescue_hide(M, now); break;
        case TP_RMSG_UNKNOWN:
        default: break;
    }
    tp_menu_drain_locked();
}

/* ---- The hook's thread ------------------------------------------------------------------------ */

/* Set 0 for an overlay that has none: the game attached again after its video reinit. A menu that is
 * wanted meanwhile gets the whole probe here, since no summon will come to make it. */
static void set0_again(void) {
    if (MK->probed)
        read_mode();
    else if (M->want_shown || M->pause_on)
        probe();
    else
        pre_probe();
    send_set0();
    set_facts();
}

/* The overlay's sets that are missing: set 0 not sent yet, the linear set that could not be made, Nano's
 * answer to `alloc` that does not come. Returns when to look again, 0 for not before something else
 * happens: with no menu wanted nothing here wakes the thread. */
static int64_t sets_due(int64_t now) {
    const int wanted = (M->want_shown || M->pause_on) && !M->rescue;
    int missing;
    if (!tp_g.attached || !M->connected || !fd_ok()) return 0;
    /* Never over a set that is on screen; a menu that is only wanted is what needs it. */
    missing = !MK->set0_sent && M->plane < 0 && !M->inflight;
    if (missing && now >= MK->sets_retry_ns) {
        set0_again();
        missing = !MK->set0_sent;
    }
    if (MK->linear_failed && wanted && now >= MK->sets_retry_ns) {
        MK->linear_failed = 0;
        set_facts(); /* the core asks again if the path still needs it */
        tp_menu_drain_locked();
    }
    if (!wanted || !MK->set0_sent || !MK->set0_nano || M->buf[0] != TP_BUF_ABSENT)
        MK->nano_wait_ns = 0;
    else if (MK->nano_wait_ns == 0)
        MK->nano_wait_ns = now;
    else if (now - MK->nano_wait_ns >= NANO_ANSWER_NS)
        without_nano_set("Nano made no buffers in 3 s");
    if (!wanted) return 0;
    if (missing || MK->linear_failed) return MK->sets_retry_ns;
    return MK->set0_nano && MK->nano_wait_ns != 0 ? MK->nano_wait_ns + NANO_ANSWER_NS : 0;
}

int64_t tp_menu_thread_locked(int64_t now) {
    int64_t next = 0;
    const int64_t back = take_back(now);
    const int64_t sets = sets_due(now);
    tp_menu_plan p;
    if (tp_menu_tick(M, now, &next)) tp_log("no heartbeat from the overlay for 2 s: the menu is down, the gate lifted");
    tp_menu_drain_locked();
    if (!tp_g.attached || MK->vblank_pending) return next; /* no display: the watchdog alone */
    if (now >= MK->solo_retry_ns && !tp_bfi_carries_menu_locked()) {
        tp_menu_plan_solo(M, now, &p);
        if (p.touch) {
            solo(&p, now);
            tp_menu_drain_locked();
            tp_menu_tick(M, now, &next);
            tp_menu_drain_locked();
        }
    }
    /* The rescue's link went away: its buffers go once the plane no longer shows them. */
    if (!M->rescue_connected && rescue_made() && !tp_menu_rescue_on_screen(M)) {
        free_rescue();
        tp_menu_drain_locked();
    }
    if (MK->drop_nano_set && !tp_menu_busy(M)) {
        MK->drop_nano_set = 0;
        drop_set(TP_MENU_LINEAR_SET);
        if (MK->set0_nano) drop_set(0);
        tp_menu_drain_locked();
    }
    if (next != 0 && next <= now) next = MK->solo_retry_ns > now ? MK->solo_retry_ns : now + 1000000LL;
    if (sets != 0 && (next == 0 || sets < next)) next = sets > now ? sets : now + 1000000LL;
    if (back != 0 && (next == 0 || back < next)) next = back > now ? back : now + 1000000LL;
    return next;
}

void tp_menu_thread_unlocked(void) {
    drmVBlank vbl;
    tp_menu_plan p;
    int fd, idx;
    pthread_mutex_lock(&tp_g.lock);
    if (!MK->vblank_pending) {
        pthread_mutex_unlock(&tp_g.lock);
        return;
    }
    fd = tp_g.drm_fd;
    idx = MK->crtc_index < 0 ? 0 : MK->crtc_index;
    p = MK->vblank_plan;
    pthread_mutex_unlock(&tp_g.lock);
    memset(&vbl, 0, sizeof(vbl));
    vbl.request.type =
        (drmVBlankSeqType)(DRM_VBLANK_RELATIVE | (((unsigned)idx << DRM_VBLANK_HIGH_CRTC_SHIFT) & DRM_VBLANK_HIGH_CRTC_MASK));
    vbl.request.sequence = 1;
    if (fd >= 0 && drmWaitVBlank(fd, &vbl) != 0) tp_log("drmWaitVBlank failed: released at once");
    pthread_mutex_lock(&tp_g.lock);
    if (MK->vblank_pending && tp_g.drm_fd == fd) {
        MK->vblank_pending = 0;
        tp_menu_committed(M, &p, 1, 1, 0, tp_now_ns());
        tp_menu_drain_locked();
    }
    pthread_mutex_unlock(&tp_g.lock);
}

/* ---- The interposers' side -------------------------------------------------------------------- */

int tp_menu_page_flip_locked(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data, int* handled) {
    tp_menu_plan p;
    drmModeAtomicReqPtr req;
    int ok, r;
    *handled = 0;
    if (fd != tp_g.drm_fd || crtc_id != menu_crtc() || !atomic_ready() || MK->primary == 0) return 0;
    if (flags & ~(uint32_t)(DRM_MODE_PAGE_FLIP_EVENT | DRM_MODE_PAGE_FLIP_ASYNC)) return 0; /* a target flip: as is */
    tp_menu_plan_game(M, &p);
    if (!p.touch) return 0;
    req = drmModeAtomicAlloc();
    if (req == NULL) return 0;
    /* The legacy flip as an atomic commit: the same event and user_data, no ASYNC (2A.4 a). */
    ok = need(req, MK->primary, MK->primary_props.fb_id, fb_id) == 0 && add_plane(req, p.idx) == 0;
    if (!ok && p.idx >= 0) MK->refusal_due = 1; /* the plane cannot even be asked */
    if (ok && p.test_first && (r = commit(req, DRM_MODE_ATOMIC_TEST_ONLY, NULL)) != 0) {
        ok = 0;
        MK->refusal_due = is_refusal(r, p.idx, 1);
    }
    if (ok && (r = commit(req, DRM_MODE_ATOMIC_NONBLOCK | (flags & DRM_MODE_PAGE_FLIP_EVENT), user_data)) != 0) {
        ok = 0;
        MK->refusal_due = is_refusal(r, p.idx, 0);
    }
    tp_real.drmModeAtomicFree(req);
    if (ok) {
        on_menu_plane(p.idx);
        tp_menu_committed(M, &p, 1, 0, 1, tp_now_ns());
        *handled = 1;
    }
    tp_menu_drain_locked();
    return 0;
}

int tp_menu_atomic_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data, uint32_t plane,
                          uint32_t fb_prop, uint32_t out_fb, int* handled) {
    tp_menu_plan p;
    drmModeAtomicReqPtr dup;
    const uint32_t f = flags & ~(uint32_t)DRM_MODE_PAGE_FLIP_ASYNC;
    int ok = 1, r;
    *handled = 0;
    if (fd != tp_g.drm_fd || !atomic_ready()) return 0;
    tp_menu_plan_game(M, &p);
    if (!p.touch) return 0;
    dup = drmModeAtomicDuplicate(req);
    if (dup == NULL) return 0;
    /* libdrm keeps the value added last for a pair, so the game's request is otherwise unchanged. */
    if (out_fb != 0 && plane != 0 && fb_prop != 0) ok = tp_real.drmModeAtomicAddProperty(dup, plane, fb_prop, out_fb) >= 0;
    ok = ok && add_plane(dup, p.idx) == 0;
    if (!ok && p.idx >= 0) MK->refusal_due = 1;
    if (ok && p.test_first &&
        (r = commit(dup, DRM_MODE_ATOMIC_TEST_ONLY | (f & DRM_MODE_ATOMIC_ALLOW_MODESET), NULL)) != 0) {
        ok = 0;
        MK->refusal_due = is_refusal(r, p.idx, 1);
    }
    if (ok && (r = commit(dup, f, user_data)) != 0) {
        ok = 0;
        MK->refusal_due = is_refusal(r, p.idx, 0);
    }
    tp_real.drmModeAtomicFree(dup);
    if (ok) {
        on_menu_plane(p.idx);
        tp_menu_committed(M, &p, 1, !(f & DRM_MODE_ATOMIC_NONBLOCK), 1, tp_now_ns());
        *handled = 1;
    }
    tp_menu_drain_locked();
    return 0;
}

int tp_menu_bfi_repeat_locked(uint32_t crtc_id, uint32_t fb, uint32_t ev, void* user_data) {
    tp_menu_plan p;
    drmModeAtomicReqPtr req;
    uint32_t prop;
    const uint32_t plane = game_plane(&prop);
    int ok, r;
    if (crtc_id != menu_crtc() || !atomic_ready() || plane == 0) return 0;
    tp_menu_plan_game(M, &p);
    if (!p.touch) return 0;
    req = drmModeAtomicAlloc();
    if (req == NULL) return 0;
    ok = (fb != 0 ? need(req, plane, prop, fb) : tp_colour_add_locked(req, crtc_id)) == 0 &&
         add_plane(req, p.idx) == 0;
    if (ok && p.test_first && (r = commit(req, DRM_MODE_ATOMIC_TEST_ONLY, NULL)) != 0) {
        ok = 0;
        count_refusal(r, p.idx, 1);
    }
    if (ok && (r = commit(req, DRM_MODE_ATOMIC_NONBLOCK | ev, user_data)) != 0) {
        ok = 0;
        count_refusal(r, p.idx, 0);
    }
    tp_real.drmModeAtomicFree(req);
    if (ok) {
        on_menu_plane(p.idx);
        tp_menu_committed(M, &p, 1, 0, 0, tp_now_ns());
    }
    tp_menu_drain_locked();
    return ok;
}

uint32_t tp_menu_flip_flags(uint32_t flags) {
    if (M->plane >= 0 && M->plane_mech != TP_MECH_QUAD) return flags & ~(uint32_t)DRM_MODE_PAGE_FLIP_ASYNC;
    return flags;
}

int tp_menu_on_crtc_locked(uint32_t crtc_id) { return crtc_id == menu_crtc(); }

int tp_menu_in_request_locked(const tp_atomic_scan* sc) {
    return sc->menu_crtc || sc->plane == 0 || MK->primary == 0 || sc->plane == MK->primary ||
           (sc->game_crtc != 0 && sc->game_crtc == menu_crtc());
}

void tp_menu_game_commit_locked(int ok) {
    if (MK->refusal_due && ok) tp_menu_refused(M); /* without the menu it went through */
    MK->refusal_due = 0;
    tp_menu_committed(M, NULL, ok, 0, 1, tp_now_ns());
    tp_menu_drain_locked();
}

void tp_menu_before_modeset_locked(void) {
    tp_menu_plan p;
    if (MK->vblank_pending) {
        /* The hook's thread still waits to report what path (b) set: the core hears it now, or it would
         * leave the plane up here and take the buffers for shown ones after the mode set. */
        MK->vblank_pending = 0;
        tp_menu_committed(M, &MK->vblank_plan, 1, 1, 0, tp_now_ns());
    }
    tp_menu_plan_modeset(M, &p);
    if (!p.touch) {
        tp_menu_drain_locked();
        return;
    }
    if (p.mech == TP_MECH_CURSOR) {
        if (cursor_commit(&p)) tp_menu_committed(M, &p, 1, 1, 0, tp_now_ns());
    } else {
        solo(&p, tp_now_ns());
    }
    tp_menu_drain_locked();
}

void tp_menu_mode_changed_locked(void) {
    if (!M->rescue_connected || !fd_ok()) return;
    read_mode();
    rescue_check_mode();
}

void tp_menu_after_modeset_locked(void) {
    if (!fd_ok()) return;
    if (crtc_moved()) {
        probe();
        set_facts();
    }
    if (set0_outgrown()) {
        drop_set(TP_MENU_LINEAR_SET);
        drop_set(0);
        send_set0();
    }
    rescue_check_mode();
    MK->primary_rect_saved = 0;
    tp_menu_new_config(M);
    tp_menu_drain_locked();
}

int tp_menu_keep_plane_locked(drmModeAtomicReqPtr req, uint32_t plane) {
    if (!MK->probed || s_on_idx < 0 || MK->on_plane != plane || MK->menu_plane != plane) return 0;
    return add_plane(req, s_on_idx);
}

static int s_moves; /* the menu left its plane for the game's next commit (tp_g.lock) */

void tp_menu_plane_moves_locked(void) {
    if (!MK->probed || s_moves) return;
    tp_menu_before_modeset_locked();
    MK->probed = 0; /* nothing puts the menu on the plane it had */
    s_moves = 1;
}

void tp_menu_plane_moved_locked(void) {
    if (!s_moves) return;
    s_moves = 0;
    if (!fd_ok()) return;
    probe();
    set_facts();
    MK->primary_rect_saved = 0;
    if (!MK->set0_sent) return;
    tp_menu_new_config(M);
    tp_menu_drain_locked();
}

int tp_menu_can_solo_primary(void) { return MK->game_atomic || MK->caps_atomic == 1; }

int tp_menu_reshade_locked(uint32_t fb) {
    drmModeAtomicReqPtr req;
    uint32_t plane, prop;
    int r, ours, placed;
    if (fb == 0 || !fd_ok()) return 0;
    if (M->plane >= 0 && M->plane_mech == TP_MECH_PRIMARY) {
        /* (d): Nano's frame covers the primary; the re-shaded frame becomes its frozen picture. */
        tp_g.last_shown_fb = fb;
        tp_menu_frozen_changed(M);
        tp_menu_drain_locked();
        return 1;
    }
    if (!tp_menu_can_solo_primary()) return 0;
    if (!MK->probed) probe();
    plane = game_plane(&prop);
    if (!atomic_ready() || plane == 0) return 0;
    req = drmModeAtomicAlloc();
    if (req == NULL) return 0;
    /* The buffer's rectangle with it, as a game's commit carries it (interpose.c's rect_wanted): a frame
     * turned while the game is paused does not have the one the plane holds. */
    ours = fb != tp_g.last_game_fb && tp_g.rect_rewrite;
    placed = (ours || tp_g.rect_on_plane) && tp_shade_rect_add_locked(req, plane, !ours);
    r = need(req, plane, prop, fb) == 0 ? commit(req, 0, NULL) : -1;
    tp_real.drmModeAtomicFree(req);
    if (r != 0) return 0;
    if (placed) tp_g.rect_on_plane = ours;
    tp_g.last_shown_fb = fb;
    tp_menu_committed(M, NULL, 1, 1, 0, tp_now_ns()); /* it completes any commit before it */
    tp_menu_frozen_changed(M); /* (d) under the gate, before Nano's frame is up: the new frozen frame */
    tp_menu_drain_locked();
    return 1;
}

void tp_menu_teardown_locked(const char* why) {
    int i;
    if (kept_shown()) { /* it stays on its plane, which this device knows no more */
        MK->left_plane = MK->on_plane;
        MK->left_crtc = menu_crtc();
        MK->left_fb = MK->bufs[s_on_idx].fb_id;
    }
    tp_menu_quad_forget_locked();
    for (i = 0; i < TP_MENU_SLOTS; i++) free_buf(i); /* the device is still valid here */
    tp_menu_display_gone(M);
    if (M->rescue_connected) {
        MK->rescue_hang_up = 1; /* the next attach starts the rescue's link again */
        wake_thread();
    }
    MK->probed = 0;
    MK->caps_atomic = MK->caps_universal = -1;
    MK->game_atomic = 0;
    MK->menu_plane = MK->primary = MK->game_plane = MK->on_plane = 0;
    s_on_idx = -1;
    MK->primary_rect_saved = 0;
    MK->set0_sent = MK->linear_failed = MK->nano_failed = 0;
    MK->sets_retry_ns = MK->nano_wait_ns = 0;
    MK->vblank_pending = MK->refusal_due = 0;
    MK->mode_w = MK->mode_h = 0;
    MK->crtc = 0;
    MK->crtc_index = -1;
    MK->driver[0] = '\0';
    memset(&MK->pick, 0, sizeof(MK->pick));
    tp_g.attached = 0;
    tp_g.last_shown_fb = 0;
    tp_menu_drain_locked();
    tp_log("%s: the menu's buffers freed", why ? why : "teardown");
}
