/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The shell's shared state (docs/linux/overlay.md 2A.2, global-shaders.md 3). Internal.
 *
 * Locking. hook.lock is overlay.md 2A.4's commit mutex: every interposed flip, set-CRTC and atomic
 * commit holds it while it decides and while the shader pass runs, and so does the hook's thread
 * for a re-shade and for the menu's solo commits and messages. The hook's EGL context is current
 * only while the lock is held, on the thread holding it; compile_ctx is current on the watch thread
 * without it, and ctx_gen tells a compile that both went. hook.settings_lock guards only the
 * settings the watch thread publishes. The pause gate has its own mutex and condition (menu_kms.c):
 * a gated game thread waits there holding no other lock.
 */
#ifndef THIMSY_PLANE_HOOK_H
#define THIMSY_PLANE_HOOK_H

#include <pthread.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "thimsy/shade_core.h"
#include "thimsy/shade_gl.h"
#include "thimsy/shade_grid.h"
#include "core/fbtable.h"
#include "core/menu.h"
#include "core/menu_plane.h"
#include "core/bfi.h"
#include "core/menu_proto.h"
#include "core/shadestate.h"
#include "core/turn.h"
#include "shell/export.h"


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
    int (*drmHandleEvent)(int, drmEventContextPtr);
    struct gbm_device* (*gbm_create_device)(int);
    void (*gbm_device_destroy)(struct gbm_device*);
    EGLBoolean (*eglSwapBuffers)(EGLDisplay, EGLSurface);
    EGLBoolean (*eglTerminate)(EGLDisplay);
    EGLBoolean (*eglDestroyContext)(EGLDisplay, EGLContext);
    void* (*dlsym)(void*, const char*);
    /* The output filter's queries (PLANE-DISPLAY, interpose.c). */
    drmModeResPtr (*drmModeGetResources)(int);
    drmModeConnectorPtr (*drmModeGetConnector)(int, uint32_t);
    drmModeConnectorPtr (*drmModeGetConnectorCurrent)(int, uint32_t);
    int (*drmSetClientCap)(int, uint64_t, uint64_t); /* the stacked view's refusal (CU-DUAL-PANEL-9) */
    /* The turned copy's landscape view (ORIENT D4c, interpose.c): the hook's own calls go here, so
     * they see the real modes. */
    drmModeCrtcPtr (*drmModeGetCrtc)(int, uint32_t);
    int (*drmModeCreatePropertyBlob)(int, const void*, size_t, uint32_t*);
    drmModePropertyBlobPtr (*drmModeGetPropertyBlob)(int, uint32_t); /* IN_FORMATS (turn_kms.c) */
    /* The display lease's open() and its relatives (DUAL-1, lease.c); libc's. */
    int (*open)(const char*, int, ...);
    int (*open64)(const char*, int, ...);
    int (*openat)(int, const char*, int, ...);
    int (*openat64)(int, const char*, int, ...);
    int (*open_2)(const char*, int);
    int (*open64_2)(const char*, int);
} tp_real_fns;

extern tp_real_fns tp_real;

/* Resolves every real function once (RTLD_NEXT, or the next definition after this library; for a
 * hook that is only linked, which libc and the libraries may precede in the search order, by handle
 * from libc, libdrm, GBM and EGL). Safe to call from any interposer; idempotent. */
void tp_real_resolve(void);

/* The hook's own drmModeGetCrtc and drmModeCreatePropertyBlob: the real ones, past the turned
 * copy's landscape view (NULL, or -ENOSYS, when libdrm lacks them). */
drmModeCrtcPtr tp_real_get_crtc(int fd, uint32_t crtc_id);
/* The real drmSetClientCap, for the hook's own caps (menu_kms.c): the interposer refuses a stacked
 * game the atomic cap (CU-DUAL-PANEL-9). drmSetClientCap's return; -1 with ENOSYS when missing. */
int tp_real_set_client_cap(int fd, uint64_t capability, uint64_t value);
/* Every cap in force on the program's descriptors, set again on fd: a kept game's new lease. The kernel
 * keeps them with the open file and gives a lease none of them. All of a kept game's descriptors are
 * copies of its one lease (lease.c), so the last value set is the value. 0 when one was refused. */
int tp_real_caps_again(int fd);
int tp_real_create_blob(int fd, const void* data, size_t size, uint32_t* id);

/* ---- Keep Running's re-target (retarget.c, core/retarget.h; DECISIONS KEEPRUN-3) ---------------- */

/* 1 once a re-target happened: the game's old ids are mapped. */
int tp_retarget_active(void);
/* The game's framebuffer and mode-blob ids on its new lease (the ids themselves before a re-target). */
uint32_t tp_retarget_fb(uint32_t id);
uint64_t tp_retarget_blob(uint64_t id);
/* The id to hand the game for a framebuffer or a mode blob it just made: the kernel's own, but for a
 * number the game still holds for an object from before a re-target (tp_idmap_give). */
uint32_t tp_retarget_give_fb(uint32_t real);
uint32_t tp_retarget_give_blob(uint32_t real);
/* The game removes the framebuffer it calls id: the kernel's id, and the map forgets it. */
uint32_t tp_retarget_take_fb(uint32_t id);
/* A mode blob the game made, as the kernel got it, by the id the game has: made again at a re-target. */
void tp_retarget_note_mode(uint32_t blob_id, const drmModeModeInfo* mode);
/* A mode the game set, or made a blob of, on fd, as the kernel got it (tp_g.lock held): whether its own
 * screen lists it, to know another TV on the same connector by at a re-target. Read once per mode, for a
 * kept game alone. */
void tp_retarget_note_listed_locked(int fd, const drmModeModeInfo* mode);
/* The game made a mode blob on fd: an atomic game's connector and CRTC, its lease's only ones, are read
 * once, to know its screen by at a re-target. */
void tp_retarget_note_screen(int fd);
/* 1 for a kept game on its display lease (THIMSY_DRM_LEASE_FD and THIMSY_STAGE_SOCK), whose lease can go
 * while it is parked. Read once. */
int tp_retarget_possible(void);
/* The game's KMS call on fd failed with err. For a kept game (THIMSY_DRM_LEASE_FD and
 * THIMSY_STAGE_SOCK set) whose lease is gone, fetches the new one from the stage and moves the game
 * onto it; 1 when the call should be made again. Takes tp_g.lock (recursive). Never per frame. */
int tp_retarget(int fd, int err);
/* A kept game opens the card (lease.c): when the lease it inherited at fd is gone, the stage's new one is
 * put at that number, and the stage hears that a move to another screen is over. Nothing without a new
 * one, or where tp_retarget_possible says no. */
void tp_retarget_reopen(int fd);
/* Keep Running on another screen (tp_g.moved): 1 while the game's lease is of a screen it was not started
 * on, and the CRTC to use for the one the game names (itself otherwise). */
int tp_retarget_moved(void);
uint32_t tp_retarget_crtc(uint32_t crtc);
/* After a call of a re-targeted game (ok: it worked): the stage is told, once, that the game shows on the
 * screen it named, or that it cannot. One read of a flag once that is said and the game is on its own
 * screen. */
