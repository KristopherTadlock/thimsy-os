/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The interposers (docs/linux/overlay.md 2A.2, 2A.4, 2A.5; global-shaders.md 3.1, 3.3). With the
 * global shader off and the menu hidden, each is the pass-through overlay.md describes: a call, a
 * few flag checks (the shader, the gate, the menu's live flag), the real function. While the menu
 * is up, the flips hand it to shell/menu_kms.c (paths (a), (b), (d)) and the swap to
 * shell/menu_quad.c (path (c)); while the pause gate holds, the game's render thread waits at the
 * top of its next swap or flip.
 *
 * The display extras (PLANE-DISPLAY) live here too: the output filter on the connector queries,
 * the colour given to the game's CRTC at its first mode set, and Refresh Rate Lock's mode. Each
 * acts at a query or a mode set, never on a frame.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/stack.h"
#include "shell/hook.h"

/* ---- Recording the game's framebuffers -------------------------------------------------------- */

static void record_fb(int fd, const tp_fb* fb) {
    tp_fb dropped;
    pthread_mutex_lock(&tp_g.lock);
    if (fd >= 0) tp_g.drm_fd = fd;
    tp_fbtable_add(&tp_g.fbs, fb, &dropped);
    if (dropped.in_use) tp_shade_drop_import_locked(&dropped);
    pthread_mutex_unlock(&tp_g.lock);
}

static void stack_fb_removed_locked(uint32_t fb_id);

static void forget_fb(uint32_t fb_id) {
    tp_fb removed;
    pthread_mutex_lock(&tp_g.lock);
    if (tp_fbtable_remove(&tp_g.fbs, fb_id, &removed)) tp_shade_drop_import_locked(&removed);
    if (tp_g.last_game_fb == fb_id) tp_g.last_game_fb = 0;
    /* Path (d) puts back, and `frozen` hands Nano, last_shown_fb first: never a removed one. */
    if (tp_g.last_shown_fb == fb_id) tp_g.last_shown_fb = 0;
    stack_fb_removed_locked(fb_id); /* nor is a removed one sent to the lower panel again */
    tp_bfi_fb_removed_locked(fb_id); /* nor shown by BFI's next content refresh */
    if (tp_turn_any()) tp_turn_fb_removed_locked(fb_id);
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
            record_fb(fd, &fb);
        }
        *buf_id = tp_retarget_give_fb(*buf_id); /* Keep Running: never an id the game holds already */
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
    record_fb(fd, &fb);
}

TP_EXPORT int drmModeAddFB2(int fd, uint32_t width, uint32_t height, uint32_t pixel_format,
                            const uint32_t bo_handles[4], const uint32_t pitches[4], const uint32_t offsets[4],
                            uint32_t* buf_id, uint32_t flags) {
    int r;
    tp_real_resolve();
    if (tp_real.drmModeAddFB2 == NULL) return -ENOSYS;
    r = tp_real.drmModeAddFB2(fd, width, height, pixel_format, bo_handles, pitches, offsets, buf_id, flags);
    if (r == 0 && buf_id && !tp_g.forked) {
        record_fb2(fd, width, height, pixel_format, bo_handles, pitches, offsets, NULL, *buf_id, flags);
        *buf_id = tp_retarget_give_fb(*buf_id);
    }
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
    if (r == 0 && buf_id && !tp_g.forked) {
        record_fb2(fd, width, height, pixel_format, bo_handles, pitches, offsets, modifier, *buf_id, flags);
        *buf_id = tp_retarget_give_fb(*buf_id);
    }
    return r;
}

TP_EXPORT int drmModeRmFB(int fd, uint32_t buffer_id) {
    tp_real_resolve();
    if (tp_real.drmModeRmFB == NULL) return -ENOSYS;
    tp_hook_start();
    buffer_id = tp_retarget_take_fb(buffer_id); /* Keep Running: the id on the new lease */
    if (!tp_g.forked) forget_fb(buffer_id); /* before: the kernel may hand the id out again at once */
    return tp_real.drmModeRmFB(fd, buffer_id);
}

TP_EXPORT int drmModeCloseFB(int fd, uint32_t buffer_id) {
    tp_real_resolve();
    if (tp_real.drmModeCloseFB == NULL) return -ENOSYS;
    tp_hook_start();
    buffer_id = tp_retarget_take_fb(buffer_id);
    if (!tp_g.forked) forget_fb(buffer_id);
    return tp_real.drmModeCloseFB(fd, buffer_id);
}

TP_EXPORT struct gbm_device* gbm_create_device(int fd) {
    struct gbm_device* gbm;
    tp_real_resolve();
    if (tp_real.gbm_create_device == NULL) {
        errno = ENOSYS;
        return NULL;
    }
    gbm = tp_real.gbm_create_device(fd);
    if (gbm && !tp_g.forked) { /* record only: the game's device, for the scanout buffers (3.1 step 4) */
        tp_hook_start();
        pthread_mutex_lock(&tp_g.lock);
        /* The newest first, which gbm_for finds first. A second device on the same fd does not take the
         * first one's place: the scanout ring may be on that one, and goes with it. */
        memmove(&tp_g.gbms[1], &tp_g.gbms[0], sizeof(tp_g.gbms[0]) * (TP_GBM_MAX - 1));
        tp_g.gbms[0].fd = fd;
        tp_g.gbms[0].gbm = gbm;
        pthread_mutex_unlock(&tp_g.lock);
    }
    return gbm;
}

static void forget_prop_caches(void);

/* Record-only too: RetroArch's drm_ctx destroys its GBM device when it reinitialises video. The
 * scanout ring was allocated on it, so the ring, the imports and the contexts go first, while the
 * device still exists; the real call follows. */
TP_EXPORT void gbm_device_destroy(struct gbm_device* gbm) {
    int i = 0;
    tp_real_resolve();
    if (gbm != NULL && !tp_g.forked) {
        pthread_mutex_lock(&tp_g.lock);
        while (i < TP_GBM_MAX) {
            if (tp_g.gbms[i].gbm != gbm) {
                i++;
                continue;
            }
            /* The menu's buffers are on the game's fd, which may close next: freed first too. */
            if (tp_turn_owns_locked(tp_g.gbms[i].fd)) {
                tp_turn_release_locked();
                tp_turn_forget_locked();
            }
            tp_bfi_teardown_locked();
            tp_menu_teardown_locked("the game destroyed its GBM device");
            tp_shade_teardown_locked("the game destroyed its GBM device");
            forget_prop_caches(); /* the next device's ids may differ */
            tp_display_forget_locked();
            /* The older ones move up, so a gap never pushes a live one off the end. */
            memmove(&tp_g.gbms[i], &tp_g.gbms[i + 1], sizeof(tp_g.gbms[0]) * (size_t)(TP_GBM_MAX - 1 - i));
            tp_g.gbms[TP_GBM_MAX - 1].gbm = NULL;
            tp_g.gbms[TP_GBM_MAX - 1].fd = -1;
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
            tp_bfi_teardown_locked(); /* its frame and its black, while the buffers and the fd are there */
            tp_menu_quad_forget_locked(); /* path (c)'s imports live on this display */
            tp_shade_teardown_locked("the game terminated its EGL display");
            tp_g.dpy = EGL_NO_DISPLAY;
        }
        pthread_mutex_unlock(&tp_g.lock);
    }
    return tp_real.eglTerminate(dpy);
}

/* Record-only: path S2's objects and path (c)'s are in the game's context, and the next context may get
 * the address of this one, where their names would be other objects'. */
TP_EXPORT EGLBoolean eglDestroyContext(EGLDisplay dpy, EGLContext ctx) {
    tp_real_resolve();
    if (tp_real.eglDestroyContext == NULL) return EGL_FALSE;
    if (ctx != EGL_NO_CONTEXT && !tp_g.forked) {
        pthread_mutex_lock(&tp_g.lock);
        if (ctx == tp_g.s2_ctx) tp_shade_s2_forget_locked();
        tp_menu_quad_context_gone_locked(ctx);
        pthread_mutex_unlock(&tp_g.lock);
    }
    return tp_real.eglDestroyContext(dpy, ctx);
}

/* ---- The display extras (PLANE-DISPLAY; DECISIONS.md CU-PLANE-DISPLAY) ------------------------- */

/* Three things the hook does to a game's display besides the menu and the shader, each at a mode set
 * or a query, never per frame:
 *   - the output filter (D-2c): with THIMSY_OUTPUT naming a connector (docked: the launcher sets it),
 *     drmModeGetResources lists only that connector and drmModeGetConnector shows every other one
 *     disconnected, so a game that takes the first connected output (SDL's KMSDRM, RetroArch's
 *     drm_ctx) draws on the TV. The CRTCs and encoders are left as they are;
 *   - the colour (D-3, S-1/kms-colour, S-25h): the matrix, gains and dim Nano's Linux Display wrote
 *     to the colour file are given to the game's CRTC as its CTM and GAMMA_LUT, composed as Nano
 *     composes them for its own CRTC, at the game's first mode set (added to an atomic game's
 *     own modeset commit; a legacy game gets a property set right after its SetCrtc), and again when
 *     the file changes during the game (the hook's thread);
 *   - Refresh Rate Lock (S-25b): with persist.gammaos.refresh.lock 1 and persist.gammaos.refresh.rate
 *     R, a mode set at another rate becomes the connector's mode of the same size at R, where the
 *     connector lists one. The keys are read once per launch.
 * Every one of them falls back to the game's own call when the kernel refuses the changed one, so
 * the game never sees an error it would not have got. The one exception is an atomic commit without
 * ALLOW_MODESET that repeats the game's MODE_ID once the locked mode is on: refused, its error is
 * returned as it is, since the game's own request (a mode change then) could only fail. The rules
 * are reimplemented from the documented behaviour (I5); no Nano code is used. */

#define TP_COLOUR_DEFAULT "/run/thimsy/colour"
#define TP_COLOUR_FILE_MAX (4 << 10) /* four short lines; anything larger is not one of Nano's */
#define TP_GAMMA_OUT_MAX 65536       /* the largest GAMMA_LUT_SIZE the hook fills */
#define TP_PERSIST_MAX (1 << 20)

/* Reads a small file whole, NUL-terminated (the NUL not counted in *len_out). NULL when absent,
 * unreadable or larger than max. */
static char* read_small_file(const char* path, size_t max, size_t* len_out) {
    char* buf;
    size_t len = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    buf = (char*)malloc(max + 1);
    if (buf == NULL) {
        close(fd);
        return NULL;
    }
    for (;;) {
        ssize_t n;
        if (len == max) { /* too large to be one of ours */
            free(buf);
            close(fd);
            return NULL;
        }
        n = read(fd, buf + len, max - len);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            free(buf);
            close(fd);
            return NULL;
        }
        if (n == 0) break;
        len += (size_t)n;
    }
    close(fd);
    buf[len] = '\0';
    *len_out = len;
    return buf;
}

/* The next line of [*p, end), NUL-terminated in place (end must be a writable NUL); NULL at the end. */
static char* next_line(char** p, char* end) {
    char* s = *p;
    char* e;
    if (s >= end) return NULL;
    e = (char*)memchr(s, '\n', (size_t)(end - s));
    if (e == NULL) e = end;
    *e = '\0';
    *p = e + 1;
    return s;
}

static int parse_u64(const char* w, uint64_t* out) {
    char* e;
    if (w == NULL || *w == '\0' || *w == '-') return 0;
    errno = 0;
    *out = strtoull(w, &e, 0);
    return errno == 0 && *e == '\0';
}

/* ---- The output filter (D-2c) ---- */

/* The kernel's connector type names (drm_connector_enum_list), by DRM_MODE_CONNECTOR_*: a
 * connector's name is "<type>-<type id>", as in /sys/class/drm/card0-HDMI-A-1. */
static const char* const kConnectorTypes[] = {"Unknown", "VGA",      "DVI-I", "DVI-D", "DVI-A",  "Composite", "SVIDEO",
                                              "LVDS",    "Component", "DIN",   "DP",    "HDMI-A", "HDMI-B",    "TV",
                                              "eDP",     "Virtual",  "DSI",   "DPI",   "Writeback", "SPI",     "USB"};

static void connector_name(const drmModeConnector* c, char* out, size_t cap) {
    const size_t n = sizeof(kConnectorTypes) / sizeof(kConnectorTypes[0]);
    snprintf(out, cap, "%s-%u", c->connector_type < n ? kConnectorTypes[c->connector_type] : "Unknown",
             (unsigned)c->connector_type_id);
}

/* tp_g.lock guards it. */
static struct {
    int read;      /* THIMSY_OUTPUT read (once) */
    char name[32]; /* the connector the game must use; "" when unset: every connector shows */
    int active;    /* that connector was there at the last drmModeGetResources: the others hide */
    int absent;    /* it was named but not there (unplugged): nothing hides, the game is on the panel */
    uint32_t id;   /* its id while active */
} s_out;

static const char* output_name_locked(void) {
    if (!s_out.read) {
        const char* v = getenv("THIMSY_OUTPUT");
        s_out.read = 1;
        /* The launcher sets it only while docked; "panel" (a dock notice's) names no connector. */
        if (v != NULL && v[0] != '\0' && strcmp(v, "panel") != 0 && strlen(v) < sizeof(s_out.name))
            snprintf(s_out.name, sizeof(s_out.name), "%s", v);
    }
    return s_out.name;
}

/* Keep Running on another screen (tp_display_moved_locked): that output, as the colour file names it. */
static char s_moved_output[32];

/* The output the game draws on, as the colour file's `output` line names it. */
static const char* game_output_locked(void) {
    const char* named = output_name_locked();
    if (s_moved_output[0] != '\0') return s_moved_output;
    return named[0] != '\0' && !s_out.absent ? named : "panel";
}

static void stack_found_locked(int fd, drmModeResPtr res);

/* With tp_g.lock held: keeps only THIMSY_OUTPUT's connector in res. The connectors are read without
 * a probe (drmModeGetConnectorCurrent): the game probes the one it keeps itself. A named connector
 * that is not there, or reads disconnected (the TV unplugged since the launch), hides nothing. */
static void filter_resources_locked(int fd, drmModeResPtr res) {
    const char* want = output_name_locked();
    int i, keep = -1;
    if (want[0] == '\0' || res->connectors == NULL || res->count_connectors <= 0) return;
    if (tp_real.drmModeGetConnectorCurrent == NULL) return;
    for (i = 0; i < res->count_connectors && keep < 0; i++) {
        drmModeConnectorPtr c = tp_real.drmModeGetConnectorCurrent(fd, res->connectors[i]);
        char name[48];
        if (c == NULL) continue;
        connector_name(c, name, sizeof(name));
        if (strcmp(name, want) == 0 && c->connection != DRM_MODE_DISCONNECTED) keep = i;
        drmModeFreeConnector(c);
    }
    if (keep < 0) {
        if (!s_out.absent) tp_log("THIMSY_OUTPUT=%s is not connected: every connector shows", want);
        s_out.active = 0;
        s_out.absent = 1;
        return;
    }
    if (!s_out.active) tp_log("THIMSY_OUTPUT=%s: the game sees only connector %u", want, (unsigned)res->connectors[keep]);
    s_out.active = 1;
    s_out.absent = 0;
    s_out.id = res->connectors[keep];
    stack_found_locked(fd, res);
    res->connectors[0] = s_out.id; /* the array stays libdrm's, so drmModeFreeResources frees it */
    res->count_connectors = 1;
}

/* A connector the filter hides reads disconnected, with no modes and no encoder. The counts are
 * cleared, not the arrays, so drmModeFreeConnector frees what libdrm allocated. */
static drmModeConnectorPtr hide_connector(drmModeConnectorPtr c) {
    if (c == NULL || tp_g.forked) return c;
    pthread_mutex_lock(&tp_g.lock);
    if (s_out.active && c->connector_id != s_out.id) {
        c->connection = DRM_MODE_DISCONNECTED;
        c->count_modes = 0;
        c->encoder_id = 0;
        c->count_encoders = 0;
    }
    pthread_mutex_unlock(&tp_g.lock);
    return c;
}

/* ---- Dual-Stack Display's stacked view (DUAL-PANEL-c2, core/stack.h; CU-DUAL-PANEL-9) ---- */

/* tp_g.lock guards it. With THIMSY_OUTPUT_BELOW naming the panel under THIMSY_OUTPUT's (the session's
 * one lease of both, CU-DUAL-PANEL-8), the game sees the top connector alone with one mode, both
 * panels stacked; its mode set and flips show the frame's top part on the top CRTC and the rest on
 * the lease's other CRTC, out of the same framebuffer at a y offset. */
