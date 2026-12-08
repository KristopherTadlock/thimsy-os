/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The interposers (docs/linux/overlay.md 2A.2, 2A.4, 2A.5; global-shaders.md 3.1, 3.3). With the
 * global shader off and the menu hidden, each is the pass-through overlay.md describes: a call, a
 * few flag checks (the shader, the gate, the menu's live flag), the real function. While the menu
 * is up, the flips hand it to shell/menu_kms.c (paths (a), (b), (d)) and the swap to
 * shell/menu_quad.c (path (c)); while the pause gate holds, the game's render thread waits at the
 * top of its next swap or flip.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <string.h>

#include "shell/hook.h"

#define TP_EXPORT __attribute__((visibility("default")))

/* ---- Recording the game's framebuffers -------------------------------------------------------- */

static void record_fb(const tp_fb* fb) {
    tp_fb dropped;
    pthread_mutex_lock(&tp_g.lock);
    tp_fbtable_add(&tp_g.fbs, fb, &dropped);
    if (dropped.in_use) tp_shade_drop_import_locked(&dropped);
    pthread_mutex_unlock(&tp_g.lock);
}

static void forget_fb(uint32_t fb_id) {
    tp_fb removed;
    pthread_mutex_lock(&tp_g.lock);
    if (tp_fbtable_remove(&tp_g.fbs, fb_id, &removed)) tp_shade_drop_import_locked(&removed);
    if (tp_g.last_game_fb == fb_id) tp_g.last_game_fb = 0;
    /* Path (d) puts back, and `frozen` hands Nano, last_shown_fb first: never a removed one. */
    if (tp_g.last_shown_fb == fb_id) tp_g.last_shown_fb = 0;
    pthread_mutex_unlock(&tp_g.lock);
}

TP_EXPORT int drmModeAddFB(int fd, uint32_t width, uint32_t height, uint8_t depth, uint8_t bpp, uint32_t pitch,
                           uint32_t bo_handle, uint32_t* buf_id) {
    int r;
    tp_real_resolve();
    if (tp_real.drmModeAddFB == NULL) return -ENOSYS;
    r = tp_real.drmModeAddFB(fd, width, height, depth, bpp, pitch, bo_handle, buf_id);
    if (r == 0 && buf_id && !tp_g.forked) {
        tp_fb fb;
        memset(&fb, 0, sizeof(fb));
        fb.fb_id = *buf_id;
        fb.width = width;
        fb.height = height;
        fb.format = tp_legacy_format(depth, bpp);
        fb.handles[0] = bo_handle;
        fb.pitches[0] = pitch;
        if (fb.format != 0) {
            tp_hook_start();
            if (fd >= 0) tp_g.drm_fd = fd;
            record_fb(&fb);
        }
    }
    return r;
}

static void record_fb2(int fd, uint32_t width, uint32_t height, uint32_t format, const uint32_t handles[4],
                       const uint32_t pitches[4], const uint32_t offsets[4], const uint64_t modifiers[4],
                       uint32_t fb_id, uint32_t flags) {
    tp_fb fb;
    int i;
    memset(&fb, 0, sizeof(fb));
    fb.fb_id = fb_id;
    fb.width = width;
    fb.height = height;
    fb.format = format;
    for (i = 0; i < 4; i++) {
        fb.handles[i] = handles ? handles[i] : 0;
        fb.pitches[i] = pitches ? pitches[i] : 0;
        fb.offsets[i] = offsets ? offsets[i] : 0;
    }
    if (modifiers && (flags & DRM_MODE_FB_MODIFIERS)) {
        fb.has_modifier = 1;
        fb.modifier = modifiers[0];
    }
    tp_hook_start();
    if (fd >= 0) tp_g.drm_fd = fd;
    record_fb(&fb);
}

TP_EXPORT int drmModeAddFB2(int fd, uint32_t width, uint32_t height, uint32_t pixel_format,
                            const uint32_t bo_handles[4], const uint32_t pitches[4], const uint32_t offsets[4],
                            uint32_t* buf_id, uint32_t flags) {
    int r;
    tp_real_resolve();
    if (tp_real.drmModeAddFB2 == NULL) return -ENOSYS;
    r = tp_real.drmModeAddFB2(fd, width, height, pixel_format, bo_handles, pitches, offsets, buf_id, flags);
    if (r == 0 && buf_id && !tp_g.forked)
        record_fb2(fd, width, height, pixel_format, bo_handles, pitches, offsets, NULL, *buf_id, flags);
    return r;
}

TP_EXPORT int drmModeAddFB2WithModifiers(int fd, uint32_t width, uint32_t height, uint32_t pixel_format,
                                         const uint32_t bo_handles[4], const uint32_t pitches[4],
                                         const uint32_t offsets[4], const uint64_t modifier[4], uint32_t* buf_id,
                                         uint32_t flags) {
    int r;
    tp_real_resolve();
    if (tp_real.drmModeAddFB2WithModifiers == NULL) return -ENOSYS;
    r = tp_real.drmModeAddFB2WithModifiers(fd, width, height, pixel_format, bo_handles, pitches, offsets, modifier,
                                           buf_id, flags);
    if (r == 0 && buf_id && !tp_g.forked)
        record_fb2(fd, width, height, pixel_format, bo_handles, pitches, offsets, modifier, *buf_id, flags);
    return r;
}

TP_EXPORT int drmModeRmFB(int fd, uint32_t buffer_id) {
    tp_real_resolve();
    if (tp_real.drmModeRmFB == NULL) return -ENOSYS;
    tp_hook_start();
    if (!tp_g.forked) forget_fb(buffer_id); /* before: the kernel may hand the id out again at once */
    return tp_real.drmModeRmFB(fd, buffer_id);
}

TP_EXPORT int drmModeCloseFB(int fd, uint32_t buffer_id) {
    tp_real_resolve();
    if (tp_real.drmModeCloseFB == NULL) return -ENOSYS;
    tp_hook_start();
    if (!tp_g.forked) forget_fb(buffer_id);
    return tp_real.drmModeCloseFB(fd, buffer_id);
}

TP_EXPORT struct gbm_device* gbm_create_device(int fd) {
    struct gbm_device* gbm;
    int i;
    tp_real_resolve();
    if (tp_real.gbm_create_device == NULL) {
        errno = ENOSYS;
        return NULL;
    }
    gbm = tp_real.gbm_create_device(fd);
    if (gbm && !tp_g.forked) { /* record only: the game's device, for the scanout buffers (3.1 step 4) */
        tp_hook_start();
        pthread_mutex_lock(&tp_g.lock);
        for (i = 0; i < TP_GBM_MAX; i++) {
            if (tp_g.gbms[i].gbm == NULL || tp_g.gbms[i].fd == fd) {
                tp_g.gbms[i].fd = fd;
                tp_g.gbms[i].gbm = gbm;
                break;
            }
        }
        pthread_mutex_unlock(&tp_g.lock);
    }
    return gbm;
}

static void forget_prop_caches(void);

/* Record-only too: RetroArch's drm_ctx destroys its GBM device when it reinitialises video. The
 * scanout ring was allocated on it, so the ring, the imports and the contexts go first, while the
 * device still exists; the real call follows. */
TP_EXPORT void gbm_device_destroy(struct gbm_device* gbm) {
    int i;
    tp_real_resolve();
    if (gbm != NULL && !tp_g.forked) {
        pthread_mutex_lock(&tp_g.lock);
        for (i = 0; i < TP_GBM_MAX; i++) {
            if (tp_g.gbms[i].gbm != gbm) continue;
            /* The menu's buffers are on the game's fd, which may close next: freed first too. */
            tp_menu_teardown_locked("the game destroyed its GBM device");
            tp_shade_teardown_locked("the game destroyed its GBM device");
            forget_prop_caches(); /* the next device's ids may differ */
            tp_g.gbms[i].gbm = NULL;
            tp_g.gbms[i].fd = -1;
        }
        pthread_mutex_unlock(&tp_g.lock);
    }
    if (tp_real.gbm_device_destroy) tp_real.gbm_device_destroy(gbm);
}

/* ---- The game's EGL display ------------------------------------------------------------------- */

/* Record-only: the hook's contexts live on the game's display, and an EGL 1.4 eglTerminate ends
 * them with the game's. They, and everything made in them, are freed first; the display is
 * forgotten, and the next swap records the new one. */
TP_EXPORT EGLBoolean eglTerminate(EGLDisplay dpy) {
    tp_real_resolve();
    if (tp_real.eglTerminate == NULL) return EGL_FALSE;
    if (dpy != EGL_NO_DISPLAY && !tp_g.forked) {
        pthread_mutex_lock(&tp_g.lock);
        if (dpy == tp_g.dpy) {
            tp_menu_quad_forget_locked(); /* path (c)'s imports live on this display */
            tp_shade_teardown_locked("the game terminated its EGL display");
            tp_g.dpy = EGL_NO_DISPLAY;
        }
        pthread_mutex_unlock(&tp_g.lock);
    }
    return tp_real.eglTerminate(dpy);
}

/* ---- The flips -------------------------------------------------------------------------------- */

/* With tp_g.lock held: the scanout buffer to show instead of fb_id, or 0 to pass through. */
static uint32_t shade_for(int fd, uint32_t fb_id) {
    if (!(tp_shade_on_fast() || tp_g.shade.resources_live)) return 0;
    if (!tp_shade_refresh_locked()) return 0;
    if (tp_shade_flip_action(&tp_g.shade, &tp_g.settings, tp_g.dpy != EGL_NO_DISPLAY, 1) != TP_DO_SHADE) return 0;
    return tp_shade_s1_locked(fd, fb_id, 1);
}

TP_EXPORT int drmModePageFlip(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data) {
    uint32_t out_fb;
    int r;
    tp_real_resolve();
    if (tp_real.drmModePageFlip == NULL) return -ENOSYS;
    if (tp_g.forked) return tp_real.drmModePageFlip(fd, crtc_id, fb_id, flags, user_data);
    tp_hook_start();
    tp_menu_gate_wait(); /* the pause gate, for a game the hook reaches only at its flip (2A.5) */
    pthread_mutex_lock(&tp_g.lock);
    tp_g.drm_fd = fd;
    tp_g.crtc_id = crtc_id;
    tp_g.last_game_fb = fb_id;
    if (!tp_g.attached) tp_menu_attach_locked();
    out_fb = shade_for(fd, fb_id);
    if (tp_menu_live()) {
        int handled = 0;
        if (out_fb != 0) tp_menu_quad_ring_locked(out_fb); /* path (c) under S1: unshaded menu */
        tp_menu_page_flip_locked(fd, crtc_id, out_fb ? out_fb : fb_id, flags, user_data, &handled);
        if (handled) { /* turned into an atomic commit carrying the menu (2A.4 a) */
            tp_g.last_shown_fb = out_fb ? out_fb : fb_id;
            tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
            pthread_mutex_unlock(&tp_g.lock);
            return 0;
        }
        flags = tp_menu_flip_flags(flags); /* no ASYNC while the menu is up */
    }
    if (out_fb != 0) {
        r = tp_real.drmModePageFlip(fd, crtc_id, out_fb, flags, user_data);
        if (r != 0) {
            /* The game's own call, unchanged: it never sees an error it would not have got. */
            r = tp_real.drmModePageFlip(fd, crtc_id, fb_id, flags, user_data);
            if (r == 0) tp_shade_demote(&tp_g.shade, TP_PATH_S2, "the shaded page flip was refused");
            out_fb = 0;
        }
    } else {
        r = tp_real.drmModePageFlip(fd, crtc_id, fb_id, flags, user_data);
    }
    if (r == 0) {
        tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
        tp_g.last_shown_fb = out_fb ? out_fb : fb_id;
    }
    if (tp_menu_live()) tp_menu_game_commit_locked(r == 0);
    pthread_mutex_unlock(&tp_g.lock);
    return r;
}

TP_EXPORT int drmModeSetCrtc(int fd, uint32_t crtc_id, uint32_t buffer_id, uint32_t x, uint32_t y,
                             uint32_t* connectors, int count, drmModeModeInfoPtr mode) {
    uint32_t out_fb = 0;
    int r, live, modeset, mode_changed;
    tp_real_resolve();
    if (tp_real.drmModeSetCrtc == NULL) return -ENOSYS;
    if (tp_g.forked) return tp_real.drmModeSetCrtc(fd, crtc_id, buffer_id, x, y, connectors, count, mode);
    tp_hook_start();
    if (buffer_id != 0) tp_menu_gate_wait(); /* a game that shows its frames by set-CRTC */
    pthread_mutex_lock(&tp_g.lock);
    tp_g.drm_fd = fd;
    tp_g.crtc_id = crtc_id;
    /* A new mode while the menu is up: the plane goes down first, and up again at the new size
     * (2A.4 a). The same mode repeated changes nothing for the menu plane. Compared only while the
     * menu is up, so a game that shows its frames by set-CRTC pays nothing more while it is hidden
     * (Z6); a mode changed while it was hidden is found at the next summon (summon_prepare). */
    live = tp_menu_live();
    modeset = live && buffer_id != 0 && mode != NULL &&
              (!tp_g.have_setcrtc || memcmp(mode, &tp_g.setcrtc_mode, sizeof(*mode)) != 0);
    if (modeset) tp_menu_before_modeset_locked();
    /* A new mode: the mode behind a plane's rectangle (7.2) is read again (shade_pass.c). Compared
     * before the kept mode is replaced below; a mode set the same as the last changes nothing. */
    mode_changed = buffer_id != 0 && mode != NULL &&
                   (!tp_g.have_setcrtc || memcmp(mode, &tp_g.setcrtc_mode, sizeof(*mode)) != 0);
    if (buffer_id != 0 && mode != NULL && connectors != NULL && count > 0 && count <= 8) {
        /* Kept for a re-shade while the game is not flipping (shade_pass.c), and for path (d)
         * without the atomic cap. */
        memcpy(tp_g.setcrtc_conn, connectors, (size_t)count * sizeof(uint32_t));
        tp_g.setcrtc_conn_count = count;
        tp_g.setcrtc_mode = *mode;
        tp_g.have_setcrtc = 1;
        if (mode->vrefresh > 0) {
            tp_g.shade.frame_period_ns = 1000000000LL / mode->vrefresh;
            tp_g.menu.frame_period_ns = tp_g.shade.frame_period_ns;
        }
    }
    if (buffer_id != 0) {
        tp_g.last_game_fb = buffer_id;
        if (!tp_g.attached) tp_menu_attach_locked();
        out_fb = shade_for(fd, buffer_id);
    }
    if (out_fb != 0) {
        r = tp_real.drmModeSetCrtc(fd, crtc_id, out_fb, x, y, connectors, count, mode);
        if (r != 0) {
            r = tp_real.drmModeSetCrtc(fd, crtc_id, buffer_id, x, y, connectors, count, mode);
            if (r == 0) tp_shade_demote(&tp_g.shade, TP_PATH_S2, "the shaded mode set was refused");
            out_fb = 0;
        }
    } else {
        r = tp_real.drmModeSetCrtc(fd, crtc_id, buffer_id, x, y, connectors, count, mode);
    }
    if (r == 0 && buffer_id != 0) {
        tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
        tp_g.last_shown_fb = out_fb ? out_fb : buffer_id;
    }
    if (r == 0 && mode_changed) tp_shade_mode_changed_locked();
    if (live) {
        if (modeset && r == 0)
            tp_menu_after_modeset_locked();
        else
            tp_menu_game_commit_locked(r == 0);
    }
    pthread_mutex_unlock(&tp_g.lock);
    return r;
}

/* ---- Atomic games ----------------------------------------------------------------------------- */

/* What a property id is, found once per id from its name (tp_g.lock held). Every id is cached,
 * the ones the hook does not care about as PROP_OTHER, so a game that sets many properties does
 * no drmModeGetProperty ioctl per call; once the table is full the oldest entry is replaced. */
enum { PROP_UNKNOWN = 0, PROP_FB_ID, PROP_ROTATION, PROP_OTHER, PROP_MODE_ID, PROP_RECT0 /* + 0..7: SRC_X ... CRTC_H */ };

/* The primary plane's rectangle (SHADE-CHAIN, slang-global-shaders.md 7.2), in shade_pass.c's order. */
static const char* const kRectProps[8] = {"SRC_X", "SRC_Y", "SRC_W", "SRC_H", "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H"};

#define TP_PROP_CACHE 256

static struct {
    uint32_t id;
    int kind;
} s_props[TP_PROP_CACHE];
static unsigned s_prop_next; /* the slot replaced next once the table is full */

static int prop_kind(int fd, uint32_t prop_id) {
    int i, free_slot = -1;
    drmModePropertyPtr p;
    int kind = PROP_OTHER;
    for (i = 0; i < TP_PROP_CACHE; i++) {
        if (s_props[i].id == prop_id) return s_props[i].kind;
        if (s_props[i].id == 0) {
            free_slot = i; /* the table fills from the front, so nothing is cached beyond here */
            break;
        }
    }
    if (fd < 0) return PROP_UNKNOWN;
    p = drmModeGetProperty(fd, prop_id);
    if (p != NULL) {
        if (strcmp(p->name, "FB_ID") == 0) kind = PROP_FB_ID;
        else if (strcmp(p->name, "rotation") == 0) kind = PROP_ROTATION;
        else if (strcmp(p->name, "MODE_ID") == 0) kind = PROP_MODE_ID;
        else {
            int k;
            for (k = 0; k < 8; k++)
                if (strcmp(p->name, kRectProps[k]) == 0) kind = PROP_RECT0 + k;
        }
        drmModeFreeProperty(p);
    } /* an id the kernel does not know is nothing the hook acts on: PROP_OTHER, cached too */
    if (free_slot < 0) free_slot = (int)(s_prop_next++ % TP_PROP_CACHE);
    s_props[free_slot].id = prop_id;
    s_props[free_slot].kind = kind;
    return kind;
}

/* Whether a plane is a primary plane, found once per plane. */
static struct {
    uint32_t id;
    int primary;
} s_planes[16];

static int plane_is_primary(int fd, uint32_t plane_id) {
    int i, free_slot = -1, primary = 0;
    drmModeObjectPropertiesPtr props;
    for (i = 0; i < 16; i++) {
        if (s_planes[i].id == plane_id) return s_planes[i].primary;
        if (s_planes[i].id == 0 && free_slot < 0) free_slot = i;
    }
    props = drmModeObjectGetProperties(fd, plane_id, DRM_MODE_OBJECT_PLANE);
    if (props == NULL) return 0;
    for (i = 0; i < (int)props->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(fd, props->props[i]);
        if (p == NULL) continue;
        if (strcmp(p->name, "type") == 0) primary = props->prop_values[i] == DRM_PLANE_TYPE_PRIMARY;
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    if (free_slot >= 0) {
        s_planes[free_slot].id = plane_id;
        s_planes[free_slot].primary = primary;
    }
    return primary;
}

/* The MODE_ID blob of the game's last successful atomic mode set: a commit that sets another one
 * changed the mode, so the mode behind the plane's rectangle is read again (7.2). A game that sends
 * the same blob with every commit reads nothing more. */
static uint64_t s_mode_blob;

/* With tp_g.lock held: the ids belonged to a device the game has destroyed. */
static void forget_prop_caches(void) {
    memset(s_props, 0, sizeof(s_props));
    s_prop_next = 0;
    memset(s_planes, 0, sizeof(s_planes));
    s_mode_blob = 0;
}

TP_EXPORT int drmModeAtomicAddProperty(drmModeAtomicReqPtr req, uint32_t object_id, uint32_t property_id,
                                       uint64_t value) {
    int r;
    tp_real_resolve();
    if (tp_real.drmModeAtomicAddProperty == NULL) return -ENOSYS;
    r = tp_real.drmModeAtomicAddProperty(req, object_id, property_id, value);
    if (r < 0 || tp_g.forked) return r;
    pthread_mutex_lock(&tp_g.lock);
    {
        const int kind = prop_kind(tp_g.drm_fd, property_id);
        /* The rectangle only for a primary plane: a game that also places a cursor or an overlay
         * plane does not fill the table with theirs (plane_is_primary is cached per plane, so this
         * is no ioctl per frame). */
        if (kind == PROP_FB_ID || kind == PROP_ROTATION || kind == PROP_MODE_ID ||
            (kind >= PROP_RECT0 && plane_is_primary(tp_g.drm_fd, object_id))) {
            int i, slot = -1;
            for (i = 0; i < TP_REQ_MAX; i++) {
                tp_req_prop* e = &tp_g.req_props[i];
                if (e->req == req && e->object_id == object_id && e->property_id == property_id) {
                    slot = i;
                    break;
                }
                if (e->req == NULL && slot < 0) slot = i;
            }
            if (slot >= 0) {
                tp_g.req_props[slot].req = req;
                tp_g.req_props[slot].object_id = object_id;
                tp_g.req_props[slot].property_id = property_id;
                tp_g.req_props[slot].value = value;
            }
        }
    }
    pthread_mutex_unlock(&tp_g.lock);
    return r;
}

/* libdrm's own drmModeAtomicCommit frees its sorted copy through this symbol, so this runs inside
 * the hook's own commits too, with tp_g.lock already held: the lock is recursive (hook.c). */
TP_EXPORT void drmModeAtomicFree(drmModeAtomicReqPtr req) {
    int i;
    tp_real_resolve();
    if (req == NULL) return;
    if (!tp_g.forked) {
        pthread_mutex_lock(&tp_g.lock);
        for (i = 0; i < TP_REQ_MAX; i++)
            if (tp_g.req_props[i].req == req) memset(&tp_g.req_props[i], 0, sizeof(tp_g.req_props[i]));
        pthread_mutex_unlock(&tp_g.lock);
    }
    if (tp_real.drmModeAtomicFree) tp_real.drmModeAtomicFree(req);
}

/* What a game's commit adds to the primary plane's rectangle (slang-global-shaders.md 7.2, tp_g.lock
 * held): RECT_OUT the scanout buffer's own (a custom preset that rewrites it), RECT_OWN the game's own
 * (the plane still holds the shaded buffer's, and this frame does not need it), RECT_NONE nothing. */
enum { RECT_NONE = 0, RECT_OUT, RECT_OWN };

static int rect_wanted(uint32_t out_fb) {
    if (out_fb != 0 && tp_g.rect_rewrite) return RECT_OUT;
    if (tp_g.rect_on_plane) return RECT_OWN;
    return RECT_NONE;
}

/* Commits the game's own request (tp_g.lock held). While the plane holds the shaded buffer's
 * rectangle, the game's own goes back with the frame: the kernel keeps a plane's values, so a game
 * that sends only FB_ID would otherwise be cropped and placed for the shaded buffer. *rect_put
 * becomes 0 when the game's rectangle went in; without it (a refusal) the request goes as it is. */
static int commit_game_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data, uint32_t plane,
                              int* rect_put) {
    if (tp_g.rect_on_plane && plane != 0) {
        drmModeAtomicReqPtr dup = drmModeAtomicDuplicate(req);
        int r = -ENOMEM;
        if (dup) {
            if (tp_shade_rect_add_locked(dup, plane, 1)) r = tp_real.drmModeAtomicCommit(fd, dup, flags, user_data);
            tp_real.drmModeAtomicFree(dup);
        }
        if (r == 0) {
            *rect_put = 0;
            return 0;
        }
    }
    return tp_real.drmModeAtomicCommit(fd, req, flags, user_data);
}

TP_EXPORT int drmModeAtomicCommit(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data) {
    uint32_t plane = 0, fb_prop = 0, game_fb = 0, out_fb = 0;
    int i, r, live;
    /* The primary plane's rectangle this request sets itself (bit i: property i), and what the plane
     * holds after a successful commit: 1 the shaded buffer's rectangle, 0 the game's own, -1 as
     * before. */
    uint32_t req_rect_plane = 0;
    unsigned req_rect = 0;
    int rect_put = -1;
    uint64_t mode_blob = 0; /* the MODE_ID this request sets, 0 none */
    const int modeset = (flags & DRM_MODE_ATOMIC_ALLOW_MODESET) != 0;
    tp_real_resolve();
    if (tp_real.drmModeAtomicCommit == NULL) return -ENOSYS;
    /* A test commit is the game's question about its own buffers: answer it as asked, shade nothing. */
    if (tp_g.forked || (flags & DRM_MODE_ATOMIC_TEST_ONLY)) return tp_real.drmModeAtomicCommit(fd, req, flags, user_data);
    tp_hook_start();
    tp_menu_gate_wait(); /* the pause gate, for an atomic game's next commit (2A.5) */
    pthread_mutex_lock(&tp_g.lock);
    tp_g.drm_fd = fd;
    for (i = 0; i < TP_REQ_MAX; i++) {
        const tp_req_prop* e = &tp_g.req_props[i];
        int kind;
        if (e->req != req) continue;
        kind = prop_kind(fd, e->property_id); /* cached: no ioctl */
        if (kind == PROP_MODE_ID) { /* a CRTC's: asked before plane_is_primary, which caches only planes */
            mode_blob = e->value;
            continue;
        }
        if (!plane_is_primary(fd, e->object_id)) continue;
        if (kind == PROP_FB_ID && e->value != 0) {
            plane = e->object_id;
            fb_prop = e->property_id;
            game_fb = (uint32_t)e->value;
        } else if (kind == PROP_ROTATION) {
            tp_g.plane_rotation = tp_plane_rotation_cw(e->value);
        } else if (kind >= PROP_RECT0) {
            tp_shade_note_rect_locked(e->object_id, kind - PROP_RECT0, e->property_id, e->value);
            if (e->object_id != req_rect_plane) {
                req_rect_plane = e->object_id;
                req_rect = 0;
            }
            req_rect |= 1u << (kind - PROP_RECT0);
        }
    }
    if (game_fb != 0) {
        tp_g.last_game_fb = game_fb;
        if (!tp_g.attached) tp_menu_attach_locked();
        out_fb = shade_for(fd, game_fb);
    }
    live = tp_menu_live();
    if (live && modeset) tp_menu_before_modeset_locked();
    if (live && !modeset) {
        int handled = 0;
        /* The menu's commit carries the same rectangle as the commits below (7.2): a copy of the
         * game's request with it added. A shaded buffer whose rectangle cannot go in is not shown. */
        const int want = game_fb != 0 ? rect_wanted(out_fb) : RECT_NONE;
        drmModeAtomicReqPtr mreq = req, rdup = NULL;
        if (want != RECT_NONE && (rdup = drmModeAtomicDuplicate(req)) != NULL &&
            tp_shade_rect_add_locked(rdup, plane, want == RECT_OWN))
            mreq = rdup;
        if (want == RECT_OUT && mreq == req) out_fb = 0;
        if (out_fb != 0) tp_menu_quad_ring_locked(out_fb); /* path (c) under S1: unshaded menu */
        tp_menu_atomic_locked(fd, mreq, flags, user_data, plane, fb_prop, out_fb, &handled);
        if (rdup) tp_real.drmModeAtomicFree(rdup);
        if (handled) { /* the menu plane's properties added to the game's own commit (2A.4 a) */
            tp_g.mk.game_atomic = 1;
            if (game_fb != 0) {
                tp_g.last_shown_fb = out_fb ? out_fb : game_fb;
                tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
            }
            if (mreq != req) tp_g.rect_on_plane = want == RECT_OUT;
            else if (req_rect == 0xffu && req_rect_plane == tp_g.plane_rect_plane) tp_g.rect_on_plane = 0;
            pthread_mutex_unlock(&tp_g.lock);
            return 0;
        }
    }
    if (out_fb != 0) {
        /* libdrm sorts a request's items by object and property, and of two values set for the
         * same pair keeps the one added last (drmModeAtomicCommit's sort and de-duplication), so
         * a copy with the scanout buffer appended carries everything else the game set unchanged
         * (to be confirmed against the shipped libdrm in SH-1). */
        const int want = rect_wanted(out_fb);
        drmModeAtomicReqPtr dup = drmModeAtomicDuplicate(req);
        r = -ENOMEM;
        if (dup) {
            /* A custom preset on a plane that takes a rectangle (7.2): the scanout buffer's own SRC
             * and CRTC go in the same commit; without that rectangle the buffer is not shown. After
             * a rewritten frame, one drawn at the game's size (a built-in type, the test overlay)
             * puts the game's own rectangle back. */
            int ok = tp_real.drmModeAtomicAddProperty(dup, plane, fb_prop, out_fb) >= 0;
            if (ok && want != RECT_NONE) {
                if (tp_shade_rect_add_locked(dup, plane, want == RECT_OWN)) rect_put = want == RECT_OUT;
                else if (want == RECT_OUT) ok = 0;
            }
            if (ok) r = tp_real.drmModeAtomicCommit(fd, dup, flags, user_data);
            tp_real.drmModeAtomicFree(dup);
        }
        if (r != 0) {
            /* Refused: the plane keeps what it held, so the game's frame goes out with its own
             * rectangle back when the plane holds the shaded buffer's. */
            rect_put = -1;
            r = commit_game_locked(fd, req, flags, user_data, plane, &rect_put);
            if (r == 0) tp_shade_demote(&tp_g.shade, TP_PATH_S2, "the shaded atomic commit was refused");
            out_fb = 0;
        }
    } else if (game_fb != 0) {
        r = commit_game_locked(fd, req, flags, user_data, plane, &rect_put);
    } else {
        r = tp_real.drmModeAtomicCommit(fd, req, flags, user_data);
    }
    if (r == 0) {
        tp_g.mk.game_atomic = 1; /* the atomic cap is the game's own */
        if (game_fb != 0) {
            tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
            tp_g.last_shown_fb = out_fb ? out_fb : game_fb;
        }
        /* What the plane holds now: what this commit added, else the game's own when its request
         * set all eight values, else as before. */
        if (rect_put >= 0) tp_g.rect_on_plane = rect_put;
        else if (req_rect == 0xffu && req_rect_plane == tp_g.plane_rect_plane) tp_g.rect_on_plane = 0;
        if (modeset && mode_blob != 0 && mode_blob != s_mode_blob) {
            s_mode_blob = mode_blob;
            tp_shade_mode_changed_locked();
        }
    }
    if (tp_menu_live()) {
        if (modeset && r == 0)
            tp_menu_after_modeset_locked();
        else
            tp_menu_game_commit_locked(r == 0);
    }
    pthread_mutex_unlock(&tp_g.lock);
    return r;
}

/* ---- The swap --------------------------------------------------------------------------------- */

TP_EXPORT EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    tp_real_resolve();
    if (tp_real.eglSwapBuffers == NULL) return EGL_FALSE;
    if (!tp_g.forked) {
        tp_hook_start();
        tp_menu_gate_wait(); /* the pause gate: the render thread waits before its real swap (2A.5) */
        pthread_mutex_lock(&tp_g.lock);
        if (tp_g.dpy == EGL_NO_DISPLAY) tp_g.dpy = dpy; /* the game's display: the hook's context's (3.1 step 2) */
        if ((tp_shade_on_fast() || tp_g.s2_chain) && tp_shade_refresh_locked() &&
            tp_shade_swap_action(&tp_g.shade, &tp_g.settings) == TP_DO_SHADE)
            tp_shade_s2_locked(dpy, surface);
        else if (tp_g.s2_chain && tp_shade_should_free_s2(&tp_g.shade, tp_now_ns(), tp_shade_on_fast()))
            tp_shade_s2_free_locked(); /* only here: it lives in the game's context */
        /* Path (c): the menu over the game's last pass, after S2's shader, so it stays unshaded;
         * left to the flip when S1 shades there. */
        if (tp_menu_live() && tp_g.menu.path == TP_MP_C && !tp_menu_quad_leaves_to_flip())
            tp_menu_quad_swap_locked(dpy, surface);
        pthread_mutex_unlock(&tp_g.lock);
    }
    return tp_real.eglSwapBuffers(dpy, surface);
}

/* ---- Exported API ----------------------------------------------------------------------------- */

TP_EXPORT void thimsy_plane_shade_owned(int owned) {
    tp_hook_start();
    pthread_mutex_lock(&tp_g.lock);
    tp_g.shade.owned_by_sdl = owned ? 1 : 0;
    pthread_mutex_unlock(&tp_g.lock);
}

TP_EXPORT unsigned thimsy_plane_settings_generation(void) {
    unsigned gen;
    tp_hook_start();
    pthread_mutex_lock(&tp_g.settings_lock);
    gen = tp_g.settings_gen;
    pthread_mutex_unlock(&tp_g.settings_lock);
    return gen;
}