void tp_retarget_called(int ok);

/* For the dlsym interposer: this library's replacement for name, or NULL when it has none. */
void* tp_interposer_for(const char* name);

/* ---- The hook's state ------------------------------------------------------------------------- */

#define TP_RING 3
#define TP_GBM_MAX 4
/* A request's FB_ID, CRTC_ID, rotation and eight SRC and CRTC properties (SHADE-CHAIN: 7.2's rectangle)
 * for each plane but a cursor: eleven a plane, room for the CRTC's own and for several planes. */
#define TP_REQ_MAX 64

typedef struct {
    struct gbm_bo* bo;     /* NULL for a dumb buffer */
    uint32_t dumb_handle;  /* the dumb buffer's GEM handle, 0 for a GBM one */
    uint32_t fb_id;
    EGLImageKHR image;
    unsigned int renderbuffer, fbo; /* GLuint, in the hook's frame context */
    unsigned int tex;               /* the same image as a texture, made when the turned copy reads it */
} tp_scanout;

/* ---- The menu plane's shell state (menu_kms.c, menu_quad.c) -------------------------------------- */

typedef struct {
    uint32_t handle;    /* GEM handle on the game's fd: a dumb buffer, or Nano's buffer imported */
    uint32_t fb_id;     /* the menu's framebuffer: ARGB8888 linear, Nano's format and modifier, or
                         * the CPU menu's XBGR8888 linear (slots TP_MENU_RESCUE_FIRST on) */
    uint32_t fb_opaque; /* XRGB8888 on the same handle, for path (d); made when first needed. A
                         * format with no alpha is its own opaque frame: fb_opaque == fb_id */
    int dumb;           /* the hook made it: DESTROY_DUMB, else GEM_CLOSE */
    uint32_t w, h, pitch, format;
    uint64_t modifier;
    uint32_t gen;       /* bumped each time the slot is made: path (c)'s textures follow it */
    EGLImageKHR image;  /* path (c)'s import on image_dpy; EGL_NO_IMAGE_KHR for none */
    EGLDisplay image_dpy;
    int given;          /* TP_FB_*: what became of fb_id while the menu's picture is kept */
} tp_menu_buf;

/* tp_menu_buf.given. fb_id keeps its number, so 0 still means no buffer. */
enum {
    TP_FB_OWN = 0, /* the hook's, which goes with the game's descriptor */
    TP_FB_KEPT,    /* given up (CLOSEFB) and on the plane: the plane's alone, its id still good there */
    TP_FB_GONE     /* given up and replaced on the plane: the id may be anyone's, the next use makes another */
};

/* A plane's property ids (0 where the plane lacks one, or before the atomic cap shows them). */
typedef struct {
    uint32_t fb_id, crtc_id, src_x, src_y, src_w, src_h, crtc_x, crtc_y, crtc_w, crtc_h, zpos, alpha, blend;
    uint32_t rotation;
} tp_plane_props;

typedef struct {
    int probed;            /* the planes read with the caps set, at the first summon */
    int caps_atomic;       /* -1 not tried, 0 refused, 1 set (by the hook, or by an atomic game) */
    int caps_universal;
    int game_atomic;       /* the game's own atomic commits succeed: the cap is its own */
    char driver[32];
    uint32_t crtc;         /* the CRTC the planes below are of, and the menu is on; 0 not read yet. A
                            * game may flip on a second one too: tp_g.crtc_id is the last it named */
    int crtc_index;
    uint32_t mode_w, mode_h;
    tp_plane_pick pick;
    uint32_t menu_plane, primary, game_plane; /* object ids; 0 for none */
    tp_plane_props menu_props, primary_props;
    uint32_t game_zpos_prop;
    uint64_t game_zpos;    /* the game plane's zpos as the probe found it */
    int primary_ok;        /* the primary takes a linear XRGB8888 frame (path d) */
    uint64_t afbc_mods[TP_PLANE_MODS]; /* the menu plane's AFBC modifiers, for `alloc` */
    int afbc_count;
    int x_name;            /* the process name starts with X: the kernel refuses the atomic cap */
    uint32_t on_plane;     /* the plane the menu was last put on, with its ids: a take-down after a re-pick */
    tp_plane_props on_props;
    uint64_t primary_rect[8]; /* the primary's SRC_X..CRTC_H before (d) took it over */
    int primary_rect_saved;
    tp_menu_buf bufs[TP_MENU_SLOTS]; /* the overlay's six, then thimsy-rescue's two */
    tp_alpha_form alpha;   /* the form set 0 was announced in */
    int set0_nano;         /* set 0 is Nano's (Cluster0's AFBC), asked for with `alloc` */
    int drop_nano_set;     /* the overlay went away: drop Nano's set once the menu is down */
    int set0_sent;         /* set 0 (or the `alloc`) went to this connection */
    int linear_failed;     /* VOP2's linear set could not be made or sent */
    int64_t sets_retry_ns; /* a set that could not be made or sent is not tried again before this */
    int nano_failed;       /* this connection's Nano made no AFBC buffers this device takes */
    int64_t nano_wait_ns;  /* since when a wanted menu waits for Nano's answer to `alloc`; 0: it does not */
    int vblank_pending;    /* path (b): the hook's thread waits one vblank, then reports */
    tp_menu_plan vblank_plan;
    int64_t solo_retry_ns; /* a refused solo commit is not retried before this */
    int refusal_due;       /* the menu was refused in a commit that carried the game's frame too: its
                            * own fault only if the game's own call then goes through */
    tp_menu_path forced;   /* THIMSY_MENU_PATH, read once */
    int rescue_hang_up;    /* rescue.sock reconnects (a new hello): 1 at once, the mode changed or the
                            * display went; 2 a little later, its buffers could not be made */
    uint32_t rescue_w, rescue_h; /* the mode told in rescue.sock's `hello` */
    /* The launcher's picture stays when the game ends (`keep on`, CU-ARCD-19). */
    int keep;              /* asked for */
    int keep_failed;       /* the kernel gave no framebuffer up: as without it, for this game */
    uint32_t left_plane, left_crtc, left_fb; /* the picture a teardown left on its plane; left_fb 0 for none */
    uint32_t found_fb;     /* what the game read on a CRTC that was not its own (its later restore names it) */
    int64_t keep_retry_ns; /* a picture not taken back yet after `keep off` is not tried again before this */
    int keep_tries;        /* and not for ever: a revoked lease refuses every one */
} tp_menu_kms;

/* An FB_ID (or rotation) a game set in an atomic request, waiting for its commit. */
typedef struct {
    drmModeAtomicReqPtr req;
    uint32_t object_id, property_id;
    uint64_t value; /* as the kernel gets it */
    uint64_t asked; /* as the game gave it: its own id, where a re-target mapped it (retarget.c) */
} tp_req_prop;

#define TP_SCAN_OTHER_FBS 4

