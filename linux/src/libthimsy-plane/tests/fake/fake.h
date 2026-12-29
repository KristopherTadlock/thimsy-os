/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The fake libdrm, GBM, EGL and GLES that libthimsy-plane's shell tests link instead of the real
 * ones (tests/shell_test.c; `make check-shell`). They are one shared library loaded after the hook,
 * so the hook's RTLD_NEXT lookups find them exactly as they find the real libraries in a game.
 *
 * The fake KMS device has CRTCs and planes the test describes, keeps each plane's state, answers
 * the property and IN_FORMATS queries the hook makes, honours the client caps (the atomic
 * properties are listed only after DRM_CLIENT_CAP_ATOMIC; primary and cursor planes only after the
 * universal-planes cap; the atomic cap refused to a thread whose name starts with X, as the kernel
 * does), and logs every call that changes something, one line each, in order, from every thread.
 * The fake GBM and EGL record misuse: a buffer object left alive when its device is destroyed, or
 * used after; an EGL context or image of a display used after eglTerminate. GLES calls succeed and
 * do nothing, but for the border ring's line pass (fk_gl_picture). Each test runs in its own process, so the state is process-wide.
 */
#ifndef THIMSY_PLANE_FAKE_H
#define THIMSY_PLANE_FAKE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- KMS -------------------------------------------------------------------------------------- */

typedef struct {
    uint32_t id;
    int type;                /* 0 overlay, 1 primary, 2 cursor */
    uint32_t possible_crtcs; /* bit i: the CRTC added i-th */
    int argb_linear;         /* IN_FORMATS: ARGB8888 with the linear modifier */
    int argb_afbc;           /* IN_FORMATS: ARGB8888 with an AFBC modifier */
    int xrgb_linear;         /* IN_FORMATS: XRGB8888 linear */
    int zpos;                /* 0 no zpos property, 1 a mutable range, 2 immutable */
    uint64_t zpos_min, zpos_max, zpos_value;
    int alpha, blend;        /* has the "alpha" / "pixel blend mode" properties */
    uint32_t crtc_id;        /* the plane's state at the start */
    /* A plane whose driver checks its state (`strict`), in TEST_ONLY and real commits: a framebuffer
     * needs a CRTC and the CRTC a framebuffer; the framebuffer's modifier must be one the plane lists
     * (above); the source must lie on the framebuffer; the size on screen must be the source's, turned
     * with it, unless the plane can_scale; the rotation must be one of `rotations`. `rotations` gives the
     * plane a "rotation" property with those DRM_MODE_ROTATE_* and _REFLECT_* bits (0: none), and
     * pitch64_rotated makes it refuse a quarter turn of a buffer whose line is no multiple of 64 pixels
     * (rockchip_drm_vop2.c's rule for AFBC). */
    int strict;
    uint32_t rotations;
    int can_scale, pitch64_rotated;
} fk_plane;

#define FK_AFBC_MOD 0x0800000000000071ull /* an AFBC modifier the fake offers */

void fk_reset(const char* driver);
void fk_add_crtc(uint32_t id, uint32_t w, uint32_t h, uint32_t vrefresh);
void fk_add_plane(const fk_plane* p);
/* Commits (TEST_ONLY or real) that put a framebuffer on this plane fail with EINVAL. */
void fk_refuse_plane(uint32_t plane_id, int refuse);
/* While on, commits (TEST_ONLY or real) and SetPlane that take the framebuffer off this plane fail with
 * EINVAL. Removing the framebuffer still turns the plane off. */
void fk_refuse_off(uint32_t plane_id, int refuse);
/* A mode set, legacy or atomic, at this refresh (Hz) fails with EINVAL though the connector lists the
 * mode; 0, as fk_reset leaves it, refuses none. */
void fk_refuse_refresh(uint32_t vrefresh);
/* After the next `after` DRM_IOCTL_MODE_CREATE_DUMB calls, count of them fail with ENOMEM (logged
 * "no-dumb"), as they do with no contiguous memory left. */
void fk_refuse_dumb(int after, int count);
/* While on, ADDFB2 with a modifier other than linear fails with EINVAL. */
void fk_refuse_modifiers(int on);
/* Sets a plane's framebuffer as if an earlier commit had (a game's start state). */
void fk_set_plane_fb(uint32_t plane_id, uint32_t crtc_id, uint32_t fb_id);

