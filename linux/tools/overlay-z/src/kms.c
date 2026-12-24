/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The overlay test programs' KMS helpers (kms.h).
 */
#define _GNU_SOURCE
#include "kms.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>

#include "ovz_core.h"

double ovz_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

uint64_t ovz_now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static const char* const kConnTypes[] = {
    "Unknown", "VGA",  "DVI-I", "DVI-D",   "DVI-A",  "Composite", "SVIDEO", "LVDS",      "Component", "DIN", "DP",
    "HDMI-A",  "HDMI-B", "TV",  "eDP",     "Virtual", "DSI",      "DPI",    "Writeback", "SPI",       "USB",
};

void ovz_connector_name(const drmModeConnector* c, char* out, size_t len) {
    const char* t = c->connector_type < sizeof(kConnTypes) / sizeof(kConnTypes[0])
                        ? kConnTypes[c->connector_type]
                        : "Unknown";
    snprintf(out, len, "%s-%u", t, c->connector_type_id);
}

static int is_builtin(uint32_t type) {
    return type == DRM_MODE_CONNECTOR_DSI || type == DRM_MODE_CONNECTOR_eDP ||
           type == DRM_MODE_CONNECTOR_LVDS || type == DRM_MODE_CONNECTOR_DPI;
}

double ovz_mode_period_ms(const drmModeModeInfo* m) {
    if (m->clock && m->htotal && m->vtotal) {
        return (double)m->htotal * (double)m->vtotal / (double)m->clock;
    }
    return m->vrefresh ? 1000.0 / (double)m->vrefresh : 0.0;
}

static int prop_is(const drmModePropertyRes* p, uint32_t type) {
    if (p->flags & DRM_MODE_PROP_EXTENDED_TYPE) return (p->flags & DRM_MODE_PROP_EXTENDED_TYPE) == type;
    return (p->flags & type) != 0;
}

uint32_t ovz_prop(int fd, uint32_t obj, uint32_t type, const char* name, uint64_t* value, drmModePropertyRes** prop) {
    drmModeObjectProperties* props = drmModeObjectGetProperties(fd, obj, type);
    uint32_t i, id = 0;
    if (prop) *prop = NULL;
    if (!props) return 0;
    for (i = 0; i < props->count_props && !id; i++) {
        drmModePropertyRes* p = drmModeGetProperty(fd, props->props[i]);
        if (!p) continue;
        if (strcmp(p->name, name) == 0) {
            id = p->prop_id;
            if (value) *value = props->prop_values[i];
            if (prop) {
                *prop = p;
                p = NULL;
            }
        }
        if (p) drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    return id;
}

int ovz_prop_enum(const drmModePropertyRes* p, const char* name, uint64_t* out) {
    int i;
    if (!p) return 0;
    for (i = 0; i < p->count_enums; i++) {
        if (strcmp(p->enums[i].name, name) != 0) continue;
        if (prop_is(p, DRM_MODE_PROP_BITMASK)) {
            *out = 1ull << p->enums[i].value;
        } else {
            *out = p->enums[i].value;
        }
        return 1;
    }
    return 0;
}

int ovz_plane_props_load(int fd, uint32_t plane_id, ovz_plane_props* p) {
    drmModePropertyRes* zp = NULL;
    memset(p, 0, sizeof(*p));
    p->fb_id = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "FB_ID", NULL, NULL);
    p->crtc_id = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_ID", NULL, NULL);
    p->src_x = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "SRC_X", NULL, NULL);
    p->src_y = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "SRC_Y", NULL, NULL);
    p->src_w = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "SRC_W", NULL, NULL);
    p->src_h = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "SRC_H", NULL, NULL);
    p->crtc_x = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_X", NULL, NULL);
    p->crtc_y = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_Y", NULL, NULL);
    p->crtc_w = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_W", NULL, NULL);
    p->crtc_h = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_H", NULL, NULL);
    p->rotation = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "rotation", NULL, NULL);
    p->blend = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "pixel blend mode", NULL, NULL);
    p->alpha = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "alpha", NULL, NULL);
    p->type = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "type", &p->type_value, NULL);
    p->zpos = ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "zpos", &p->zpos_now, &zp);
    if (zp) {
        p->zpos_mutable = !(zp->flags & DRM_MODE_PROP_IMMUTABLE);
        if (prop_is(zp, DRM_MODE_PROP_RANGE) && zp->count_values >= 2) {
            p->zpos_min = zp->values[0];
            p->zpos_max = zp->values[1];
        } else if (prop_is(zp, DRM_MODE_PROP_SIGNED_RANGE) && zp->count_values >= 2) {
            p->zpos_min = zp->values[0];
            p->zpos_max = zp->values[1];
        } else {
            p->zpos_min = p->zpos_max = p->zpos_now; /* no range given: the current value both ways */
        }
        drmModeFreeProperty(zp);
    }
    return p->fb_id && p->crtc_id ? 0 : -1;
}