/* What the atomic interposer read from a game's request (interpose.c): the FB_ID of the plane that
 * carries the game's frame (plane 0 when the request sets none; the primary, or another plane where the
 * game shows its frames on that, as Thimsy's SDL does on a plane that rotates) and the CRTC_ID it sets
 * there, the game's MODE_ID, that plane's rectangle the request sets itself (bit i of req_rect: property
 * i of plane_rect), whether it sets a fence (IN_FENCE_FD or OUT_FENCE_PTR) or a property blob (the game
 * may destroy it once the call returns): a commit that must go when the game makes it, never held; the
 * framebuffers it puts on other planes; and whether it puts a frame on the game's plane of the menu's own
 * CRTC. plane_off: the request takes the plane that had the game's frames off, and shows them on no
 * other. */
typedef struct {
    uint32_t plane, fb_prop, game_fb;
    uint32_t crtc_prop, game_crtc;
    int plane_off;
    uint32_t mode_crtc, mode_prop;
    uint64_t mode_blob;
    uint32_t req_rect_plane;
    unsigned req_rect;
    int fence;
    uint32_t other_fb[TP_SCAN_OTHER_FBS];
    int other_fbs;
    int menu_crtc;
} tp_atomic_scan;

/* A game flip Black Frame Insertion holds for its next content refresh (bfi_kms.c). */
typedef struct {
    int kind;                /* 0 none, 1 a legacy page flip, 2 an atomic commit */
    int fd;
    uint32_t crtc_id;
    uint32_t fb_id;          /* the game's framebuffer (an atomic commit's primary FB_ID) */
    uint32_t flags;          /* as the game asked, less ASYNC, and less EVENT when its event is synthetic */
    void* user_data;
    int own_event;           /* the commit that shows it carries the game's own event */
    int tries;               /* refused content commits so far */
    uint64_t frame_id;       /* the cadence's id (core/bfi.h) */
    drmModeAtomicReqPtr req; /* an atomic commit: the hook's copy of the game's request */
    tp_atomic_scan scan;
} tp_bfi_frame;

/* A page-flip event BFI owes the game: synthetic ones are delivered by the interposed
 * drmHandleEvent at the first vblank after after_ns; real ones ride on the hook's next commit. */
typedef struct {
    void* user_data;
    int fd;
    uint32_t crtc_id;
    int64_t after_ns;
    uint32_t queued_vbl; /* tp_g.bfi_vbl_count when queued: one left untaken for long is stale */
    int real;
    int tries;           /* a real one: commits that were to carry it and were refused */
} tp_bfi_event;

#define TP_BFI_EVENTS 32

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
    uint32_t last_game_fb; /* the game's last framebuffer on its plane */
    /* An atomic game's plane: the one its last commit put a frame on, with its FB_ID and CRTC_ID
     * properties (the last 0 until a commit sets it). 0 for a legacy game, whose frames are on the
     * primary (mk.primary). */
    uint32_t show_plane, show_fb_prop, show_crtc_prop;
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
    /* The rectangle of the game's plane (slang-global-shaders.md 7.2), as its atomic commits set
     * it: SRC_X, SRC_Y, SRC_W, SRC_H (16.16 fixed point), CRTC_X, CRTC_Y, CRTC_W, CRTC_H, with each
     * property's id; bit i of plane_rect_mask says rect[i] is known. The kernel keeps a plane's
     * values between commits, so these are kept too. */
    uint32_t plane_rect_plane;
    uint32_t plane_rect_props[8];
    uint64_t plane_rect[8];
    unsigned plane_rect_mask;
    /* What the shader pass wants on the plane instead (shade_pass.c): rect_rewrite while the scanout
     * buffer it returned needs the rectangle rect_out; rect_on_plane while the plane holds it, so the
     * next commit of a frame at the game's size (pass-through, a built-in type, the test overlay, a
     * refused shaded commit's fallback) puts the game's own back. Set from what each successful
     * commit carried (interpose.c). */
    int rect_rewrite;
    uint64_t rect_out[8];
    int rect_on_plane;

    /* The turned copy (ORIENT D4c, core/turn.h; shade_pass.c). turn_deg is read once, before the
     * game's first query (tp_turn_init); the rest lives in the frame context. */
    int turn_env, turn_env_auto; /* THIMSY_TURN_COPY's turn for this launch, and whether it said `auto` */
    /* The turn the hook owns for one descriptor (turn_kms.c), set for each of its commits: turn_own the
     * frames are that descriptor's; turn_must they are the copy's, and may not go out without it (never
     * sideways); turn_fence the program's IN_FENCE_FD for the frame being copied, -1 for none. */
    int turn_own, turn_must, turn_fence;
    int own_gl;                 /* a program with no EGL display: the hook may make its own (shade_pass.c) */
    int turn_deg;               /* 0 off; 90, 180 or 270: the hook turns the game's frames */
    int live_delta_rotation;    /* live_turn_delta came from a `rotation` line (menu_kms.c) */
    int live_turn_delta;        /* parity item 20: the live turn beyond turn_deg, clockwise as
                                   turn_deg is (the overlay's `turn <delta>` converted from the
                                   session's counter-clockwise value, or Thimsy's SDL's
                                   thimsy_plane_turn_copy); while it is not 0 the copy runs and
                                   fits the turned frame into the panel. Guarded by lock */
    int live_rotation;          /* parity item 20: the overlay's `rotation <deg>` for Thimsy's SDL,
                                   as the session's THIMSY_PANEL_ROTATION value (counter-clockwise);
                                   -1 for none yet. Atomic: SDL reads it at its swap */
    int turn_base;              /* what a live turn's delta counts from after a move to another screen: the
                                   turn the program itself had made of its picture since its launch, and
                                   the plane's (retarget.c); else 0 */
    /* Keep Running on another screen (retarget.c): the game came back on a lease of a screen it was not
     * started on. Its calls name the old CRTC, connector and mode; the interposers use these instead,
     * and every frame is shown through the copy above, fitted into this mode. Guarded by lock; on is
     * also read without it (atomic). */
    struct {
        int on;
        uint32_t game_crtc;     /* as the game knows it */
        uint32_t game_plane;    /* and the plane an atomic game's frames were on, 0 for none */
        uint32_t crtc, conn;
        drmModeModeInfo mode;
        int rotation;           /* from the picture to this screen, clockwise (the rescue's hello) */
        uint32_t pic_w, pic_h;  /* the shape the game's plane gave its frame; 0: the frame's own */
    } moved;
    int turn_failed;            /* the copy failed: the game's frames pass through, sideways (logged) */
    tp_scanout turn_ring[TP_RING];
    int turn_ring_count, turn_ring_next;
    uint32_t turn_w, turn_h, turn_format;
    uint64_t turn_modifier;
    unsigned int turn_program;  /* GLuint */
    int turn_u_tex, turn_u_m;   /* its uniforms */
    int turn_frames;            /* frames turned, for the log's first line */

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

    EGLDisplay gl_dpy;       /* the display ctx and compile_ctx were made on */
    EGLContext ctx;          /* the hook's frame context, surfaceless, on gl_dpy */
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
    int grid_border;         /* the border ring's reader runs (crop.border, ts_grid_reads_lines) */
    uint32_t grid_frame;     /* the generation's new frames, counted */
    tgb_pace grid_pace;      /* when the reader's lines are due, for the generation */
    int grid_lines_lost;     /* a line readback of the generation failed since the last frame */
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
    int wake_fd; /* eventfd: wakes the thread for a compile request, an attach or a summon */

    /* Black Frame Insertion (parity item 15; shell/bfi_kms.c), tp_g.lock held unless said. */
    tp_bfi bfi;                   /* the cadence (core/bfi.h) */
    tp_bfi_settings bfi_settings; /* the three keys as the frame path last took them */
    int bfi_started;              /* BFI held a frame this launch: the thread keeps up with it */
    int bfi_active;               /* the last answer of refresh_locked */
    int bfi_kind;                 /* the game's flips: 1 legacy, 2 atomic */
    uint32_t bfi_crtc;            /* the CRTC BFI runs on, with what was read of it */
    int bfi_crtc_index;
    uint32_t bfi_mode_w, bfi_mode_h;
    int64_t bfi_refresh_ns;
    uint32_t bfi_plane, bfi_fb_prop; /* an atomic game's primary plane and its FB_ID property */
    int bfi_black_on;             /* bfi_crtc shows black (layer: the black buffer; ctm, gamma: the colour).
                                   * With the colour it stays 1 until the colour is back, whatever shows */
    int bfi_black_mode;           /* the mode the black on screen was made in */
    int bfi_restore_tries;
    int bfi_vbl_failed;           /* the last drmWaitVBlank failed: the thread ticks by the clock */
    int64_t bfi_tick_ns;          /* by the clock: when the next tick is due */
    int64_t bfi_vbl_ns;           /* the last vblank seen (the thread's wait, or a wake-up event) */
    unsigned bfi_vbl_seq;
    uint32_t bfi_vbl_count;
    int64_t bfi_last_flip_ns;     /* the game's last held flip, for its frame period */
    int bfi_handle_seen;          /* the game calls drmHandleEvent: its events can be synthetic */
    int bfi_fallback_hold;        /* an event went untaken: held frames keep their own events */
    int bfi_logged_mode_fallback, bfi_logged_hold, bfi_logged_fallback, bfi_logged_vbl, bfi_logged_wait;
    struct gbm_bo* bfi_black_bo;  /* the black buffer on a plane that takes no linear one, else NULL */
    uint32_t bfi_black_handle, bfi_black_fb, bfi_black_w, bfi_black_h, bfi_black_format;
    double bfi_black_floor_made;
    uint32_t bfi_black_blob;      /* ctm or gamma: the black CTM or GAMMA_LUT blob, kept */
    int bfi_black_blob_mode;
    double bfi_black_blob_floor;
    uint32_t bfi_props_crtc;      /* the CRTC whose colour properties were read */
    uint32_t bfi_ctm_prop, bfi_gamma_prop;
    uint64_t bfi_gamma_size;
    tp_bfi_event bfi_events[TP_BFI_EVENTS];
    int bfi_event_count;          /* also read without the lock (atomic): drmHandleEvent's fast check */
    tp_bfi_frame bfi_pending;
    int bfi_copy;                 /* BFI shows a held frame: shade_for copies it when nothing else does */

    /* The menu plane (overlay.md 2A.3 to 2A.6). */
    int attached;           /* the game showed its fd and CRTC: the thread connects to the overlay */
    uint32_t last_shown_fb; /* what the game's last commit put on its plane (a shaded copy or its own) */
    tp_menu menu;           /* the core's state */
    tp_menu_kms mk;         /* the shell's */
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

