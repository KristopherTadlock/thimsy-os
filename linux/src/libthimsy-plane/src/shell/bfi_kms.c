/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Black Frame Insertion's shell (parity item 15; docs/linux/design/parity-15-bfi.md). The cadence's
 * decisions are core/bfi.c; this file does what they say on the game's CRTC.
 *
 * While BFI runs, every game flip is held (the interposer returns 0 at once) and the hook's thread
 * is the only one that commits: it waits for each vblank (drmWaitVBlank, without the lock) and
 * commits the next refresh right after it, so each commit lands on the vblank after and never on
 * one still pending. A content refresh sends the held frame through the interposers' own frame
 * paths (interpose.c), so the global shader, the turned copy and the plane's rectangle apply to
 * every frame shown and to no frame dropped; it is always shown from a copy in the hook's own
 * buffer (the shader's, the turned copy, else tp_bfi_copy_frame_locked's), since the game reuses
 * its buffer once its event comes, maybe while BFI would still show it. A black refresh is a black
 * dumb buffer on the game's primary plane (Mode layer), or the CRTC's CTM or GAMMA_LUT scaled to
 * the Black Floor (ctm, gamma: an atomic game's, on a CRTC that has them; else layer, logged); the
 * content refresh after it carries the colour file's CTM and GAMMA_LUT in the same commit as the
 * frame.
 *
 * Pacing. A held flip that asks for an event gets it at the vblank where it would have shown
 * without BFI, so the game keeps its own rate and its audio does not stretch: the event is queued
 * here and delivered by the interposed drmHandleEvent, and a vblank event with the hook's own
 * cookie, asked for at the hold, makes the game's fd readable at that vblank so a game blocked in
 * poll() wakes up (drmHandleEvent swallows the cookie). The frame itself is then committed with no
 * event. Until the game has called drmHandleEvent once, and for the rest of the launch after an
 * event it was owed stayed untaken for TP_BFI_STALE_VBLANKS (a game that reads the DRM fd itself),
 * a held frame keeps its own event: the game then runs at the shown rate (the slowed fallback,
 * logged once).
 *
 * Off (persist.gammaos.bfi.enable false) the interposers pay one atomic load and the thread is
 * never woken. Turned off, or the menu up, the thread sends the held frame and takes the black away
 * at its next vblank, and events still queued are delivered. Until that commit is on screen the
 * game's flips are held as before (stopping_locked): one sent to the kernel meanwhile would be
 * refused behind it (EBUSY).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <drm_fourcc.h>

#include "shell/hook.h"

/* An event owed to a game that calls drmHandleEvent and left untaken for this many vblanks: the
 * game reads the fd itself (or not at all), and held frames keep their own events from then on.
 * Long enough that a slow frame (a loading screen) is not taken for that. */
#define TP_BFI_STALE_VBLANKS 30u
/* A real event the hook's commits could not carry after this many tries is given up (logged). */
#define TP_BFI_EVENT_TRIES 5
/* The largest GAMMA_LUT the black refresh fills. */
#define TP_BFI_GAMMA_MAX 4096u

static int s_bfi_on;                /* atomic: persist.gammaos.bfi.enable */
static tp_bfi_settings s_published; /* tp_g.settings_lock: the keys the watch thread read */
static int s_ticking;               /* the thread's last answer was not 0: a hold need not wake it */
static unsigned s_own_events;       /* held frames that kept their own event, for the log */
static char s_cookie;               /* the wake-up vblank events' user data */
static int s_passed;                /* a flip of the game's went to the kernel since BFI last stopped */
static int s_released;              /* BFI stopped, and nothing of the hook's is in the game's way any more */
static int s_reread;                /* the mode may be another by now: the CRTC is read again at the next hold */

static int64_t s_vbl_gap_ns;        /* bfi_vbl_failed: how long after a failed wait the next is tried, and when */
static int64_t s_vbl_retry_ns;
static unsigned s_idle_ticks;       /* ticks since BFI stopped with nothing left but events the game has not taken */

/* A failed vblank wait is tried again after this long, then twice as long each time up to the longest: a
 * wait whose vblank never comes takes the kernel up to three seconds to give up. */
#define TP_BFI_VBL_RETRY_NS 1000000000LL
#define TP_BFI_VBL_RETRY_MAX_NS 60000000000LL

/* A synthetic event of a flip held while BFI stops: due only once the thread has sent the frame. */
#define TP_BFI_NOT_DUE INT64_MAX

/* ---- Settings and state -------------------------------------------------------------------------- */

int tp_bfi_on_fast(void) { return __atomic_load_n(&s_bfi_on, __ATOMIC_ACQUIRE); }

int tp_bfi_events_fast(void) { return __atomic_load_n(&tp_g.bfi_event_count, __ATOMIC_ACQUIRE) > 0; }

void tp_bfi_publish_settings(const ts_store* store) {
    const tp_bfi_settings s = tp_bfi_parse(ts_store_get(store, "persist.gammaos.bfi.enable"),
                                           ts_store_get(store, "persist.gammaos.bfi.mode"),
                                           ts_store_get(store, "persist.gammaos.bfi.black_floor"));
    pthread_mutex_lock(&tp_g.settings_lock);
    s_published = s;
    pthread_mutex_unlock(&tp_g.settings_lock);
    /* Turned on, the next game flip starts the cadence. Turned off, the flips go on through the hold
     * until the thread's tick (this is the thread) has nothing left to send or take away: tick()
     * clears the flag there. */
    if (s.enabled) __atomic_store_n(&s_bfi_on, 1, __ATOMIC_RELEASE);
}

static void wake_thread(void) {
    uint64_t v = 1;
    if (tp_g.wake_fd >= 0 && write(tp_g.wake_fd, &v, sizeof(v)) < 0) {
        /* the eventfd is full: the thread is awake already */
    }
}

/* A menu BFI stops for is up, or on its way: the Quick Menu, the button map, the pause gate, or the
 * CPU Quick Menu between its show and hide. A connected rescue link alone is not a menu, nor is a
 * banner or the volume bar on its own plane over the running game (tp_menu_stops_bfi). */
static int menu_up_locked(void) { return tp_menu_stops_bfi(&tp_g.menu); }

static int64_t mode_period_ns(const drmModeModeInfo* m) {
    if (m->clock != 0 && m->htotal != 0 && m->vtotal != 0)
        return (int64_t)m->htotal * (int64_t)m->vtotal * 1000000LL / (int64_t)m->clock; /* clock in kHz */
    if (m->vrefresh != 0) return 1000000000LL / (int64_t)m->vrefresh;
    return 16666667;
}

/* Ctm's or gamma's black taken off bfi_crtc at once, by blocking property sets, where no commit of
 * the hook's is to carry the colour back: a frame that was not held, a legacy flip, a teardown. The
 * game's own commits never carry it, so the picture would stay at the Black Floor. 0 when there is no
 * such black (any more). */
static int colour_undo_locked(void) {
    if (!tp_g.bfi_black_on || tp_g.bfi_black_mode == TP_BFI_MODE_LAYER) return 0;
    if (tp_colour_set_locked(tp_g.bfi_crtc) != 0) return -EINVAL;
    tp_g.bfi_black_on = 0;
    tp_g.bfi_restore_tries = 0;
    return 0;
}

/* The CRTC BFI runs on: its index (for the vblank waits), its mode's size and refresh. Read again
 * when the CRTC changes, after a mode set, and when BFI starts (a mode set while it was off is not
 * told here). bfi_crtc itself stays through a mode set: what is on it may have to be taken back. */
static void read_crtc_locked(uint32_t crtc) {
    drmModeCrtcPtr c;
    drmModeResPtr res;
    int i;
    if (crtc == 0 || (crtc == tp_g.bfi_crtc && !s_reread)) return;
    if (crtc != tp_g.bfi_crtc) { /* the black of the CRTC it leaves says nothing about this one */
        colour_undo_locked();
        tp_g.bfi_black_on = 0;
    }
    s_reread = 0;
    tp_g.bfi_crtc = crtc;
    tp_g.bfi_crtc_index = -1;
    tp_g.bfi_mode_w = tp_g.bfi_mode_h = 0;
    tp_g.bfi_refresh_ns = 16666667;
    tp_g.bfi_props_crtc = 0; /* its colour properties are read again too */
    if (tp_g.drm_fd < 0) return;
    c = tp_real_get_crtc(tp_g.drm_fd, crtc);
    if (c != NULL) {
        if (c->mode_valid) {
            tp_g.bfi_mode_w = c->mode.hdisplay;
            tp_g.bfi_mode_h = c->mode.vdisplay;
            tp_g.bfi_refresh_ns = mode_period_ns(&c->mode);
        }
        drmModeFreeCrtc(c);
    }
    res = tp_real.drmModeGetResources ? tp_real.drmModeGetResources(tp_g.drm_fd) : NULL;
    if (res != NULL) {
        for (i = 0; i < res->count_crtcs; i++)
            if (res->crtcs[i] == crtc) tp_g.bfi_crtc_index = i;
        drmModeFreeResources(res);
    }
    tp_bfi_set_periods(&tp_g.bfi, tp_g.bfi_refresh_ns, 0);
}

/* The CRTC an atomic game's primary plane is on (the plane's own, else the game's CRTC), read once
 * per plane and forgotten at a mode set and with the device (tp_bfi_teardown_locked). */
static uint32_t s_plane, s_crtc;

static uint32_t plane_crtc_locked(int fd, uint32_t plane) {
    drmModePlanePtr p;
    if (plane == 0) return 0;
    if (plane == s_plane && s_crtc != 0) return s_crtc;
    s_plane = plane;
    s_crtc = 0;
    p = drmModeGetPlane(fd, plane);
    if (p != NULL) {
        s_crtc = p->crtc_id;
        drmModeFreePlane(p);
    }
    return s_crtc != 0 ? s_crtc : tp_g.crtc_id; /* not on one yet: asked again at the next frame */
}

/* Takes the published keys and says whether BFI runs: enabled, the hook's thread up (it is the one
 * that shows the held frames), no menu, not Dual-Stack Display's stacked view (one picture on two
 * CRTCs), not turned off for the launch by misses. */
static int refresh_locked(void) {
    tp_bfi_settings s;
    int active;
    if (tp_g.bfi.next_frame_id == 0) tp_bfi_init(&tp_g.bfi, 16666667);
    pthread_mutex_lock(&tp_g.settings_lock);
    s = s_published;
    pthread_mutex_unlock(&tp_g.settings_lock);
    tp_g.bfi_settings = s;
    tp_bfi_set_enabled(&tp_g.bfi, s.enabled);
    tp_bfi_set_menu_up(&tp_g.bfi, menu_up_locked());
    active = tp_bfi_active(&tp_g.bfi) && tp_g.thread_started && tp_g.drm_fd >= 0 && !tp_stack_active_locked();
    if (active && !tp_g.bfi_active) {
        s_reread = 1;
        s_vbl_gap_ns = s_vbl_retry_ns = 0;
    }
    tp_g.bfi_active = active;
    if (active)
        s_released = 0;
    else
        s_passed = 0;
    return active;
}

/* BFI has stopped, but a commit of the hook's may still be pending, or the held frame or the black is
 * still the thread's to send or take away: the game's flip is held for the thread's next tick. */
static int stopping_locked(void) { return s_ticking && !s_released; }

int tp_bfi_active_locked(void) { return tp_g.bfi_active; }

int tp_bfi_carries_menu_locked(void) { return tp_g.bfi_active && tp_g.bfi_started && tp_g.bfi.shown_id != 0; }

/* Keep Running (parity item 19): a kept game's lease is revoked while it is parked, and only a call of
 * the game's own that fails has it moved onto the new one (retarget.c). A held flip always answers 0, and
 * its event could then never come, so for such a game the first flip after BFI starts, or starts again
 * under a menu that closed (it is parked from the menu), goes to the kernel as asked. */
static int must_pass_locked(void) { return !s_passed && tp_retarget_possible(); }

/* ---- Events ------------------------------------------------------------------------------------- */

static void set_event_count_locked(int n) { __atomic_store_n(&tp_g.bfi_event_count, n, __ATOMIC_RELEASE); }

static int queue_event_locked(void* user_data, int fd, uint32_t crtc, int64_t after_ns, int real) {
    tp_bfi_event* e;
    if (tp_g.bfi_event_count >= TP_BFI_EVENTS) return 0;
    e = &tp_g.bfi_events[tp_g.bfi_event_count];
    memset(e, 0, sizeof(*e));
    e->user_data = user_data;
    e->fd = fd;
    e->crtc_id = crtc;
    e->after_ns = after_ns;
    e->queued_vbl = tp_g.bfi_vbl_count;
    e->real = real;
    set_event_count_locked(tp_g.bfi_event_count + 1);
    return 1;
}

static void remove_event_locked(int i) {
    const int n = tp_g.bfi_event_count;
    if (i < 0 || i >= n) return;
    memmove(&tp_g.bfi_events[i], &tp_g.bfi_events[i + 1], sizeof(tp_g.bfi_events[0]) * (size_t)(n - i - 1));
    set_event_count_locked(n - 1);
}

/* The oldest real event for fd, taken off the queue for the hook's next commit to carry. */
static int take_real_event_locked(int fd, tp_bfi_event* out) {
    int i;
    for (i = 0; i < tp_g.bfi_event_count; i++) {
        if (!tp_g.bfi_events[i].real || tp_g.bfi_events[i].fd != fd) continue;
        *out = tp_g.bfi_events[i];
        remove_event_locked(i);
        return 1;
    }
    return 0;
}

/* The commit that was to carry e was refused: e goes back at the head of the queue, or is given up
 * after TP_BFI_EVENT_TRIES: a game that calls drmHandleEvent gets it from the next call then. */
static void put_back_event_locked(tp_bfi_event* e) {
    const int n = tp_g.bfi_event_count;
    if (++e->tries >= TP_BFI_EVENT_TRIES && tp_g.bfi_handle_seen &&
        queue_event_locked(e->user_data, e->fd, e->crtc_id, -1, 0))
        return;
    if (e->tries >= TP_BFI_EVENT_TRIES || n >= TP_BFI_EVENTS) {
        tp_log("bfi: a page-flip event the hook's commits could not carry is lost");
        return;
    }
    memmove(&tp_g.bfi_events[1], &tp_g.bfi_events[0], sizeof(tp_g.bfi_events[0]) * (size_t)n);
    tp_g.bfi_events[0] = *e;
    set_event_count_locked(n + 1);
}

static int has_synthetic_locked(void) {
    int i;
    for (i = 0; i < tp_g.bfi_event_count; i++)
        if (!tp_g.bfi_events[i].real) return 1;
    return 0;
}

static unsigned crtc_bits(int idx) {
    if (idx < 0) idx = 0;
    return ((unsigned)idx << DRM_VBLANK_HIGH_CRTC_SHIFT) & DRM_VBLANK_HIGH_CRTC_MASK;
}

/* Asks for a vblank event carrying the hook's cookie at the next vblank: the game's fd turns readable
 * there, and its drmHandleEvent then takes the synthetic events that are due. */
static void arm_wake_locked(int fd) {
    drmVBlank v;
    if (fd < 0) return;
    memset(&v, 0, sizeof(v));
    v.request.type = (drmVBlankSeqType)(DRM_VBLANK_RELATIVE | DRM_VBLANK_EVENT | crtc_bits(tp_g.bfi_crtc_index));
    v.request.sequence = 1;
    v.request.signal = (unsigned long)(uintptr_t)&s_cookie;
    if (drmWaitVBlank(fd, &v) != 0 && !tp_g.bfi_logged_vbl) {
        tp_g.bfi_logged_vbl = 1;
        tp_log("bfi: a vblank event for the game's wake-up was refused: %s", strerror(errno));
    }
}

/* A vblank was seen (the thread's wait, or a wake-up event the game read): synthetic events of
 * flips made before it are due. */
static void note_vblank_locked(int64_t t, unsigned seq) {
    if (t <= tp_g.bfi_vbl_ns) return;
    tp_g.bfi_vbl_ns = t;
    tp_g.bfi_vbl_seq = seq;
    tp_g.bfi_vbl_count++;
}

/* The vblank wait failed: the CRTC is off or its driver has no working vblank now. The thread follows
 * the clock, and no wake-up event comes either, so a game blocked on its fd would wait for a synthetic
 * event for ever: the queued ones become real, carried by the hook's next commits, and held frames keep
 * their own until a wait works again. */
static void vblank_failed_locked(int64_t now) {
    int i;
    for (i = 0; i < tp_g.bfi_event_count; i++)
        if (tp_g.bfi_events[i].after_ns >= 0) tp_g.bfi_events[i].real = 1; /* -1: no commit could carry it */
    s_vbl_gap_ns = s_vbl_gap_ns == 0 ? TP_BFI_VBL_RETRY_NS : 2 * s_vbl_gap_ns;
    if (s_vbl_gap_ns > TP_BFI_VBL_RETRY_MAX_NS) s_vbl_gap_ns = TP_BFI_VBL_RETRY_MAX_NS;
    s_vbl_retry_ns = now + s_vbl_gap_ns;
    if (!tp_g.bfi_vbl_failed && !tp_g.bfi_logged_wait) {
        tp_g.bfi_logged_wait = 1;
        tp_log("bfi: drmWaitVBlank failed on CRTC %u: the black refreshes follow the clock, and the game's flips keep "
               "their own events, until it works again",
               (unsigned)tp_g.bfi_crtc);
    }
    tp_g.bfi_vbl_failed = 1;
}

/* An event owed for a long time was not taken: the game does not read its events through
 * drmHandleEvent. Every synthetic event becomes a real one, carried by the hook's next commits, and
 * held frames keep their own events from now on. */
static void stale_events_locked(void) {
    int i, stale = 0;
    for (i = 0; i < tp_g.bfi_event_count; i++)
        if (!tp_g.bfi_events[i].real && tp_g.bfi_vbl_count - tp_g.bfi_events[i].queued_vbl >= TP_BFI_STALE_VBLANKS)
            stale = 1;
    if (!stale) return;
    tp_g.bfi_fallback_hold = 1;
    for (i = 0; i < tp_g.bfi_event_count; i++) tp_g.bfi_events[i].real = 1;
    if (!tp_g.bfi_logged_fallback) {
        tp_g.bfi_logged_fallback = 1;
        tp_log("bfi: the game did not take a page-flip event through drmHandleEvent for %u refreshes: its flips keep "
               "their own events from now on (it runs at the shown rate)",
               TP_BFI_STALE_VBLANKS);
    }
}

/* ---- What the CRTC shows -------------------------------------------------------------------------- */

static void read_colour_props_locked(void) {
    drmModeObjectPropertiesPtr props;
    uint32_t i;
    if (tp_g.bfi_props_crtc == tp_g.bfi_crtc && tp_g.bfi_crtc != 0) return;
    tp_g.bfi_ctm_prop = tp_g.bfi_gamma_prop = 0;
    tp_g.bfi_gamma_size = 0;
    if (tp_g.drm_fd < 0 || tp_g.bfi_crtc == 0) return;
    props = drmModeObjectGetProperties(tp_g.drm_fd, tp_g.bfi_crtc, DRM_MODE_OBJECT_CRTC);
    if (props == NULL) return; /* asked again at the next black refresh */
    tp_g.bfi_props_crtc = tp_g.bfi_crtc;
    for (i = 0; i < props->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(tp_g.drm_fd, props->props[i]);
        if (p == NULL) continue;
        if (strcmp(p->name, "CTM") == 0)
            tp_g.bfi_ctm_prop = p->prop_id;
        else if (strcmp(p->name, "GAMMA_LUT") == 0)
            tp_g.bfi_gamma_prop = p->prop_id;
        else if (strcmp(p->name, "GAMMA_LUT_SIZE") == 0)
            tp_g.bfi_gamma_size = props->prop_values[i];
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
}

/* The Mode the black refresh is made in: ctm and gamma need an atomic game and the CRTC's property;
 * without them, layer (logged once). */
static tp_bfi_mode effective_mode_locked(void) {
    const tp_bfi_mode want = tp_g.bfi_settings.mode;
    const char* why = NULL;
    if (want == TP_BFI_MODE_LAYER) return want;
    read_colour_props_locked();
    if (tp_g.bfi_kind != 2)
        why = "the game uses legacy page flips";
    else if (want == TP_BFI_MODE_CTM && tp_g.bfi_ctm_prop == 0)
        why = "the CRTC has no CTM";
    else if (want == TP_BFI_MODE_GAMMA &&
             (tp_g.bfi_gamma_prop == 0 || tp_g.bfi_gamma_size < 2 || tp_g.bfi_gamma_size > TP_BFI_GAMMA_MAX))
        why = "the CRTC has no usable GAMMA_LUT";
    if (why == NULL) return want;
    if (!tp_g.bfi_logged_mode_fallback) {
        tp_g.bfi_logged_mode_fallback = 1;
        tp_log("bfi: Mode %s falls back to layer on CRTC %u: %s", tp_bfi_mode_name(want), (unsigned)tp_g.bfi_crtc, why);
    }
    return TP_BFI_MODE_LAYER;
}

static uint32_t format_bpp(uint32_t format) {
    switch (format) {
        case DRM_FORMAT_XRGB8888:
        case DRM_FORMAT_ARGB8888:
        case DRM_FORMAT_XBGR8888:
        case DRM_FORMAT_ABGR8888:
            return 32;
        case DRM_FORMAT_RGB565:
        case DRM_FORMAT_BGR565:
            return 16;
        default:
            return 0;
    }
}

/* The size and format of a framebuffer the game's plane may show: the game's own, or one of the
 * shader's or the turned copy's scanout buffers. */
static int fb_info_locked(uint32_t fb, uint32_t* w, uint32_t* h, uint32_t* format) {
    const tp_fb* f;
    int i;
    if (fb == 0) return 0;
    f = tp_fbtable_find(&tp_g.fbs, fb);
    if (f != NULL) {
        *w = f->width;
        *h = f->height;
        *format = f->format;
        return 1;
    }
    for (i = 0; i < tp_g.ring_count; i++) {
        if (tp_g.ring[i].fb_id != fb) continue;
        *w = tp_g.ring_w;
        *h = tp_g.ring_h;
        *format = tp_g.ring_format;
        return 1;
    }
    for (i = 0; i < tp_g.turn_ring_count; i++) {
        if (tp_g.turn_ring[i].fb_id != fb) continue;
        *w = tp_g.turn_w;
        *h = tp_g.turn_h;
        *format = tp_g.turn_format;
        return 1;
    }
    return 0;
}

static void drop_black_fb_locked(void) {
    if (tp_g.bfi_black_fb != 0 && tp_g.drm_fd >= 0) {
        /* CloseFB leaves the plane as it is where libdrm has it; RmFB would turn a plane showing it off. */
        if (tp_real.drmModeCloseFB != NULL)
            tp_real.drmModeCloseFB(tp_g.drm_fd, tp_g.bfi_black_fb);
        else if (tp_real.drmModeRmFB != NULL)
            tp_real.drmModeRmFB(tp_g.drm_fd, tp_g.bfi_black_fb);
    }
    if (tp_g.bfi_black_bo != NULL) gbm_bo_destroy(tp_g.bfi_black_bo); /* before its device (teardown's order) */
    tp_g.bfi_black_bo = NULL;
    if (tp_g.bfi_black_handle != 0 && tp_g.drm_fd >= 0) {
        struct drm_mode_destroy_dumb dd;
        memset(&dd, 0, sizeof(dd));
        dd.handle = tp_g.bfi_black_handle;
        drmIoctl(tp_g.drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    }
    tp_g.bfi_black_fb = tp_g.bfi_black_handle = 0;
    tp_g.bfi_black_w = tp_g.bfi_black_h = tp_g.bfi_black_format = 0;
}

/* Fills the dumb buffer with the Black Floor's grey (opaque). A dumb buffer comes zeroed, so a
 * black floor of 0 in a format without alpha needs no fill. */
static void fill_black_locked(const struct drm_mode_create_dumb* cd, uint32_t format) {
    const uint32_t g = (uint32_t)(tp_g.bfi_settings.black_floor * 255.0 + 0.5);
    const int alpha = format == DRM_FORMAT_ARGB8888 || format == DRM_FORMAT_ABGR8888;
    struct drm_mode_map_dumb md;
    void* map;
    uint32_t x, y;
    if (g == 0 && !alpha) return;
    memset(&md, 0, sizeof(md));
    md.handle = cd->handle;
    if (drmIoctl(tp_g.drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &md) != 0) {
        tp_log("bfi: the black buffer cannot be mapped: the Black Floor is not filled in");
        return;
    }
    map = mmap(NULL, (size_t)cd->size, PROT_READ | PROT_WRITE, MAP_SHARED, tp_g.drm_fd, (off_t)md.offset);
    if (map == MAP_FAILED) {
        tp_log("bfi: the black buffer cannot be mapped (%s): the Black Floor is not filled in", strerror(errno));
        return;
    }
    if (cd->bpp == 16) {
        const uint16_t v = (uint16_t)(((g >> 3) << 11) | ((g >> 2) << 5) | (g >> 3));
        for (y = 0; y < cd->height; y++) {
            uint16_t* row = (uint16_t*)(void*)((char*)map + (size_t)y * cd->pitch);
            for (x = 0; x < cd->width; x++) row[x] = v;
        }
    } else {
        const uint32_t v = 0xff000000u | (g << 16) | (g << 8) | g;
        for (y = 0; y < cd->height; y++) {
            uint32_t* row = (uint32_t*)(void*)((char*)map + (size_t)y * cd->pitch);
            for (x = 0; x < cd->width; x++) row[x] = v;
        }
    }
    munmap(map, (size_t)cd->size);
}

/* The black buffer for Mode layer, made the first time and kept for the launch: at least the size
 * of the mode and of the frames the plane shows (the plane keeps the game's source rectangle, and a
 * legacy flip needs a buffer that covers the mode), in the format of the shown frame (a legacy flip
 * may not change the format), filled with the Black Floor's grey. Made again only when it is too
 * small, of another format or of another floor. */
static int ensure_black_fb_locked(void) {
    struct drm_mode_create_dumb cd;
    uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
    uint32_t w = tp_g.bfi_mode_w, h = tp_g.bfi_mode_h, format = DRM_FORMAT_XRGB8888, fw = 0, fh = 0, ff = 0;
    if (fb_info_locked(tp_g.last_shown_fb, &fw, &fh, &ff) || fb_info_locked(tp_g.last_game_fb, &fw, &fh, &ff)) {
        if (fw > w) w = fw;
        if (fh > h) h = fh;
        if (format_bpp(ff) != 0) format = ff;
    }
    if (w == 0 || h == 0 || tp_g.drm_fd < 0 || tp_real.drmModeAddFB2 == NULL) return 0;
    if (tp_g.bfi_black_fb != 0 && tp_g.bfi_black_w >= w && tp_g.bfi_black_h >= h && tp_g.bfi_black_format == format &&
        tp_g.bfi_black_floor_made == tp_g.bfi_settings.black_floor)
        return 1;
    if (tp_g.bfi_black_fb != 0) {
        /* Grow only: the larger of the two sizes. */
        if (tp_g.bfi_black_w > w) w = tp_g.bfi_black_w;
        if (tp_g.bfi_black_h > h) h = tp_g.bfi_black_h;
    }
    drop_black_fb_locked();
    {
        /* The plane shows tiled buffers (Cluster0 takes nothing else): the black is one of the same kind. */
        const uint32_t like = tp_g.last_shown_fb ? tp_g.last_shown_fb : tp_g.last_game_fb;
        if (tp_g.bfi_kind == 2 && tp_shade_fb_tiled_locked(tp_g.drm_fd, like)) {
            if (!tp_shade_solid_locked(tp_g.drm_fd, like, w, h, (float)tp_g.bfi_settings.black_floor, &tp_g.bfi_black_fb,
                                       &tp_g.bfi_black_bo)) {
                tp_log("bfi: no %ux%u black buffer of the game's kind", (unsigned)w, (unsigned)h);
                tp_g.bfi_black_fb = 0;
                return 0;
            }
            tp_g.bfi_black_w = w;
            tp_g.bfi_black_h = h;
            tp_g.bfi_black_format = format;
            tp_g.bfi_black_floor_made = tp_g.bfi_settings.black_floor;
            return 1;
        }
    }
    memset(&cd, 0, sizeof(cd));
    cd.width = w;
    cd.height = h;
    cd.bpp = format_bpp(format);
    if (drmIoctl(tp_g.drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) != 0) {
        tp_log("bfi: no %ux%u black buffer: %s", (unsigned)w, (unsigned)h, strerror(errno));
        return 0;
    }
    tp_g.bfi_black_handle = cd.handle;
    fill_black_locked(&cd, format);
    handles[0] = cd.handle;
    pitches[0] = cd.pitch;
    if (tp_real.drmModeAddFB2(tp_g.drm_fd, w, h, format, handles, pitches, offsets, &tp_g.bfi_black_fb, 0) != 0) {
        tp_log("bfi: the black buffer's framebuffer was refused");
        tp_g.bfi_black_fb = 0;
        drop_black_fb_locked();
        return 0;
    }
    tp_g.bfi_black_w = w;
    tp_g.bfi_black_h = h;
    tp_g.bfi_black_format = format;
    tp_g.bfi_black_floor_made = tp_g.bfi_settings.black_floor;
    return 1;
}

static void drop_black_blob_locked(void) {
    if (tp_g.bfi_black_blob != 0 && tp_g.drm_fd >= 0) drmModeDestroyPropertyBlob(tp_g.drm_fd, tp_g.bfi_black_blob);
    tp_g.bfi_black_blob = 0;
}

/* S31.32 sign-magnitude, for a value in 0..1. */
static uint64_t s3132(double v) {
    if (!(v > 0.0)) return 0;
    if (v > 1.0) v = 1.0;
    return (uint64_t)(v * 4294967296.0 + 0.5);
}

/* The black CTM (the Black Floor on the diagonal) or GAMMA_LUT (a ramp to the Black Floor), kept
 * until the Mode or the floor changes. */
static int ensure_black_blob_locked(tp_bfi_mode mode) {
    const double f = tp_g.bfi_settings.black_floor;
    int ok = 0;
    if (tp_g.bfi_black_blob != 0 && tp_g.bfi_black_blob_mode == (int)mode && tp_g.bfi_black_blob_floor == f) return 1;
    drop_black_blob_locked();
    if (mode == TP_BFI_MODE_CTM) {
        struct drm_color_ctm m;
        memset(&m, 0, sizeof(m));
        m.matrix[0] = m.matrix[4] = m.matrix[8] = s3132(f);
        ok = tp_real_create_blob(tp_g.drm_fd, &m, sizeof(m), &tp_g.bfi_black_blob) == 0;
    } else {
        const uint32_t n = (uint32_t)tp_g.bfi_gamma_size;
        struct drm_color_lut* l = (struct drm_color_lut*)calloc(n, sizeof(*l));
        uint32_t i;
        if (l == NULL) return 0;
        for (i = 0; i < n; i++) {
            const uint16_t v = (uint16_t)((double)i / (double)(n - 1) * f * 65535.0 + 0.5);
            l[i].red = l[i].green = l[i].blue = v;
        }
        ok = tp_real_create_blob(tp_g.drm_fd, l, sizeof(*l) * (size_t)n, &tp_g.bfi_black_blob) == 0;
        free(l);
    }
    if (!ok) {
        tp_g.bfi_black_blob = 0;
        return 0;
    }
    tp_g.bfi_black_blob_mode = (int)mode;
    tp_g.bfi_black_blob_floor = f;
    return 1;
}

/* A solo NONBLOCK commit of one property, with the event ev (0 or DRM_MODE_PAGE_FLIP_EVENT). */
static int atomic_one_locked(uint32_t obj, uint32_t prop, uint64_t value, uint32_t ev, void* user_data) {
    drmModeAtomicReqPtr req;
    int r = -EINVAL;
    if (obj == 0 || prop == 0 || tp_real.drmModeAtomicCommit == NULL || tp_real.drmModeAtomicAddProperty == NULL)
        return -EINVAL;
    req = drmModeAtomicAlloc();
    if (req == NULL) return -ENOMEM;
    if (tp_real.drmModeAtomicAddProperty(req, obj, prop, value) >= 0)
        r = tp_real.drmModeAtomicCommit(tp_g.drm_fd, req, DRM_MODE_ATOMIC_NONBLOCK | ev, user_data);
    tp_real.drmModeAtomicFree(req);
    return r;
}

/* A framebuffer on the game's plane by itself: the game's own kind of commit. */
static int show_fb_locked(uint32_t fb, uint32_t ev, void* user_data) {
    if (tp_g.bfi_kind == 2) return atomic_one_locked(tp_g.bfi_plane, tp_g.bfi_fb_prop, fb, ev, user_data);
    if (tp_real.drmModePageFlip == NULL) return -ENOSYS;
    return tp_real.drmModePageFlip(tp_g.drm_fd, tp_g.bfi_crtc, fb, ev, user_data);
}

/* The colour file's CTM and GAMMA_LUT back on the CRTC by themselves (ctm and gamma's black taken
 * away while the plane keeps its frame). flags: DRM_MODE_ATOMIC_NONBLOCK or 0 (a blocking commit,
 * which waits for a commit still pending instead of being refused), with the event or not. */
static int colour_back_locked(uint32_t flags, void* user_data) {
    drmModeAtomicReqPtr req;
    int r = -EINVAL;
    if (tp_real.drmModeAtomicCommit == NULL) return -ENOSYS;
    req = drmModeAtomicAlloc();
    if (req == NULL) return -ENOMEM;
    if (tp_colour_add_locked(req, tp_g.bfi_crtc) == 0)
        r = tp_real.drmModeAtomicCommit(tp_g.drm_fd, req, flags, user_data);
    tp_real.drmModeAtomicFree(req);
    return r;
}

/* The black refresh, carrying owed (a real event the game is owed) when given. */
static int commit_black_locked(const tp_bfi_event* owed) {
    const tp_bfi_mode mode = effective_mode_locked();
    const uint32_t ev = owed != NULL ? DRM_MODE_PAGE_FLIP_EVENT : 0;
    void* ud = owed != NULL ? owed->user_data : NULL;
    int r;
    if (mode == TP_BFI_MODE_LAYER) {
        if (!ensure_black_fb_locked()) return -ENOMEM;
        /* The Mode was ctm or gamma until now, and that black is still on the CRTC. */
        if ((r = colour_undo_locked()) != 0) return r;
        r = show_fb_locked(tp_g.bfi_black_fb, ev, ud);
    } else {
        if (!ensure_black_blob_locked(mode)) return -ENOMEM;
        r = atomic_one_locked(tp_g.bfi_crtc, mode == TP_BFI_MODE_CTM ? tp_g.bfi_ctm_prop : tp_g.bfi_gamma_prop,
                              tp_g.bfi_black_blob, ev, ud);
    }
    if (r == 0) {
        tp_g.bfi_black_on = 1;
        tp_g.bfi_black_mode = (int)mode;
    }
    return r;
}

/* Black off the screen with nothing new to show (BFI stopped): the last frame back on the plane, or
 * the colour back on the CRTC. 0 when done (or nothing to do).
 *
 * BFI has stopped, so the game's own commits go on meanwhile and a non-blocking one may be refused
 * behind them. Layer's black is replaced by the game's next frame anyway. Ctm's and gamma's is not
 * (the game's commits do not carry the colour), so after a refusal the colour goes back with a
 * blocking commit, which waits for the game's instead of being refused; after three of those fail,
 * each property is set by itself, and only when that fails too is it left (logged). */
static int restore_locked(void) {
    tp_bfi_event owed;
    int took;
    uint32_t ev;
    void* ud;
    int r;
    if (!tp_g.bfi_black_on) return 0;
    took = take_real_event_locked(tp_g.drm_fd, &owed);
    ev = took ? DRM_MODE_PAGE_FLIP_EVENT : 0;
    ud = took ? owed.user_data : NULL;
    if (tp_g.bfi_black_mode == TP_BFI_MODE_LAYER) {
        const uint32_t fb = tp_g.last_shown_fb ? tp_g.last_shown_fb : tp_g.last_game_fb;
        if (fb == 0) { /* nothing to put back: the game's next frame replaces the black */
            if (took) put_back_event_locked(&owed);
            tp_g.bfi_black_on = 0;
            return 0;
        }
        r = show_fb_locked(fb, ev, ud);
    } else {
        r = colour_back_locked(ev | (tp_g.bfi_restore_tries == 0 ? DRM_MODE_ATOMIC_NONBLOCK : 0u), ud);
    }
    if (r == 0) {
        tp_g.bfi_black_on = 0;
        tp_g.bfi_restore_tries = 0;
        return 0;
    }
    if (took) put_back_event_locked(&owed);
    if (++tp_g.bfi_restore_tries >= (tp_g.bfi_black_mode == TP_BFI_MODE_LAYER ? 3 : 4)) {
        if (colour_undo_locked() == 0 && !tp_g.bfi_black_on) return 0;
        if (tp_g.bfi_black_mode == TP_BFI_MODE_LAYER)
            tp_log("bfi: the black refresh could not be taken away (%d): the game's next frame replaces it", r);
        else
            tp_log("bfi: CRTC %u refused the colour back (%d): its %s stays at the Black Floor", (unsigned)tp_g.bfi_crtc,
                   r, tp_g.bfi_black_mode == TP_BFI_MODE_CTM ? "CTM" : "GAMMA_LUT");
        tp_g.bfi_black_on = 0;
        tp_g.bfi_restore_tries = 0;
    }
    return r;
}

/* ---- The held frame ------------------------------------------------------------------------------ */

static void release_pending_locked(void) {
    if (tp_g.bfi_pending.req != NULL) tp_real.drmModeAtomicFree(tp_g.bfi_pending.req);
    memset(&tp_g.bfi_pending, 0, sizeof(tp_g.bfi_pending));
}

/* The held frame is dropped: replaced by a newer flip, refused twice, or its framebuffer gone. Its
 * event, when the frame was to carry it, is still owed: synthetic for a game that calls
 * drmHandleEvent (at the next vblank, as a flip's comes), else real on the hook's next commit. */
static void drop_pending_locked(void) {
    tp_bfi_frame* p = &tp_g.bfi_pending;
    if (p->kind == 0) return;
    if (p->own_event) {
        const int real = !tp_g.bfi_handle_seen || tp_g.bfi_fallback_hold || tp_g.bfi_vbl_failed;
        if (!queue_event_locked(p->user_data, p->fd, p->crtc_id, tp_now_ns(), real))
            tp_log("bfi: the event queue is full: a dropped frame's event is lost");
        else if (!real)
            arm_wake_locked(p->fd);
    }
    release_pending_locked();
}

/* Commits the held frame through the interposers' frame path, with no event of its own when its
 * event is synthetic (a real one owed may ride on it instead), and, after a ctm or gamma black, the
 * colour back in the same commit. */
static int commit_pending_locked(void) {
    tp_bfi_frame* p = &tp_g.bfi_pending;
    uint32_t flags = p->flags;
    void* ud = p->user_data;
    tp_bfi_event owed;
    int took = 0, r, colour = 0;
    if (!p->own_event) {
        flags &= ~(uint32_t)DRM_MODE_PAGE_FLIP_EVENT;
        took = take_real_event_locked(p->fd, &owed);
        if (took) {
            flags |= DRM_MODE_PAGE_FLIP_EVENT;
            ud = owed.user_data;
        }
    }
    tp_g.bfi_copy = 1; /* shown from a copy, never the game's own buffer (hook.h) */
    if (p->kind == 1) {
        r = tp_flip_game_frame_locked(p->fd, p->crtc_id, p->fb_id, flags, ud);
    } else {
        drmModeAtomicReqPtr req = p->req, merged = NULL;
        if (tp_g.bfi_black_on && tp_g.bfi_black_mode != TP_BFI_MODE_LAYER) {
            /* The colour first and the game's own items after, so a CTM the game sets itself wins. */
            merged = drmModeAtomicAlloc();
            if (merged != NULL && tp_colour_add_locked(merged, p->crtc_id) == 0 && drmModeAtomicMerge(merged, p->req) == 0) {
                req = merged;
                colour = 1;
            }
        }
        r = tp_commit_game_req_locked(p->fd, req, flags | DRM_MODE_ATOMIC_NONBLOCK, ud, &p->scan);
        if (merged != NULL) tp_real.drmModeAtomicFree(merged);
    }
    tp_g.bfi_copy = 0;
    if (r == 0) {
        if (tp_g.bfi_black_mode == TP_BFI_MODE_LAYER || colour)
            tp_g.bfi_black_on = 0;
        else
            colour_undo_locked(); /* a legacy flip now, or no memory for the merge: the frame went without it */
    } else if (took) {
        put_back_event_locked(&owed);
    }
    return r;
}

/* A content refresh: the held frame. Refused (EBUSY behind a commit that has not latched, say), it
 * stays held for the next vblank; refused twice, it is dropped and its event still sent. */
static void show_pending_locked(int64_t at) {
    tp_bfi_frame* p = &tp_g.bfi_pending;
    int r;
    if (p->kind == 0) return;
    r = commit_pending_locked();
    if (r == 0) {
        tp_bfi_shown(&tp_g.bfi, p->frame_id, at);
        release_pending_locked();
        return;
    }
    if (++p->tries >= 2) {
        tp_log("bfi: a held frame was refused twice (%d): dropped", r);
        tp_bfi_drop_pending(&tp_g.bfi);
        drop_pending_locked();
    }
}

/* The game has stalled: its last frame again (the plane still holds it after a ctm or gamma black:
 * the colour alone comes back). */
static void repeat_locked(uint64_t frame, int64_t at) {
    tp_bfi_event owed;
    const int took = take_real_event_locked(tp_g.drm_fd, &owed);
    const uint32_t ev = took ? DRM_MODE_PAGE_FLIP_EVENT : 0;
    void* ud = took ? owed.user_data : NULL;
    const int colour = tp_g.bfi_black_on && tp_g.bfi_black_mode != TP_BFI_MODE_LAYER;
    const uint32_t fb = tp_g.last_shown_fb ? tp_g.last_shown_fb : tp_g.last_game_fb;
    int r;
    /* No flip of the game's is coming to carry a change of the menu's plane, so this commit does. */
    if ((colour || fb != 0) && tp_menu_live() && tp_menu_bfi_repeat_locked(tp_g.bfi_crtc, colour ? 0 : fb, ev, ud))
        r = 0;
    else if (colour)
        r = colour_back_locked(DRM_MODE_ATOMIC_NONBLOCK | ev, ud);
    else
        r = fb != 0 ? show_fb_locked(fb, ev, ud) : -ENOENT;
    if (r == 0) {
        tp_g.bfi_black_on = 0;
        tp_bfi_shown(&tp_g.bfi, frame, at);
    } else if (took) {
        put_back_event_locked(&owed);
    }
}

/* A black refresh: committed once, then kept on screen. A real event the game is owed rides on a
 * black commit, the same black again if need be. */
static void black_locked(int64_t at) {
    tp_bfi_event owed;
    const int took = take_real_event_locked(tp_g.drm_fd, &owed);
    const int again = tp_g.bfi_black_on;
    int r;
    if (again && !took) return;
    r = commit_black_locked(took ? &owed : NULL);
    if (r == 0) return;
    if (took) put_back_event_locked(&owed);
    if (again) return; /* the black is on screen all the same: no refresh was missed */
    if (tp_bfi_note_miss(&tp_g.bfi, at))
        tp_log("bfi: 3 black refreshes refused within a second (the last: %d): off for this launch", r);
}

/* A real event owed with nothing else to carry it: what is on screen is committed again with it. */
static void send_owed_locked(void) {
    tp_bfi_event owed;
    uint32_t fb;
    int r;
    if (!take_real_event_locked(tp_g.drm_fd, &owed)) return;
    if (tp_g.bfi_black_on) {
        r = commit_black_locked(&owed);
    } else {
        fb = tp_g.last_shown_fb ? tp_g.last_shown_fb : tp_g.last_game_fb;
        r = fb != 0 ? show_fb_locked(fb, DRM_MODE_PAGE_FLIP_EVENT, owed.user_data) : -ENOENT;
    }
    if (r != 0) put_back_event_locked(&owed);
}

/* BFI stopped (off, the menu, the stacked view, misses): the held frame goes at once with its
 * event, the black is taken away. */
static void flush_locked(void) {
    int sent = 0, guarded = 0, i;
    if (tp_g.bfi_pending.kind != 0) {
        const int own = tp_g.bfi_pending.own_event;
        if (commit_pending_locked() == 0) {
            release_pending_locked();
            sent = 1;
            guarded = own; /* the kernel sends the game its event when the frame is on screen */
        } else if (++tp_g.bfi_pending.tries >= 2) {
            drop_pending_locked();
        }
    }
    if (tp_g.bfi_pending.kind == 0 && tp_g.bfi_black_on) {
        if (restore_locked() == 0) sent = 1;
        guarded = 0;
    }
    if (tp_g.bfi_pending.kind != 0 || tp_g.bfi_black_on) return; /* tried again at the next tick */
    if (sent || tp_g.bfi_event_count > 0) {
        /* The game's events wait for the commit just made, so its next flip comes after that commit
         * has landed. */
        const int64_t now = tp_now_ns();
        for (i = 0; i < tp_g.bfi_event_count; i++) {
            tp_bfi_event* e = &tp_g.bfi_events[i];
            if (e->real) continue;
            if (sent || e->after_ns == TP_BFI_NOT_DUE) e->after_ns = now;
            guarded = 1;
        }
    }
    /* Nothing sent, or the game is waiting for an event that comes when what was sent is on screen:
     * its next flip may go to the kernel. Else it is held until the next vblank. */
    if (!sent || guarded) s_released = 1;
}

/* BFI runs again (the key, the menu closed) before a frame held while it stopped was sent: the cadence
 * takes that frame up, and its event is due at the next vblank as any held flip's. */
static void adopt_held_locked(void) {
    const int64_t now = tp_now_ns();
    int i;
    if (tp_g.bfi_pending.kind != 0 && tp_g.bfi.pending_id != tp_g.bfi_pending.frame_id)
        tp_g.bfi_pending.frame_id = tp_bfi_flip(&tp_g.bfi, now, NULL, NULL);
    for (i = 0; i < tp_g.bfi_event_count; i++)
        if (!tp_g.bfi_events[i].real && tp_g.bfi_events[i].after_ns == TP_BFI_NOT_DUE) tp_g.bfi_events[i].after_ns = now;
}

/* ---- The interposers' side ------------------------------------------------------------------------ */

/* Holds f (BFI runs). The game's frame period is measured from its flips; the replaced frame is
 * dropped; the flip's event is made synthetic when the game reads its events through
 * drmHandleEvent, else the frame keeps it. */
static int hold_locked(tp_bfi_frame* f) {
    const int64_t now = tp_now_ns();
    read_crtc_locked(f->crtc_id);
    if (tp_g.bfi_last_flip_ns != 0 && now > tp_g.bfi_last_flip_ns && now - tp_g.bfi_last_flip_ns < 250000000LL) {
        const int64_t d = now - tp_g.bfi_last_flip_ns, old = tp_g.bfi.content_period_ns;
        tp_bfi_set_periods(&tp_g.bfi, tp_g.bfi_refresh_ns, old > 0 ? (3 * old + d) / 4 : d);
    }
    tp_g.bfi_last_flip_ns = now;
    f->frame_id = tp_bfi_flip(&tp_g.bfi, now, NULL, NULL);
    if (tp_g.bfi_pending.kind != 0) drop_pending_locked(); /* dropped: a newer frame replaces it */
    f->flags &= ~(uint32_t)DRM_MODE_PAGE_FLIP_ASYNC;      /* BFI shows frames at vblanks only */
    f->own_event = 0;
    if (f->flags & DRM_MODE_PAGE_FLIP_EVENT) {
        if (tp_g.bfi_handle_seen && !tp_g.bfi_fallback_hold && !tp_g.bfi_vbl_failed &&
            queue_event_locked(f->user_data, f->fd, f->crtc_id, tp_g.bfi_active ? now : TP_BFI_NOT_DUE, 0)) {
            f->flags &= ~(uint32_t)DRM_MODE_PAGE_FLIP_EVENT;
            arm_wake_locked(f->fd);
        } else {
            f->own_event = 1;
            if (++s_own_events == 120 && !tp_g.bfi_handle_seen && !tp_g.bfi_logged_hold) {
                tp_g.bfi_logged_hold = 1;
                tp_log("bfi: the game has not called drmHandleEvent: its flips keep their own events (it runs at the "
                       "shown rate)");
            }
        }
    }
    tp_g.bfi_pending = *f;
    tp_g.bfi_kind = f->kind;
    tp_g.bfi_started = 1;
    if (!s_ticking) wake_thread(); /* the thread starts its vblank ticks */
    return 1;
}

int tp_bfi_hold_page_flip_locked(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data) {
    tp_bfi_frame f;
    if (flags & ~(uint32_t)(DRM_MODE_PAGE_FLIP_EVENT | DRM_MODE_PAGE_FLIP_ASYNC)) return 0; /* a target flip: as asked */
    if (refresh_locked() ? must_pass_locked() : !stopping_locked()) return 0;
    memset(&f, 0, sizeof(f));
    f.kind = 1;
    f.fd = fd;
    f.crtc_id = crtc_id;
    f.fb_id = fb_id;
    f.flags = flags;
    f.user_data = user_data;
    return hold_locked(&f);
}

int tp_bfi_hold_atomic_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data,
                              const tp_atomic_scan* scan) {
    tp_bfi_frame f;
    uint32_t crtc;
    if (flags & (DRM_MODE_ATOMIC_TEST_ONLY | DRM_MODE_ATOMIC_ALLOW_MODESET)) return 0;
    if (refresh_locked() ? must_pass_locked() : !stopping_locked()) return 0;
    if (scan->fence) {
        /* A fence the game sets is for this commit as it makes it: an IN_FENCE_FD it may close once
         * the call returns, an OUT_FENCE_PTR the kernel writes into the game's memory at the
         * commit. So is a blob (a CTM or GAMMA_LUT of its own), which it may destroy at once, and
         * the held copy would then be refused. BFI stays off for this launch. */
        tp_g.bfi.disabled_for_launch = 1;
        tp_g.bfi_active = 0;
        tp_log("bfi: the game's commits carry fences or property blobs, which cannot wait: off for this launch");
        return 0;
    }
    crtc = plane_crtc_locked(fd, scan->plane);
    if (crtc == 0) return 0;
    memset(&f, 0, sizeof(f));
    f.req = drmModeAtomicDuplicate(req);
    if (f.req == NULL) return 0;
    f.kind = 2;
    f.fd = fd;
    f.crtc_id = crtc;
    f.fb_id = scan->game_fb;
    f.flags = flags;
    f.user_data = user_data;
    f.scan = *scan;
    tp_g.bfi_plane = scan->plane;
    tp_g.bfi_fb_prop = scan->fb_prop;
    return hold_locked(&f);
}

void tp_bfi_wait_after_hold(int fd) {
    drmVBlank v;
    int idx;
    pthread_mutex_lock(&tp_g.lock);
    idx = tp_g.bfi_crtc_index;
    pthread_mutex_unlock(&tp_g.lock);
    memset(&v, 0, sizeof(v));
    v.request.type = (drmVBlankSeqType)(DRM_VBLANK_RELATIVE | crtc_bits(idx));
    v.request.sequence = 1;
    if (drmWaitVBlank(fd, &v) != 0) {
        /* no vblank to wait for: the game goes on at once */
    }
}

void tp_bfi_passed_locked(int modeset) {
    if (modeset) {
        s_reread = 1;         /* the mode, its size and refresh */
        s_plane = s_crtc = 0; /* the plane may be on another CRTC now */
        s_vbl_gap_ns = s_vbl_retry_ns = 0; /* and its vblanks may work */
    }
    /* The frame that went through replaced layer's black; the colour's is still on the CRTC. */
    if (tp_g.bfi_black_mode == TP_BFI_MODE_LAYER)
        tp_g.bfi_black_on = 0;
    else
        colour_undo_locked();
    /* The frame still held is older than it (a mode set, a target flip or a fence is never held). */
    if (tp_g.bfi_pending.kind != 0) drop_pending_locked();
    if (!tp_g.bfi_active) return;
    s_passed = 1;
    /* After a mode set the game may show nothing new for long, or have turned the CRTC off, and a
     * black commit refused there would count as a miss: the cadence starts again at its next flip. */
    if (modeset)
        tp_bfi_restart(&tp_g.bfi);
    else
        tp_bfi_content_shown(&tp_g.bfi, tp_now_ns());
}

void tp_bfi_primary_replaced_locked(uint32_t crtc_id) {
    if (tp_g.bfi_black_mode == TP_BFI_MODE_LAYER && tp_g.bfi_crtc == crtc_id) tp_g.bfi_black_on = 0;
}

void tp_bfi_fb_removed_locked(uint32_t fb_id) {
    const tp_bfi_frame* p = &tp_g.bfi_pending;
    int i, used;
    if (p->kind == 0) return;
    used = p->fb_id == fb_id;
    for (i = 0; i < p->scan.other_fbs; i++) used |= p->scan.other_fb[i] == fb_id;
    if (!used) return;
    tp_bfi_drop_pending(&tp_g.bfi);
    drop_pending_locked();
}

/* ---- The hook's thread ----------------------------------------------------------------------------- */

/* The thread's answer, noted: while it ticks, a hold need not wake it. Once it stops ticking with BFI
 * turned off, the interposers' fast check is off too. */
static int64_t tick(int64_t next) {
    s_ticking = next != 0;
    if (next == 0 && tp_bfi_on_fast()) {
        pthread_mutex_lock(&tp_g.settings_lock);
        if (!s_published.enabled) __atomic_store_n(&s_bfi_on, 0, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&tp_g.settings_lock);
    }
    return next;
}

int64_t tp_bfi_wait_vblank_unlocked(unsigned* seq) {
    drmVBlank v;
    int fd, idx;
    int64_t t;
    pthread_mutex_lock(&tp_g.lock);
    fd = tp_g.drm_fd;
    idx = tp_g.bfi_crtc_index;
    pthread_mutex_unlock(&tp_g.lock);
    if (fd < 0) return -1;
    memset(&v, 0, sizeof(v));
    v.request.type = (drmVBlankSeqType)(DRM_VBLANK_RELATIVE | crtc_bits(idx));
    v.request.sequence = 1;
    if (drmWaitVBlank(fd, &v) != 0) return -1;
    *seq = v.reply.sequence;
    t = (int64_t)v.reply.tval_sec * 1000000000LL + (int64_t)v.reply.tval_usec * 1000LL;
    return t > 0 ? t : tp_now_ns();
}

int64_t tp_bfi_thread_locked(int64_t now_ns, int64_t vbl_ns, unsigned vbl_seq) {
    uint64_t frame = 0;
    int64_t at;
    if (!tp_g.bfi_started) return tick(0);
    if (vbl_ns > 0) {
        note_vblank_locked(vbl_ns, vbl_seq);
        tp_g.bfi_vbl_failed = 0;
        s_vbl_gap_ns = s_vbl_retry_ns = 0;
    } else if (vbl_ns < 0) {
        vblank_failed_locked(now_ns);
    }
    if (!refresh_locked()) {
        int i, real = 0;
        flush_locked();
        send_owed_locked();
        for (i = 0; i < tp_g.bfi_event_count; i++) {
            real |= tp_g.bfi_events[i].real;
            /* A game gated under the menu takes its event when it goes on: the time here says nothing
             * about how it reads its events (stale_events_locked). */
            tp_g.bfi_events[i].queued_vbl = tp_g.bfi_vbl_count;
        }
        if (s_released && tp_g.bfi_pending.kind == 0 && !tp_g.bfi_black_on && !real) {
            if (tp_g.bfi_event_count == 0) return tick(0);
            /* The events left are due and the game's fd has been readable for a while: its next
             * drmHandleEvent gives them, however long that takes, with no thread awake for it. */
            if (s_idle_ticks >= TP_BFI_STALE_VBLANKS) return tick(0);
            if (vbl_ns > 0 || tp_g.bfi_vbl_failed) s_idle_ticks++;
        }
        if (has_synthetic_locked() && tp_g.bfi_handle_seen) arm_wake_locked(tp_g.drm_fd);
        /* At the next vblank, when what was just committed has landed. */
        return tick(tp_g.bfi_vbl_failed ? now_ns + tp_g.bfi_refresh_ns : TP_BFI_WAIT_VBLANK);
    }
    s_idle_ticks = 0;
    adopt_held_locked();
    stale_events_locked();
    if (tp_g.bfi_vbl_failed) {
        if (now_ns < tp_g.bfi_tick_ns) return tick(tp_g.bfi_tick_ns);
        at = now_ns;
        tp_g.bfi_tick_ns = now_ns + tp_g.bfi_refresh_ns;
    } else if (vbl_ns <= 0) {
        return tick(TP_BFI_WAIT_VBLANK); /* woken by a hold: the vblank first */
    } else {
        at = vbl_ns;
    }
    if (!tp_g.bfi.started_logged) {
        tp_g.bfi.started_logged = 1;
        tp_log("bfi: on: Mode %s (black by %s), Black Floor %.3f, CRTC %u at %.3f Hz, the game's frames every %.2f ms "
               "(no refresh gate)",
               tp_bfi_mode_name(tp_g.bfi_settings.mode), tp_bfi_mode_name(effective_mode_locked()),
               tp_g.bfi_settings.black_floor, (unsigned)tp_g.bfi_crtc, 1e9 / (double)tp_g.bfi_refresh_ns,
               (double)tp_g.bfi.content_period_ns / 1e6);
    }
    switch (tp_bfi_vblank(&tp_g.bfi, at, &frame)) {
        case TP_BFI_SHOW_CONTENT:
            show_pending_locked(at);
            break;
        case TP_BFI_SHOW_REPEAT:
            repeat_locked(frame, at);
            break;
        case TP_BFI_SHOW_BLACK:
            black_locked(at);
            break;
        case TP_BFI_SHOW_NOTHING:
        default:
            send_owed_locked();
            break;
    }
    /* A synthetic event still owed: the game's fd is woken at the next vblank too, in case it read
     * the last wake-up before the event was due. */
    if (has_synthetic_locked() && tp_g.bfi_handle_seen) arm_wake_locked(tp_g.drm_fd);
    return tick(tp_g.bfi_vbl_failed && now_ns < s_vbl_retry_ns ? tp_g.bfi_tick_ns : TP_BFI_WAIT_VBLANK);
}

void tp_bfi_teardown_locked(void) {
    int i;
    colour_undo_locked(); /* the CRTC may be the next device's too, and nothing else gives it its colour back */
    drop_pending_locked();
    /* The device goes: no commit carries a real event any more; the game may still read them. */
    for (i = 0; i < tp_g.bfi_event_count; i++) {
        tp_g.bfi_events[i].real = 0;
        tp_g.bfi_events[i].after_ns = -1;
    }
    drop_black_fb_locked();
    drop_black_blob_locked();
    tp_g.bfi_black_on = 0;
    tp_g.bfi_crtc = 0;
    tp_g.bfi_props_crtc = 0;
    tp_g.bfi_plane = tp_g.bfi_fb_prop = 0;
    s_plane = s_crtc = 0;
    tp_g.bfi_kind = 0;
    tp_g.bfi_last_flip_ns = 0;
    tp_bfi_init(&tp_g.bfi, tp_g.bfi_refresh_ns);
    tp_g.bfi_started = 0;
    tp_g.bfi_active = 0; /* until the next device's first flip */
    tp_g.bfi_vbl_failed = 0; /* a revoked lease's waits fail; the next device's need not */
    s_vbl_gap_ns = s_vbl_retry_ns = 0;
    s_idle_ticks = 0;
    s_passed = 0;
    s_released = 1; /* nothing of the hook's is on the next device */
}

/* ---- drmHandleEvent --------------------------------------------------------------------------------- */

/* The game's own handlers while the real drmHandleEvent runs on this thread with the hook's. */
static __thread const drmEventContext* t_game_ctx;

static void wake_vblank(int fd, unsigned int seq, unsigned int sec, unsigned int usec, void* user_data) {
    if (user_data == (void*)&s_cookie) {
        pthread_mutex_lock(&tp_g.lock);
        note_vblank_locked((int64_t)sec * 1000000000LL + (int64_t)usec * 1000LL, seq);
        pthread_mutex_unlock(&tp_g.lock);
        return;
    }
    if (t_game_ctx != NULL && t_game_ctx->vblank_handler != NULL) t_game_ctx->vblank_handler(fd, seq, sec, usec, user_data);
}

static void send_flip_event(int fd, const drmEventContext* ctx, unsigned seq, int64_t t, uint32_t crtc,
                            void* user_data) {
    const unsigned sec = (unsigned)(t / 1000000000LL), usec = (unsigned)((t % 1000000000LL) / 1000LL);
    (void)crtc;
#if DRM_EVENT_CONTEXT_VERSION >= 3
    if (ctx->version >= 3 && ctx->page_flip_handler2 != NULL) {
        ctx->page_flip_handler2(fd, seq, sec, usec, crtc, user_data);
        return;
    }
#endif
    if (ctx->version >= 2 && ctx->page_flip_handler != NULL) ctx->page_flip_handler(fd, seq, sec, usec, user_data);
}

/* Delivers the synthetic events for fd that are due (a vblank after their flip has been seen), the
 * oldest first, with the hook's lock free while each handler runs (it may flip again). */
static int deliver_due(int fd, const drmEventContext* ctx) {
    int n = 0;
    for (;;) {
        tp_bfi_event e;
        unsigned seq;
        int64_t t;
        int i, found = -1;
        pthread_mutex_lock(&tp_g.lock);
        for (i = 0; i < tp_g.bfi_event_count && found < 0; i++) {
            const tp_bfi_event* q = &tp_g.bfi_events[i];
            if (!q->real && q->fd == fd && tp_g.bfi_vbl_ns > q->after_ns) found = i;
        }
        if (found < 0) {
            pthread_mutex_unlock(&tp_g.lock);
            return n;
        }
        e = tp_g.bfi_events[found];
        remove_event_locked(found);
        seq = tp_g.bfi_vbl_seq;
        t = tp_g.bfi_vbl_ns > 0 ? tp_g.bfi_vbl_ns : tp_now_ns();
        pthread_mutex_unlock(&tp_g.lock);
        send_flip_event(fd, ctx, seq, t, e.crtc_id, e.user_data);
        n++;
    }
}

static int readable(int fd) {
    struct pollfd p;
    p.fd = fd;
    p.events = POLLIN;
    p.revents = 0;
    return poll(&p, 1, 0) > 0 && (p.revents & POLLIN) != 0;
}

int tp_bfi_handle_event(int fd, drmEventContextPtr evctx) {
    drmEventContext mine;
    const drmEventContext* saved;
    int r, delivered;
    if (evctx == NULL) {
        if (tp_real.drmHandleEvent == NULL) {
            errno = ENOSYS;
            return -1;
        }
        return tp_real.drmHandleEvent(fd, evctx);
    }
    pthread_mutex_lock(&tp_g.lock);
    tp_g.bfi_handle_seen = 1;
    pthread_mutex_unlock(&tp_g.lock);
    delivered = deliver_due(fd, evctx);
    /* Events given: the real read only if the fd has more, so a call that would have returned on
     * the event does not block. */
    if (delivered > 0 && !readable(fd)) return 0;
    if (tp_real.drmHandleEvent == NULL) {
        if (delivered > 0) return 0;
        errno = ENOSYS;
        return -1;
    }
    /* The real read with the hook's vblank handler, which swallows the wake-up events and passes
     * every other one on; the game's page-flip handlers as they are. */
    memset(&mine, 0, sizeof(mine));
    mine.version = evctx->version < 2 ? 2 : evctx->version;
    if (mine.version > DRM_EVENT_CONTEXT_VERSION) mine.version = DRM_EVENT_CONTEXT_VERSION;
    mine.vblank_handler = wake_vblank;
    if (evctx->version >= 2) mine.page_flip_handler = evctx->page_flip_handler;
#if DRM_EVENT_CONTEXT_VERSION >= 3
    if (evctx->version >= 3) mine.page_flip_handler2 = evctx->page_flip_handler2;
#endif
#if DRM_EVENT_CONTEXT_VERSION >= 4
    if (evctx->version >= 4) mine.sequence_handler = evctx->sequence_handler;
#endif
    saved = t_game_ctx;
    t_game_ctx = evctx;
    r = tp_real.drmHandleEvent(fd, &mine);
    t_game_ctx = saved;
    deliver_due(fd, evctx);
    return r;
}