int ovz_kms_plane_props(const ovz_kms* k, uint32_t plane_id, ovz_plane_props* p) {
    int fd, rc = -1;
    if (k->atomic) return ovz_plane_props_load(k->fd, plane_id, p);
    memset(p, 0, sizeof(*p));
    fd = open(k->path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    if (drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1) == 0) rc = ovz_plane_props_load(fd, plane_id, p);
    close(fd);
    return rc;
}

int ovz_plane_type(int fd, uint32_t plane_id) {
    uint64_t v = 0;
    if (!ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "type", &v, NULL)) return -1;
    return (int)v;
}

static int plane_on_crtc(int fd, uint32_t plane_id, int crtc_index) {
    drmModePlane* p = drmModeGetPlane(fd, plane_id);
    int ok;
    if (!p) return 0;
    ok = (p->possible_crtcs & (1u << crtc_index)) != 0;
    drmModeFreePlane(p);
    return ok;
}

uint32_t ovz_primary_plane(const ovz_kms* k) {
    drmModePlaneRes* pr = drmModeGetPlaneResources(k->fd);
    uint32_t i, found = 0;
    if (!pr) return 0;
    for (i = 0; i < pr->count_planes && !found; i++) {
        if (!plane_on_crtc(k->fd, pr->planes[i], k->crtc_index)) continue;
        if (ovz_plane_type(k->fd, pr->planes[i]) == DRM_PLANE_TYPE_PRIMARY) found = pr->planes[i];
    }
    drmModeFreePlaneResources(pr);
    return found;
}

int ovz_plane_mods(int fd, uint32_t plane_id, uint32_t fourcc, uint64_t* out, int max) {
    uint64_t blob_id = 0;
    drmModePropertyBlobRes* blob;
    int n;
    if (!ovz_prop(fd, plane_id, DRM_MODE_OBJECT_PLANE, "IN_FORMATS", &blob_id, NULL) || !blob_id) {
        /* No IN_FORMATS: the plane takes linear buffers of its formats. */
        drmModePlane* p = drmModeGetPlane(fd, plane_id);
        uint32_t i;
        int has = 0;
        if (!p) return 0;
        for (i = 0; i < p->count_formats; i++) has |= p->formats[i] == fourcc;
        drmModeFreePlane(p);
        if (has && max > 0) out[0] = DRM_FORMAT_MOD_LINEAR;
        return has;
    }
    blob = drmModeGetPropertyBlob(fd, (uint32_t)blob_id);
    if (!blob) return 0;
    n = ovz_in_formats_mods(blob->data, blob->length, fourcc, out, max);
    drmModeFreePropertyBlob(blob);
    return n < 0 ? 0 : n;
}

int ovz_plane_has(int fd, uint32_t plane_id, uint32_t fourcc, uint64_t modifier) {
    uint64_t mods[64];
    int n = ovz_plane_mods(fd, plane_id, fourcc, mods, 64), i;
    for (i = 0; i < n && i < 64; i++) {
        if (mods[i] == modifier) return 1;
    }
    return 0;
}