static struct {
    int read;              /* THIMSY_OUTPUT_BELOW read (once) */
    int want;              /* it names a panel, and the hook does not turn the game's frames */
    char below[32];
    uint32_t below_id;     /* the lower panel's connector, found by the filter */
    uint32_t crtcs[2];     /* the lease's two CRTCs (its resources list no others) */
    int ready;             /* the stacked mode is made: the game is shown it */
    drmModeModeInfo top_mode, below_mode, tall;
    int active;            /* the game set the stacked mode: its frames go to both CRTCs */
    uint32_t top_crtc, below_crtc;
    uint32_t below_y;      /* the lower part's first line in the game's framebuffer */
    int below_lit;         /* the lower CRTC shows the game's framebuffer */
    unsigned busy;         /* the lower CRTC's flips refused (a frame it skips, or gets late) */
    uint64_t colour_hash;  /* the colour file's text whose colour is on the lower CRTC; 0 for none */
    /* A lower-CRTC flip refused with EBUSY, for the hook's thread to send again if the game flips
     * no more (core/stack.h): */
    uint32_t retry_fb;     /* its framebuffer, the game's own; 0 for none */
    uint32_t retry_flags;  /* its flags */
    int retry_fd;          /* the fd it was made on */
    int64_t retry_at;      /* when it is next tried */
    int retry_left;        /* tries left */
} s_stack;

/* The turned copy at any angle keeps the game on the top panel: at 180 degrees too the frame shown
 * is the hook's copy at one panel's size, so stacking would leave the game unturned (shade_for
 * makes no hook buffer for a stacked game). */
static int stack_wanted_locked(void) {
    if (!s_stack.read) {
        s_stack.read = 1;
        if (tp_stack_below(getenv("THIMSY_OUTPUT_BELOW"), s_stack.below, sizeof(s_stack.below))) {
            tp_turn_init();
            if (!tp_stack_with_turn(tp_g.turn_deg))
                tp_log("THIMSY_OUTPUT_BELOW=%s: not stacked under the turned copy", s_stack.below);
            else
                s_stack.want = 1;
        }
    }
    return s_stack.want;
}

/* With tp_g.lock held, from the filter: the lower panel's connector and the lease's two CRTCs. */
static void stack_found_locked(int fd, drmModeResPtr res) {
    int i;
    if (!stack_wanted_locked() || s_stack.below_id != 0) return;
    for (i = 0; i < res->count_connectors; i++) {
        drmModeConnectorPtr c = tp_real.drmModeGetConnectorCurrent(fd, res->connectors[i]);
        char name[48];
        if (c == NULL) continue;
        connector_name(c, name, sizeof(name));
        if (strcmp(name, s_stack.below) == 0 && c->connection != DRM_MODE_DISCONNECTED) s_stack.below_id = c->connector_id;
        drmModeFreeConnector(c);
    }
    if (s_stack.below_id == 0) {
        tp_log("THIMSY_OUTPUT_BELOW=%s is not connected: one panel", s_stack.below);
        s_stack.want = 0;
        return;
    }
    if (res->count_crtcs != 2 || res->crtcs == NULL) {
        tp_log("THIMSY_OUTPUT_BELOW=%s: %d CRTCs, not a lease of two: one panel", s_stack.below, res->count_crtcs);
        s_stack.want = 0;
        return;
    }
    s_stack.crtcs[0] = res->crtcs[0];
    s_stack.crtcs[1] = res->crtcs[1];
}

/* A connector's preferred mode, else its first; 0 when it lists none. */
static int preferred_mode(const drmModeConnector* c, drmModeModeInfo* out) {
    int i;
    if (c == NULL || c->count_modes <= 0 || c->modes == NULL) return 0;
    for (i = 0; i < c->count_modes; i++)
        if (c->modes[i].type & DRM_MODE_TYPE_PREFERRED) {
            *out = c->modes[i];
            return 1;
        }
    *out = c->modes[0];
    return 1;
}

static void timing_of(const drmModeModeInfo* m, tp_stack_timing* t) {
    t->clock = m->clock;
    t->hdisplay = m->hdisplay;
    t->hsync_start = m->hsync_start;
    t->hsync_end = m->hsync_end;
    t->htotal = m->htotal;
    t->hskew = m->hskew;
    t->vdisplay = m->vdisplay;
    t->vsync_start = m->vsync_start;
    t->vsync_end = m->vsync_end;
    t->vtotal = m->vtotal;
    t->vscan = m->vscan;
    t->vrefresh = m->vrefresh;
}

/* With tp_g.lock held: the stacked mode from the top connector c (as the kernel lists it) and the
 * lower panel's, made once. 0 when they do not stack (logged once): the game then sees the top
 * panel alone, as without the variable. */
static int stack_ready_locked(int fd, const drmModeConnector* c) {
    drmModeConnectorPtr b;
    tp_stack_timing top, below, tall;
    int ok;
    if (s_stack.ready) return 1;
    if (!s_stack.want || s_stack.below_id == 0) return 0;
    b = tp_real.drmModeGetConnectorCurrent(fd, s_stack.below_id);
    ok = preferred_mode(c, &s_stack.top_mode) && preferred_mode(b, &s_stack.below_mode);
    if (b != NULL) drmModeFreeConnector(b);
    if (ok) {
        timing_of(&s_stack.top_mode, &top);
        timing_of(&s_stack.below_mode, &below);
        ok = tp_stack_mode(&top, &below, &tall);
    }
    if (!ok) {
        tp_log("THIMSY_OUTPUT_BELOW=%s: the panels' modes do not stack (%ux%u over %ux%u): one panel", s_stack.below,
               s_stack.top_mode.hdisplay, s_stack.top_mode.vdisplay, s_stack.below_mode.hdisplay,
               s_stack.below_mode.vdisplay);
        s_stack.want = 0;
        return 0;
    }
    s_stack.tall = s_stack.top_mode;
    s_stack.tall.clock = tall.clock;
    s_stack.tall.vdisplay = tall.vdisplay;
    s_stack.tall.vsync_start = tall.vsync_start;
    s_stack.tall.vsync_end = tall.vsync_end;
    s_stack.tall.vtotal = tall.vtotal;
    s_stack.tall.type = DRM_MODE_TYPE_PREFERRED | DRM_MODE_TYPE_DRIVER;
    tp_stack_mode_name(tall.hdisplay, tall.vdisplay, s_stack.tall.name, sizeof(s_stack.tall.name));
    s_stack.ready = 1;
    tp_log("Dual-Stack Display: the game sees %s, its top %u lines on %s and the rest on %s", s_stack.tall.name,
           (unsigned)s_stack.top_mode.vdisplay, output_name_locked(), s_stack.below);
    return 1;
}

/* The top connector as the game reads it: one mode, the stacked one. The array stays libdrm's, so
 * drmModeFreeConnector frees it. A read that lists no modes has no entry to hold the stacked one
 * (libdrm gives a NULL array with a count of 0): it is left as the kernel gave it, and decides
 * nothing about the stack, also once the stacked mode is made. */
static drmModeConnectorPtr stack_connector(int fd, drmModeConnectorPtr c) {
    if (c == NULL || tp_g.forked) return c;
    pthread_mutex_lock(&tp_g.lock);
    if (s_stack.want && s_out.active && c->connector_id == s_out.id && c->connection != DRM_MODE_DISCONNECTED &&
        c->count_modes > 0 && c->modes != NULL && stack_ready_locked(fd, c)) {
        c->modes[0] = s_stack.tall;
        c->count_modes = 1;
    }
    pthread_mutex_unlock(&tp_g.lock);
    return c;
}

/* Whether a mode the game sets is the stacked one. */
static int is_stacked_mode(const drmModeModeInfo* m) {
    return m != NULL && s_stack.ready && m->hdisplay == s_stack.tall.hdisplay && m->vdisplay == s_stack.tall.vdisplay;
}

/* With tp_g.lock held, after the top CRTC's mode set showed fb (0: turned off): the lower CRTC the
 * same, at the lower part's line. A refusal is logged; the top panel keeps the game. */
static void stack_set_below_locked(int fd, uint32_t fb, uint32_t x, uint32_t y) {
    int r;
    s_stack.retry_fb = 0; /* this mode set says what the lower panel shows now */
    if (fb == 0) {
        if (s_stack.below_lit) tp_real.drmModeSetCrtc(fd, s_stack.below_crtc, 0, 0, 0, NULL, 0, NULL);
        s_stack.below_lit = 0;
        return;
    }
    s_stack.below_y = y + s_stack.top_mode.vdisplay;
    r = tp_real.drmModeSetCrtc(fd, s_stack.below_crtc, fb, x, s_stack.below_y, &s_stack.below_id, 1,
                               &s_stack.below_mode);
    if (r != 0 && s_stack.below_lit) tp_log("Dual-Stack Display: the lower panel's mode set was refused (%d)", r);
    if (r != 0 && !s_stack.below_lit) tp_log("Dual-Stack Display: the lower panel's first mode set was refused (%d): the top panel only", r);
    s_stack.below_lit = r == 0;
}

static void stack_wake_thread(void) {
    uint64_t one = 1;
    if (tp_g.wake_fd >= 0 && write(tp_g.wake_fd, &one, sizeof(one)) < 0) {
    }
}

/* With tp_g.lock held, after the top CRTC's flip to fb went through: the lower CRTC to the same
 * framebuffer, keeping its offset, with no event (the game waits for the top's alone). Refused, the
 * lower panel skips that frame while the game goes on flipping. A frame refused because the lower
 * CRTC's last flip was still pending (EBUSY) is kept for the hook's thread, which sends it again if
 * the game flips no more (tp_stack_thread_locked): the two halves would else stay a frame apart for
 * as long as the game is paused. The kept frame is fb, the one on the top CRTC now, so the game does
 * not draw into it; it is dropped at the game's next flip or mode set (which show a newer one on
 * both panels), when the game removes the framebuffer, and when it tears its device down. */
static void stack_flip_below_locked(int fd, uint32_t crtc_id, uint32_t fb, uint32_t flags) {
    const uint32_t below_flags = flags & ~(uint32_t)(DRM_MODE_PAGE_FLIP_EVENT | DRM_MODE_PAGE_FLIP_ASYNC);
    const int kept = s_stack.retry_fb != 0; /* the hook's thread already has a time to look at */
    int r;
    if (!s_stack.active || !s_stack.below_lit || crtc_id != s_stack.top_crtc) return;
    s_stack.retry_fb = 0; /* an older refused frame is not wanted any more */
    r = tp_real.drmModePageFlip(fd, s_stack.below_crtc, fb, below_flags, NULL);
    if (r == 0) return;
    if (s_stack.busy++ == 0)
        tp_log("Dual-Stack Display: a lower-panel flip was refused (%d); a game that goes on flipping skips such frames", r);
    if (r != -EBUSY) return; /* not a pending flip: sending it again would be refused again */
    s_stack.retry_fb = fb;
    s_stack.retry_flags = below_flags;
    s_stack.retry_fd = fd;
    s_stack.retry_left = TP_STACK_RETRY_TRIES;
    s_stack.retry_at = tp_stack_retry_at(tp_now_ns(), tp_g.shade.frame_period_ns);
    /* The thread's sleep may be endless: it learns of the try here. With a frame kept already it
     * wakes at that one's time and finds this one's, so a game whose every flip is refused (flips
     * faster than the lower panel's refresh) does not wake it per frame. */
    if (!kept) stack_wake_thread();
}

/* With tp_g.lock held: the game removes fb_id (the kernel may hand the id out again at once). */
static void stack_fb_removed_locked(uint32_t fb_id) {
    if (s_stack.retry_fb == fb_id) s_stack.retry_fb = 0;
}

/* The hook's thread, tp_g.lock held: sends a refused lower-panel frame again once it is due, which
 * is once the game has not flipped since (a flip drops or replaces the kept frame). No event, as at
 * the game's own flip. Returns when the thread must look again, 0 for never. */
int64_t tp_stack_thread_locked(int64_t now) {
    int r;
    if (s_stack.retry_fb == 0) return 0;
    if (now < s_stack.retry_at) return s_stack.retry_at;
    r = tp_real.drmModePageFlip(s_stack.retry_fd, s_stack.below_crtc, s_stack.retry_fb, s_stack.retry_flags, NULL);
    if (r == -EBUSY && --s_stack.retry_left > 0) {
        s_stack.retry_at = tp_stack_retry_at(now, tp_g.shade.frame_period_ns);
        return s_stack.retry_at;
    }
    if (r != 0) tp_log("Dual-Stack Display: the lower panel's frame could not be sent again (%d)", r);
    s_stack.retry_fb = 0;
    return 0;
}

/* With tp_g.lock held, for a game that asks for the atomic cap: whether it is, or will be, shown the
 * stacked mode. A game may set its caps straight after opening the card, before the reads that
 * decide the stack (its resources: both panels and the lease's two CRTCs; the top connector: modes
 * that stack), so the hook makes those reads itself here, through the same steps. 1: stacked. 0: not
 * (why is logged where it was found). -1: this fd would not say. */
static int stack_resolve_locked(int fd) {
    drmModeResPtr res;
    drmModeConnectorPtr c;
    int ok;
    if (s_stack.ready) return 1;
    if (!stack_wanted_locked()) return 0;
    if (tp_real.drmModeGetResources == NULL || tp_real.drmModeGetConnector == NULL ||
        tp_real.drmModeGetConnectorCurrent == NULL)
        return -1;
    res = tp_real.drmModeGetResources(fd);
    if (res == NULL) return -1;
    filter_resources_locked(fd, res); /* the top panel's connector, and through it stack_found_locked */
    drmModeFreeResources(res);
    if (!s_stack.want || !s_out.active || s_stack.below_id == 0) return 0;
    /* The top connector's modes as the kernel holds them; a list never filled is probed, as the
     * game's own drmModeGetConnector would. */
    c = tp_real.drmModeGetConnectorCurrent(fd, s_out.id);
    if (c != NULL && c->count_modes <= 0) {
        drmModeFreeConnector(c);
        c = tp_real.drmModeGetConnector(fd, s_out.id);
    }
    if (c == NULL) return -1;
    ok = c->connection != DRM_MODE_DISCONNECTED && c->count_modes > 0 && c->modes != NULL && stack_ready_locked(fd, c);
    drmModeFreeConnector(c);
    return ok;
}

/* drmSetClientCap: the stacked view is the legacy mode set and flip's (SDL's KMSDRM and RetroArch's
 * drm_ctx use them), so a stacked game asking for the atomic cap is refused it and stays legacy. Only
 * a stacked one: THIMSY_OUTPUT_BELOW alone does not make the panels stack, so the stack is decided
 * first (stack_resolve_locked), and a game whose panels do not stack gets the cap it asked for. Where
 * the fd would not say, the cap is refused, as it was before the stack was decided here. The hook's
 * own menu asks the real function. */
TP_EXPORT int drmSetClientCap(int fd, uint64_t capability, uint64_t value) {
    int stacked;
    tp_real_resolve();
    if (tp_real.drmSetClientCap == NULL) {
        errno = ENOSYS;
        return -1;
    }
    if (capability == DRM_CLIENT_CAP_ATOMIC && value != 0 && !tp_g.forked) {
        pthread_mutex_lock(&tp_g.lock);
        stacked = stack_resolve_locked(fd);
        if (stacked == 0 && s_stack.want) {
            /* The game is atomic from here on: the stacked mode is not shown to it later either. */
            tp_log("THIMSY_OUTPUT_BELOW=%s: the panels do not stack at the game's atomic cap: one panel", s_stack.below);
            s_stack.want = 0;
        }
        pthread_mutex_unlock(&tp_g.lock);
        if (stacked != 0) {
            tp_log("Dual-Stack Display: the game's atomic cap is refused (the stacked view is legacy)");
            errno = EOPNOTSUPP;
            return -1;
        }
    }
    if (capability == DRM_CLIENT_CAP_ATOMIC && value == 0 && !tp_g.forked) {
        pthread_mutex_lock(&tp_g.lock);
        /* A Vulkan game has no GBM device to destroy: giving back its atomic cap is the end of its
         * window (SDL's, CU-GPU-LINUX-2). The next window may be on another open of the card, where
         * neither the cap nor the menu's buffers hold. With an EGL display this is not that. */
        if (tp_g.mk.game_atomic && tp_g.dpy == EGL_NO_DISPLAY) {
            if (tp_turn_any()) { /* while the cap still lets the rotating plane be given back */
                tp_turn_release_locked();
                tp_turn_forget_locked();
            }
            tp_bfi_teardown_locked();
            tp_menu_teardown_locked("the game gave its atomic cap back");
            tp_shade_teardown_locked("the game gave its atomic cap back");
            forget_prop_caches();
            tp_display_forget_locked();
            tp_g.drm_fd = -1; /* SDL may close it next; the next window's own comes with its first call */
        }
        pthread_mutex_unlock(&tp_g.lock);
    }
    return tp_real_set_client_cap(fd, capability, value); /* noted for a kept game's next lease */
}

/* ---- The turned copy's landscape view (ORIENT D4c, core/turn.h) ---- */

static pthread_once_t s_turn_once = PTHREAD_ONCE_INIT;

