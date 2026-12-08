/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The shell's shared state (docs/linux/overlay.md 2A.2, global-shaders.md 3). Internal.
 *
 * Locking. hook.lock is overlay.md 2A.4's commit mutex: every interposed flip, set-CRTC and atomic
 * commit holds it while it decides and while the shader pass runs, and so does the hook's thread
 * for a re-shade. The hook's EGL context is current only while the lock is held, on the thread
 * holding it. hook.settings_lock guards only the settings the watch thread publishes.
 */
#ifndef THIMSY_PLANE_HOOK_H
#define THIMSY_PLANE_HOOK_H

#include <pthread.h>
#include <stdint.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "thimsy/shade_core.h"
#include "thimsy/shade_gl.h"
#include "thimsy/shade_grid.h"
#include "core/fbtable.h"
#include "core/shadestate.h"

/* ---- The real functions (real.c) -------------------------------------------------------------- */

typedef struct {
    int (*drmModePageFlip)(int, uint32_t, uint32_t, uint32_t, void*);
    int (*drmModeSetCrtc)(int, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t*, int, drmModeModeInfoPtr);
    int (*drmModeAtomicCommit)(int, drmModeAtomicReqPtr, uint32_t, void*);
    int (*drmModeAtomicAddProperty)(drmModeAtomicReqPtr, uint32_t, uint32_t, uint64_t);
    void (*drmModeAtomicFree)(drmModeAtomicReqPtr);
    int (*drmModeAddFB)(int, uint32_t, uint32_t, uint8_t, uint8_t, uint32_t, uint32_t, uint32_t*);
    int (*drmModeAddFB2)(int, uint32_t, uint32_t, uint32_t, const uint32_t[4], const uint32_t[4], const uint32_t[4],
                         uint32_t*, uint32_t);
    int (*drmModeAddFB2WithModifiers)(int, uint32_t, uint32_t, uint32_t, const uint32_t[4], const uint32_t[4],
                                      const uint32_t[4], const uint64_t[4], uint32_t*, uint32_t);
    int (*drmModeRmFB)(int, uint32_t);
    int (*drmModeCloseFB)(int, uint32_t);
    struct gbm_device* (*gbm_create_device)(int);
    void (*gbm_device_destroy)(struct gbm_device*);
    EGLBoolean (*eglSwapBuffers)(EGLDisplay, EGLSurface);
    EGLBoolean (*eglTerminate)(EGLDisplay);
    void* (*dlsym)(void*, const char*);
} tp_real_fns;

extern tp_real_fns tp_real;

/* Resolves every real function once (RTLD_NEXT, or the next definition after this library).
 * Safe to call from any interposer; idempotent. */
void tp_real_resolve(void);

/* For the dlsym interposer: this library's replacement for name, or NULL when it has none. */
void* tp_interposer_for(const char* name);

/* ---- The hook's state ------------------------------------------------------------------------- */

#define TP_RING 3
#define TP_GBM_MAX 4
#define TP_REQ_MAX 8

typedef struct {
    struct gbm_bo* bo;     /* NULL for a dumb buffer */
    uint32_t dumb_handle;  /* the dumb buffer's GEM handle, 0 for a GBM one */
    uint32_t fb_id;
    EGLImageKHR image;
    unsigned int renderbuffer, fbo; /* GLuint, in the hook's frame context */
} tp_scanout;

/* An FB_ID (or rotation) a game set in an atomic request, waiting for its commit. */
typedef struct {
    drmModeAtomicReqPtr req;
    uint32_t object_id, property_id;
    uint64_t value;
} tp_req_prop;

typedef struct {
    pthread_mutex_t lock;
    int forked; /* in a child after fork: everything passes through */

    /* What the game showed the hook. */
    EGLDisplay dpy;
    int drm_fd;
    uint32_t crtc_id;
    int have_setcrtc; /* the last SetCrtc's arguments, for a re-shade's solo commit */
    uint32_t setcrtc_conn[8];
    int setcrtc_conn_count;
    drmModeModeInfo setcrtc_mode;
    uint32_t last_game_fb; /* the game's last framebuffer on the primary */
    struct {
        int fd;
        struct gbm_device* gbm;
    } gbms[TP_GBM_MAX];
    tp_fbtable fbs;
    EGLImageKHR fb_images[TP_FB_MAX]; /* by cookie - 1 */
    unsigned int fb_textures[TP_FB_MAX];
    tp_req_prop req_props[TP_REQ_MAX];
    int panel_rotation;
    int plane_rotation;

    /* The shader. */
    tp_shade_state shade;
    pthread_mutex_t settings_lock;
    ts_store store_staged;   /* written by the watch thread under settings_lock */
    uint32_t settings_gen;   /* bumped by the watch thread under settings_lock */
    char param_file[64 << 10]; /* GammaShader/.shader_params, staged with the store */
    size_t param_file_len;
    ts_store store;          /* the frame path's copy */
    ts_settings settings;
    uint32_t settings_used;  /* settings_gen the frame path last copied */
    float param_values[TS_MAX_PARAMS];

    EGLContext ctx;          /* the hook's frame context, surfaceless, on dpy */
    EGLContext compile_ctx;  /* shares objects with ctx; current on the watch thread */
    EGLConfig config;
    ts_gl_caps caps;
    ts_chain* chain;
    char chain_dir[512];
    ts_chain* pending_chain; /* compiled on the watch thread, taken by the next frame */
    uint32_t ctx_gen;        /* bumped whenever ctx and compile_ctx are destroyed: a compile that
                              * started on an older generation forgets its chain */
    char pending_dir[512];
    char wanted_dir[512];    /* the bundle the frame path asked for; "" for none */
    tp_scanout ring[TP_RING];
    int ring_count, ring_next;

    /* The pixel grid (slang-global-shaders.md 7.3.2): its GPU passes in the frame context, and the
     * picture its detector is tracking. */
    ts_grid* grid;
    int grid_unavailable;    /* ts_grid_create failed in this context: not retried until a new one */
    uint32_t grid_gen;       /* bumped when the analysed picture changes (grid_worker.c) */
    int grid_w, grid_h, grid_rotation, grid_mode;
    uint32_t ring_w, ring_h, ring_format;
    uint64_t ring_modifier;

    /* Path S2: the game's own context. */
    ts_chain* s2_chain;
    char s2_dir[512];
    EGLContext s2_ctx; /* the game context s2_chain was built in */
    unsigned int s2_copy_tex, s2_copy_fbo;
    int s2_w, s2_h;
    unsigned int s2_copy_format; /* the copy's internal format, matched to framebuffer 0's */

    /* The watch thread. */
    pthread_t thread;
    int thread_started;
    int wake_fd; /* eventfd: wakes the thread for a compile request */
} tp_hook;