/* The turned copy (ORIENT D4c). tp_turn_init reads THIMSY_TURN_COPY and THIMSY_PANEL_ROTATION once
 * (any thread, idempotent). tp_turn_frame_locked draws fb_id (the game's framebuffer, or one of the
 * shader's scanout buffers) turned into one of the turn's own scanout buffers and returns that
 * buffer's id; 0 to show fb_id as it is (the copy failed: logged once, and the game is left
 * sideways from then on). It also sets the plane's rectangle for atomic games (rect_rewrite).
 * tp_turn_refused_locked: the kernel refused a turned buffer; the turn stops for this game. */
void tp_turn_init(void);
/* Whether the copy runs for this frame (tp_g.lock held): a launch turn, or a live one (parity item
 * 20), even when the two add up to a whole turn: a hook port's frame is at the swapped mode, so it
 * is still fitted into the panel's. A game on another screen than its own (moved) always needs it. */
static inline int tp_turn_active(void) {
    return tp_g.turn_deg != 0 || tp_g.live_turn_delta != 0 || tp_g.moved.on;
}
uint32_t tp_turn_frame_locked(int fd, uint32_t fb_id);
/* The framebuffer and the rectangle a commit of fb_id would carry, for a TEST_ONLY commit: nothing is
 * waited for or drawn, and no buffer of the ring changes, since the panel shows one of them. */
uint32_t tp_turn_ask_locked(int fd, uint32_t fb_id);
void tp_turn_refused_locked(const char* what);

/* ---- The turn the hook owns (turn_kms.c), tp_g.lock held but for tp_turn_any ---- */

/* 1 while any descriptor is registered (thimsy_plane_turn_fd): the interposers' one check. */
int tp_turn_any(void);
/* The clockwise turn of the modes fd's program is shown: its registration's, or env_deg. */
int tp_turn_view_locked(int fd, int env_deg, int env_auto);
void tp_turn_note_width_locked(int fd, uint32_t w);
void tp_turn_view_crtc_locked(int fd, drmModeCrtcPtr c);
/* The blob to give the program in place of blob_id (its plane's IN_FORMATS), or NULL to ask the card. */
drmModePropertyBlobPtr tp_turn_view_blob_locked(int fd, uint32_t blob_id);
/* 1 when fd's commits are rewritten now: registered, and something is turned. 0 on another screen (moved),
 * where every game's frames go by the copy, turned as tp_turn_select_locked says. */
int tp_turn_owns_locked(int fd);
int tp_turn_registered_locked(int fd); /* the hook owns fd's turn, whatever it is now */
/* Before a commit of fd's: whose turn tp_g.turn_deg is. fd -1: none registered is left. */
void tp_turn_select_locked(int fd);
void tp_turn_fb_removed_locked(uint32_t fb_id);
/* Keep Running put `lease` in place of the file old (its fstat before): the registrations of old's
 * descriptors go on, each on the new file, every other number of old moved there too. */
void tp_turn_moved_locked(const struct stat* old, int lease);
/* The live orientation from overlay.sock (`rotation`, or `turn` with is_delta): 1 when a registered
 * program's frames take it, so nothing else has to. */
int tp_turn_live_locked(int session_degrees, int is_delta);