static void turn_read(void) {
    const char* e = getenv("THIMSY_TURN_COPY");
    tp_g.turn_deg = tp_turn_degrees(e, tp_panel_rotation(getenv("THIMSY_PANEL_ROTATION")));
    tp_g.turn_env = tp_g.turn_deg;
    tp_g.turn_env_auto = tp_g.turn_deg != 0 && strcmp(e, "auto") == 0;
    if (tp_g.turn_deg != 0) tp_log("turned copy: on, %d degrees", tp_g.turn_deg);
}

void tp_turn_init(void) { pthread_once(&s_turn_once, turn_read); }

/* Whether fd's program is shown a landscape panel: a quarter turn, outside a forked child. The view
 * stays for the whole process, even after a failed copy, because the game sized its buffers by it. A
 * registered descriptor (turn_kms.c) has its own answer. */
static int view_turned(int fd) {
    int deg;
    tp_turn_init();
    if (tp_g.forked) return 0;
    if (!tp_turn_any()) return tp_turn_swaps(tp_g.turn_env);
    pthread_mutex_lock(&tp_g.lock);
    deg = tp_turn_view_locked(fd, tp_g.turn_env, tp_g.turn_env_auto);
    pthread_mutex_unlock(&tp_g.lock);
    return tp_turn_swaps(deg);
}

/* A mode as the game sees it, or back as the kernel knows it: the same swap both ways. The totals
 * swap with the sizes, so the refresh rate the game works out from them is the mode's own. */
static void turn_mode(drmModeModeInfo* m) {
    char name[sizeof(m->name) + 1];
    char turned[sizeof(m->name)];
    uint16_t t;
#define TP_SWAP(a, b) (t = m->a, m->a = m->b, m->b = t)
    TP_SWAP(hdisplay, vdisplay);
    TP_SWAP(hsync_start, vsync_start);
    TP_SWAP(hsync_end, vsync_end);
    TP_SWAP(htotal, vtotal);
#undef TP_SWAP
    memcpy(name, m->name, sizeof(m->name));
    name[sizeof(m->name)] = '\0';
    if (tp_turn_mode_name(name, turned, sizeof(turned))) memcpy(m->name, turned, sizeof(turned));
}

static drmModeConnectorPtr turn_connector(int fd, drmModeConnectorPtr c) {
    int i;
    uint32_t t;
    if (c == NULL || !view_turned(fd)) return c;
    for (i = 0; i < c->count_modes; i++) turn_mode(&c->modes[i]);
    if (tp_turn_any() && c->count_modes > 0) {
        int best = 0;
        for (i = 0; i < c->count_modes && best == 0; i++)
            if (c->modes[i].type & DRM_MODE_TYPE_PREFERRED) best = i;
        pthread_mutex_lock(&tp_g.lock);
        tp_turn_note_width_locked(fd, c->modes[best].hdisplay);
        pthread_mutex_unlock(&tp_g.lock);
    }
    t = c->mmWidth;
    c->mmWidth = c->mmHeight;
    c->mmHeight = t;
    return c;
}

TP_EXPORT drmModeCrtcPtr drmModeGetCrtc(int fd, uint32_t crtc_id) {
    drmModeCrtcPtr c;
    uint32_t t;
    tp_real_resolve();
    if (tp_real.drmModeGetCrtc == NULL) {
        errno = ENOSYS;
        return NULL;
    }
    c = tp_real.drmModeGetCrtc(fd, tp_retarget_crtc(crtc_id));
    if (c != NULL) c->crtc_id = crtc_id; /* a game on another screen asks for its own */
    if (c != NULL && !tp_g.forked && c->buffer_id != 0) {
        pthread_mutex_lock(&tp_g.lock);
        tp_menu_found_fb_locked(c->buffer_id);
        pthread_mutex_unlock(&tp_g.lock);
    }
    if (c != NULL && !tp_g.forked && tp_turn_any()) {
        pthread_mutex_lock(&tp_g.lock);
        tp_turn_view_crtc_locked(fd, c);
        pthread_mutex_unlock(&tp_g.lock);
    }
    if (c == NULL || !view_turned(fd)) return c;
    if (c->mode_valid) turn_mode(&c->mode);
    t = c->width;
    c->width = c->height;
    c->height = t;
    return c;
}

/* A MODE_ID blob an atomic game makes from a mode it read: the kernel gets the real mode. Any other
 * blob, and every blob the hook makes itself (tp_real_create_blob), goes as it is. */
TP_EXPORT int drmModeCreatePropertyBlob(int fd, const void* data, size_t size, uint32_t* id) {
    drmModeModeInfo m;
    int r;
    tp_real_resolve();
    if (tp_real.drmModeCreatePropertyBlob == NULL) return -ENOSYS;
    if (data == NULL || size != sizeof(m)) return tp_real.drmModeCreatePropertyBlob(fd, data, size, id);
    memcpy(&m, data, sizeof(m));
    if (view_turned(fd)) turn_mode(&m);
    r = tp_real.drmModeCreatePropertyBlob(fd, &m, sizeof(m), id);
    /* A mode blob: kept for Keep Running's re-target, which makes it again on a new lease. */
    if (r == 0 && id != NULL) {
        *id = tp_retarget_give_blob(*id);
        tp_retarget_note_mode(*id, &m);
        tp_retarget_note_screen(fd);
        if (!tp_g.forked) {
            pthread_mutex_lock(&tp_g.lock);
            tp_retarget_note_listed_locked(fd, &m);
            pthread_mutex_unlock(&tp_g.lock);
        }
    }
    return r;
}

/* A registered program's plane, asked what buffers it takes: what the turn can show (turn_kms.c). */
TP_EXPORT drmModePropertyBlobPtr drmModeGetPropertyBlob(int fd, uint32_t blob_id) {
    drmModePropertyBlobPtr b = NULL;
    tp_real_resolve();
    if (tp_real.drmModeGetPropertyBlob == NULL) {
        errno = ENOSYS;
        return NULL;
    }
    if (!tp_g.forked && tp_turn_any()) {
        pthread_mutex_lock(&tp_g.lock);
        b = tp_turn_view_blob_locked(fd, blob_id);
        pthread_mutex_unlock(&tp_g.lock);
    }
    return b != NULL ? b : tp_real.drmModeGetPropertyBlob(fd, blob_id);
}

TP_EXPORT drmModeResPtr drmModeGetResources(int fd) {
    drmModeResPtr res;
    tp_real_resolve();
    if (tp_real.drmModeGetResources == NULL) {
        errno = ENOSYS;
        return NULL;
    }
    res = tp_real.drmModeGetResources(fd);
    if (res == NULL || tp_g.forked) return res;
    /* A query: the hook does not start for it. The menu's own CRTC lookup (menu_kms.c) comes here
     * too; it reads only the CRTCs, which the filter never changes. */
    pthread_mutex_lock(&tp_g.lock);
    filter_resources_locked(fd, res);
    pthread_mutex_unlock(&tp_g.lock);
    return res;
}

TP_EXPORT drmModeConnectorPtr drmModeGetConnector(int fd, uint32_t connector_id) {
    tp_real_resolve();
    if (tp_real.drmModeGetConnector == NULL) {
        errno = ENOSYS;
        return NULL;
    }
    return turn_connector(fd, stack_connector(fd, hide_connector(tp_real.drmModeGetConnector(fd, connector_id))));
}

TP_EXPORT drmModeConnectorPtr drmModeGetConnectorCurrent(int fd, uint32_t connector_id) {
    tp_real_resolve();
    if (tp_real.drmModeGetConnectorCurrent == NULL) {
        errno = ENOSYS;
        return NULL;
    }
    return turn_connector(fd, stack_connector(fd, hide_connector(tp_real.drmModeGetConnectorCurrent(fd, connector_id))));
}

/* ---- The colour (D-3, S-1/kms-colour) ---- */

/* The colour file, as Nano's Linux Display writes it (DISPLAY-2's linux/docs/display-colour.md "The
 * file for the plane hook"; DECISIONS.md CU-DISPLAY-2-7 and CU-PLANE-DISPLAY-2; text, one item per
 * line, replaced by rename):
 *
 *   thimsy-colour 1
 *   matrix m00 m01 m02 m10 m11 m12 m20 m21 m22   the cross-channel part (Saturation, Reading
 *                                                Mode), row-major: out[r] = sum m[r][c] * in[c]
 *   gains r g b                                  the per-channel part without the DC dim
 *                                                (calibration, Night Light), 0 to 1
 *   dim f                                        the DC dim (1 when off, or docked), 0 to 1
 *   output <connector|panel>                     optional, not written by DISPLAY-2: the output the
 *                                                file was made for; elsewhere it is not used
 *
 * All numbers are decimals. A line the file leaves out is the identity (matrix) or 1 (gains, dim).
 * Lines starting with '#', and lines of a keyword this version does not know, are skipped; a file
 * whose first line is not `thimsy-colour 1` is not read. */
typedef struct {
    double m[9];     /* matrix, row-major */
    double g[3];     /* gains */
    double dim;      /* the DC dim */
    char output[32]; /* "" for any output */
} colour_file;

/* A decimal as Nano writes it (printf's "%.9f": an optional sign, digits, an optional fraction),
 * read without the C library's locale: the game may have set LC_NUMERIC to one with a decimal
 * comma, and the hook's thread reads the file inside the game's process. */
static int parse_dec(const char* w, double* out) {
    uint64_t whole = 0, frac = 0, scale = 1;
    int neg = 0, digits = 0;
    if (w == NULL) return 0;
    if (*w == '-' || *w == '+') neg = *w++ == '-';
    for (; *w >= '0' && *w <= '9'; w++) {
        if (++digits > 9) return 0; /* nothing in the file is that large */
        whole = whole * 10u + (uint64_t)(*w - '0');
    }
    if (*w == '.') {
        for (w++; *w >= '0' && *w <= '9'; w++, digits++) {
            if (scale >= 1000000000000000000ull) continue; /* 18 places are plenty */
            frac = frac * 10u + (uint64_t)(*w - '0');
            scale *= 10u;
        }
    }
    if (digits == 0 || *w != '\0') return 0;
    *out = ((double)whole + (double)frac / (double)scale) * (neg ? -1.0 : 1.0);
    return 1;
}

static double clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

/* Within 1e-9 of want: what the file's nine places can tell apart. */
static int near_value(double v, double want) { return v - want <= 1e-9 && want - v <= 1e-9; }

static int colour_parse(char* text, size_t len, colour_file* c) {
    char* p = text;
    char* end = text + len;
    char* line;
    int first = 1, i;
    memset(c, 0, sizeof(*c));
    for (i = 0; i < 9; i++) c->m[i] = i % 4 == 0 ? 1.0 : 0.0; /* 0, 4 and 8: the diagonal */
    c->g[0] = c->g[1] = c->g[2] = 1.0;
    c->dim = 1.0;
    while ((line = next_line(&p, end)) != NULL) {
        char* save = NULL;
        char* w = strtok_r(line, " \t\r", &save);
        uint64_t v = 0;
        if (w == NULL || w[0] == '#') continue;
        if (first) {
            if (strcmp(w, "thimsy-colour") != 0 || !parse_u64(strtok_r(NULL, " \t\r", &save), &v) || v != 1) return 0;
            first = 0;
        } else if (strcmp(w, "output") == 0) {
            w = strtok_r(NULL, " \t\r", &save);
            if (w == NULL || strlen(w) >= sizeof(c->output)) return 0;
            snprintf(c->output, sizeof(c->output), "%s", w);
        } else if (strcmp(w, "matrix") == 0) {
            for (i = 0; i < 9; i++)
                if (!parse_dec(strtok_r(NULL, " \t\r", &save), &c->m[i])) return 0;
        } else if (strcmp(w, "gains") == 0) {
            for (i = 0; i < 3; i++)
                if (!parse_dec(strtok_r(NULL, " \t\r", &save), &c->g[i])) return 0;
        } else if (strcmp(w, "dim") == 0) {
            if (!parse_dec(strtok_r(NULL, " \t\r", &save), &c->dim)) return 0;
        } /* else: a later version's line */
    }
    return !first; /* no header: not a colour file */
}

/* A value in DRM's S31.32 sign-magnitude form (struct drm_color_ctm: bit 63 the sign, then 31
 * integer and 32 fraction bits; not two's complement), rounded to the nearest. */
static uint64_t to_s3132(double v) {
    const int neg = v < 0.0;
    double a = neg ? -v : v;
    uint64_t mag;
    if (a > 2147483647.0) a = 2147483647.0;
    mag = (uint64_t)(a * 4294967296.0 + 0.5);
    return neg && mag != 0 ? (mag | 0x8000000000000000ull) : mag;
}

/* Entry i of an n-entry GAMMA_LUT ramp that multiplies a channel by gain (0 to 1):
 * round(i / (n - 1) * gain * 65535). */
static uint16_t ramp_entry(int i, int n, double gain) {
    const double v = (double)i / (double)(n - 1) * gain * 65535.0 + 0.5;
    return (uint16_t)(v >= 65535.0 ? 65535.0 : v);
}