extern tp_hook tp_g;

/* Starts the watch thread and reads the store once, the first time any interposer runs. */
void tp_hook_start(void);

/* 1 while a global shader should draw (atomic; the interposers' fast check while it is off). */
int tp_shade_on_fast(void);

/* Monotonic now, ns. */
int64_t tp_now_ns(void);

/* Logs to stderr when THIMSY_PLANE_DEBUG is set. */
void tp_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

/* ---- The shader pass (shade_pass.c) ----------------------------------------------------------- */

/* Called with tp_g.lock held. Takes new settings and a compiled chain if the watch thread published
 * them. Returns whether the shader draws now. */
int tp_shade_refresh_locked(void);

/* Path S1, with tp_g.lock held: shades the game's framebuffer fb_id into the next scanout buffer and
 * returns that buffer's framebuffer id, or 0 when nothing was shaded (the caller passes the game's
 * call through, and the reason is recorded). advance is 0 for a re-shade of the same frame. */
uint32_t tp_shade_s1_locked(int fd, uint32_t fb_id, int advance);

/* Path S2, in the game's context at its eglSwapBuffers (tp_g.lock held). */
void tp_shade_s2_locked(EGLDisplay dpy, EGLSurface surface);

/* Frees the context, the chains, the imports and the scanout buffers (tp_g.lock held). */
void tp_shade_free_locked(void);

/* The game is tearing down its display (gbm_device_destroy or eglTerminate, before the real call;
 * tp_g.lock held): frees everything tp_shade_free_locked frees while the device and the display are
 * still valid, closes the GEM handles the hook opened, forgets every framebuffer record, path S2's
 * chain and the DRM fd, so nothing of the old device is touched again. The next flip rebuilds. */
void tp_shade_teardown_locked(const char* why);

/* Path S2, in the game's context at its swap (tp_g.lock held): frees the chain and the copy 10 s
 * after the shader went off (global-shaders.md 3.5), with the game's GL state put back. */
void tp_shade_s2_free_locked(void);

/* Forgets an import (tp_g.lock held): a framebuffer was removed or replaced. */
void tp_shade_drop_import_locked(const tp_fb* fb);

/* The watch thread compiles bundle dir in the compile context and publishes it as pending. */
void tp_shade_compile_on_thread(const char* dir);

/* ---- The pixel grid's worker (grid_worker.c) ---------------------------------------------------- */

/* With tp_g.lock held, on the frame path. Never waits: 1 with the worker's input profiles and its
 * lock held (fill them, then call tp_grid_input_end), 0 when the worker cannot start or is taking the
 * previous profiles right now (this readback is then skipped). */
int tp_grid_input_begin(pg_profile** x, pg_profile** y);

/* Releases the input. posted 1 hands the filled profiles to the worker, made for generation gen, at
 * now_ns, with the buffer turned a quarter or not; debug logs each lock change (crop.debug). */
void tp_grid_input_end(int posted, uint32_t gen, int turned, int64_t now_ns, int debug);

/* The latest locks the worker found for generation gen, or unlocked locks. Never waits. */
void tp_grid_locks(uint32_t gen, pg_axis_lock* x, pg_axis_lock* y);

/* Whether Pass A should read the raw lines for the next frames (pg_tracker_wants_lines, as the worker
 * last published it; 1 until it has run). Never waits. */
int tp_grid_wants_lines(void);

/* ---- overlay.sock (overlay_link.c) ------------------------------------------------------------ */

/* Sends line on overlay.sock if the overlay is there; drops it otherwise. Never blocks. */
void tp_overlay_send(const char* line);

#endif /* THIMSY_PLANE_HOOK_H */