/* What a request sets that the turn has to know (interpose.c reads it from the program's request). */
typedef struct {
    uint32_t plane;          /* the program's plane in it, 0 for none */
    int legacy;              /* made from a legacy call */
    int has_fb, has_crtc;
    uint32_t fb, crtc;
    unsigned rect_mask;      /* bit i: rect[i] is set (SRC_X ... CRTC_H) */
    uint64_t rect[8];
    uint32_t mode_crtc, mode_prop;
    uint64_t mode_blob;
    int fence, fence_fd;     /* any fence; the plane's IN_FENCE_FD, -1 for none */
} tp_turn_req;

typedef struct {
    drmModeAtomicReqPtr req; /* the program's request rewritten */
    tp_atomic_scan sc;       /* as if the program had sent that one */
    int path;
    int moved;               /* the frames go to another plane: the menu picks its own again */
    uint32_t prog, fb, crtc; /* the program's own state once the commit is in */
    uint64_t rect[8];
    unsigned rect_mask;
    int saved, s_own, s_must, s_deg, s_delta, s_panel, s_rewrite; /* a test's: put back after it */
    uint64_t s_rect[8];
    uint32_t s_rect_plane, s_rect_props[8];
    uint64_t s_plane_rect[8];
    unsigned s_rect_mask;
    uint32_t s_plane;
    int s_failed;            /* and what a test with a mode set clears before it asks */
} tp_turn_made;

/* Rewrites base for the panel: 0 with m filled (m->req to commit), or the error for the program. first is
 * 1 for a request seen the first time. tp_turn_end_locked follows with the commit's result, always; it
 * returns 1 when a plane refused the frame and the same request goes again, by the copy. */
int tp_turn_begin_locked(int fd, drmModeAtomicReqPtr base, const tp_turn_req* v, uint32_t flags, int first,
                         tp_turn_made* m);
int tp_turn_end_locked(tp_turn_made* m, int r, int test);
/* Legacy calls as requests. The mode is the panel's real one. NULL when one cannot be made. whole: the
 * whole framebuffer over the whole screen, whatever its size, not the mode's size of it from x and y. */
drmModeAtomicReqPtr tp_turn_set_request_locked(int fd, uint32_t crtc, uint32_t fb_id, uint32_t x, uint32_t y,
                                               const uint32_t* conns, int count, const drmModeModeInfo* mode,
                                               int whole, tp_turn_req* v);
void tp_turn_flip_request_locked(int fd, uint32_t crtc, uint32_t fb_id, tp_turn_req* v);
/* 1 when a legacy mode set puts back a picture that is not the program's (Nano's, or none). */
int tp_turn_restores_locked(int fd, uint32_t fb_id, const drmModeModeInfo* mode);
/* The rotating plane off, and nothing turned until the next frame that is. */
void tp_turn_plain_locked(void);
uint32_t tp_turn_prog_plane_locked(void);
void tp_turn_release_locked(void);
void tp_turn_forget_locked(void); /* with no commit: the file is going, or gone */
/* The panel's mode while the copy is the hook's to make, and the modifiers its buffers may have on the
 * program's plane, best first (like, the program's buffer's, before the others; linear last). */
int tp_turn_mode_locked(uint32_t* w, uint32_t* h);
int tp_turn_copy_mods_locked(uint32_t format, uint64_t like, uint64_t* out, int max);
/* interpose.c: a mode set of a program whose turn the hook owns, from Keep Running's re-target too
 * (whole: as in tp_turn_set_request_locked). */
int tp_turned_set_crtc_locked(int fd, uint32_t crtc, uint32_t fb_id, uint32_t x, uint32_t y, const uint32_t* conns,
                              int count, const drmModeModeInfo* mode, int whole);

/* ---- The hook's own GL for a program with none (shade_pass.c), tp_g.lock held ---- */

/* From here on the hook may make its own EGL display (surfaceless) and GBM device when a copy, a shader or
 * a screenshot first needs them. begin: make them now; 0 when they cannot be made. */
void tp_shade_own_allow_locked(void);
int tp_shade_own_begin_locked(int fd);
void tp_shade_own_end_locked(void);
/* The modifiers the hook's GL can read a buffer of format with. */
int tp_shade_import_mods_locked(uint32_t format, uint64_t* out, int max);
/* fb_id's size, format and modifier: the hook's own buffer, the program's, or the card's answer. */
int tp_shade_fb_like_locked(int fd, uint32_t fb_id, tp_fb* like);

/* Black Frame Insertion's copy (tp_g.lock held): fb_id drawn unturned into one of the turn's scanout
 * buffers, whose id it returns; 0 to show fb_id itself (a turned game, whose frame is a copy already,
 * or the copy failed: logged once). A frame BFI shows is a copy, never the game's own buffer: the
 * game is told its frame was shown at the vblank where it would have been without BFI, and reuses
 * the buffer before it then, maybe while BFI still shows that one. */
uint32_t tp_bfi_copy_frame_locked(int fd, uint32_t fb_id);

/* Black Frame Insertion's black for a plane that takes no linear buffer, such as VOP2's Cluster0
 * (tp_g.lock held): a w x h scanout buffer in the format and modifier of like_fb, cleared once to the
 * grey level (0 to 1). The caller owns *fb_id and *bo (removed first and destroyed after). 0 when none
 * could be made. tp_shade_fb_tiled_locked: like_fb's buffer has a modifier that is not linear. */
int tp_shade_solid_locked(int fd, uint32_t like_fb, uint32_t w, uint32_t h, float level, uint32_t* fb_id,
                          struct gbm_bo** bo);
int tp_shade_fb_tiled_locked(int fd, uint32_t like_fb);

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
/* The game's context that path S2's objects are in is gone, or going (tp_g.lock held): forgets them. */
void tp_shade_s2_forget_locked(void);

/* Forgets an import (tp_g.lock held): a framebuffer was removed or replaced. */
void tp_shade_drop_import_locked(const tp_fb* fb);

/* tp_g.lock held, in a game's atomic commit: the request set property i (0 SRC_X ... 7 CRTC_H) of
 * the game's plane to value. */
void tp_shade_note_rect_locked(uint32_t plane, int i, uint32_t prop_id, uint64_t value);

/* tp_g.lock held: adds to req the rectangle the shaded buffer needs (rect_out, when rect_rewrite) or,
 * with own 1, the game's own rectangle (any frame drawn at the game's size after a rewrite). Returns
 * 0 when a property id is unknown or the add failed: interpose.c then does not show a buffer that
 * needs rect_out, and commits a frame that needs the game's own as the game sent it. */
int tp_shade_rect_add_locked(drmModeAtomicReqPtr req, uint32_t plane, int own);

/* tp_g.lock held: the display mode may have changed (an atomic commit that allowed a mode set, or a
 * set-CRTC with a new mode). The mode behind the game's plane is read again at the next frame. */
void tp_shade_mode_changed_locked(void);

/* Follow Screen over a game (W40-D12b, sample.c), tp_g.lock held, on the hook's thread: draws
 * fb_id (the game's framebuffer, or a shaded or turned copy) into an n x n picture, one nearest texel
 * a pixel, and reads it into out (n * n * 4 bytes, R, G, B, A). 1 when out holds it. */
int tp_shade_sample_locked(int fd, uint32_t fb_id, int n, uint8_t* out);