/* FNV-1a: what is on the CRTC, so a change event with the same text applies nothing. */
static uint64_t text_hash(const char* s, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= (unsigned char)s[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

/* The CRTC's colour property ids (0 where it has none), its GAMMA_LUT_SIZE (0 when not given) and,
 * with gamma_now, the blob on its GAMMA_LUT now (0 for none). */
static void crtc_colour_props(int fd, uint32_t crtc, uint32_t* ctm_prop, uint32_t* gamma_prop, uint64_t* gamma_size,
                              uint32_t* gamma_now) {
    drmModeObjectPropertiesPtr props = drmModeObjectGetProperties(fd, crtc, DRM_MODE_OBJECT_CRTC);
    uint32_t i;
    *ctm_prop = *gamma_prop = 0;
    *gamma_size = 0;
    if (gamma_now != NULL) *gamma_now = 0;
    if (props == NULL) return;
    for (i = 0; i < props->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(fd, props->props[i]);
        if (p == NULL) continue;
        if (strcmp(p->name, "CTM") == 0) *ctm_prop = p->prop_id;
        else if (strcmp(p->name, "GAMMA_LUT") == 0) {
            *gamma_prop = p->prop_id;
            if (gamma_now != NULL) *gamma_now = (uint32_t)props->prop_values[i];
        } else if (strcmp(p->name, "GAMMA_LUT_SIZE") == 0) *gamma_size = props->prop_values[i];
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
}

/* What one apply sets: each property to a blob the hook made (destroyed once the commit is done:
 * the CRTC's state holds its own reference), or to 0 to clear it. */
typedef struct {
    uint32_t ctm_prop, gamma_prop;
    uint32_t ctm_blob, gamma_blob;
    int set_ctm, set_gamma;
    int table_on;   /* a CRTC with a GAMMA_LUT alone: a table was on it as the plan was made */
    int table_same; /* and it is this plan's */
    uint64_t hash; /* the file's text; 0 when there is no file */
} colour_plan;

/* tp_g.lock guards it: the CRTC the game's first mode set put the colour on. */
static struct {
    int fd;
    uint32_t crtc;  /* 0: no mode set seen yet */
    uint64_t hash;  /* the text whose colour is on it; 0 for none */
} s_colour = {.fd = -1};

const char* tp_colour_path(void) {
    static const char* s_path; /* getenv's string: the environment is not changed after the start */
    const char* p = __atomic_load_n(&s_path, __ATOMIC_ACQUIRE);
    if (p == NULL) {
        const char* e = getenv("THIMSY_COLOUR_FILE"); /* the tests' */
        p = e != NULL && e[0] != '\0' ? e : TP_COLOUR_DEFAULT;
        __atomic_store_n(&s_path, p, __ATOMIC_RELEASE);
    }
    return p;
}

/* Whether blob is the n-entry table l, one step of 65535 apart counting as the same (Nano works its
 * gains out itself, the hook has them from the file with nine places). */
static int table_is(int fd, uint32_t blob, const struct drm_color_lut* l, int n) {
    drmModePropertyBlobPtr b = tp_real.drmModeGetPropertyBlob != NULL ? tp_real.drmModeGetPropertyBlob(fd, blob) : NULL;
    int i, same;
    if (b == NULL) return 0;
    same = b->length == sizeof(*l) * (size_t)n;
    for (i = 0; same && i < n; i++) {
        const struct drm_color_lut* e = (const struct drm_color_lut*)b->data + i;
        same = abs((int)e->red - (int)l[i].red) <= 1 && abs((int)e->green - (int)l[i].green) <= 1 &&
               abs((int)e->blue - (int)l[i].blue) <= 1;
    }
    drmModeFreePropertyBlob(b);
    return same;
}

/* With tp_g.lock held: reads the colour file and makes the blobs for crtc. Returns 1 when there is
 * something to set; p->hash is filled either way.
 *
 * The parts go on the CRTC as Nano's Linux Display puts them on its own (display-colour.md): with a
 * CTM and a GAMMA_LUT, CTM = matrix and the LUT = gains * dim as a ramp per channel (the gains, the
 * DC dim's deep dims included, get the LUT's full 16 bits); with a CTM alone, CTM = diag(gains *
 * dim) x matrix; with a GAMMA_LUT alone, the LUT = gains * dim (the matrix is lost). A part that is
 * the identity is cleared (blob 0), so no earlier client's matrix or curve stays behind. A
 * GAMMA_LUT counts only with a GAMMA_LUT_SIZE of 2 or more: the drivers want exactly that many
 * entries (vop2 refuses another length), and the docked CRTC's size may differ from the panel's. */
static int colour_plan_make_locked(int fd, uint32_t crtc, colour_plan* p) {
    colour_file cf;
    char* text;
    size_t len = 0;
    uint64_t gamma_size;
    uint32_t gamma_now = 0;
    double g[3];
    int ok, i, lut, matrix_id;
    memset(p, 0, sizeof(*p));
    text = read_small_file(tp_colour_path(), TP_COLOUR_FILE_MAX, &len);
    if (text == NULL) return 0; /* no colour set, or Nano has none to give */
    p->hash = text_hash(text, len);
    if (p->hash == 0) p->hash = 1; /* 0 means "no file" */
    ok = colour_parse(text, len, &cf);
    free(text);
    if (!ok) {
        tp_log("%s: not a colour file this hook reads; the CRTC's colour is left alone", tp_colour_path());
        return 0;
    }
    if (cf.output[0] != '\0' && strcmp(cf.output, game_output_locked()) != 0) {
        tp_log("the colour file is for %s, the game is on %s: not applied", cf.output, game_output_locked());
        return 0;
    }
    crtc_colour_props(fd, crtc, &p->ctm_prop, &p->gamma_prop, &gamma_size, &gamma_now);
    lut = p->gamma_prop != 0 && gamma_size >= 2 && gamma_size <= TP_GAMMA_OUT_MAX;
    if (!lut) p->gamma_prop = 0; /* a GAMMA_LUT without a usable size is not touched */
    for (i = 0; i < 3; i++) g[i] = clamp01(cf.g[i]) * clamp01(cf.dim);
    matrix_id = 1;
    for (i = 0; i < 9; i++)
        if (!near_value(cf.m[i], i % 4 == 0 ? 1.0 : 0.0)) matrix_id = 0;
    if (p->ctm_prop != 0) {
        struct drm_color_ctm m;
        int identity = 1;
        for (i = 0; i < 9; i++) {
            /* Row i / 3 times its channel's gain when the CTM carries everything. */
            const double v = lut ? cf.m[i] : g[i / 3] * cf.m[i];
            if (!near_value(v, i % 4 == 0 ? 1.0 : 0.0)) identity = 0;
            m.matrix[i] = to_s3132(v);
        }
        p->set_ctm = identity || tp_real_create_blob(fd, &m, sizeof(m), &p->ctm_blob) == 0;
    } else if (!matrix_id) {
        tp_log("CRTC %u has no CTM: the colour file's matrix (Saturation, Reading Mode) is not applied", (unsigned)crtc);
    }
    if (lut) {
        if (near_value(g[0], 1.0) && near_value(g[1], 1.0) && near_value(g[2], 1.0)) {
            p->set_gamma = 1; /* blob 0: cleared */
        } else {
            const int n = (int)gamma_size;
            struct drm_color_lut* l = (struct drm_color_lut*)calloc((size_t)n, sizeof(*l));
            if (l != NULL) {
                for (i = 0; i < n; i++) {
                    l[i].red = ramp_entry(i, n, g[0]);
                    l[i].green = ramp_entry(i, n, g[1]);
                    l[i].blue = ramp_entry(i, n, g[2]);
                    l[i].reserved = 0;
                }
                p->set_gamma = tp_real_create_blob(fd, l, sizeof(*l) * (size_t)n, &p->gamma_blob) == 0;
                p->table_on = p->ctm_prop == 0 && gamma_now != 0;
                p->table_same = p->table_on && table_is(fd, gamma_now, l, n);
                free(l);
            }
        }
    } else if (p->ctm_prop == 0) {
        tp_log("CRTC %u has neither a CTM nor a sized GAMMA_LUT: the colour file is not applied", (unsigned)crtc);
    }
    return p->set_ctm || p->set_gamma;
}

static void colour_plan_release(int fd, colour_plan* p) {
    if (p->ctm_blob != 0) drmModeDestroyPropertyBlob(fd, p->ctm_blob);
    if (p->gamma_blob != 0) drmModeDestroyPropertyBlob(fd, p->gamma_blob);
    p->ctm_blob = p->gamma_blob = 0;
}

static int colour_plan_add(drmModeAtomicReqPtr req, uint32_t crtc, const colour_plan* p) {
    int r = 0;
    if (p->set_ctm && tp_real.drmModeAtomicAddProperty(req, crtc, p->ctm_prop, p->ctm_blob) < 0) r = -1;
    if (p->set_gamma && tp_real.drmModeAtomicAddProperty(req, crtc, p->gamma_prop, p->gamma_blob) < 0) r = -1;
    return r;
}

/* With tp_g.lock held: sets the plan with legacy property sets, each a blocking commit with no
 * event (any client may, the atomic cap is not needed). 1 when every one was taken. */
static int colour_plan_set(int fd, uint32_t crtc, const colour_plan* p) {
    int ok = 1;
    if (p->set_ctm && drmModeObjectSetProperty(fd, crtc, DRM_MODE_OBJECT_CRTC, p->ctm_prop, p->ctm_blob) != 0) {
        tp_log("CRTC %u refused the CTM", (unsigned)crtc);
        ok = 0;
    }
    if (p->set_gamma && drmModeObjectSetProperty(fd, crtc, DRM_MODE_OBJECT_CRTC, p->gamma_prop, p->gamma_blob) != 0) {
        tp_log("CRTC %u refused the GAMMA_LUT", (unsigned)crtc);
        ok = 0;
    }
    return ok;
}

/* With tp_g.lock held: colour_plan_set for the colour file's own changes. A GAMMA_LUT alone (the
 * RK3566's one table) is written into while it may be on the screen, and Linux 7.3.5's driver does not
 * wait for it to be off: a table that is right already is left alone, as Nano leaves it on the CRTC for
 * the game, and another one is taken off first, by a commit of its own (display-colour.md). Not for
 * Black Frame Insertion, whose black is a table too. */
static int colour_plan_put(int fd, uint32_t crtc, const colour_plan* p) {
    colour_plan q = *p;
    if (p->table_same) q.set_gamma = 0;
    else if (p->table_on && drmModeObjectSetProperty(fd, crtc, DRM_MODE_OBJECT_CRTC, p->gamma_prop, 0) != 0)
        tp_log("CRTC %u kept its GAMMA_LUT", (unsigned)crtc);
    return colour_plan_set(fd, crtc, &q);
}

/* With tp_g.lock held: the game's legacy mode set on crtc succeeded. The first one on this CRTC
 * gets the colour (one blocking property set per property, so the game's first frame or two may
 * show without it); later ones cost one comparison, which a game that shows every frame by
 * set-CRTC pays per frame. */
static void colour_after_setcrtc_locked(int fd, uint32_t crtc) {
    colour_plan p;
    if (s_colour.crtc == crtc && s_colour.fd == fd) return;
    s_colour.fd = fd;
    s_colour.crtc = crtc;
    s_colour.hash = 0;
    if (!colour_plan_make_locked(fd, crtc, &p)) return;
    if (colour_plan_put(fd, crtc, &p)) s_colour.hash = p.hash;
    colour_plan_release(fd, &p);
}

/* With tp_g.lock held: a stacked game's lower CRTC gets the colour too (Dual-Stack Display shows one
 * picture across both panels, CU-DUAL-PANEL-9). Asked when the lower CRTC is first lit and after
 * the colour file changed; the file's text is compared, so the same colour is not set twice. The
 * plan is made for the lower CRTC's own properties, which may differ from the top one's. */
static void colour_stack_below_locked(int fd) {
    colour_plan p;
    if (!s_stack.active || !s_stack.below_lit || s_stack.below_crtc == 0) return;
    if (colour_plan_make_locked(fd, s_stack.below_crtc, &p) && p.hash != s_stack.colour_hash &&
        colour_plan_put(fd, s_stack.below_crtc, &p))
        s_stack.colour_hash = p.hash;
    colour_plan_release(fd, &p);
}

/* Black Frame Insertion's copy of the colour (bfi_kms.c): in its ctm and gamma modes the black
 * refresh replaces the CRTC's CTM or GAMMA_LUT, and every content refresh puts the colour back in
 * the same commit as the frame. The plan is made once and kept, with its blobs, until the colour
 * file changes or the device goes; each of the CRTC's two properties the plan does not set goes
 * back to 0 (the identity), since the black refresh replaced whatever was there. tp_g.lock guards
 * it. */
static struct {
    int valid;
    int fd;
    uint32_t crtc;
    colour_plan plan;
} s_bfi_colour = {.fd = -1};

void tp_colour_bfi_forget_locked(void) {
    if (s_bfi_colour.valid && s_bfi_colour.fd >= 0) colour_plan_release(s_bfi_colour.fd, &s_bfi_colour.plan);
    memset(&s_bfi_colour, 0, sizeof(s_bfi_colour));
    s_bfi_colour.fd = -1;
}

/* The kept plan for crtc, made when there is none; NULL without a CRTC or a device. */
static const colour_plan* bfi_colour_plan_locked(uint32_t crtc) {
    colour_plan* p = &s_bfi_colour.plan;
    if (crtc == 0 || tp_g.drm_fd < 0) return NULL;
    if (!s_bfi_colour.valid || s_bfi_colour.fd != tp_g.drm_fd || s_bfi_colour.crtc != crtc) {
        uint32_t ctm_prop, gamma_prop;
        uint64_t gamma_size;
        tp_colour_bfi_forget_locked();
        s_bfi_colour.valid = 1;
        s_bfi_colour.fd = tp_g.drm_fd;
        s_bfi_colour.crtc = crtc;
        if (!colour_plan_make_locked(tp_g.drm_fd, crtc, p)) {
            colour_plan_release(tp_g.drm_fd, p); /* a plan with nothing to set holds no blob, but be sure */
            memset(p, 0, sizeof(*p));
        }
        crtc_colour_props(tp_g.drm_fd, crtc, &ctm_prop, &gamma_prop, &gamma_size, NULL);
        if (!p->set_ctm && ctm_prop != 0) {
            p->ctm_prop = ctm_prop;
            p->ctm_blob = 0;
            p->set_ctm = 1;
        }
        if (!p->set_gamma && gamma_prop != 0 && gamma_size >= 2) {
            p->gamma_prop = gamma_prop;
            p->gamma_blob = 0;
            p->set_gamma = 1;
        }
    }
    return p;
}

int tp_colour_add_locked(drmModeAtomicReqPtr req, uint32_t crtc) {
    const colour_plan* p = bfi_colour_plan_locked(crtc);
    return p != NULL ? colour_plan_add(req, crtc, p) : -1;
}

int tp_colour_set_locked(uint32_t crtc) {
    const colour_plan* p = bfi_colour_plan_locked(crtc);
    return p != NULL && colour_plan_set(tp_g.drm_fd, crtc, p) ? 0 : -1;
}

int tp_stack_active_locked(void) { return s_stack.active; }

void tp_colour_changed_locked(void) {
    colour_plan p;
    tp_colour_bfi_forget_locked(); /* BFI's next content refresh carries the new colour */
    if (tp_g.forked || s_colour.crtc == 0 || s_colour.fd < 0 || s_colour.fd != tp_g.drm_fd) return;
    if (!colour_plan_make_locked(s_colour.fd, s_colour.crtc, &p)) {
        /* Removed, unreadable or for another output: what is on the CRTC stays (Nano clears it by
         * writing `none`). */
        colour_plan_release(s_colour.fd, &p);
        return;
    }
    if (p.hash != s_colour.hash && colour_plan_put(s_colour.fd, s_colour.crtc, &p)) {
        s_colour.hash = p.hash;
        tp_log("the colour file changed: applied again on CRTC %u", (unsigned)s_colour.crtc);
    }
    colour_plan_release(s_colour.fd, &p);
    colour_stack_below_locked(s_colour.fd);
}

/* ---- Refresh Rate Lock (S-25b) ---- */

/* tp_g.lock guards them. */
static struct {
    int read; /* the keys were read: once per launch */
    int rate; /* the locked rate in Hz; 0 while the lock is off or the rate is Automatic */
} s_lock;

static struct {
    int valid, changed;
    drmModeModeInfo in, out; /* the last mode looked at, and what it became */
} s_lockmode;

static const char* key_value(const char* line, const char* key) {
    const size_t n = strlen(key);
    return strncmp(line, key, n) == 0 && line[n] == '=' ? line + n + 1 : NULL;
}

/* persist.gammaos.refresh.lock and .rate from persist.props (Android: SurfaceFlinger's
 * GetIntProperty, so the lock is on only for "1", and the rate is honoured only while it is). Only
 * those two lines are looked at; the copy is wiped before it is freed (the file holds the
 * scraper account too). */
static int read_lock_rate(void) {
    const char* persist;
    const char* run_dir;
    char* text;
    char* p;
    char* line;
    size_t len = 0;
    int lock = 0;
    long rate = 0;
    ts_store_roots(NULL, &persist, &run_dir);
    text = read_small_file(persist, TP_PERSIST_MAX, &len);
    if (text == NULL) return 0;
    p = text;
    while ((line = next_line(&p, text + len)) != NULL) {
        const char* v;
        if ((v = key_value(line, "persist.gammaos.refresh.lock")) != NULL) lock = strcmp(v, "1") == 0;
        else if ((v = key_value(line, "persist.gammaos.refresh.rate")) != NULL) rate = strtol(v, NULL, 10);
    }
    explicit_bzero(text, len + 1); /* a memset before free is one the compiler may leave out */
    free(text);
    return lock && rate > 0 && rate <= 1000 ? (int)rate : 0;
}

static int lock_rate_locked(void) {
    if (!s_lock.read) {
        s_lock.read = 1;
        s_lock.rate = read_lock_rate();
        if (s_lock.rate) tp_log("Refresh Rate Lock: %d Hz", s_lock.rate);
    }
    return s_lock.rate;
}

static int same_shape(const drmModeModeInfo* a, const drmModeModeInfo* b) {
    const uint32_t f = DRM_MODE_FLAG_INTERLACE | DRM_MODE_FLAG_DBLSCAN;
    return a->hdisplay == b->hdisplay && a->vdisplay == b->vdisplay && (a->flags & f) == (b->flags & f);
}

/* The same timings (the aspect-ratio bits the atomic cap adds aside). */
static int same_timing(const drmModeModeInfo* a, const drmModeModeInfo* b) {
    return a->clock == b->clock && a->hdisplay == b->hdisplay && a->hsync_start == b->hsync_start &&
           a->hsync_end == b->hsync_end && a->htotal == b->htotal && a->vdisplay == b->vdisplay &&
           a->vsync_start == b->vsync_start && a->vsync_end == b->vsync_end && a->vtotal == b->vtotal &&
           (a->flags & ~(uint32_t)DRM_MODE_FLAG_PIC_AR_MASK) == (b->flags & ~(uint32_t)DRM_MODE_FLAG_PIC_AR_MASK);
}

/* The connector's mode of want's size at rate, its preferred one first. */
static int pick_locked_mode(const drmModeConnector* c, const drmModeModeInfo* want, int rate, drmModeModeInfo* out) {
    int i, best = -1;
    for (i = 0; i < c->count_modes; i++) {
        const drmModeModeInfo* m = &c->modes[i];
        if (!same_shape(m, want) || (int)m->vrefresh != rate) continue;
        if (best < 0 || ((m->type & DRM_MODE_TYPE_PREFERRED) && !(c->modes[best].type & DRM_MODE_TYPE_PREFERRED)))
            best = i;
    }
    if (best < 0) return 0;
    *out = c->modes[best];
    return 1;
}

static int lists_mode(const drmModeConnector* c, const drmModeModeInfo* want) {
    int i;
    for (i = 0; i < c->count_modes; i++)
        if (same_timing(&c->modes[i], want)) return 1;
    return 0;
}

/* With tp_g.lock held: the mode to set instead of want under Refresh Rate Lock; 1 when it differs.
 * conns are a legacy mode set's connectors; NULL for an atomic game's, whose connector is the one
 * listing want. The connectors are read without a probe: the game has just read them. The answer
 * for the last mode is kept, so a game that sets its mode on every frame pays a comparison. */
static int locked_mode_locked(int fd, const uint32_t* conns, int count, const drmModeModeInfo* want,
                              drmModeModeInfo* out) {
    const int rate = lock_rate_locked();
    drmModeResPtr res = NULL;
    const uint32_t* ids = conns;
    int n = count, i, found = 0;
    if (rate == 0 || want == NULL || (int)want->vrefresh == rate) return 0;
    if (s_lockmode.valid && memcmp(&s_lockmode.in, want, sizeof(*want)) == 0) {
        if (s_lockmode.changed) *out = s_lockmode.out;
        return s_lockmode.changed;
    }
    if (tp_real.drmModeGetConnectorCurrent == NULL) return 0;
    if (ids == NULL) {
        if (tp_real.drmModeGetResources == NULL || (res = tp_real.drmModeGetResources(fd)) == NULL) return 0;
        ids = res->connectors;
        n = res->count_connectors;
    }
    for (i = 0; i < n && ids != NULL && !found; i++) {
        drmModeConnectorPtr c;
        /* THIMSY_OUTPUT's alone: the other output may list the same mode, and another rate for it. */
        if (conns == NULL && s_out.active && ids[i] != s_out.id) continue;
        c = tp_real.drmModeGetConnectorCurrent(fd, ids[i]);
        if (c == NULL) continue;
        if (c->connection != DRM_MODE_DISCONNECTED && (conns != NULL || lists_mode(c, want)))
            found = pick_locked_mode(c, want, rate, out);
        drmModeFreeConnector(c);
    }
    if (res != NULL) drmModeFreeResources(res);
    s_lockmode.valid = 1;
    s_lockmode.in = *want;
    s_lockmode.changed = found;
    if (found) {
        s_lockmode.out = *out;
        tp_log("Refresh Rate Lock: %ux%u at %u Hz instead of %u Hz", (unsigned)out->hdisplay, (unsigned)out->vdisplay,
               (unsigned)out->vrefresh, (unsigned)want->vrefresh);
    } else {
        tp_log("Refresh Rate Lock: no %ux%u mode at %d Hz; the game's %u Hz stays", (unsigned)want->hdisplay,
               (unsigned)want->vdisplay, rate, (unsigned)want->vrefresh);
    }
    return found;
}

/* The kernel refused the locked mode and took the game's own: that mode is not changed again. */
static void lock_refused_locked(const drmModeModeInfo* want) {
    tp_log("the locked mode was refused; the game's own mode stays");
    s_lockmode.valid = 1;
    s_lockmode.in = *want;
    s_lockmode.changed = 0;
}

/* An atomic game's MODE_ID: the hook's blob with the locked mode in place of the game's, kept while
 * the game goes on naming its blob (a later commit that repeats the game's MODE_ID without
 * ALLOW_MODESET must carry the same mode, or the kernel refuses it as a mode change). */
static struct {
    int fd;
    uint64_t game_blob;
    drmModeModeInfo game_mode;
    uint32_t our_blob; /* 0: the game's mode stays */
} s_modemap = {.fd = -1};

static void modemap_forget_locked(void) {
    if (s_modemap.our_blob != 0 && s_modemap.fd >= 0) drmModeDestroyPropertyBlob(s_modemap.fd, s_modemap.our_blob);
    memset(&s_modemap, 0, sizeof(s_modemap));
    s_modemap.fd = -1;
}

/* With tp_g.lock held: the blob to commit in place of the game's MODE_ID blob, or 0 to leave it.
 * A blob is read only in a commit that may change the mode. */
static uint32_t mode_blob_for_locked(int fd, uint64_t game_blob, int modeset) {
    drmModePropertyBlobPtr b;
    drmModeModeInfo want, out;
    uint32_t id = 0;
    if (game_blob == 0 || lock_rate_locked() == 0) return 0;
    if (!modeset) return s_modemap.fd == fd && s_modemap.game_blob == game_blob ? s_modemap.our_blob : 0;
    b = tp_real.drmModeGetPropertyBlob(fd, (uint32_t)game_blob);
    if (b == NULL) return 0;
    if (b->length != sizeof(want)) {
        drmModeFreePropertyBlob(b);
        return 0;
    }
    memcpy(&want, b->data, sizeof(want));
    drmModeFreePropertyBlob(b);
    /* The same blob with the same mode (an id the kernel handed out again would differ): reused. */
    if (s_modemap.fd == fd && s_modemap.game_blob == game_blob && memcmp(&s_modemap.game_mode, &want, sizeof(want)) == 0)
        return s_modemap.our_blob;
    modemap_forget_locked();
    if (locked_mode_locked(fd, NULL, 0, &want, &out) && tp_real_create_blob(fd, &out, sizeof(out), &id) != 0) id = 0;
    s_modemap.fd = fd;
    s_modemap.game_blob = game_blob;
    s_modemap.game_mode = want;
    s_modemap.our_blob = id;
    return id;
}

/* ---- An atomic game's commit ---- */

typedef struct {
    drmModeAtomicReqPtr req; /* the game's request with the extras, or NULL for none */
    colour_plan colour;
    int has_colour;
    uint32_t crtc;           /* where the colour goes */
    int has_mode;            /* the locked MODE_ID is in it */
} atomic_extras;

/* With tp_g.lock held: a request carrying the game's commit plus the colour (at the first mode set
 * on its CRTC) and the locked MODE_ID. The colour goes in first and the game's own items after, so
 * a CTM or GAMMA_LUT the game sets itself wins (libdrm keeps the value added last for a pair); the
 * locked MODE_ID goes in last. The game's request is never changed: its copy is merged. */
static void atomic_extras_make_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags, uint32_t mode_crtc,
                                      uint32_t mode_prop, uint64_t mode_blob, atomic_extras* x) {
    const int modeset = (flags & DRM_MODE_ATOMIC_ALLOW_MODESET) != 0;
    const uint32_t crtc = mode_crtc != 0 ? mode_crtc : tp_g.crtc_id;
    uint32_t ours = 0;
    drmModeAtomicReqPtr copy;
    memset(x, 0, sizeof(*x));
    if (modeset && crtc != 0 && !(s_colour.fd == fd && s_colour.crtc == crtc)) {
        s_colour.fd = fd; /* tried once per CRTC, whatever comes of it */
        s_colour.crtc = crtc;
        s_colour.hash = 0;
        x->has_colour = colour_plan_make_locked(fd, crtc, &x->colour);
        if (x->colour.table_same) x->colour.set_gamma = 0; /* as colour_plan_put */
        x->crtc = crtc;
    }
    if (mode_prop != 0 && mode_crtc != 0) ours = mode_blob_for_locked(fd, mode_blob, modeset);
    if (!x->has_colour && ours == 0) return;
    x->req = drmModeAtomicAlloc();
    copy = drmModeAtomicDuplicate(req);
    if (x->req == NULL || copy == NULL || (x->has_colour && colour_plan_add(x->req, crtc, &x->colour) != 0) ||
        drmModeAtomicMerge(x->req, copy) != 0 ||
        (ours != 0 && tp_real.drmModeAtomicAddProperty(x->req, mode_crtc, mode_prop, ours) < 0)) {
        if (x->req != NULL) tp_real.drmModeAtomicFree(x->req);
        x->req = NULL;
    }
    if (copy != NULL) tp_real.drmModeAtomicFree(copy);
    x->has_mode = x->req != NULL && ours != 0;
    if (x->req == NULL && x->has_colour) { /* no memory: the colour waits for the file's next change */
        colour_plan_release(fd, &x->colour);
        x->has_colour = 0;
    }
    /* No memory at the mode set: the CRTC gets the game's mode, so its next commits must not name the
     * locked one. */
    if (x->req == NULL && ours != 0 && modeset) modemap_forget_locked();
}

/* After the commit: committed says whether x->req went through; game_ok whether, x->req refused,
 * the game's own request then went through. The locked mode counts as refused only at a modeset
 * (ALLOW_MODESET) whose fallback to the game's own request was taken. A refused commit without
 * ALLOW_MODESET (EBUSY on a NONBLOCK flip, EINTR, a bad item of the game's own) keeps the swap: the
 * CRTC still runs the locked mode, and the game's next commit must name it again. */
static void atomic_extras_done_locked(int fd, atomic_extras* x, int committed, int modeset, int game_ok) {
    if (x->req != NULL) tp_real.drmModeAtomicFree(x->req);
    x->req = NULL;
    if (x->has_colour) {
        if (committed) s_colour.hash = x->colour.hash;
        else if (!game_ok) s_colour.crtc = 0; /* no mode set happened: the next one is still the first */
        colour_plan_release(fd, &x->colour);
    }
    if (x->has_mode && !committed && modeset && game_ok) { /* the game's own mode from now on */
        lock_refused_locked(&s_modemap.game_mode);
        if (s_modemap.our_blob != 0) drmModeDestroyPropertyBlob(fd, s_modemap.our_blob);
        s_modemap.our_blob = 0;
    }
}

/* The game tore its device down (tp_g.lock held, the fd still open): the hook's blobs go, and the
 * next mode set is a first one again. */
void tp_display_forget_locked(void) {
    modemap_forget_locked();
    tp_colour_bfi_forget_locked();
    s_colour.fd = -1;
    s_colour.crtc = 0;
    s_colour.hash = 0;
    s_stack.colour_hash = 0;
    s_stack.retry_fb = 0; /* its fd may close next */
    s_lockmode.valid = 0;
}

/* Keep Running's re-target lit the screen on the game's new lease (retarget.c): Nano had the CRTC
 * meanwhile, so the colour is given again as after a mode set. */
void tp_display_lit_locked(int fd, uint32_t crtc) { colour_after_setcrtc_locked(fd, crtc); }

int tp_display_moved_locked(int fd, uint32_t conn) {
    drmModeConnectorPtr c;
    char name[48];
    s_moved_output[0] = '\0';
    if (conn == 0) return 1;
    if (s_stack.want) return 0;
    s_out.active = 0; /* the connector it kept is not in this lease, which lists one */
    c = tp_real.drmModeGetConnectorCurrent != NULL ? tp_real.drmModeGetConnectorCurrent(fd, conn) : NULL;
    if (c == NULL) return 1;
    connector_name(c, name, sizeof(name));
    switch (c->connector_type) {
        case DRM_MODE_CONNECTOR_DSI:
        case DRM_MODE_CONNECTOR_eDP:
        case DRM_MODE_CONNECTOR_LVDS:
        case DRM_MODE_CONNECTOR_DPI: snprintf(s_moved_output, sizeof(s_moved_output), "panel"); break;
        default:
            if (strlen(name) < sizeof(s_moved_output)) memcpy(s_moved_output, name, strlen(name) + 1);
            break;
    }
    drmModeFreeConnector(c);
    return 1;
}

/* ---- The flips -------------------------------------------------------------------------------- */

/* Whether the last shade_for shaded, and whether it turned: a refused buffer is then put down to the
 * part that made it (frame_refused_locked). */
static int s_frame_shaded, s_frame_turned;

/* With tp_g.lock held: the scanout buffer to show instead of fb_id, or 0 to pass through. The
 * shader's buffer, then, for a game the hook turns (ORIENT D4c), that buffer or the game's own
 * turned into the turn's. */
static uint32_t shade_for(int fd, uint32_t fb_id) {
    uint32_t out = 0, turned;
    s_frame_shaded = s_frame_turned = 0;
    /* A stacked game's frame shows on two CRTCs at two offsets: no shader buffer (CU-DUAL-PANEL-9). */
    if (s_stack.active) return 0;
    if ((tp_shade_on_fast() || tp_g.shade.resources_live) && tp_shade_refresh_locked() &&
        tp_shade_flip_action(&tp_g.shade, &tp_g.settings, tp_g.dpy != EGL_NO_DISPLAY || tp_g.own_gl, 1) == TP_DO_SHADE)
        out = tp_shade_s1_locked(fd, fb_id, 1);
    s_frame_shaded = out != 0;
    if (!tp_turn_active()) {
        /* Black Frame Insertion shows its held frames from a copy (tp_bfi_copy_frame_locked): the
         * game reuses its own buffer as soon as its event comes, which may be while BFI shows it. */
        if (out != 0 || !tp_g.bfi_copy) return out;
        turned = tp_bfi_copy_frame_locked(fd, fb_id);
        s_frame_turned = turned != 0;
        return turned;
    }
    turned = tp_turn_frame_locked(fd, out ? out : fb_id);
    if (turned == 0) return out; /* the copy failed (logged): the shaded frame, or the game's, unturned */
    s_frame_turned = 1;
    return turned;
}

/* The kernel refused a buffer shade_for made; the game's own call went through instead. */
static void frame_refused_locked(const char* what) {
    if (s_frame_shaded) tp_shade_demote(&tp_g.shade, TP_PATH_S2, what);
    if (s_frame_turned) tp_turn_refused_locked(what);
}

/* With tp_g.lock held: a legacy game frame's flip from the hold on, the part BFI's held frames go
 * through too (bfi_kms.c), so the global shader, the turned copy, the menu and the lower panel see
 * every frame that is shown and no frame that is dropped. The game's own call when the shaded one is
 * refused. Returns the flip's result. */
int tp_flip_game_frame_locked(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data) {
    uint32_t out_fb;
    int r;
    out_fb = shade_for(fd, fb_id);
    if (tp_menu_live()) {
        int handled = 0;
        tp_menu_quad_ring_locked(out_fb); /* path (c): into the hook's own buffer, not shaded or turned */
        tp_menu_page_flip_locked(fd, crtc_id, out_fb ? out_fb : fb_id, flags, user_data, &handled);
        if (handled) { /* turned into an atomic commit carrying the menu (2A.4 a) */
            tp_g.last_shown_fb = out_fb ? out_fb : fb_id;
            stack_flip_below_locked(fd, crtc_id, tp_g.last_shown_fb, flags);
            tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
            return 0;
        }
        flags = tp_menu_flip_flags(flags); /* no ASYNC while the menu is up */
    }
    if (out_fb != 0) {
        r = tp_real.drmModePageFlip(fd, crtc_id, out_fb, flags, user_data);
        /* EBUSY says the last flip is still pending, nothing about the buffer: it is the game's answer,
         * as its own frame would have got it. Tried again just after that flip landed, the game's frame
         * would show unshaded and the shader would be given up for it. */
        if (r != 0 && r != -EBUSY) {
            /* The game's own call, unchanged: it never sees an error it would not have got. */
            r = tp_real.drmModePageFlip(fd, crtc_id, fb_id, flags, user_data);
            if (r == 0) frame_refused_locked("the shaded page flip was refused");
            out_fb = 0;
        }
    } else {
        r = tp_real.drmModePageFlip(fd, crtc_id, fb_id, flags, user_data);
    }
    if (r == 0) {
        tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
        tp_g.last_shown_fb = out_fb ? out_fb : fb_id;
        stack_flip_below_locked(fd, crtc_id, tp_g.last_shown_fb, flags);
    }
    if (tp_menu_live() && tp_menu_on_crtc_locked(crtc_id)) tp_menu_game_commit_locked(r == 0);
    return r;
}

static int test_commit(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data, uint32_t mode_crtc,
                       uint32_t mode_prop, uint64_t mode_blob);

/* A commit of a program whose turn the hook owns (turn_kms.c), tp_g.lock held: req, the program's request
 * or the one made of its legacy call, is rewritten for the panel, and then goes the way of every other
 * game's. When a plane refuses a frame it took in a test, the same request goes once more by the copy.
 * *held: Black Frame Insertion shows the frame later. */
/* What the frame's plane leaves out of a request that Black Frame Insertion may hold (defined below). */
static void scan_held_locked(int fd, drmModeAtomicReqPtr req, uint32_t plane, tp_atomic_scan* sc);

static int turned_commit_locked(int fd, drmModeAtomicReqPtr req, const tp_turn_req* v, uint32_t flags, void* user_data,
                                int* held) {
    const int test = (flags & DRM_MODE_ATOMIC_TEST_ONLY) != 0;
    const int modeset = (flags & DRM_MODE_ATOMIC_ALLOW_MODESET) != 0;
    tp_turn_made m;
    int r, first = 1;
    *held = 0;
    do {
        r = tp_turn_begin_locked(fd, req, v, flags, first, &m);
        first = 0;
        if (r != 0) continue;
        if (test) {
            r = test_commit(fd, m.req, flags, user_data, v->mode_crtc, v->mode_prop, v->mode_blob);
            continue;
        }
        if (m.sc.game_crtc != 0) tp_g.crtc_id = m.sc.game_crtc;
        if (m.sc.game_fb != 0) {
            scan_held_locked(fd, req, v->plane, &m.sc);
            tp_g.last_game_fb = m.sc.game_fb;
            if (!tp_g.attached) tp_menu_attach_locked();
            if (!modeset && tp_bfi_on_fast() && tp_bfi_hold_atomic_locked(fd, m.req, flags, user_data, &m.sc)) {
                *held = 1;
                continue;
            }
        }
        r = tp_commit_game_req_locked(fd, m.req, flags, user_data, &m.sc);
        if (r == 0 && (m.sc.game_fb != 0 || modeset) && tp_bfi_on_fast()) tp_bfi_passed_locked(modeset);
    } while (tp_turn_end_locked(&m, r, test));
    return r;
}

/* The same for a legacy mode set, with the panel's real mode. */
int tp_turned_set_crtc_locked(int fd, uint32_t crtc, uint32_t fb_id, uint32_t x, uint32_t y, const uint32_t* conns,
                              int count, const drmModeModeInfo* mode, int whole) {
    tp_turn_req v;
    int r, held;
    drmModeAtomicReqPtr req = tp_turn_set_request_locked(fd, crtc, fb_id, x, y, conns, count, mode, whole, &v);
    if (req == NULL) return -EINVAL;
    r = turned_commit_locked(fd, req, &v, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL, &held);
    tp_real.drmModeAtomicFree(req);
    if (r == 0 && mode->vrefresh > 0) {
        tp_g.shade.frame_period_ns = 1000000000LL / mode->vrefresh;
        tp_g.menu.frame_period_ns = tp_g.shade.frame_period_ns;
    }
    return r;
}

/* And for a legacy flip: the same event with the same user_data. */
static int turned_page_flip_locked(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data) {
    tp_turn_req v;
    int r, held;
    drmModeAtomicReqPtr req = drmModeAtomicAlloc();
    if (req == NULL) return -ENOMEM;
    tp_turn_flip_request_locked(fd, crtc_id, fb_id, &v);
    r = turned_commit_locked(fd, req, &v, DRM_MODE_ATOMIC_NONBLOCK | (flags & DRM_MODE_PAGE_FLIP_EVENT), user_data, &held);
    tp_real.drmModeAtomicFree(req);
    return r;
}

static int page_flip_once(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data) {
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
    if (tp_turn_any()) {
        tp_turn_select_locked(fd);
        if (tp_turn_owns_locked(fd)) {
            r = turned_page_flip_locked(fd, crtc_id, fb_id, flags, user_data);
            pthread_mutex_unlock(&tp_g.lock);
            return r;
        }
    }
    if (!tp_g.attached) tp_menu_attach_locked();
    /* Black Frame Insertion holds the frame for its next content refresh (one atomic load when off). */
    if (tp_bfi_on_fast() && tp_bfi_hold_page_flip_locked(fd, crtc_id, fb_id, flags, user_data)) {
        pthread_mutex_unlock(&tp_g.lock);
        return 0;
    }
    r = tp_flip_game_frame_locked(fd, crtc_id, fb_id, flags, user_data);
    if (r == 0 && tp_bfi_on_fast()) tp_bfi_passed_locked(0);
    pthread_mutex_unlock(&tp_g.lock);
    return r;
}

/* The real mode set with mode; when that is Refresh Rate Lock's mode and the kernel refuses it, the
 * game's own call (game_mode), so the game never sees an error it would not have got. */
static int setcrtc_real(int fd, uint32_t crtc_id, uint32_t fb, uint32_t x, uint32_t y, uint32_t* connectors, int count,
                        drmModeModeInfoPtr mode, drmModeModeInfoPtr game_mode) {
    int r = tp_real.drmModeSetCrtc(fd, crtc_id, fb, x, y, connectors, count, mode);
    if (r != 0 && mode != game_mode) {
        r = tp_real.drmModeSetCrtc(fd, crtc_id, fb, x, y, connectors, count, game_mode);
        if (r == 0) {
            lock_refused_locked(game_mode);
            /* The hook took the locked mode as the game's before the call: the game's own again,
             * with its frame period for the menu and the shader. */
            if (tp_g.have_setcrtc && memcmp(&tp_g.setcrtc_mode, mode, sizeof(*mode)) == 0) {
                tp_g.setcrtc_mode = *game_mode;
                if (game_mode->vrefresh > 0) {
                    tp_g.shade.frame_period_ns = 1000000000LL / game_mode->vrefresh;
                    tp_g.menu.frame_period_ns = tp_g.shade.frame_period_ns;
                }
            }
        }
    }
    return r;
}

/* The game's last mode set, as the hook keeps it for a re-shade, path (d) and a re-target. */
typedef struct {
    int have, conn_count;
    uint32_t conn[8];
    drmModeModeInfo mode;
    int64_t shade_period_ns, menu_period_ns;
} kept_setcrtc;

/* With tp_g.lock held, both. */
static void keep_setcrtc(kept_setcrtc* k) {
    k->have = tp_g.have_setcrtc;
    k->conn_count = tp_g.setcrtc_conn_count;
    memcpy(k->conn, tp_g.setcrtc_conn, sizeof(k->conn));
    k->mode = tp_g.setcrtc_mode;
    k->shade_period_ns = tp_g.shade.frame_period_ns;
    k->menu_period_ns = tp_g.menu.frame_period_ns;
}

static void put_back_setcrtc(const kept_setcrtc* k) {
    tp_g.have_setcrtc = k->have;
    tp_g.setcrtc_conn_count = k->conn_count;
    memcpy(tp_g.setcrtc_conn, k->conn, sizeof(k->conn));
    tp_g.setcrtc_mode = k->mode;
    tp_g.shade.frame_period_ns = k->shade_period_ns;
    tp_g.menu.frame_period_ns = k->menu_period_ns;
}

/* With tp_g.lock held: the game takes its picture off or puts back what it found, under the launcher's own
 * picture, which stays (tp_menu_keeps_crtc_locked). The call is not made; what the hook knew of the game's
 * frames ends as it does with one that is, and its descriptor's close takes the frames themselves away. */
static void game_leaves_locked(int fd) {
    if (tp_turn_any()) {
        tp_turn_select_locked(fd);
        if (tp_turn_owns_locked(fd)) tp_turn_plain_locked();
    }
    tp_g.last_game_fb = tp_g.last_shown_fb = 0;
    if (tp_bfi_on_fast()) tp_bfi_passed_locked(1);
}

static int set_crtc_once(int fd, uint32_t crtc_id, uint32_t buffer_id, uint32_t x, uint32_t y, uint32_t* connectors,
                         int count, drmModeModeInfoPtr mode) {
    uint32_t out_fb = 0;
    int r, live, modeset, mode_changed;
    drmModeModeInfoPtr game_mode = mode;
    drmModeModeInfo locked, real_mode;
    kept_setcrtc before = {0};
    tp_real_resolve();
    if (tp_real.drmModeSetCrtc == NULL) return -ENOSYS;
    if (tp_g.forked) return tp_real.drmModeSetCrtc(fd, crtc_id, buffer_id, x, y, connectors, count, mode);
    /* A turned game names a mode from its landscape view: the kernel, and everything below, get the
     * real one (ORIENT D4c). */
    if (mode != NULL && view_turned(fd)) {
        real_mode = *mode;
        turn_mode(&real_mode);
        mode = game_mode = &real_mode;
    }
    tp_hook_start();
    if (buffer_id != 0) tp_menu_gate_wait(); /* a game that shows its frames by set-CRTC */
    pthread_mutex_lock(&tp_g.lock);
    tp_g.drm_fd = fd;
    if (tp_g.mk.keep && tp_menu_foreign_fb_locked(buffer_id) && tp_menu_keeps_crtc_locked(crtc_id)) {
        game_leaves_locked(fd);
        pthread_mutex_unlock(&tp_g.lock);
        return 0;
    }
    if (buffer_id != 0 || tp_g.crtc_id == 0) tp_g.crtc_id = crtc_id; /* another CRTC turned off is not the game's */
    if (tp_turn_any()) {
        tp_turn_select_locked(fd);
        if (tp_turn_owns_locked(fd)) {
            if (!tp_turn_restores_locked(fd, buffer_id, mode)) {
                r = tp_turned_set_crtc_locked(fd, crtc_id, buffer_id, x, y, connectors, count, mode, 0);
                pthread_mutex_unlock(&tp_g.lock);
                return r;
            }
            tp_turn_plain_locked(); /* Nano's picture put back, or the CRTC turned off: as it is */
        }
    }
    /* Dual-Stack Display (CU-DUAL-PANEL-9): the stacked mode is the top panel's own on this CRTC;
     * the lower panel gets the rest of the frame after the call. Everything below (the menu, the
     * rescue, Refresh Rate Lock) sees the top panel's mode. */
    if (is_stacked_mode(mode) && s_stack.want) {
        real_mode = s_stack.top_mode;
        mode = game_mode = &real_mode;
        if (!s_stack.active) tp_log("Dual-Stack Display: on, CRTC %u on top", (unsigned)crtc_id);
        s_stack.active = 1;
        s_stack.top_crtc = crtc_id;
        s_stack.below_crtc = s_stack.crtcs[0] == crtc_id ? s_stack.crtcs[1] : s_stack.crtcs[0];
    }
    /* Refresh Rate Lock (S-25b): the connector's mode of the same size at the locked rate. From here
     * on the hook sees that mode as the game's, so the menu's mode comparison and the re-shade's
     * repeated mode set use what is on screen. With the lock off this is one test of a value read
     * once per launch. */
    if (buffer_id != 0 && mode != NULL && connectors != NULL && count > 0 &&
        locked_mode_locked(fd, connectors, count, mode, &locked))
        mode = &locked;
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
    if (mode_changed) keep_setcrtc(&before);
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
        if (live && !modeset) tp_menu_quad_ring_locked(out_fb); /* path (c), as at a flip */
    }
    if (out_fb != 0) {
        r = setcrtc_real(fd, crtc_id, out_fb, x, y, connectors, count, mode, game_mode);
        if (r != 0) {
            r = setcrtc_real(fd, crtc_id, buffer_id, x, y, connectors, count, mode, game_mode);
            if (r == 0) frame_refused_locked("the shaded mode set was refused");
            out_fb = 0;
        }
    } else {
        r = setcrtc_real(fd, crtc_id, buffer_id, x, y, connectors, count, mode, game_mode);
    }
    if (r == 0 && s_stack.active && crtc_id == s_stack.top_crtc) {
        const int was_lit = s_stack.below_lit;
        stack_set_below_locked(fd, buffer_id != 0 ? (out_fb ? out_fb : buffer_id) : 0, x, y);
        /* The lower panel's colour, when it lights: the top's is set below, once per CRTC. */
        if (!was_lit && s_stack.below_lit) colour_stack_below_locked(fd);
    }
    if (r == 0 && buffer_id != 0) {
        tp_g.show_plane = tp_g.show_fb_prop = tp_g.show_crtc_prop = 0; /* on the primary, by legacy calls */
        tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
        tp_g.last_shown_fb = out_fb ? out_fb : buffer_id;
        /* The colour (D-3): given at the first mode set on this CRTC; a comparison after that. */
        if (mode != NULL) colour_after_setcrtc_locked(fd, crtc_id);
    }
    /* Refused: the screen still runs the mode before, which is the one to set again later. */
    if (r != 0 && mode_changed) put_back_setcrtc(&before);
    /* Turned off by the game: no frame of its is on screen, so none is shaded again or put back. */
    if (r == 0 && buffer_id == 0 && crtc_id == tp_g.crtc_id) tp_g.last_game_fb = tp_g.last_shown_fb = 0;
    if (r == 0 && mode_changed) {
        tp_retarget_note_listed_locked(fd, &tp_g.setcrtc_mode); /* the one on screen: the lock's or the game's */
        tp_shade_mode_changed_locked();
        tp_menu_mode_changed_locked();
    }
    /* A frame shown by set-CRTC is not held: BFI's cadence counts it as shown content. The game's CRTC
     * turned off takes no commit: BFI waits for the next frame, as after a new mode. */
    if (r == 0 && tp_bfi_on_fast() && (buffer_id != 0 || crtc_id == tp_g.crtc_id))
        tp_bfi_passed_locked(buffer_id == 0 || mode_changed);
    if (live) {
        if (modeset && r == 0)
            tp_menu_after_modeset_locked();
        else if (tp_menu_on_crtc_locked(crtc_id))
            tp_menu_game_commit_locked(r == 0);
    }
    pthread_mutex_unlock(&tp_g.lock);
    return r;
}

/* ---- Atomic games ----------------------------------------------------------------------------- */

/* What a property id is, found once per id from its name (tp_g.lock held). Every id is cached,
 * the ones the hook does not care about as PROP_OTHER, so a game that sets many properties does
 * no drmModeGetProperty ioctl per call; once the table is full the oldest entry is replaced. */
enum {
    PROP_UNKNOWN = 0,
    PROP_FB_ID,
    PROP_ROTATION,
    PROP_OTHER,
    PROP_MODE_ID,
    PROP_CRTC_ID,
    PROP_FENCE, /* a plane's IN_FENCE_FD: Black Frame Insertion never holds such a commit */
    PROP_OUT_FENCE, /* a CRTC's OUT_FENCE_PTR: nor one with this */
    PROP_ACTIVE, /* a CRTC's */
    PROP_BLOB,  /* any other property that names a blob (CTM, GAMMA_LUT): nor one that sets it */
    PROP_RECT0  /* + 0..7: SRC_X ... CRTC_H */
};

/* The game's plane's rectangle (SHADE-CHAIN, slang-global-shaders.md 7.2), in shade_pass.c's order. */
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
    if (p == NULL) return PROP_OTHER; /* nothing the hook acts on now; asked again, not kept as an answer */
    {
        if (strcmp(p->name, "FB_ID") == 0) kind = PROP_FB_ID;
        else if (strcmp(p->name, "CRTC_ID") == 0) kind = PROP_CRTC_ID;
        else if (strcmp(p->name, "rotation") == 0) kind = PROP_ROTATION;
        else if (strcmp(p->name, "MODE_ID") == 0) kind = PROP_MODE_ID;
        else if (strcmp(p->name, "IN_FENCE_FD") == 0) kind = PROP_FENCE;
        else if (strcmp(p->name, "OUT_FENCE_PTR") == 0) kind = PROP_OUT_FENCE;
        else if (strcmp(p->name, "ACTIVE") == 0) kind = PROP_ACTIVE;
        else {
            int k;
            for (k = 0; k < 8; k++)
                if (strcmp(p->name, kRectProps[k]) == 0) kind = PROP_RECT0 + k;
            if (kind == PROP_OTHER && (p->flags & DRM_MODE_PROP_BLOB) && !(p->flags & DRM_MODE_PROP_IMMUTABLE))
                kind = PROP_BLOB;
        }
        drmModeFreeProperty(p);
    }
    if (free_slot < 0) free_slot = (int)(s_prop_next++ % TP_PROP_CACHE);
    s_props[free_slot].id = prop_id;
    s_props[free_slot].kind = kind;
    return kind;
}