uint32_t ovz_overlay_plane(const ovz_kms* k, uint32_t fourcc, int want_linear, uint32_t not_this) {
    drmModePlaneRes* pr = drmModeGetPlaneResources(k->fd);
    uint32_t i, found = 0;
    if (!pr) return 0;
    for (i = 0; i < pr->count_planes && !found; i++) {
        uint32_t id = pr->planes[i];
        if (id == not_this || !plane_on_crtc(k->fd, id, k->crtc_index)) continue;
        if (ovz_plane_type(k->fd, id) != DRM_PLANE_TYPE_OVERLAY) continue;
        if (want_linear ? ovz_plane_has(k->fd, id, fourcc, DRM_FORMAT_MOD_LINEAR)
                        : ovz_plane_mods(k->fd, id, fourcc, NULL, 0) > 0) {
            found = id;
        }
    }
    drmModeFreePlaneResources(pr);
    return found;
}

static int pick_output(ovz_kms* k, drmModeRes* res, const char* connector, char* err, size_t err_len) {
    drmModeConnector* best = NULL;
    int i, j;
    for (i = 0; i < res->count_connectors; i++) {
        drmModeConnector* c = drmModeGetConnector(k->fd, res->connectors[i]);
        char name[32];
        int take;
        if (!c) continue;
        ovz_connector_name(c, name, sizeof(name));
        if (connector) {
            take = strcmp(name, connector) == 0;
        } else {
            take = c->connection == DRM_MODE_CONNECTED && c->count_modes > 0 &&
                   (!best || (is_builtin(c->connector_type) && !is_builtin(best->connector_type)));
        }
        if (take) {
            if (best) drmModeFreeConnector(best);
            best = c;
        } else {
            drmModeFreeConnector(c);
        }
    }
    if (!best) {
        if (connector) {
            snprintf(err, err_len, "no connector named %s", connector);
        } else {
            snprintf(err, err_len, "no connected connector");
        }
        return -1;
    }
    if (best->connection != DRM_MODE_CONNECTED || best->count_modes == 0) {
        snprintf(err, err_len, "connector %s is not connected", connector ? connector : "?");
        drmModeFreeConnector(best);
        return -1;
    }
    k->conn_id = best->connector_id;
    ovz_connector_name(best, k->conn_name, sizeof(k->conn_name));
    k->mode = best->modes[0];
    for (i = 0; i < best->count_modes; i++) {
        if (best->modes[i].type & DRM_MODE_TYPE_PREFERRED) {
            k->mode = best->modes[i];
            break;
        }
    }
    /* The CRTC: the one its encoder drives now, else the first its encoders can use. */
    k->crtc_id = 0;
    if (best->encoder_id) {
        drmModeEncoder* e = drmModeGetEncoder(k->fd, best->encoder_id);
        if (e) {
            k->crtc_id = e->crtc_id;
            drmModeFreeEncoder(e);
        }
    }
    for (i = 0; i < best->count_encoders && !k->crtc_id; i++) {
        drmModeEncoder* e = drmModeGetEncoder(k->fd, best->encoders[i]);
        if (!e) continue;
        for (j = 0; j < res->count_crtcs; j++) {
            if (e->possible_crtcs & (1u << j)) {
                k->crtc_id = res->crtcs[j];
                break;
            }
        }
        drmModeFreeEncoder(e);
    }
    drmModeFreeConnector(best);
    if (!k->crtc_id) {
        snprintf(err, err_len, "no CRTC for %s", k->conn_name);
        return -1;
    }
    for (i = 0; i < res->count_crtcs; i++) {
        if (res->crtcs[i] == k->crtc_id) k->crtc_index = i;
    }
    return 0;
}

static int open_one(ovz_kms* k, const char* path, const char* connector, char* err, size_t err_len) {
    drmModeRes* res;
    int rc;
    k->fd = open(path, O_RDWR | O_CLOEXEC);
    if (k->fd < 0) {
        snprintf(err, err_len, "%s: %s", path, strerror(errno));
        return -1;
    }
    snprintf(k->path, sizeof(k->path), "%s", path);
    res = drmModeGetResources(k->fd);
    if (!res) {
        snprintf(err, err_len, "%s: no KMS resources (a render-only node?)", path);
        close(k->fd);
        k->fd = -1;
        return -1;
    }
    rc = pick_output(k, res, connector, err, err_len);
    drmModeFreeResources(res);
    if (rc != 0) {
        close(k->fd);
        k->fd = -1;
    }
    return rc;
}