/* The Screenshot tile's capture (parity-09, shot.c), tp_g.lock held, on the hook's thread, never
 * in the game's flip: what the panel shows, upright -- the panel's mode, black around the plane's
 * rectangle, which holds the shaded or turned copy when there is one, else the game's last
 * framebuffer (core/turn.h's tp_turn_shot_*). tp_shade_shot_size_locked names its size (the mode's,
 * swapped when the panel is turned; the buffer's own while the mode cannot be read); the capture
 * draws it into a full-size target in the frame context (freed right after), turned upright by
 * the inverse of the panel's turn when the source is the turned copy, and reads it back into out
 * (h rows of stride bytes, RGBA8888). 1 when out holds it; 0 with *why "no-frame" (nothing shown
 * yet, or its size changed) or "no-context". fd is the card's. */
int tp_shade_shot_size_locked(int fd, uint32_t* w, uint32_t* h, const char** why);
int tp_shade_shot_locked(int fd, uint8_t* out, uint32_t w, uint32_t h, uint32_t stride, const char** why);

/* The watch thread compiles bundle dir in the compile context and publishes it as pending. */
void tp_shade_compile_on_thread(const char* dir);

/* ---- The pixel grid's worker (grid_worker.c) ---------------------------------------------------- */

/* The state text's longest: pg_format_state's two axes and the border's word. */
#define TP_GRID_STATE_MAX 192

/* The worker's input, filled by the frame path: the two profiles, and room for the lines of a border
 * ring's plan (TS_LINES_BYTES); rgba is NULL while the worker has not taken the last lines. */
typedef struct {
    pg_profile* x;
    pg_profile* y;
    uint8_t* rgba;
} tp_grid_input;

/* With tp_g.lock held, on the frame path. Never waits: 1 with the worker's input and its lock held (fill
 * it, post what was filled, then call tp_grid_input_end), 0 when the worker cannot start or holds the
 * lock right now (what is read back then stays with the GPU until the next frame). */
int tp_grid_input_begin(tp_grid_input* in);

/* The filled profiles, or the filled lines, of the buffer they were read from, whose generation's new
 * frame `frame` they show. */
void tp_grid_post_profiles(const bg_buffer* buffer, uint32_t frame, int64_t now_ns);
void tp_grid_post_lines(const bg_buffer* buffer, uint32_t frame, const ts_grid_lines_info* info);

/* Releases the input, and wakes the worker for what was posted. debug logs each change of the state
 * (crop.debug), as drawn for a custom preset or not. */
void tp_grid_input_end(int custom, int debug);

/* What the worker last published, as far as the frame path has seen; bg_plan_frame leaves out an older
 * generation's. Never waits, and copies only what is new. */
const bg_view* tp_grid_view(void);

/* ---- overlay.sock (overlay_link.c) ------------------------------------------------------------ */

/* Sends line on overlay.sock if the overlay is there; drops it otherwise. Never blocks, never
 * connects (the hook's thread does). The last `shader`, `grid`, `target` and `path` lines are kept
 * and sent again after every connect. Any thread. */
void tp_overlay_send(const char* line);

/* As tp_overlay_send, with n dma-buf fds (SCM_RIGHTS); the caller keeps and closes its fds.
 * Returns 1 when sent. */
int tp_overlay_send_fds(const char* line, const int* fds, int n);

/* `grid <state>` (the pixel grid's locks, pg_format_state's text, while crop.debug is on) and
 * `target <surface|composition>` (a custom preset's resolved target): core/menu_proto.h's lines,
 * kept and sent again after every connect like `shader`. Any thread; never blocks. */
void tp_overlay_send_grid(const char* state);
void tp_overlay_send_target(const char* target);

/* THIMSY_OVERLAY_SOCK is set: this game has an overlay to connect to. */
int tp_overlay_wanted(void);

/* The socket's fd for the hook thread's poll, or -1 while not connected. */
int tp_overlay_fd(void);

/* The hook's thread: tries to connect (at most once a second); on success sends `hello` and the
 * kept lines and calls tp_menu_on_connect_locked under tp_g.lock. Returns 1 when connected. */
int tp_overlay_try_connect(int64_t now);

/* The hook's thread, when the socket is readable or hung up: every queued message goes to
 * tp_menu_on_message_locked (tp_g.lock taken per message); a close goes to tp_menu_on_lost_locked. */
void tp_overlay_read(int64_t now);
/* Lines either link reads in one pass of the hook's thread. The rest wait for the next pass, so a peer
 * that never stops sending keeps the thread neither from its commits nor from its watchdogs. */
#define TP_READ_MAX 64

/* The next time tp_overlay_try_connect wants to run (1 for now), or 0 (connected, or no overlay). */
int64_t tp_overlay_next_try(void);

/* ---- Follow Screen over a game (sample.c; W40-D12b) ------------------------------------------- */

/* tp_g.lock held, on the hook's thread. The overlay's `sample` line (n 0: off): makes the shared
 * samples and sends `samples` with their fd, once per connection and size. */
void tp_sample_on_message_locked(const tp_msg* m, int64_t now);
/* The overlay went away: sampling stops and the samples are dropped (a new connection asks again). */
void tp_sample_on_lost_locked(void);
/* The overlay is sampling: the 10 s free leaves the frame context alone. */
int tp_sample_active_locked(void);
/* When the next sample is due (ns), 0 for none. */
int64_t tp_sample_due_locked(void);
/* Takes a sample if one is due. */
void tp_sample_run_locked(int64_t now);

/* ---- The Screenshot tile (shot.c; parity-09) ---------------------------------------------------- */

/* tp_g.lock held, on the hook's thread: the overlay's `shot <n>`; answers `shot <n> ...` with a
 * sealed memfd, or `shot <n> fail <why>`. */
void tp_shot_on_message_locked(const tp_msg* m);

/* ---- The links' transport (seqpacket.c) ------------------------------------------------------- */

/* A non-blocking SOCK_SEQPACKET client on path; the server must be one tp_server_ok lets be
 * (core/menu_proto.h). -1 when it is not there or is refused. name is the socket's, for the log. */
int tp_seq_connect(const char* path, const char* name);

/* Sends one line with n fds (SCM_RIGHTS; the caller keeps its fds). Never blocks: a full queue or a
 * gone peer drops the line (logged). 1 when sent. */
int tp_seq_send(int fd, const char* line, const int* fds, int n, const char* name);

/* Receives one packet: > 0 its length (*cut when it or its fds were cut short; fds received go to
 * fds, at most TP_PROTO_MAX_FDS, the caller's to close); 0 the peer closed or the socket failed;
 * -1 nothing waiting. */
ssize_t tp_seq_recv(int fd, char* buf, size_t cap, int* fds, int* nfds, int* cut);

/* ---- rescue.sock (rescue_link.c; overlay.md 8.1, W40-D13b) ------------------------------------- */

/* THIMSY_RESCUE_SOCK is set (the stage sets it when thimsy-rescue runs): this game's CPU Quick Menu
 * is served there. */