/* A plane's type (DRM_PLANE_TYPE_*), found once per plane; -1 for an object that is no plane. */
static struct {
    uint32_t id;
    int type;
} s_planes[16];

static int plane_type(int fd, uint32_t plane_id) {
    int i, free_slot = -1, type = -1;
    drmModeObjectPropertiesPtr props;
    for (i = 0; i < 16; i++) {
        if (s_planes[i].id == plane_id) return s_planes[i].type;
        if (s_planes[i].id == 0 && free_slot < 0) free_slot = i;
    }
    props = drmModeObjectGetProperties(fd, plane_id, DRM_MODE_OBJECT_PLANE);
    if (props == NULL) return -1;
    for (i = 0; i < (int)props->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(fd, props->props[i]);
        if (p == NULL) continue;
        if (strcmp(p->name, "type") == 0) type = (int)props->prop_values[i];
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    if (free_slot >= 0) {
        s_planes[free_slot].id = plane_id;
        s_planes[free_slot].type = type;
    }
    return type;
}

/* A plane that can carry the game's frame: any but a cursor. */
static int plane_can_show(int fd, uint32_t plane_id) {
    const int type = plane_type(fd, plane_id);
    return type == DRM_PLANE_TYPE_PRIMARY || type == DRM_PLANE_TYPE_OVERLAY;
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

/* The last request with an item that found no room in tp_g.req_props (three requests filled at once,
 * say): what it holds is not all known, a fence perhaps, so Black Frame Insertion does not hold it.
 * tp_g.lock guards it. */
static drmModeAtomicReqPtr s_req_cut;

TP_EXPORT int drmModeAtomicAddProperty(drmModeAtomicReqPtr req, uint32_t object_id, uint32_t property_id,
                                       uint64_t value) {
    const uint64_t asked = value;
    int r;
    tp_real_resolve();
    if (tp_real.drmModeAtomicAddProperty == NULL) return -ENOSYS;
    if (tp_retarget_active() && !tp_g.forked) {
        /* Keep Running: the game's framebuffer and mode ids name their copies on the new lease. */
        int kind;
        pthread_mutex_lock(&tp_g.lock);
        kind = prop_kind(tp_g.drm_fd, property_id);
        pthread_mutex_unlock(&tp_g.lock);
        if (kind == PROP_FB_ID) value = tp_retarget_fb((uint32_t)value);
        else if (kind == PROP_MODE_ID) value = tp_retarget_blob(value);
    }
    r = tp_real.drmModeAtomicAddProperty(req, object_id, property_id, value);
    if (r < 0 || tp_g.forked) return r;
    pthread_mutex_lock(&tp_g.lock);
    {
        const int kind = prop_kind(tp_g.drm_fd, property_id);
        /* The rectangle of any plane but a cursor: the game's frame may be on an overlay plane (Thimsy's
         * SDL's rotating one). plane_type is cached per plane, so this is no ioctl per frame. */
        if (kind == PROP_FB_ID || kind == PROP_CRTC_ID || kind == PROP_ROTATION || kind == PROP_MODE_ID ||
            kind == PROP_FENCE || kind == PROP_OUT_FENCE || kind == PROP_ACTIVE || (kind == PROP_BLOB && value != 0) ||
            (kind >= PROP_RECT0 && plane_can_show(tp_g.drm_fd, object_id))) {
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
                tp_g.req_props[slot].asked = asked;
            } else {
                s_req_cut = req;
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
        if (s_req_cut == req) s_req_cut = NULL;
        pthread_mutex_unlock(&tp_g.lock);
    }
    if (tp_real.drmModeAtomicFree) tp_real.drmModeAtomicFree(req);
}

/* What a game's commit adds to its plane's rectangle (slang-global-shaders.md 7.2, tp_g.lock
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
        if (r == -EBUSY) return r; /* a commit still pending: the rectangle was not the reason */
    }
    return tp_real.drmModeAtomicCommit(fd, req, flags, user_data);
}

/* Commits the game's frame (tp_g.lock held): with the shader's scanout buffer in place of the game's
 * frame when *out_fb is set, and the plane's rectangle the frame needs (rect_wanted, 7.2); refused,
 * the game's own frame (with its rectangle back when the plane holds the shaded buffer's), *out_fb 0,
 * and the shader demoted only when the shaded frame was the reason. *rect_put says what the plane
 * holds after a successful commit (1 the shaded buffer's rectangle, 0 the game's own, -1 as before).
 * req is the game's request or its copy with the display extras (PLANE-DISPLAY). */
static int commit_frame_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data, uint32_t plane,
                               uint32_t fb_prop, uint32_t game_fb, uint32_t* out_fb, int* rect_put) {
    int r;
    if (*out_fb != 0) {
        /* libdrm sorts a request's items by object and property, and of two values set for the
         * same pair keeps the one added last (drmModeAtomicCommit's sort and de-duplication), so
         * a copy with the scanout buffer appended carries everything else the game set unchanged
         * (to be confirmed against the shipped libdrm in SH-1). */
        const int want = rect_wanted(*out_fb);
        drmModeAtomicReqPtr dup = drmModeAtomicDuplicate(req);
        r = -ENOMEM;
        if (dup) {
            /* A custom preset on a plane that takes a rectangle (7.2): the scanout buffer's own SRC
             * and CRTC go in the same commit; without that rectangle the buffer is not shown. After
             * a rewritten frame, one drawn at the game's size (a built-in type, the test overlay)
             * puts the game's own rectangle back. */
            int ok = tp_real.drmModeAtomicAddProperty(dup, plane, fb_prop, *out_fb) >= 0;
            if (ok && want != RECT_NONE) {
                if (tp_shade_rect_add_locked(dup, plane, want == RECT_OWN)) *rect_put = want == RECT_OUT;
                else if (want == RECT_OUT) ok = 0;
            }
            if (ok) r = tp_real.drmModeAtomicCommit(fd, dup, flags, user_data);
            tp_real.drmModeAtomicFree(dup);
        }
        if (r == -EBUSY) { /* the last commit is still pending: the game's answer, not the buffer's fault */
            *rect_put = -1;
            *out_fb = 0;
            return r;
        }
        if (r != 0 && tp_g.turn_must) return r; /* the frame itself would be sideways: turn_kms.c */
        if (r != 0) {
            /* Refused: the plane keeps what it held, so the game's frame goes out with its own
             * rectangle back when the plane holds the shaded buffer's. */
            *rect_put = -1;
            r = commit_game_locked(fd, req, flags, user_data, plane, rect_put);
            if (r == 0) frame_refused_locked("the shaded atomic commit was refused");
            *out_fb = 0;
        }
        return r;
    }
    if (game_fb != 0) return commit_game_locked(fd, req, flags, user_data, plane, rect_put);
    return tp_real.drmModeAtomicCommit(fd, req, flags, user_data);
}