int ovz_kms_open(ovz_kms* k, const char* device, const char* connector, int want_atomic, int need_master,
                 char* err, size_t err_len) {
    drmModeCrtc* crtc;
    int i;
    memset(k, 0, sizeof(*k));
    k->fd = -1;
    if (err && err_len) err[0] = 0;
    if (device) {
        if (open_one(k, device, connector, err, err_len) != 0) return -1;
    } else {
        for (i = 0; i < 8 && k->fd < 0; i++) {
            char path[32];
            snprintf(path, sizeof(path), "/dev/dri/card%d", i);
            if (access(path, F_OK) != 0) continue;
            open_one(k, path, connector, err, err_len);
        }
        if (k->fd < 0) {
            if (!err[0]) snprintf(err, err_len, "no /dev/dri/card* with a connected output");
            return -1;
        }
    }
    k->universal = drmSetClientCap(k->fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) == 0;
    if (want_atomic && ovz_kms_enable_atomic(k) != 0) {
        snprintf(err, err_len, "%s: the driver refuses the atomic cap", k->path);
        ovz_kms_close(k);
        return -1;
    }
    k->master = drmIsMaster(k->fd) || drmSetMaster(k->fd) == 0;
    if (need_master && !k->master) {
        snprintf(err, err_len,
                 "%s: another program is DRM master (the home, or a game): run this through ovz-run, "
                 "which stops the home for the test",
                 k->path);
        ovz_kms_close(k);
        return -1;
    }
    crtc = drmModeGetCrtc(k->fd, k->crtc_id);
    if (crtc) {
        if (crtc->mode_valid) {
            k->saved_mode = crtc->mode;
            k->saved_fb = crtc->buffer_id;
            k->have_saved = 1;
        }
        drmModeFreeCrtc(crtc);
    }
    return 0;
}

int ovz_kms_enable_atomic(ovz_kms* k) {
    if (k->atomic) return 0;
    if (drmSetClientCap(k->fd, DRM_CLIENT_CAP_ATOMIC, 1) != 0) return -1;
    k->atomic = 1;
    k->universal = 1; /* the atomic cap implies it */
    return 0;
}

void ovz_kms_restore(ovz_kms* k) {
    drmModeFB* fb;
    if (k->fd < 0 || !k->have_saved || !k->master || !k->saved_fb) return;
    fb = drmModeGetFB(k->fd, k->saved_fb);
    if (!fb) return; /* its owner is gone: the next master sets its own mode */
    drmModeFreeFB(fb);
    drmModeSetCrtc(k->fd, k->crtc_id, k->saved_fb, 0, 0, &k->conn_id, 1, &k->saved_mode);
}

void ovz_kms_close(ovz_kms* k) {
    if (k->fd >= 0) close(k->fd);
    k->fd = -1;
}

int ovz_dumb_create(int fd, uint32_t w, uint32_t h, uint32_t fourcc, ovz_dumb* d) {
    struct drm_mode_create_dumb creq;
    struct drm_mode_map_dumb mreq;
    uint32_t handles[4] = {0}, pitches[4] = {0}, offsets[4] = {0};
    memset(d, 0, sizeof(*d));
    memset(&creq, 0, sizeof(creq));
    creq.width = w;
    creq.height = h;
    creq.bpp = 32;
    if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) != 0) return -1;
    d->handle = creq.handle;
    d->pitch = creq.pitch;
    d->size = creq.size;
    d->w = w;
    d->h = h;
    d->fourcc = fourcc;
    memset(&mreq, 0, sizeof(mreq));
    mreq.handle = d->handle;
    if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) != 0) goto fail;
    d->map = mmap(NULL, (size_t)d->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)mreq.offset);
    if (d->map == MAP_FAILED) {
        d->map = NULL;
        goto fail;
    }
    handles[0] = d->handle;
    pitches[0] = d->pitch;
    if (drmModeAddFB2(fd, w, h, fourcc, handles, pitches, offsets, &d->fb_id, 0) != 0) goto fail;
    return 0;