int tp_rescue_wanted(void);

/* The socket's fd for the hook thread's poll, or -1 while not connected. */
int tp_rescue_fd(void);

/* The next time tp_rescue_try_connect wants to run (1 for now), or 0 (connected, or no rescue). */
int64_t tp_rescue_next_try(void);

/* Sends a line (and n fds) to thimsy-rescue if connected. Never blocks. 1 when sent. */
int tp_rescue_send(const char* line, const int* fds, int n);

/* The hook's thread, once tp_menu_rescue_may_connect_locked: connects (at most once a second) and
 * calls tp_menu_rescue_on_connect_locked under tp_g.lock, which sends `hello`. 1 when connected. */
int tp_rescue_try_connect(int64_t now);

/* The hook's thread, when the socket is readable or hung up: each message goes to
 * tp_menu_rescue_on_message_locked; a close to tp_menu_rescue_on_lost_locked. */
void tp_rescue_read(int64_t now);

/* The hook's thread: closes the link (tp_menu_rescue_on_lost_locked follows) so it reconnects. */
void tp_rescue_hang_up(int64_t now, int later);

/* ---- The menu plane (menu_kms.c) --------------------------------------------------------------- */

/* 1 while the menu needs the interposers: shown, on screen, being taken down, or gated (an atomic
 * load). While 0 every interposer stays the pass-through of overlay.md 2A.2. */
int tp_menu_live(void);

/* At the top of the game's swap and flips, holding no lock: waits while the pause gate holds (an
 * atomic load while it does not). Never waits on the hook's own thread or after fork. */
void tp_menu_gate_wait(void);

/* The hook's thread only, right after it releases tp_g.lock: tells the gate listener (plane.h's
 * thimsy_plane_gate_listener) the gate's state when it differs from the last state told. The gate
 * itself changes under tp_g.lock (tp_menu_drain_locked, on the hook's thread or in an interposer on
 * the game's render thread), which only records it and wakes the thread, so the listener, which
 * takes SDL's audio locks, runs outside every hook lock and never on the game's thread. */
void tp_menu_gate_notify(void);

/* tp_g.lock held: the game's flip, mode set or commit showed its fd and CRTC. Wakes the thread. */
void tp_menu_attach_locked(void);

/* The overlay connected, went away, or sent a line (fds: its SCM_RIGHTS, taken over: closed here). */
void tp_menu_on_connect_locked(int64_t now);
void tp_menu_on_lost_locked(void);
void tp_menu_on_message_locked(const tp_msg* m, int* fds, int nfds, int64_t now);

/* The CPU Quick Menu's link (W40-D13b), tp_g.lock held, on the hook's thread. may_connect: the game
 * has attached, its mode is known and the rescue's last buffers are gone. wants_hang_up: the mode
 * changed or the display went, so the link starts again with a new `hello`. */
int tp_menu_rescue_may_connect_locked(void);
int tp_menu_rescue_wants_hang_up_locked(void);
void tp_menu_rescue_on_connect_locked(int64_t now);
void tp_menu_rescue_on_lost_locked(int64_t now);
void tp_menu_rescue_on_message_locked(const tp_rmsg* m, int* fds, int nfds, int64_t now);

/* The hook's thread, tp_g.lock held: the watchdog and the solo commits. Returns the next time it is
 * due, 0 for none. Then, without the lock, tp_menu_thread_unlocked runs path (b)'s vblank wait. */
int64_t tp_menu_thread_locked(int64_t now);
void tp_menu_thread_unlocked(void);

/* The interposers, tp_g.lock held, only while tp_menu_live(). The menu's commit for the game's flip
 * or atomic commit: *handled 1 when it was committed (return value is the game's result), 0 to pass
 * the game's own call through (then report it with tp_menu_game_commit_locked). */
int tp_menu_page_flip_locked(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data, int* handled);
int tp_menu_atomic_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data, uint32_t plane,
                          uint32_t fb_prop, uint32_t out_fb, int* handled);
/* BFI shows the last frame again (a stalled game): 1 when the menu's plane had a change and one
 * NONBLOCK commit with event flags ev carried it with fb on the game's plane, or with the colour back on the
 * CRTC (fb 0); 0 to repeat without it. */
int tp_menu_bfi_repeat_locked(uint32_t crtc_id, uint32_t fb, uint32_t ev, void* user_data);
uint32_t tp_menu_flip_flags(uint32_t flags); /* DRM_MODE_PAGE_FLIP_ASYNC dropped while the menu is up */
void tp_menu_game_commit_locked(int ok);
/* 1 when the menu is on this CRTC, or this atomic request is not known to be for another one alone. A
 * game's commit for another screen neither carries the menu nor says anything about its buffers. */
int tp_menu_on_crtc_locked(uint32_t crtc_id);
int tp_menu_in_request_locked(const tp_atomic_scan* sc);
void tp_menu_before_modeset_locked(void);
void tp_menu_after_modeset_locked(void);
/* The game's frames go to another plane with the next commit: the menu leaves its own (moves), and picks
 * one for where they are after the commit (moved). Nothing for a menu that has not picked yet. */
void tp_menu_plane_moves_locked(void);
void tp_menu_plane_moved_locked(void);
/* Adds the menu's own state to a request that names plane, which the menu is on: the turned program's
 * plane, which its every commit fills (turn_kms.c). 0, or -1 when it could not. */
int tp_menu_keep_plane_locked(drmModeAtomicReqPtr req, uint32_t plane);
/* 1 while the launcher's picture on this CRTC is to outlive the game (`keep on`): the game's own way out, the
 * CRTC off or what it found there put back, would only take it down and is not made (CU-ARCD-19). */
int tp_menu_keeps_crtc_locked(uint32_t crtc_id);
/* The game read a CRTC that shows fb. */
void tp_menu_found_fb_locked(uint32_t fb);
/* 1 for a framebuffer the game did not make: what it found on the CRTC, or 0. */
int tp_menu_foreign_fb_locked(uint32_t fb);
/* fb is one of the menu's own framebuffers (tp_g.lock held): never the game's frame. */
int tp_menu_is_ours_locked(uint32_t fb);
/* The game set a new mode (set-CRTC, or a new MODE_ID), the menu up or not: rescue.sock, if
 * connected at another size, starts again with a new `hello` (its buffers are the mode's size). */
void tp_menu_mode_changed_locked(void);

/* The hook's thread, tp_g.lock held: a re-shade under the gate produced fb. 1 when the menu module
 * showed it by an atomic solo commit, or (path (d), Nano's frame on the primary) made it the frozen
 * frame; 0 to fall back on the game's mode set repeated. */
int tp_menu_reshade_locked(uint32_t fb);

/* An atomic solo commit on the primary is possible (the cap is set, the planes are known). */
int tp_menu_can_solo_primary(void);

/* The game tears its display down (tp_g.lock held, the device still valid): frees the menu's
 * buffers and framebuffers and forgets the planes; the next flip attaches again. */
void tp_menu_teardown_locked(const char* why);