/* A game's TEST_ONLY commit. Once the hook has put Refresh Rate Lock's mode on the CRTC, a test that
 * repeats the game's MODE_ID blob without ALLOW_MODESET would be a mode change to the kernel (the
 * game's rate against the locked one) and be refused, and the game would take its configuration
 * for one that does not work: such a test carries the hook's blob instead, as the real commit will.
 * Nothing else is added (no colour, no shader). With the lock off, or no locked mode on the
 * CRTC, it is one comparison under the lock. mode_crtc, mode_prop and mode_blob: the MODE_ID the request
 * sets, or zeros. */
static int test_commit(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data, uint32_t mode_crtc,
                       uint32_t mode_prop, uint64_t mode_blob) {
    uint32_t ours = 0;
    int r = 0, tried = 0;
    if (flags & DRM_MODE_ATOMIC_ALLOW_MODESET) return tp_real.drmModeAtomicCommit(fd, req, flags, user_data);
    pthread_mutex_lock(&tp_g.lock);
    if (s_modemap.our_blob != 0 && s_modemap.fd == fd && mode_crtc != 0 && mode_blob != 0 &&
        mode_blob == s_modemap.game_blob)
        ours = s_modemap.our_blob;
    if (ours != 0) {
        drmModeAtomicReqPtr dup = drmModeAtomicDuplicate(req);
        if (dup != NULL) {
            if (tp_real.drmModeAtomicAddProperty(dup, mode_crtc, mode_prop, ours) >= 0) {
                r = tp_real.drmModeAtomicCommit(fd, dup, flags, user_data);
                tried = 1;
            }
            tp_real.drmModeAtomicFree(dup);
        }
    }
    pthread_mutex_unlock(&tp_g.lock);
    if (tried) return r;
    return tp_real.drmModeAtomicCommit(fd, req, flags, user_data); /* as asked (or no memory for the copy) */
}

