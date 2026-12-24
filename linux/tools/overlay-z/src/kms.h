/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The overlay test programs' KMS helpers (libdrm): opening the card as DRM master, picking the
 * connector, CRTC and mode, looking properties up by name, dumb buffers, and atomic requests.
 */
#ifndef THIMSY_OVZ_KMS_H
#define THIMSY_OVZ_KMS_H

#include <stddef.h>
#include <stdint.h>

#include <xf86drm.h>
#include <xf86drmMode.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int fd;
    char path[64];
    int master;            /* this fd is DRM master */
    int universal;         /* DRM_CLIENT_CAP_UNIVERSAL_PLANES set */
    int atomic;            /* DRM_CLIENT_CAP_ATOMIC set */
    uint32_t conn_id;
    char conn_name[32];    /* "DSI-1" */
    uint32_t crtc_id;
    int crtc_index;
    drmModeModeInfo mode;
    drmModeModeInfo saved_mode; /* the CRTC's mode when we opened it */
    uint32_t saved_fb;
    int have_saved;
} ovz_kms;

/* Opens DEVICE (NULL: the first /dev/dri/cardN with a connected connector), sets the universal
 * planes cap, and the atomic cap when WANT_ATOMIC. CONNECTOR names one ("DSI-1", "HDMI-A-1"), or
 * NULL for the first connected built-in panel, else the first connected one. NEED_MASTER asks for
 * DRM master and fails with a hint when the home holds it. Returns 0, or -1 with ERR set. */
int ovz_kms_open(ovz_kms* k, const char* device, const char* connector, int want_atomic, int need_master,
                 char* err, size_t err_len);
void ovz_kms_close(ovz_kms* k);
/* Sets the atomic cap later (the hook sets it lazily at its first show, overlay.md 2A.2). */
int ovz_kms_enable_atomic(ovz_kms* k);
/* The mode's frame period in ms (0 if the mode has no clock). */
double ovz_mode_period_ms(const drmModeModeInfo* m);
/* "DSI-1": the connector's type name and its type index. */
void ovz_connector_name(const drmModeConnector* c, char* out, size_t len);

/* A property of OBJ by NAME: its id (0 if absent); VALUE and PROP get its current value and its
 * description (free with drmModeFreeProperty) when not NULL. */
uint32_t ovz_prop(int fd, uint32_t obj, uint32_t type, const char* name, uint64_t* value, drmModePropertyRes** prop);
/* The value an enum or bitmask property gives NAME: for an enum its value, for a bitmask 1 << its
 * bit. Returns 0 and leaves OUT when the property has no such name. */
int ovz_prop_enum(const drmModePropertyRes* p, const char* name, uint64_t* out);

/* The properties a plane commit sets, looked up once (0: the plane lacks it). */
typedef struct {
    uint32_t fb_id, crtc_id, src_x, src_y, src_w, src_h, crtc_x, crtc_y, crtc_w, crtc_h;
    uint32_t zpos, rotation, blend, alpha, type;
    int zpos_mutable;
    uint64_t zpos_now, zpos_min, zpos_max;
    uint64_t type_value;
} ovz_plane_props;

/* FD needs the atomic cap: the kernel shows FB_ID, CRTC_ID and the rectangles to no other. 0, or -1
 * without FB_ID or CRTC_ID. */
int ovz_plane_props_load(int fd, uint32_t plane_id, ovz_plane_props* p);
/* The same on K's card, also while K has no atomic cap yet: read through a descriptor of its own, so
 * K's stays a legacy game's until ovz_kms_enable_atomic. */
int ovz_kms_plane_props(const ovz_kms* k, uint32_t plane_id, ovz_plane_props* p);
/* DRM_PLANE_TYPE_PRIMARY, _OVERLAY or _CURSOR; -1 if unknown. */
int ovz_plane_type(int fd, uint32_t plane_id);
/* The primary plane of the CRTC (universal planes cap needed); 0 if none. */
uint32_t ovz_primary_plane(const ovz_kms* k);
/* The first overlay plane of the CRTC that offers FOURCC (linear if WANT_LINEAR), other than
 * NOT_THIS; 0 if none. */
uint32_t ovz_overlay_plane(const ovz_kms* k, uint32_t fourcc, int want_linear, uint32_t not_this);
/* Whether PLANE offers FOURCC with MODIFIER (IN_FORMATS; without the property, linear only). */
int ovz_plane_has(int fd, uint32_t plane_id, uint32_t fourcc, uint64_t modifier);
/* The plane's modifiers for FOURCC: up to MAX, returns how many. */
int ovz_plane_mods(int fd, uint32_t plane_id, uint32_t fourcc, uint64_t* out, int max);

/* A dumb buffer with a framebuffer, mapped. */
typedef struct {
    uint32_t handle, pitch, fb_id, w, h, fourcc;
    uint64_t size;
    void* map;
} ovz_dumb;

int ovz_dumb_create(int fd, uint32_t w, uint32_t h, uint32_t fourcc, ovz_dumb* d);
void ovz_dumb_destroy(int fd, ovz_dumb* d);

/* Plane state for an atomic request. A zero FB disables the plane. */
typedef struct {
    uint32_t plane_id;
    uint32_t fb_id;
    int32_t x, y;        /* on the CRTC */
    uint32_t w, h;       /* on the CRTC */
    uint32_t src_w, src_h; /* of the buffer (pixels) */
    int64_t zpos;        /* -1: leave */
    uint64_t rotation;   /* 0: upright */
    int blend;           /* -1 leave, 0 straight ("Coverage"), 1 premultiplied ("Pre-multiplied") */
} ovz_plane_state;

/* Adds the plane's properties to REQ. Returns 0, or -1 when a needed property is missing, or the
 * plane has a blend mode property that does not offer the blend asked for. */
int ovz_atomic_plane(drmModeAtomicReq* req, int fd, const ovz_plane_props* p, const ovz_plane_state* s,
                     uint32_t crtc_id);
/* Adds the mode set: MODE_ID (a new blob, returned in BLOB so the caller frees it), ACTIVE and the
 * connector's CRTC_ID. */
int ovz_atomic_modeset(drmModeAtomicReq* req, ovz_kms* k, const drmModeModeInfo* mode, uint32_t* blob);

/* Puts back the CRTC's mode and framebuffer from when we opened it (best effort). */
void ovz_kms_restore(ovz_kms* k);

/* Milliseconds of CLOCK_MONOTONIC. */
double ovz_now_ms(void);
uint64_t ovz_now_us(void);

#ifdef __cplusplus
}
#endif

#endif