/* Sends the core's queued events as lines, and acts on the gate and the linear set. */
void tp_menu_drain_locked(void);

/* ---- The display extras (PLANE-DISPLAY: interpose.c; overlay.md 2A.2, DECISIONS.md CU-PLANE-DISPLAY) -- */

/* The colour file Nano's Linux Display writes for the hook (THIMSY_COLOUR_FILE, else
 * /run/thimsy/colour): the CTM and GAMMA_LUT the game's CRTC is given at its first mode set. The
 * hook's thread watches its folder. */
const char* tp_colour_path(void);

/* The hook's thread, tp_g.lock held: the colour file changed. After the game's first mode set it
 * is applied again on that CRTC (a blocking property set, once per change); before it, nothing. */
void tp_colour_changed_locked(void);

/* The hook's thread, tp_g.lock held, each wake-up (Dual-Stack Display's stacked view, core/stack.h):
 * a lower-panel flip the kernel refused as busy is sent again once the game has not flipped for 2
 * frame periods. Returns when it is next due (ns), 0 for none. */
int64_t tp_stack_thread_locked(int64_t now);

/* ---- Path (c) (menu_quad.c) -------------------------------------------------------------------- */

/* At the game's swap, tp_g.lock held, path (c): draws the menu over framebuffer 0 in the game's
 * GLES context, with every piece of GL state it touches put back, after any S2 shader pass. Left to
 * the flip while that shows a buffer of the hook's own. */
void tp_menu_quad_swap_locked(EGLDisplay dpy, EGLSurface surface);

/* At each of the game's frames shown while the menu is up, before the flip. out_fb: the hook's own
 * scanout buffer that goes out (S1's, or the turned copy's), into which path (c) draws the menu in the
 * hook's own context, so it is neither shaded (2A.7) nor turned with the game; 0: the game's own
 * frame, and the next swap draws the menu. */
void tp_menu_quad_ring_locked(uint32_t out_fb);

/* The import of menu buffer idx is stale (its slot was freed or made again). */
void tp_menu_quad_drop_locked(int idx);

/* The game's display or contexts are going: forget every import and cached GL name. */
void tp_menu_quad_forget_locked(void);
/* This context is being destroyed: the next one may get its address, but not its GL names. */
void tp_menu_quad_context_gone_locked(EGLContext ctx);


/* ---- Black Frame Insertion (shell/bfi_kms.c; parity item 15) ---------------------------------- */

/* tp_bfi_thread_locked's answer when the thread is to wait for the next vblank before its next
 * tick. */
#define TP_BFI_WAIT_VBLANK ((int64_t)-1)

/* 1 while persist.gammaos.bfi.enable is on, and after it is turned off until the thread has nothing
 * left to send or take away (atomic; the interposers' fast check while it is off). */
int tp_bfi_on_fast(void);
/* 1 while BFI has page-flip events queued for the game (atomic). */
int tp_bfi_events_fast(void);
/* The watch thread read the store: the three keys, published for the frame path. */
void tp_bfi_publish_settings(const ts_store* store);
/* 1 while BFI runs: enabled, the hook's thread up, no menu, not stacked, not disabled. */
int tp_bfi_active_locked(void);
/* 1 while every frame BFI shows, new or shown again, carries the menu plane's changes: the menu's own
 * blocking commits then keep out of its cadence. */
int tp_bfi_carries_menu_locked(void);
/* The interposers, tp_g.lock held, BFI on: 1 when the game's frame is held for a content refresh
 * (the call returns 0 to the game at once), or, while BFI stops, for the thread's next tick; 0 to go
 * on as without BFI. An atomic hold copies req. */
int tp_bfi_hold_page_flip_locked(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data);
int tp_bfi_hold_atomic_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data,
                              const tp_atomic_scan* scan);
/* After a held blocking atomic commit, without the lock: waits one vblank, as the commit would. */
void tp_bfi_wait_after_hold(int fd);
/* A game frame went through without being held while BFI is on (modeset: it set a mode, or turned the
 * CRTC off). A black made by the CRTC's colour is taken away here, since no such frame carries it. */
void tp_bfi_passed_locked(int modeset);
/* The menu put its own frame, or the game's, on crtc_id's primary plane (path (d)): layer's black is no
 * longer there, and putting the game's frame back for it would cover the menu. */
void tp_bfi_primary_replaced_locked(uint32_t crtc_id);
/* The game removed a framebuffer: a held frame that shows it, on any plane, is dropped (its event still
 * sent). */
void tp_bfi_fb_removed_locked(uint32_t fb_id);
/* The hook's thread, without the lock: waits for the next vblank on BFI's CRTC. Returns its time
 * (monotonic ns) with *seq, or -1 when the wait failed. */
int64_t tp_bfi_wait_vblank_unlocked(unsigned* seq);
/* The hook's thread, tp_g.lock held, each wake-up: vbl_ns is the vblank just waited for (0 none,
 * -1 the wait failed). Commits the refresh BFI decides; returns TP_BFI_WAIT_VBLANK, a time (ns) for
 * the next tick, or 0 when BFI needs nothing (no thread wake). */
int64_t tp_bfi_thread_locked(int64_t now_ns, int64_t vbl_ns, unsigned vbl_seq);
/* The game's device is going: everything BFI made on it is freed, a held frame dropped. */
void tp_bfi_teardown_locked(void);
/* The drmHandleEvent interposer's work while BFI is on or has events queued. */
int tp_bfi_handle_event(int fd, drmEventContextPtr evctx);

/* interpose.c's frame paths, shared with the frames BFI holds (tp_g.lock held): a legacy flip and
 * an atomic commit from the hold on. */
int tp_flip_game_frame_locked(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data);
int tp_commit_game_req_locked(int fd, drmModeAtomicReqPtr req, uint32_t flags, void* user_data,
                              const tp_atomic_scan* scan);
/* Adds the colour file's CTM and GAMMA_LUT for crtc to req (0, the identity, for a property the
 * file does not set), from a plan kept until the file changes. 0 when added. */
int tp_colour_add_locked(drmModeAtomicReqPtr req, uint32_t crtc);
/* The same colour put on crtc at once, by blocking property sets (a legacy game's CRTC too). 0 when
 * the CRTC took it. */
int tp_colour_set_locked(uint32_t crtc);
void tp_colour_bfi_forget_locked(void);
/* With tp_g.lock held: the hook's own state on the game's CRTC goes with its device or its lease (Refresh
 * Rate Lock's blob, the colour's, the fd still open), and after a re-target lit the screen, the colour
 * file's colour on the new lease (interpose.c). */
void tp_display_forget_locked(void);
void tp_display_lit_locked(int fd, uint32_t crtc);
/* The game's lease is of connector conn, another than it was started on, or of its own again (0): the
 * output's name for the colour file, and the output filter. 0 for a game stacked over two panels, which
 * one screen cannot show. */
int tp_display_moved_locked(int fd, uint32_t conn);
/* 1 while Dual-Stack Display's stacked view is on (no BFI then). */
int tp_stack_active_locked(void);

#endif /* THIMSY_PLANE_HOOK_H */