/* The MODE_ID a game's own request sets (tp_g.lock held). */
static void request_mode_locked(int fd, drmModeAtomicReqPtr req, uint32_t* crtc, uint32_t* prop, uint64_t* blob) {
    int i;
    *crtc = *prop = 0;
    *blob = 0;
    for (i = 0; i < TP_REQ_MAX; i++) {
        const tp_req_prop* e = &tp_g.req_props[i];
        if (e->req != req || prop_kind(fd, e->property_id) != PROP_MODE_ID) continue;
        *crtc = e->object_id;
        *prop = e->property_id;
        *blob = e->value;
    }
}

/* After a commit that went through (tp_g.lock held): the plane the game's frames are on now. */
static void note_game_plane_locked(const tp_atomic_scan* sc) {
    if (sc->plane != 0) {
        if (sc->plane != tp_g.show_plane) tp_g.show_crtc_prop = 0;
        tp_g.show_plane = sc->plane;
        if (sc->game_crtc != 0) tp_g.crtc_id = sc->game_crtc; /* the CPU menu asks for its mode first */
        tp_g.show_fb_prop = sc->fb_prop;
        if (sc->crtc_prop != 0) tp_g.show_crtc_prop = sc->crtc_prop;
    } else if (sc->plane_off) {
        tp_g.show_plane = tp_g.show_fb_prop = tp_g.show_crtc_prop = 0;
        tp_g.plane_rotation = 0;
    }
}

/* With tp_g.lock held: an atomic game's commit from the hold on, the part BFI's held frames go
 * through too (bfi_kms.c): the shader's buffer in place of the game's frame, the display extras, the
 * menu, the plane's rectangle, and what the plane holds after. sc is what the interposer read from
 * the request. Returns the commit's result. */
int tp_commit_game_req_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data,
                              const tp_atomic_scan* sc) {
    const uint32_t plane = sc->plane, fb_prop = sc->fb_prop, game_fb = sc->game_fb;
    const int modeset = (flags & DRM_MODE_ATOMIC_ALLOW_MODESET) != 0;
    uint32_t out_fb = 0;
    int r, live, menus;
    int rect_put = -1;
    atomic_extras x;
    drmModeAtomicReqPtr use;
    if (game_fb != 0) out_fb = shade_for(fd, game_fb);
    if (game_fb != 0 && tp_g.turn_must && !s_frame_turned) {
        tp_log("turn: the frame could not be turned: not shown");
        return -EINVAL;
    }
    /* The display extras (PLANE-DISPLAY): at a mode set, the colour for a CRTC that has not had it
     * and Refresh Rate Lock's MODE_ID; at any commit that repeats the game's MODE_ID, the locked
     * one again. Neither applies to most commits, which then go on as before. The plane's
     * rectangle (SHADE-CHAIN) goes into the request with the extras. */
    atomic_extras_make_locked(fd, req, flags, sc->mode_crtc, sc->mode_prop, sc->mode_blob, &x);
    use = x.req != NULL ? x.req : req;
    live = tp_menu_live();
    menus = live && tp_menu_in_request_locked(sc); /* not a second screen's commit */
    if (live && modeset) tp_menu_before_modeset_locked();
    if (menus && !modeset) {
        int handled = 0;
        /* The menu's commit carries the same rectangle as the commits below (7.2): a copy of the
         * game's request with it added. A shaded buffer whose rectangle cannot go in is not shown. */
        const int want = game_fb != 0 ? rect_wanted(out_fb) : RECT_NONE;
        drmModeAtomicReqPtr mreq = use, rdup = NULL;
        if (want != RECT_NONE && (rdup = drmModeAtomicDuplicate(use)) != NULL &&
            tp_shade_rect_add_locked(rdup, plane, want == RECT_OWN))
            mreq = rdup;
        if (want == RECT_OUT && mreq == use && !tp_g.turn_must) out_fb = 0;
        if (game_fb != 0) tp_menu_quad_ring_locked(out_fb); /* path (c), as at a legacy flip */
        if (!(want == RECT_OUT && mreq == use))
            tp_menu_atomic_locked(fd, mreq, flags, user_data, plane, fb_prop, out_fb, &handled);
        if (rdup) tp_real.drmModeAtomicFree(rdup);
        if (handled) { /* the menu plane's properties added to the game's own commit (2A.4 a) */
            tp_g.mk.game_atomic = 1;
            note_game_plane_locked(sc);
            if (game_fb != 0) {
                tp_g.last_shown_fb = out_fb ? out_fb : game_fb;
                tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
            }
            if (mreq != use) tp_g.rect_on_plane = want == RECT_OUT;
            else if (sc->req_rect == 0xffu && sc->req_rect_plane == tp_g.plane_rect_plane) tp_g.rect_on_plane = 0;
            atomic_extras_done_locked(fd, &x, 1, modeset, 0);
            return 0;
        }
    }
    {
        const uint32_t shaded = out_fb;
        r = commit_frame_locked(fd, use, flags, user_data, plane, fb_prop, game_fb, &out_fb, &rect_put);
        if (r != 0 && r != -EBUSY && use != req && modeset) {
            /* The colour or the locked mode was refused: the game's own commit, as it asked. */
            tp_log("the commit with the colour or the locked mode was refused (%d): the game's own", r);
            out_fb = shaded;
            rect_put = -1;
            r = commit_frame_locked(fd, req, flags, user_data, plane, fb_prop, game_fb, &out_fb, &rect_put);
            atomic_extras_done_locked(fd, &x, 0, modeset, r == 0);
        } else {
            /* Without ALLOW_MODESET the only extra is the repeated locked MODE_ID (the colour goes
             * only into a modeset). Refused, the game's own request is not tried: its MODE_ID is a
             * mode change against the locked mode the CRTC runs, so it could only be refused too,
             * with EINVAL in place of the game's real error. The first error is the game's. So is
             * EBUSY at a mode set (a commit still pending): neither extra was the reason. */
            atomic_extras_done_locked(fd, &x, r == 0, modeset, 0);
        }
    }
    if (r == 0) {
        tp_g.mk.game_atomic = 1; /* the atomic cap is the game's own */
        note_game_plane_locked(sc);
        if (game_fb != 0) {
            tp_shade_note_flip(&tp_g.shade, tp_now_ns(), out_fb != 0);
            tp_g.last_shown_fb = out_fb ? out_fb : game_fb;
        }
        /* What the plane holds now: what this commit added, else the game's own when its request
         * set all eight values, else as before. */
        if (rect_put >= 0) tp_g.rect_on_plane = rect_put;
        else if (sc->req_rect == 0xffu && sc->req_rect_plane == tp_g.plane_rect_plane) tp_g.rect_on_plane = 0;
        /* A new MODE_ID blob from the game (the locked one in its place or not): the mode behind
         * the plane's rectangle is read again (shade_pass.c). */
        if (modeset && sc->mode_blob != 0 && sc->mode_blob != s_mode_blob) {
            s_mode_blob = sc->mode_blob;
            tp_shade_mode_changed_locked();
            tp_menu_mode_changed_locked();
        }
    }
    if (tp_menu_live()) {
        if (modeset && r == 0)
            tp_menu_after_modeset_locked();
        else if (menus || !live)
            tp_menu_game_commit_locked(r == 0);
    }
    return r;
}

/* With tp_g.lock held: what of the program's request, beside its frame on plane, decides whether Black
 * Frame Insertion may hold it: a property blob, an item that was not recorded, and the framebuffers on
 * other planes (tp_bfi_fb_removed_locked). */
static void scan_held_locked(int fd, drmModeAtomicReqPtr req, uint32_t plane, tp_atomic_scan* sc) {
    int i;
    for (i = 0; i < TP_REQ_MAX; i++) {
        const tp_req_prop* e = &tp_g.req_props[i];
        int kind;
        if (e->req != req || e->value == 0) continue;
        kind = prop_kind(fd, e->property_id); /* cached: no ioctl */
        if (kind == PROP_BLOB) {
            sc->fence = 1;
        } else if (kind == PROP_FB_ID && e->object_id != plane) {
            if (sc->other_fbs < TP_SCAN_OTHER_FBS)
                sc->other_fb[sc->other_fbs++] = (uint32_t)e->value;
            else
                sc->fence = 1; /* more than are kept: not held, since one could go unnoticed */
        }
    }
    if (req != NULL && req == s_req_cut) sc->fence = 1; /* an item was not recorded: it may be one */
}

/* With tp_g.lock held: reads what the hook acts on from the game's request (hook.h's tp_atomic_scan).
 *
 * The plane with the game's frame is the primary when the request puts a framebuffer on it. Else it is
 * the plane that had the frames before (a flip that sends only its FB_ID), or, when none had or the
 * request takes that one off, the first plane but a cursor that is given a framebuffer: Thimsy's SDL
 * shows a turned game on an overlay plane that rotates (VOP2's Cluster0), with the primary off. A
 * framebuffer of the menu's own is never the game's. A game on the primary that only moves an overlay
 * of its own has no new frame in that request. */
static void scan_request_locked(int fd, drmModeAtomicReqPtr req, tp_atomic_scan* sc) {
    const tp_req_prop *primary = NULL, *kept = NULL, *other = NULL;
    uint32_t rect_plane;
    int i, off = 0, turned = 0;
    memset(sc, 0, sizeof(*sc));
    for (i = 0; i < TP_REQ_MAX; i++) {
        const tp_req_prop* e = &tp_g.req_props[i];
        int kind;
        if (e->req != req) continue;
        kind = prop_kind(fd, e->property_id); /* cached: no ioctl */
        if (kind == PROP_MODE_ID) { /* a CRTC's */
            sc->mode_crtc = e->object_id;
            sc->mode_prop = e->property_id;
            sc->mode_blob = e->value;
        } else if (kind == PROP_FENCE || kind == PROP_OUT_FENCE) {
            sc->fence = 1;
        } else if (kind == PROP_FB_ID && e->value == 0) {
            if (e->object_id == tp_g.show_plane) off = 1;
        } else if (kind == PROP_FB_ID && plane_can_show(fd, e->object_id)) {
            const int type = plane_type(fd, e->object_id);
            if (e->object_id == tp_g.mk.primary || e->object_id == tp_g.mk.game_plane ||
                (e->object_id == tp_g.show_plane && type != DRM_PLANE_TYPE_PRIMARY))
                sc->menu_crtc = 1;
            if (type == DRM_PLANE_TYPE_PRIMARY) primary = e;
            else if (e->object_id == tp_g.show_plane) kept = e;
            else if (other == NULL && !tp_menu_is_ours_locked((uint32_t)e->value)) other = e;
        }
    }
    if (primary == NULL) primary = kept;
    if (primary == NULL && (tp_g.show_plane == 0 || off)) primary = other;
    if (primary != NULL) {
        sc->plane = primary->object_id;
        sc->fb_prop = primary->property_id;
        sc->game_fb = (uint32_t)primary->value;
    }
    sc->plane_off = off && sc->plane == 0;
    scan_held_locked(fd, req, sc->plane, sc);
    /* The rectangle, the rotation and the CRTC of that plane; of the one that has the frames (or the
     * primary, while none has) when the request brings no frame. */
    rect_plane = sc->plane != 0 ? sc->plane : tp_g.show_plane;
    for (i = 0; i < TP_REQ_MAX; i++) {
        const tp_req_prop* e = &tp_g.req_props[i];
        int kind;
        if (e->req != req) continue;
        kind = prop_kind(fd, e->property_id);
        if (kind != PROP_ROTATION && kind != PROP_CRTC_ID && kind < PROP_RECT0) continue;
        if (rect_plane != 0 ? e->object_id != rect_plane : plane_type(fd, e->object_id) != DRM_PLANE_TYPE_PRIMARY)
            continue;
        if (kind == PROP_CRTC_ID) {
            sc->crtc_prop = e->property_id;
            sc->game_crtc = (uint32_t)e->value;
        } else if (kind == PROP_ROTATION) {
            tp_g.plane_rotation = tp_plane_rotation_cw(e->value);
            turned = 1;
        } else {
            tp_shade_note_rect_locked(e->object_id, kind - PROP_RECT0, e->property_id, e->value);
            if (e->object_id != sc->req_rect_plane) {
                sc->req_rect_plane = e->object_id;
                sc->req_rect = 0;
            }
            sc->req_rect |= 1u << (kind - PROP_RECT0);
        }
    }
    /* Another plane now, with nothing said of its rotation: the last one's does not hold for it. */
    if (sc->plane != 0 && tp_g.show_plane != 0 && sc->plane != tp_g.show_plane && !turned) tp_g.plane_rotation = 0;
}