fail:
    ovz_dumb_destroy(fd, d);
    return -1;
}

void ovz_dumb_destroy(int fd, ovz_dumb* d) {
    struct drm_mode_destroy_dumb dreq;
    if (d->map) munmap(d->map, (size_t)d->size);
    if (d->fb_id) drmModeRmFB(fd, d->fb_id);
    if (d->handle) {
        memset(&dreq, 0, sizeof(dreq));
        dreq.handle = d->handle;
        drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
    }
    memset(d, 0, sizeof(*d));
}

#define ADD(prop, val)                                                                  \
    do {                                                                                \
        if (!(prop)) return -1;                                                         \
        if (drmModeAtomicAddProperty(req, s->plane_id, (prop), (uint64_t)(val)) < 0) return -1; \
    } while (0)

int ovz_atomic_plane(drmModeAtomicReq* req, int fd, const ovz_plane_props* p, const ovz_plane_state* s,
                     uint32_t crtc_id) {
    (void)fd;
    if (!s->fb_id) {
        ADD(p->fb_id, 0);
        ADD(p->crtc_id, 0);
        return 0;
    }
    ADD(p->fb_id, s->fb_id);
    ADD(p->crtc_id, crtc_id);
    ADD(p->src_x, 0);
    ADD(p->src_y, 0);
    ADD(p->src_w, (uint64_t)s->src_w << 16);
    ADD(p->src_h, (uint64_t)s->src_h << 16);
    ADD(p->crtc_x, (uint64_t)(int64_t)s->x);
    ADD(p->crtc_y, (uint64_t)(int64_t)s->y);
    ADD(p->crtc_w, s->w);
    ADD(p->crtc_h, s->h);
    if (s->zpos >= 0 && p->zpos && p->zpos_mutable) ADD(p->zpos, s->zpos);
    if (s->rotation) {
        ADD(p->rotation, s->rotation);
    } else if (p->rotation) {
        /* A plane keeps its rotation when its program ends: a turned game's, or our own --rotate's. */
        ADD(p->rotation, DRM_MODE_ROTATE_0);
    }
    if (s->blend >= 0 && p->blend) {
        drmModePropertyRes* bp = drmModeGetProperty(fd, p->blend);
        uint64_t v = 0;
        int ok = ovz_prop_enum(bp, s->blend ? "Pre-multiplied" : "Coverage", &v);
        if (bp) drmModeFreeProperty(bp);
        if (!ok) return -1; /* else the plane would go on with the blend it was left with */
        ADD(p->blend, v);
    }
    return 0;
}

#undef ADD

int ovz_atomic_modeset(drmModeAtomicReq* req, ovz_kms* k, const drmModeModeInfo* mode, uint32_t* blob) {
    uint32_t mode_id = ovz_prop(k->fd, k->crtc_id, DRM_MODE_OBJECT_CRTC, "MODE_ID", NULL, NULL);
    uint32_t active = ovz_prop(k->fd, k->crtc_id, DRM_MODE_OBJECT_CRTC, "ACTIVE", NULL, NULL);
    uint32_t conn_crtc = ovz_prop(k->fd, k->conn_id, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", NULL, NULL);
    *blob = 0;
    if (!mode_id || !active || !conn_crtc) return -1;
    if (drmModeCreatePropertyBlob(k->fd, mode, sizeof(*mode), blob) != 0) return -1;
    if (drmModeAtomicAddProperty(req, k->crtc_id, mode_id, *blob) < 0) return -1;
    if (drmModeAtomicAddProperty(req, k->crtc_id, active, 1) < 0) return -1;
    if (drmModeAtomicAddProperty(req, k->conn_id, conn_crtc, k->crtc_id) < 0) return -1;
    return 0;
}