int fk_cap_atomic(void); /* 1 when any open file has it (they are kept per file) */
int fk_cap_universal(void);
uint32_t fk_plane_fb(uint32_t plane_id);
uint32_t fk_plane_crtc(uint32_t plane_id);
uint64_t fk_plane_prop(uint32_t plane_id, const char* name); /* the value a commit or SetPlane set */
/* Sets a plane's property as if a program before had left it so. */
void fk_set_plane_prop(uint32_t plane_id, const char* name, uint64_t value);
/* A live framebuffer's size: 1 with *w and *h set, 0 when fb_id names none. */
int fk_fb_size(uint32_t fb_id, uint32_t* w, uint32_t* h);
/* The CRTC's next count page flips are refused with EBUSY and change nothing, as the kernel refuses
 * a flip while the CRTC's last one has not completed. */
void fk_flip_busy(uint32_t crtc_id, int count);
/* SetCrtc refuses (EINVAL) a mode whose viewport at x, y runs off its framebuffer, as the kernel
 * does; off by default (older scenarios set a larger mode over the game's last buffers). */
void fk_check_viewport(int on);
/* Keep Running's revoked lease (DECISIONS KEEPRUN-3): from here on, a call that shows or sets something
 * (a flip, SetCrtc, SetPlane, an atomic commit, a property set) on a descriptor that names the same
 * file as fd (fstat's device and inode) fails with ENOENT, and a vblank wait with EINVAL, as a
 * lessee's calls fail once its lease is revoked; each is logged "revoked <op>". A new file put at that
 * descriptor's number works. fk_reset forgets it. */
void fk_revoke_file(int fd);
/* The file behind fd is a lease of one CRTC and one connector: drmModeGetResources lists those two alone,
 * and a flip or SetCrtc that names another fails with ENOENT (logged "unleased <op>"), as a lessee's do.
 * Every other descriptor lists everything. */
void fk_lease_objects(int fd, uint32_t crtc_id, uint32_t connector_id);

/* The vblank clock: vblank n of a CRTC is n refresh periods after fk_reset. Its refresh is the
 * mode's (vrefresh Hz) unless set here in millihertz (59960 for the ARC's panel). drmWaitVBlank
 * sleeps to the vblank asked for and reports its time (CLOCK_MONOTONIC) and number, or with
 * DRM_VBLANK_EVENT queues a vblank event; a page flip or atomic commit with DRM_MODE_PAGE_FLIP_EVENT
 * queues its event for the next vblank. drmHandleEvent delivers the events that are due (sleeping
 * until the earliest when none is), as libdrm's reads them. */
void fk_crtc_refresh_mhz(uint32_t crtc_id, uint32_t mhz);
/* While on, a non-blocking flip or commit on a CRTC whose last one has not landed (its vblank has
 * not passed) is refused with EBUSY and logged `busy crtc=<id>`; a blocking one waits for it. */
void fk_strict_flips(int on);
/* While on, drmWaitVBlank fails with EINVAL, a wait and a wake-up event alike (logged "no-vblank"), as
 * it does while the CRTC is off. */
void fk_refuse_vblank(int on);
int fk_events_queued(void);
/* drmHandleEvent's work, under another name: a game that reads the DRM fd itself and never calls
 * drmHandleEvent (the hook interposes that name only). evctx is a drmEventContextPtr. */
int fk_read_events(int fd, void* evctx);
/* DRM_IOCTL_MODE_MAP_DUMB gives handle h the offset h * FK_DUMB_MAP_STRIDE: a test that uses a memfd
 * as the game's fd reads what was written into a dumb buffer there. */
#define FK_DUMB_MAP_STRIDE (8ull << 20)

/* The log since the last clear: one line per call, "op args...\n". */
const char* fk_log(void);
void fk_log_clear(void);
int fk_log_count(const char* op);         /* lines starting with op and a space */
int fk_log_index(const char* op, int from); /* the first such line at or after line from, or -1 */
const char* fk_log_line(int i);           /* line i, or "" */
int fk_log_lines(void);

/* While on, giving a framebuffer up (drmModeCloseFB) fails with EINVAL, as before Linux 6.8. */
void fk_refuse_closefb(int on);
/* The game's descriptor closes, as when it is killed: every framebuffer still listed on it is removed, which
 * turns the planes that show one off, and its GEM handles go. One that was given up stays on its plane. */
void fk_close_card(void);

int fk_handles_open(void); /* GEM handles made (dumb, prime import, GETFB2) and not yet closed */
int fk_fbs_live(void);     /* framebuffers added and not removed or closed */

/* ---- Connectors and the CRTCs' own properties (PLANE-DISPLAY) ---------------------------------- */

/* A connector (type: DRM_MODE_CONNECTOR_*), listed by drmModeGetResources in the order added. */
void fk_add_connector(uint32_t id, uint32_t type, uint32_t type_id, int connected);
/* A mode the connector lists: w x h at vrefresh, with CEA-like blanking; preferred marks it. */
void fk_add_connector_mode(uint32_t id, uint32_t w, uint32_t h, uint32_t vrefresh, int preferred);
void fk_set_connector_connected(uint32_t id, int connected);
/* The connector lists w x h no more: another TV on the same port. */
void fk_drop_connector_mode(uint32_t id, uint32_t w, uint32_t h);
/* While on, a read of the connector lists no modes the way libdrm returns such a read: a count of
 * 0 and a NULL array (a connector that only has none added keeps a one-entry array). */