/* With tp_g.lock held: what the turn has to know of a registered program's request (turn_kms.c). The
 * program's plane is the primary it gives a framebuffer, else the plane it had, else the first but a
 * cursor that is given one. */
static void turn_scan_locked(int fd, drmModeAtomicReqPtr req, tp_turn_req* v) {
    const uint32_t had = tp_turn_prog_plane_locked();
    uint32_t other = 0;
    int i;
    memset(v, 0, sizeof(*v));
    v->fence_fd = -1;
    request_mode_locked(fd, req, &v->mode_crtc, &v->mode_prop, &v->mode_blob);
    for (i = 0; i < TP_REQ_MAX; i++) {
        const tp_req_prop* e = &tp_g.req_props[i];
        if (e->req != req || prop_kind(fd, e->property_id) != PROP_FB_ID || !plane_can_show(fd, e->object_id)) continue;
        if (e->value == 0 && e->object_id != had) continue;
        if (plane_type(fd, e->object_id) == DRM_PLANE_TYPE_PRIMARY) v->plane = e->object_id;
        else if (other == 0 || e->object_id == had) other = e->object_id;
    }
    if (v->plane == 0) v->plane = other != 0 ? other : had;
    for (i = 0; i < TP_REQ_MAX; i++) {
        const tp_req_prop* e = &tp_g.req_props[i];
        int kind;
        if (e->req != req) continue;
        kind = prop_kind(fd, e->property_id);
        if (kind == PROP_FENCE || kind == PROP_OUT_FENCE) {
            v->fence = 1;
            if (v->plane != 0 && e->object_id == v->plane) v->fence_fd = (int)(int64_t)e->value;
        }
        if (v->plane == 0 || e->object_id != v->plane) continue;
        if (kind == PROP_FB_ID) {
            v->has_fb = 1;
            v->fb = (uint32_t)e->value;
        } else if (kind == PROP_CRTC_ID) {
            v->has_crtc = 1;
            v->crtc = (uint32_t)e->value;
        } else if (kind >= PROP_RECT0) {
            v->rect_mask |= 1u << (kind - PROP_RECT0);
            v->rect[kind - PROP_RECT0] = e->value;
        }
    }
}

/* With tp_g.lock held, and only while the launcher's picture is kept: the request shows no frame of the
 * game's own. It turns the CRTC or planes off, or puts back what was there (game_leaves_locked). One that
 * waits for an event is made as asked. */
static int request_leaves_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags) {
    int i, says = 0;
    if ((flags & DRM_MODE_PAGE_FLIP_EVENT) || !tp_menu_keeps_crtc_locked(tp_g.crtc_id)) return 0;
    for (i = 0; i < TP_REQ_MAX; i++) {
        const tp_req_prop* e = &tp_g.req_props[i];
        int kind;
        if (e->req != req) continue;
        kind = prop_kind(fd, e->property_id);
        if (kind == PROP_MODE_ID || kind == PROP_ACTIVE) {
            if (!tp_menu_keeps_crtc_locked(e->object_id)) return 0; /* another screen's */
            says = 1;
        } else if (kind == PROP_FB_ID) {
            if (e->value != 0 && tp_fbtable_find(&tp_g.fbs, (uint32_t)e->value) != NULL) return 0;
            says = 1;
        }
    }
    return says;
}

static int atomic_commit_once(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data) {
    int r;
    tp_atomic_scan sc;
    const int modeset = (flags & DRM_MODE_ATOMIC_ALLOW_MODESET) != 0;
    tp_real_resolve();
    if (tp_real.drmModeAtomicCommit == NULL) return -ENOSYS;
    if (tp_g.forked) return tp_real.drmModeAtomicCommit(fd, req, flags, user_data);
    /* A test commit is the game's question about its own buffers: answer it as asked, shade nothing
     * (Refresh Rate Lock's MODE_ID swap aside, test_commit). */
    if (flags & DRM_MODE_ATOMIC_TEST_ONLY) {
        uint32_t mode_crtc, mode_prop;
        uint64_t mode_blob;
        pthread_mutex_lock(&tp_g.lock);
        if (tp_turn_any() && tp_turn_owns_locked(fd)) {
            tp_turn_req v;
            int held;
            tp_g.drm_fd = fd;
            turn_scan_locked(fd, req, &v);
            r = turned_commit_locked(fd, req, &v, flags, user_data, &held);
            pthread_mutex_unlock(&tp_g.lock);
            return r;
        }
        request_mode_locked(fd, req, &mode_crtc, &mode_prop, &mode_blob);
        pthread_mutex_unlock(&tp_g.lock);
        return test_commit(fd, req, flags, user_data, mode_crtc, mode_prop, mode_blob);
    }
    tp_hook_start();
    tp_menu_gate_wait(); /* the pause gate, for an atomic game's next commit (2A.5) */
    pthread_mutex_lock(&tp_g.lock);
    tp_g.drm_fd = fd;
    if (tp_g.mk.keep && request_leaves_locked(fd, req, flags)) {
        game_leaves_locked(fd);
        pthread_mutex_unlock(&tp_g.lock);
        return 0;
    }
    if (tp_turn_any()) {
        tp_turn_select_locked(fd);
        if (tp_turn_owns_locked(fd)) {
            tp_turn_req v;
            int held;
            turn_scan_locked(fd, req, &v);
            r = turned_commit_locked(fd, req, &v, flags, user_data, &held);
            pthread_mutex_unlock(&tp_g.lock);
            if (held && !(flags & DRM_MODE_ATOMIC_NONBLOCK)) tp_bfi_wait_after_hold(fd);
            return r;
        }
    }
    scan_request_locked(fd, req, &sc);
    if (sc.game_fb != 0) {
        tp_g.last_game_fb = sc.game_fb;
        if (!tp_g.attached) tp_menu_attach_locked();
        /* Black Frame Insertion holds the frame for its next content refresh (one atomic load when
         * off). A mode set is never held. */
        if (!modeset && tp_bfi_on_fast() && tp_bfi_hold_atomic_locked(fd, req, flags, user_data, &sc)) {
            pthread_mutex_unlock(&tp_g.lock);
            /* A blocking commit returns once its frame is on screen: the game keeps that pace. */
            if (!(flags & DRM_MODE_ATOMIC_NONBLOCK)) tp_bfi_wait_after_hold(fd);
            return 0;
        }
    }
    r = tp_commit_game_req_locked(fd, req, flags, user_data, &sc);
    if (r == 0 && (sc.game_fb != 0 || modeset) && tp_bfi_on_fast()) tp_bfi_passed_locked(modeset);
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
         * left to the flip when a buffer of the hook's own goes out there. */
        if (tp_menu_live() && tp_g.menu.path == TP_MP_C) tp_menu_quad_swap_locked(dpy, surface);
        pthread_mutex_unlock(&tp_g.lock);
    }
    return tp_real.eglSwapBuffers(dpy, surface);
}

/* Black Frame Insertion delivers the events of the flips it holds here (bfi_kms.c): while it runs,
 * and while any of its events is still queued after it stops. Otherwise the real function, after
 * two atomic loads. */
TP_EXPORT int drmHandleEvent(int fd, drmEventContextPtr evctx) {
    tp_real_resolve();
    if (tp_g.forked || (!tp_bfi_on_fast() && !tp_bfi_events_fast())) {
        if (tp_real.drmHandleEvent == NULL) {
            errno = ENOSYS;
            return -1;
        }
        return tp_real.drmHandleEvent(fd, evctx);
    }
    tp_hook_start();
    return tp_bfi_handle_event(fd, evctx);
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

/* ---- Keep Running's re-target (retarget.c): the exported flip, mode set and commit -------------------
 * Each is the call above once, with the game's ids mapped onto a new lease after a re-target; when it
 * fails as a revoked lease's call does, the hook moves the game onto its new lease (tp_retarget) and
 * makes the call once more. A call that works costs one branch. */

/* libdrm's mode calls return -errno, -1 (EPERM) included; errno itself may be another call's by now. */
static int failed_errno(int r) { return -r; }

static int page_flip_mapped(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data) {
    int r;
    if (!tp_retarget_active()) return page_flip_once(fd, crtc_id, fb_id, flags, user_data);
    r = page_flip_once(fd, tp_retarget_crtc(crtc_id), tp_retarget_fb(fb_id), flags, user_data);
    tp_retarget_called(r == 0);
    return r;
}

/* Keep Running on another screen (tp_g.moved): a mode set of the game's CRTC is that screen's, with its
 * own mode, whatever mode the game asks for; the frame is fitted into it (shade_for). */
static int set_crtc_moved(int fd, uint32_t crtc_id, uint32_t buffer_id) {
    drmModeModeInfo mode;
    uint32_t conn;
    if (buffer_id == 0) return set_crtc_once(fd, crtc_id, 0, 0, 0, NULL, 0, NULL);
    pthread_mutex_lock(&tp_g.lock);
    mode = tp_g.moved.mode;
    conn = tp_g.moved.conn;
    pthread_mutex_unlock(&tp_g.lock);
    if (view_turned(fd)) turn_mode(&mode); /* set_crtc_once takes the game's view, and turns it back */
    return set_crtc_once(fd, crtc_id, buffer_id, 0, 0, &conn, 1, &mode);
}

static int set_crtc_mapped(int fd, uint32_t crtc_id, uint32_t buffer_id, uint32_t x, uint32_t y, uint32_t* connectors,
                           int count, drmModeModeInfoPtr mode) {
    uint32_t crtc;
    int r;
    if (!tp_retarget_active()) return set_crtc_once(fd, crtc_id, buffer_id, x, y, connectors, count, mode);
    crtc = tp_retarget_crtc(crtc_id);
    if (tp_retarget_moved() && crtc == tp_g.moved.crtc)
        r = set_crtc_moved(fd, crtc, tp_retarget_fb(buffer_id));
    else
        r = set_crtc_once(fd, crtc_id, tp_retarget_fb(buffer_id), x, y, connectors, count, mode);
    tp_retarget_called(r == 0 && buffer_id != 0);
    return r;
}

/* An atomic game on another screen: its request names the planes, the CRTC and the mode of the screen it
 * was started on, which its new lease does not hold. Its frame (its plane's, else the first in the
 * request) is taken out and shown as a legacy game's is. A test is answered with yes: the game's set-up is
 * not the screen's any more. The copy waits for the game's in-fence, and its out-fence is one that is already
 * signalled (-1). */
static int commit_moved(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data) {
    const uint32_t event = flags & DRM_MODE_PAGE_FLIP_EVENT;
    uint32_t fb = 0, crtc;
    int i, r, fence = -1;
    if (flags & DRM_MODE_ATOMIC_TEST_ONLY) return 0;
    pthread_mutex_lock(&tp_g.lock);
    for (i = 0; i < TP_REQ_MAX; i++) {
        const tp_req_prop* e = &tp_g.req_props[i];
        int kind;
        if (e->req != req || e->value == 0) continue;
        kind = prop_kind(fd, e->property_id);
        if (kind == PROP_FB_ID) {
            if (fb == 0 || e->object_id == tp_g.moved.game_plane) fb = (uint32_t)e->value;
        } else if (kind == PROP_FENCE) {
            fence = (int)(int64_t)e->value;
        } else if (kind == PROP_OUT_FENCE) {
            *(int32_t*)(uintptr_t)e->value = -1;
        }
    }
    if (fb == 0 && event != 0) fb = tp_g.last_game_fb; /* no new frame, but the game waits for the event */
    crtc = tp_g.moved.crtc;
    tp_g.turn_fence = fb == 0 || tp_bfi_on_fast() ? -1 : fence;
    pthread_mutex_unlock(&tp_g.lock);
    if (fb == 0) return event != 0 ? -EINVAL : 0;
    if (fence >= 0 && tp_bfi_on_fast()) { /* it may show the frame later, with the fence closed by then */
        struct pollfd p;
        p.fd = fence;
        p.events = POLLIN;
        p.revents = 0;
        poll(&p, 1, 1000);
    }
    if (event == 0 && !(flags & DRM_MODE_ATOMIC_NONBLOCK)) {
        r = set_crtc_moved(fd, crtc, fb); /* returns with the frame on screen, as the commit would */
    } else {
        for (i = 0;; i++) { /* a blocking commit waits for the last flip instead of being refused */
            r = page_flip_once(fd, crtc, fb, event, user_data);
            if (r != -EBUSY || (flags & DRM_MODE_ATOMIC_NONBLOCK) || i == 100) break;
            usleep(1000);
        }
    }
    pthread_mutex_lock(&tp_g.lock);
    tp_g.turn_fence = -1;
    pthread_mutex_unlock(&tp_g.lock);
    return r;
}

static int atomic_commit_mapped(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data) {
    int r;
    if (!tp_retarget_active() || tp_g.forked) return atomic_commit_once(fd, req, flags, user_data);
    r = tp_retarget_moved() ? commit_moved(fd, req, flags, user_data) : atomic_commit_once(fd, req, flags, user_data);
    if (!(flags & DRM_MODE_ATOMIC_TEST_ONLY)) tp_retarget_called(r == 0);
    return r;
}

TP_EXPORT int drmModePageFlip(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data) {
    int r = page_flip_mapped(fd, crtc_id, fb_id, flags, user_data);
    if (r < 0 && !tp_g.forked && tp_retarget(fd, failed_errno(r)))
        r = page_flip_mapped(fd, crtc_id, fb_id, flags, user_data);
    return r;
}

TP_EXPORT int drmModeSetCrtc(int fd, uint32_t crtc_id, uint32_t buffer_id, uint32_t x, uint32_t y,
                             uint32_t* connectors, int count, drmModeModeInfoPtr mode) {
    int r = set_crtc_mapped(fd, crtc_id, buffer_id, x, y, connectors, count, mode);
    if (r < 0 && !tp_g.forked && tp_retarget(fd, failed_errno(r)))
        r = set_crtc_mapped(fd, crtc_id, buffer_id, x, y, connectors, count, mode);
    return r;
}

TP_EXPORT int drmModeAtomicCommit(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data) {
    tp_req_prop mine[TP_REQ_MAX];
    int n = 0, i, r;
    r = atomic_commit_mapped(fd, req, flags, user_data);
    if (r >= 0 || tp_g.forked || (flags & DRM_MODE_ATOMIC_TEST_ONLY) || req == NULL) return r;
    /* What the hook follows of the request, before the re-target's teardown forgets it. */
    pthread_mutex_lock(&tp_g.lock);
    for (i = 0; i < TP_REQ_MAX; i++)
        if (tp_g.req_props[i].req == req) mine[n++] = tp_g.req_props[i];
    pthread_mutex_unlock(&tp_g.lock);
    if (!tp_retarget(fd, failed_errno(r))) return r;
    /* Added again as the game gave it, its framebuffer and mode by the ids it holds: the interposer maps
     * those to the new lease's and follows the rest (a turned program's rectangle) as before. libdrm keeps
     * the later of two. */
    for (i = 0; i < n; i++)
        drmModeAtomicAddProperty(req, mine[i].object_id, mine[i].property_id, mine[i].asked);
    return atomic_commit_mapped(fd, req, flags, user_data);
}