void fk_connector_no_modes(uint32_t id, int on);
/* drmModeGetConnector calls (each a forced probe on a real kernel); drmModeGetConnectorCurrent
 * is not counted. */
int fk_connector_probes(void);

/* The CRTC has CTM, GAMMA_LUT and GAMMA_LUT_SIZE (gamma_size; 0 lists no GAMMA_LUT_SIZE). Every
 * CRTC has MODE_ID and ACTIVE for atomic clients. A GAMMA_LUT of another length than gamma_size
 * is refused, as vop2 refuses it; a MODE_ID that changes the mode without ALLOW_MODESET too. */
void fk_crtc_colour(uint32_t crtc_id, uint32_t gamma_size);
/* The same without the CTM, as the RK3566's CRTCs. */
void fk_crtc_gamma_only(uint32_t crtc_id, uint32_t gamma_size);
int fk_crtc_ctm(uint32_t crtc_id, uint64_t m[9]);           /* 1 when a CTM is set */
int fk_crtc_gamma(uint32_t crtc_id, uint16_t* rgb, int cap); /* entries set (r, g, b each), 0 none */
uint32_t fk_crtc_vrefresh(uint32_t crtc_id);
int fk_blobs_live(void); /* blobs made by drmModeCreatePropertyBlob and not destroyed */

#define FK_PROP_CTM 300u
#define FK_PROP_GAMMA_LUT 301u
#define FK_PROP_GAMMA_LUT_SIZE 302u
#define FK_PROP_MODE_ID 303u
#define FK_PROP_ACTIVE 304u
#define FK_PROP_OUT_FENCE_PTR 305u /* a CRTC's: the kernel writes the out-fence fd at the pointer */
#define FK_PROP_IN_FENCE_FD 306u /* a plane's, listed while fk_in_fence is on */
void fk_in_fence(int on);
#define FK_PROP_FB_ID 1u   /* a plane's */
#define FK_PROP_CRTC_ID 2u /* a plane's */

/* ---- GBM -------------------------------------------------------------------------------------- */

int fk_gbm_live_bos(void);

/* ---- EGL -------------------------------------------------------------------------------------- */

void* fk_egl_display(void);
/* The surfaceless platform the hook makes its own display on: offered unless turned off. */
void fk_egl_surfaceless(int on);
/* The game's display imports dma-bufs: offered unless turned off (the hook then draws in the game's own
 * context at the swap, path S2). */
void fk_egl_dma_buf(int on);
/* A GLES 3 context and a 640x480 window surface, current on the calling thread (a game's). */
void fk_egl_make_game_current(void);
void* fk_egl_game_surface(void);
/* The display has no EGL_KHR_surfaceless_context, so the hook makes no context of its own and shades
 * in the game's at its swap (path S2). */
void fk_egl_no_surfaceless(void);

/* ---- GLES ------------------------------------------------------------------------------------- */

/* glReadPixels of RGBA bytes fills the destination with this colour (bytes r, g, b, a) and counts
 * the call; 0, the default that fk_reset sets, leaves the destination alone. */
void fk_gl_read_fill(uint32_t rgba);
int fk_gl_reads(void);
/* The viewport (x, y, width, height) the last glDrawArrays drew into. */
void fk_gl_draw_view(int out[4]);

/* The pixel grid's detector (libthimsy-shade's grid_gl.c). fk_gl_float: the GPU draws to float buffers, so
 * the detector and the border ring's reader run (off, as at the start: neither). fk_gl_picture: the
 * frame the hook's shader passes sample, RGBA, w x h, rows as the texture has them; copied, NULL none. The
 * one pass the fake draws is the reader's line pass, which it knows by its uniform uRun: its readback into a
 * pixel buffer holds the picture's own rows and columns, and is logged "gl-lines <rows>" where another is
 * "gl-read WxH". The detector's readback stays 0s, in which it finds nothing. */
void fk_gl_float(int on);
void fk_gl_picture(const unsigned char* rgba, int w, int h);
/* The next count mappings of a line readback fail; -1: every one, 0: none. */
void fk_gl_lose_lines(int count);
/* While on, no fence has signalled: the GPU is behind. */
void fk_gl_hold_fences(int on);

/* ---- Misuse ----------------------------------------------------------------------------------- */

int fk_violations(void);
const char* fk_violation_text(void);
void fk_violation(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void fk_logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_FAKE_H */
