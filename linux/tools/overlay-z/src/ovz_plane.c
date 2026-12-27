/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * ovz-plane: the menu-plane client of overlay.md section 12.
 *
 *   ovz-plane dump [--json]      Z0: every plane's type, possible CRTCs, formats with their
 *                                modifiers (IN_FORMATS), rotation, zpos, blend and alpha; the
 *                                connectors with their panel orientation; the CRTCs.
 *   ovz-plane commit [options]   Z1: one atomic commit of a game-like buffer on the game plane
 *                                and a menu above it, premultiplied or straight alpha, linear,
 *                                AFBC (rendered by the GPU) or a dumb buffer drawn by EGL on the
 *                                render node; TEST_ONLY first, then the real commit, then the
 *                                kernel log is watched for underflow while the picture is held.
 *
 * The menu's picture carries an alpha ramp over a black strip of the game's picture, with an
 * opaque reference ramp below it: blended the right way, the two rows look the same (ovz_core.h).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <drm_fourcc.h>

#include "egl_gbm.h"
#include "kms.h"
#include "ovz_core.h"

static volatile sig_atomic_t g_stop;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void usage(void) {
    fputs("usage: ovz-plane dump [--json] [--device /dev/dri/cardN]\n"
          "       ovz-plane commit [--menu-plane ID|auto|primary] [--game-plane ID|primary] [--zpos N]\n"
          "                        [--alpha premul|straight|both] [--menu-buffer linear|afbc|render-node]\n"
          "                        [--game-buffer linear|afbc] [--rotate 0|90|180|270] [--hold SECS]\n"
          "                        [--render-node PATH] [--device /dev/dri/cardN] [--connector NAME]\n"
          "Z0 and Z1 of docs/linux/overlay.md section 12.\n",
          stderr);
}

/* ---- dump (Z0) --------------------------------------------------------------------------- */

static const char* plane_type_name(int t) {
    switch (t) {
    case DRM_PLANE_TYPE_PRIMARY:
        return "primary";
    case DRM_PLANE_TYPE_OVERLAY:
        return "overlay";
    case DRM_PLANE_TYPE_CURSOR:
        return "cursor";
    default:
        return "unknown";
    }
}

static void json_str(const char* s) {
    putchar('"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') putchar('\\');
        if ((unsigned char)*s < 0x20) {
            printf("\\u%04x", (unsigned char)*s);
        } else {
            putchar(*s);
        }
    }
    putchar('"');
}

/* The names an enum or bitmask property offers, space separated. */
static void enum_names(const drmModePropertyRes* p, char* out, size_t len) {
    int i;
    out[0] = 0;
    for (i = 0; p && i < p->count_enums; i++) {
        size_t used = strlen(out);
        snprintf(out + used, len - used, "%s%s", used ? " " : "", p->enums[i].name);
    }
}

/* The name of an enum property's current VALUE. */
static const char* enum_value_name(const drmModePropertyRes* p, uint64_t value) {
    int i;
    for (i = 0; p && i < p->count_enums; i++) {
        if (p->enums[i].value == value) return p->enums[i].name;
    }
    return "?";
}

static void dump_plane(int fd, drmModeRes* res, uint32_t id, int json, int first) {
    drmModePlane* p = drmModeGetPlane(fd, id);
    drmModePropertyRes* rot = NULL;
    drmModePropertyRes* zp = NULL;
    drmModePropertyRes* blend = NULL;
    drmModePropertyRes* alpha = NULL;
    uint64_t blob_id = 0, zval = 0, bval = 0, rval = 0;
    drmModePropertyBlobRes* blob = NULL;
    char names[512], buf[64];
    uint32_t i;
    int j, type = ovz_plane_type(fd, id);
    if (!p) return;
    ovz_prop(fd, id, DRM_MODE_OBJECT_PLANE, "rotation", &rval, &rot);
    ovz_prop(fd, id, DRM_MODE_OBJECT_PLANE, "zpos", &zval, &zp);
    ovz_prop(fd, id, DRM_MODE_OBJECT_PLANE, "pixel blend mode", &bval, &blend);
    ovz_prop(fd, id, DRM_MODE_OBJECT_PLANE, "alpha", NULL, &alpha);
    if (ovz_prop(fd, id, DRM_MODE_OBJECT_PLANE, "IN_FORMATS", &blob_id, NULL) && blob_id) {
        blob = drmModeGetPropertyBlob(fd, (uint32_t)blob_id);
    }
    if (json) {
        printf("%s\n    {\"id\": %u, \"type\": \"%s\", \"possible_crtcs\": [", first ? "" : ",", id,
               plane_type_name(type));
        for (j = 0; j < res->count_crtcs; j++) {
            if (p->possible_crtcs & (1u << j)) printf("%s%u", (p->possible_crtcs & ((1u << j) - 1)) ? ", " : "", res->crtcs[j]);
        }
        printf("], \"crtc\": %u, \"fb\": %u, \"formats\": {", p->crtc_id, p->fb_id);
        for (i = 0; i < p->count_formats; i++) {
            uint64_t mods[64];
            char fc[5];
            int n, k;
            ovz_fourcc_name(p->formats[i], fc);
            printf("%s\"%s\": [", i ? ", " : "", fc);
            n = blob ? ovz_in_formats_mods(blob->data, blob->length, p->formats[i], mods, 64) : 1;
            if (!blob) mods[0] = DRM_FORMAT_MOD_LINEAR;
            for (k = 0; k < n && k < 64; k++) {
                ovz_mod_name(mods[k], buf, sizeof(buf));
                printf("%s", k ? ", " : "");
                json_str(buf);
            }
            printf("]");
        }
        printf("}");
        enum_names(rot, names, sizeof(names));
        printf(", \"rotation\": ");
        json_str(names);
        if (zp) {
            printf(", \"zpos\": {\"value\": %llu, \"min\": %llu, \"max\": %llu, \"immutable\": %s}",
                   (unsigned long long)zval,
                   (unsigned long long)(zp->count_values >= 2 ? zp->values[0] : zval),
                   (unsigned long long)(zp->count_values >= 2 ? zp->values[1] : zval),
                   (zp->flags & DRM_MODE_PROP_IMMUTABLE) ? "true" : "false");
        }
        enum_names(blend, names, sizeof(names));
        printf(", \"pixel_blend_mode\": ");
        json_str(names);
        printf(", \"alpha\": %s}", alpha ? "true" : "false");
    } else {
        printf("plane %u: %s, possible CRTCs:", id, plane_type_name(type));
        for (j = 0; j < res->count_crtcs; j++) {
            if (p->possible_crtcs & (1u << j)) printf(" %u", res->crtcs[j]);
        }
        printf("; now on CRTC %u, FB %u\n", p->crtc_id, p->fb_id);
        for (i = 0; i < p->count_formats; i++) {
            uint64_t mods[64];
            char fc[5];
            int n, k;
            ovz_fourcc_name(p->formats[i], fc);
            printf("  %s:", fc);
            n = blob ? ovz_in_formats_mods(blob->data, blob->length, p->formats[i], mods, 64) : 1;
            if (!blob) mods[0] = DRM_FORMAT_MOD_LINEAR;
            for (k = 0; k < n && k < 64; k++) {
                ovz_mod_name(mods[k], buf, sizeof(buf));
                printf(" %s", buf);
            }
            printf("%s\n", blob ? "" : " (no IN_FORMATS: linear)");
        }
        enum_names(rot, names, sizeof(names));
        printf("  rotation: %s\n", rot ? names : "(no property)");
        if (zp) {
            if (zp->flags & DRM_MODE_PROP_IMMUTABLE) {
                printf("  zpos: %llu (immutable)\n", (unsigned long long)zval);
            } else {
                printf("  zpos: %llu, range %llu..%llu\n", (unsigned long long)zval,
                       (unsigned long long)(zp->count_values >= 2 ? zp->values[0] : 0),
                       (unsigned long long)(zp->count_values >= 2 ? zp->values[1] : 0));
            }
        } else {
            printf("  zpos: (no property)\n");
        }
        enum_names(blend, names, sizeof(names));
        printf("  pixel blend mode: %s%s%s\n", blend ? names : "(no property)", blend ? "; now " : "",
               blend ? enum_value_name(blend, bval) : "");
        printf("  alpha: %s\n", alpha ? "yes" : "(no property)");
    }
    if (blob) drmModeFreePropertyBlob(blob);
    if (rot) drmModeFreeProperty(rot);
    if (zp) drmModeFreeProperty(zp);
    if (blend) drmModeFreeProperty(blend);
    if (alpha) drmModeFreeProperty(alpha);
    drmModeFreePlane(p);
}

static int cmd_dump(int argc, char** argv) {
    const char* device = NULL;
    char path[32];
    int json = 0, i, fd = -1;
    drmModeRes* res;
    drmModePlaneRes* pr;
    for (i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--json")) {
            json = 1;
        } else if (!strcmp(argv[i], "--device") && i + 1 < argc) {
            device = argv[++i];
        } else {
            usage();
            return 2;
        }
    }
    if (!json) ovz_check_banner(stdout, "Z0");
    if (device) {
        fd = open(device, O_RDWR | O_CLOEXEC);
    } else {
        for (i = 0; i < 8 && fd < 0; i++) {
            snprintf(path, sizeof(path), "/dev/dri/card%d", i);
            fd = open(path, O_RDWR | O_CLOEXEC);
            if (fd >= 0) {
                res = drmModeGetResources(fd);
                if (!res) {
                    close(fd);
                    fd = -1;
                } else {
                    drmModeFreeResources(res);
                    device = path;
                }
            }
        }
    }
    if (fd < 0) {
        fprintf(stderr, "ovz-plane: no KMS device%s%s\n", device ? ": " : "", device ? device : "");
        return 1;
    }
    /* Read only: no master needed. The universal planes cap shows the primary and cursor planes. */
    drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1);
    res = drmModeGetResources(fd);
    pr = drmModeGetPlaneResources(fd);
    if (!res || !pr) {
        fprintf(stderr, "ovz-plane: no KMS resources on %s\n", device);
        return 1;
    }
    if (json) {
        printf("{\"device\": ");
        json_str(device);
        printf(", \"crtcs\": [");
    } else {
        printf("device: %s\n", device);
    }
    for (i = 0; i < res->count_crtcs; i++) {
        drmModeCrtc* c = drmModeGetCrtc(fd, res->crtcs[i]);
        if (!c) continue;
        if (json) {
            printf("%s{\"id\": %u, \"index\": %d, \"active\": %s, \"mode\": \"%ux%u@%u\", \"fb\": %u}", i ? ", " : "",
                   c->crtc_id, i, c->mode_valid ? "true" : "false", c->mode.hdisplay, c->mode.vdisplay,
                   c->mode.vrefresh, c->buffer_id);
        } else {
            printf("crtc %u (index %d): %s %ux%u@%u, FB %u\n", c->crtc_id, i, c->mode_valid ? "active" : "off",
                   c->mode.hdisplay, c->mode.vdisplay, c->mode.vrefresh, c->buffer_id);
        }
        drmModeFreeCrtc(c);
    }
    if (json) printf("], \"connectors\": [");
    for (i = 0; i < res->count_connectors; i++) {
        drmModeConnector* c = drmModeGetConnector(fd, res->connectors[i]);
        drmModePropertyRes* orient = NULL;
        uint64_t oval = 0;
        uint32_t crtc = 0;
        char name[32];
        int k, pref = -1;
        if (!c) continue;
        ovz_connector_name(c, name, sizeof(name));
        ovz_prop(fd, c->connector_id, DRM_MODE_OBJECT_CONNECTOR, "panel orientation", &oval, &orient);
        {
            uint64_t v = 0;
            if (ovz_prop(fd, c->connector_id, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", &v, NULL)) crtc = (uint32_t)v;
        }
        for (k = 0; k < c->count_modes; k++) {
            if (c->modes[k].type & DRM_MODE_TYPE_PREFERRED) pref = k;
        }
        if (pref < 0 && c->count_modes > 0) pref = 0;
        if (json) {
            printf("%s{\"id\": %u, \"name\": ", i ? ", " : "", c->connector_id);
            json_str(name);
            printf(", \"connected\": %s, \"crtc\": %u, \"preferred\": \"", c->connection == DRM_MODE_CONNECTED ? "true" : "false",
                   crtc);
            if (pref >= 0) printf("%ux%u@%u", c->modes[pref].hdisplay, c->modes[pref].vdisplay, c->modes[pref].vrefresh);
            printf("\", \"panel_orientation\": ");
            json_str(orient ? enum_value_name(orient, oval) : "");
            printf("}");
        } else {
            printf("connector %u %s: %s, CRTC %u", c->connector_id, name,
                   c->connection == DRM_MODE_CONNECTED ? "connected" : "not connected", crtc);
            if (pref >= 0) {
                printf(", preferred %ux%u@%u (%d modes)", c->modes[pref].hdisplay, c->modes[pref].vdisplay,
                       c->modes[pref].vrefresh, c->count_modes);
            }
            printf(", panel orientation: %s\n", orient ? enum_value_name(orient, oval) : "(no property)");
        }
        if (orient) drmModeFreeProperty(orient);
        drmModeFreeConnector(c);
    }
    if (json) printf("], \"planes\": [");
    for (i = 0; i < (int)pr->count_planes; i++) dump_plane(fd, res, pr->planes[i], json, i == 0);
    if (json) printf("\n  ]}\n");
    drmModeFreePlaneResources(pr);
    drmModeFreeResources(res);
    close(fd);
    if (!json) {
        printf("\nrecord: copy this into docs/linux/overlay.md table 4.3's family row; compare with "
               "`modetest -p` and the expectations in Z0's row\n");
    }
    return 0;
}

/* ---- commit (Z1) ------------------------------------------------------------------------- */

static struct {
    const char* device;
    const char* connector;
    const char* menu_plane;
    const char* game_plane;
    const char* render_node;
    int64_t zpos;
    int alpha; /* 1 premul, 0 straight, 2 both */
    enum { BUF_LINEAR, BUF_AFBC, BUF_RENDER_NODE } menu_buffer, game_buffer;
    int rotate;
    double hold;
} copt = {NULL, NULL, "auto", "primary", NULL, -1, 2, BUF_LINEAR, BUF_LINEAR, 0, 10};

static int parse_plane(const ovz_kms* k, const char* s, uint32_t primary, uint32_t* out) {
    if (!strcmp(s, "primary")) {
        *out = primary;
        return primary != 0;
    }
    if (!strcmp(s, "auto")) {
        *out = 0;
        return 1;
    }
    (void)k;
    return ovz_parse_u32(s, out);
}

/* The AFBC modifiers PLANE offers for FOURCC, up to MAX. */
static int afbc_mods(int fd, uint32_t plane, uint32_t fourcc, uint64_t* out, int max) {
    uint64_t all[64];
    int n = ovz_plane_mods(fd, plane, fourcc, all, 64), i, m = 0;
    for (i = 0; i < n && i < 64; i++) {
        if (ovz_mod_is_afbc(all[i]) && m < max) out[m++] = all[i];
    }
    return m;
}

/* Watches /dev/kmsg (opened at its end before the commit) for SECS; returns the display errors. */
static int watch_kmsg(int kfd, double secs) {
    double until = ovz_now_ms() + secs * 1000.0;
    int bad = 0;
    char rec[2048];
    while (!g_stop && ovz_now_ms() < until) {
        struct pollfd p;
        p.fd = kfd;
        p.events = POLLIN;
        if (kfd < 0) {
            usleep(100000);
            continue;
        }
        if (poll(&p, 1, 200) <= 0) continue;
        for (;;) {
            ssize_t n = read(kfd, rec, sizeof(rec) - 1);
            uint64_t us;
            const char* msg;
            if (n <= 0) break; /* EAGAIN, or EPIPE for overwritten records: read on */
            rec[n] = 0;
            if (ovz_kmsg_parse(rec, &us, &msg) && ovz_kmsg_is_display_error(msg)) {
                printf("kernel log at %.3f s: %s", (double)us / 1e6, msg);
                if (msg[0] && msg[strlen(msg) - 1] != '\n') putchar('\n');
                bad++;
            }
        }
    }
    return bad;
}

static ovz_zpos zpos_of(uint32_t plane, const ovz_plane_props* p) {
    ovz_zpos z;
    z.plane_id = plane;
    z.has = p->zpos != 0;
    z.settable = p->zpos_mutable;
    z.now = (int64_t)p->zpos_now;
    z.min = (int64_t)p->zpos_min;
    z.max = (int64_t)p->zpos_max;
    return z;
}

static void print_zpos(const char* who, const ovz_zpos* z, int64_t set) {
    if (!z->has) {
        printf("%s (no property)", who);
    } else {
        printf("%s %lld%s", who, (long long)(set >= 0 ? set : z->now), z->settable ? "" : " (immutable)");
    }
}

/* Fills the menu buffer for one alpha form. Returns the framebuffer, 0 on failure. */
typedef struct {
    ovz_dumb dumb;
    ovz_egl egl;
    struct gbm_bo* bo;
    uint64_t modifier;
    uint32_t fb;
} menu_buf;

static void menu_buf_free(int fd, menu_buf* m) {
    if (m->bo) gbm_surface_release_buffer(m->egl.surf, m->bo);
    if (m->egl.gbm || m->egl.own_fd >= 0) ovz_egl_close(&m->egl);
    if (m->dumb.handle) ovz_dumb_destroy(fd, &m->dumb);
    memset(m, 0, sizeof(*m));
    m->egl.own_fd = -1;
}

static int make_menu(ovz_kms* k, uint32_t plane, uint32_t w, uint32_t h, int premul, menu_buf* m, char* err,
                     size_t err_len) {
    ovz_rect r[32];
    int n = ovz_menu_rects(w, h, premul, 230, 0, r, 32);
    memset(m, 0, sizeof(*m));
    m->egl.own_fd = -1;
    if (n > 32) n = 32;
    if (copt.menu_buffer == BUF_AFBC) {
        uint64_t mods[16];
        int nm = afbc_mods(k->fd, plane, DRM_FORMAT_ARGB8888, mods, 16);
        if (nm <= 0) {
            snprintf(err, err_len, "plane %u offers no AFBC modifier for ARGB8888", plane);
            return -1;
        }
        if (ovz_egl_window(&m->egl, k->fd, w, h, GBM_FORMAT_ARGB8888, mods, (unsigned)nm, err, err_len) != 0) return -1;
        ovz_gl_paint(r, n, w, h, 1, 0x00000000u);
        if (ovz_egl_present(&m->egl, k->fd, &m->bo, &m->fb, &m->modifier) != 0) {
            snprintf(err, err_len, "no AFBC framebuffer (eglSwapBuffers or ADDFB2 refused)");
            return -1;
        }
        return 0;
    }
    if (ovz_dumb_create(k->fd, w, h, DRM_FORMAT_ARGB8888, &m->dumb) != 0) {
        snprintf(err, err_len, "dumb buffer: %s", strerror(errno));
        return -1;
    }
    m->fb = m->dumb.fb_id;
    m->modifier = DRM_FORMAT_MOD_LINEAR;
    if (copt.menu_buffer == BUF_RENDER_NODE) {
        int prime = -1, rc;
        if (drmPrimeHandleToFD(k->fd, m->dumb.handle, DRM_CLOEXEC | DRM_RDWR, &prime) != 0) {
            snprintf(err, err_len, "PRIME export of the dumb buffer: %s", strerror(errno));
            return -1;
        }
        if (ovz_egl_surfaceless(&m->egl, copt.render_node, err, err_len) != 0) {
            close(prime);
            return -1;
        }
        rc = ovz_egl_paint_dmabuf(&m->egl, prime, w, h, m->dumb.pitch, DRM_FORMAT_ARGB8888, r, n, err, err_len);
        close(prime);
        return rc;
    }
    {
        ovz_image im;
        im.px = (uint32_t*)m->dumb.map;
        im.stride = m->dumb.pitch / 4;
        im.w = w;
        im.h = h;
        ovz_menu_frame(&im, premul, 230, 0);
    }
    return 0;
}

static int run_commit(ovz_kms* k, uint32_t game_plane, uint32_t menu_plane, uint32_t game_fb, int premul) {
    ovz_plane_props gp, mp;
    ovz_plane_state gs, ms;
    ovz_zpos gz, mz;
    ovz_order order;
    menu_buf m;
    drmModeAtomicReq* req = NULL;
    drmModePlaneRes* pr;
    uint32_t blob = 0, w = k->mode.hdisplay, h = k->mode.vdisplay, bw = w, bh = h, i;
    char err[256] = "", modname[64];
    int test_rc, rc, bad, kfd, ok = 1;
    uint64_t rot = 0;

    printf("\n-- alpha %s --\n", premul ? "premultiplied (Nano's form)" : "straight");
    ovz_plane_props_load(k->fd, game_plane, &gp);
    if (ovz_plane_props_load(k->fd, menu_plane, &mp) != 0) {
        printf("result: FAIL: plane %u has no FB_ID or CRTC_ID\n", menu_plane);
        return 0;
    }
    if (copt.rotate == 90 || copt.rotate == 270) {
        bw = h;
        bh = w;
    }
    if (copt.rotate) {
        drmModePropertyRes* rp = mp.rotation ? drmModeGetProperty(k->fd, mp.rotation) : NULL;
        char name[16];
        snprintf(name, sizeof(name), "rotate-%d", copt.rotate);
        if (!rp || !ovz_prop_enum(rp, name, &rot)) {
            printf("result: FAIL: plane %u offers no %s\n", menu_plane, name);
            if (rp) drmModeFreeProperty(rp);
            return 0;
        }
        drmModeFreeProperty(rp);
    }
    if (make_menu(k, menu_plane, bw, bh, premul, &m, err, sizeof(err)) != 0) {
        printf("result: FAIL: the menu buffer: %s\n", err);
        menu_buf_free(k->fd, &m);
        return 0;
    }
    ovz_mod_name(m.modifier, modname, sizeof(modname));
    printf("menu plane %u: %ux%u ARGB8888, %s, %s, rotation %d\n", menu_plane, bw, bh, modname,
           copt.menu_buffer == BUF_RENDER_NODE ? "drawn by EGL on the render node into a dumb buffer"
           : copt.menu_buffer == BUF_AFBC     ? "rendered by the GPU"
                                              : "drawn by the CPU",
           copt.rotate);
    if (!mp.blend) printf("menu plane %u has no pixel blend mode property: the driver's own blend applies\n", menu_plane);

    req = drmModeAtomicAlloc();
    if (!req || ovz_atomic_modeset(req, k, &k->mode, &blob) != 0) {
        printf("result: FAIL: no atomic mode set (MODE_ID, ACTIVE or the connector's CRTC_ID missing)\n");
        ok = 0;
        goto out;
    }
    /* every other plane on this CRTC off, so only the two of the test show */
    pr = drmModeGetPlaneResources(k->fd);
    for (i = 0; pr && i < pr->count_planes; i++) {
        drmModePlane* p = drmModeGetPlane(k->fd, pr->planes[i]);
        if (p && p->crtc_id == k->crtc_id && p->plane_id != game_plane && p->plane_id != menu_plane) {
            ovz_plane_props op;
            ovz_plane_state off;
            memset(&off, 0, sizeof(off));
            off.plane_id = p->plane_id;
            if (ovz_plane_props_load(k->fd, p->plane_id, &op) == 0) ovz_atomic_plane(req, k->fd, &op, &off, k->crtc_id);
        }
        if (p) drmModeFreePlane(p);
    }
    if (pr) drmModeFreePlaneResources(pr);
    memset(&gs, 0, sizeof(gs));
    gs.plane_id = game_plane;
    gs.fb_id = game_fb;
    gs.w = gs.src_w = w;
    gs.h = gs.src_h = h;
    gs.blend = -1;
    memset(&ms, 0, sizeof(ms));
    ms.plane_id = menu_plane;
    ms.fb_id = m.fb;
    ms.w = w;
    ms.h = h;
    ms.src_w = bw;
    ms.src_h = bh;
    ms.rotation = rot;
    ms.blend = premul;
    gz = zpos_of(game_plane, &gp);
    mz = zpos_of(menu_plane, &mp);
    order = ovz_plane_order(&gz, &mz, copt.zpos);
    gs.zpos = order.game;
    ms.zpos = order.menu;
    if (ovz_atomic_plane(req, k->fd, &gp, &gs, k->crtc_id) != 0 ||
        ovz_atomic_plane(req, k->fd, &mp, &ms, k->crtc_id) != 0) {
        printf("result: FAIL: a plane lacks a property the commit needs, or its pixel blend mode offers no \"%s\"\n",
               premul ? "Pre-multiplied" : "Coverage");
        ok = 0;
        goto out;
    }
    print_zpos("zpos: game", &gz, order.game);
    print_zpos(", menu", &mz, order.menu);
    putchar('\n');
    if (order.above == 0) {
        printf("fail: the menu plane is under the game's: try another --menu-plane or --zpos\n");
        ok = 0;
    } else if (order.above < 0) {
        printf("the driver's own order applies: look whether the menu is above the game\n");
    }

    test_rc = drmModeAtomicCommit(k->fd, req, DRM_MODE_ATOMIC_TEST_ONLY | DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
    printf("TEST_ONLY: %s\n", test_rc == 0 ? "accepted" : strerror(errno));
    if (test_rc != 0) {
        ok = 0;
        goto out;
    }
    kfd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (kfd >= 0) lseek(kfd, 0, SEEK_END);
    rc = drmModeAtomicCommit(k->fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
    printf("commit: %s\n", rc == 0 ? "shown" : strerror(errno));
    if (rc != 0) {
        ok = 0;
        if (kfd >= 0) close(kfd);
        goto out;
    }
    printf("look, for %.0f s: the scrim dims the top half; the panel and its translucent box sit above the game;\n"
           "  the white alpha ramp over the black strip matches the grey reference ramp below it (it is darker\n"
           "  if the plane treats premultiplied colour as straight, brighter the other way); the corners are red\n"
           "  top left, green top right, blue bottom left, white bottom right, and the yellow arrow points up%s\n",
           copt.hold, copt.rotate ? "\n  (rotated: the menu's ramp lands elsewhere; record where and which way up)" : "");
    if (kfd < 0) {
        printf("fail: /dev/kmsg not readable: the kernel log was not watched\n");
        ok = 0;
    }
    bad = watch_kmsg(kfd, copt.hold);
    if (kfd >= 0) {
        close(kfd);
        printf("kernel log: %d display errors while held\n", bad);
    }
    if (bad) ok = 0;
    printf("record: alpha %s %s on plane %u (%s)\n", premul ? "premultiplied" : "straight",
           mp.blend ? (premul ? "\"Pre-multiplied\"" : "\"Coverage\"") : "(no blend property)", menu_plane, modname);
out:
    if (req) drmModeAtomicFree(req);
    if (blob) drmModeDestroyPropertyBlob(k->fd, blob);
    menu_buf_free(k->fd, &m);
    return ok;
}

static int cmd_commit(int argc, char** argv) {
    ovz_kms k;
    char err[256] = "", modname[64];
    uint32_t primary, game_plane = 0, menu_plane = 0;
    ovz_dumb game;
    ovz_egl gegl;
    struct gbm_bo* gbo = NULL;
    uint32_t game_fb = 0;
    uint64_t game_mod = DRM_FORMAT_MOD_LINEAR;
    int i, ok = 1, form;
    memset(&game, 0, sizeof(game));
    memset(&gegl, 0, sizeof(gegl));
    gegl.own_fd = -1;
    for (i = 0; i < argc; i++) {
        const char* a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!v) {
            usage();
            return 2;
        }
        i++;
        if (!strcmp(a, "--menu-plane")) {
            copt.menu_plane = v;
        } else if (!strcmp(a, "--game-plane")) {
            copt.game_plane = v;
        } else if (!strcmp(a, "--zpos")) {
            uint32_t z;
            if (!ovz_parse_u32(v, &z)) return 2;
            copt.zpos = z;
        } else if (!strcmp(a, "--alpha")) {
            if (!strcmp(v, "premul")) {
                copt.alpha = 1;
            } else if (!strcmp(v, "straight")) {
                copt.alpha = 0;
            } else if (!strcmp(v, "both")) {
                copt.alpha = 2;
            } else {
                usage();
                return 2;
            }
        } else if (!strcmp(a, "--menu-buffer") || !strcmp(a, "--game-buffer")) {
            int menu = !strcmp(a, "--menu-buffer");
            if (!strcmp(v, "linear")) {
                if (menu) copt.menu_buffer = BUF_LINEAR;
                else copt.game_buffer = BUF_LINEAR;
            } else if (!strcmp(v, "afbc")) {
                if (menu) copt.menu_buffer = BUF_AFBC;
                else copt.game_buffer = BUF_AFBC;
            } else if (menu && !strcmp(v, "render-node")) {
                copt.menu_buffer = BUF_RENDER_NODE;
            } else {
                usage();
                return 2;
            }
        } else if (!strcmp(a, "--rotate")) {
            uint32_t r;
            if (!ovz_parse_u32(v, &r) || (r != 0 && r != 90 && r != 180 && r != 270)) return 2;
            copt.rotate = (int)r;
        } else if (!strcmp(a, "--hold")) {
            if (!ovz_parse_double(v, &copt.hold) || copt.hold < 0) return 2;
        } else if (!strcmp(a, "--render-node")) {
            copt.render_node = v;
        } else if (!strcmp(a, "--device")) {
            copt.device = v;
        } else if (!strcmp(a, "--connector")) {
            copt.connector = v;
        } else {
            usage();
            return 2;
        }
    }
    ovz_check_banner(stdout, "Z1");
    if (ovz_kms_open(&k, copt.device, copt.connector, 1, 1, err, sizeof(err)) != 0) {
        fprintf(stderr, "ovz-plane: %s\n", err);
        return 1;
    }
    primary = ovz_primary_plane(&k);
    if (!parse_plane(&k, copt.game_plane, primary, &game_plane) || !game_plane) {
        fprintf(stderr, "ovz-plane: no game plane (%s)\n", copt.game_plane);
        return 1;
    }
    if (!parse_plane(&k, copt.menu_plane, primary, &menu_plane)) {
        fprintf(stderr, "ovz-plane: bad --menu-plane %s\n", copt.menu_plane);
        return 1;
    }
    if (!menu_plane) {
        menu_plane = ovz_overlay_plane(&k, DRM_FORMAT_ARGB8888, copt.menu_buffer != BUF_AFBC, game_plane);
        if (!menu_plane) {
            fprintf(stderr, "ovz-plane: no overlay plane on this CRTC takes %s ARGB8888: give --menu-plane\n",
                    copt.menu_buffer == BUF_AFBC ? "AFBC" : "linear");
            return 1;
        }
    }
    if (menu_plane == game_plane) {
        /* One request keeps a property's last value: the menu alone would show, and pass. */
        fprintf(stderr, "ovz-plane: plane %u is both the game's and the menu's: give --game-plane too\n", menu_plane);
        return 1;
    }
    printf("output: %s %ux%u on %s; game plane %u, menu plane %u\n", k.conn_name, k.mode.hdisplay,
           k.mode.vdisplay, k.path, game_plane, menu_plane);

    /* The game's picture, once: linear by the CPU, or AFBC rendered by the GPU (a game on Cluster0). */
    if (copt.game_buffer == BUF_AFBC) {
        uint64_t mods[16];
        ovz_rect r[OVZ_GAME_RECTS_MAX + 1 + OVZ_RAMP_STEPS];
        int n = ovz_game_rects(k.mode.hdisplay, k.mode.vdisplay, 0, 0, r, OVZ_GAME_RECTS_MAX);
        int nm = afbc_mods(k.fd, game_plane, DRM_FORMAT_XRGB8888, mods, 16);
        if (n > OVZ_GAME_RECTS_MAX) n = OVZ_GAME_RECTS_MAX;
        n += ovz_game_z1_rects(k.mode.hdisplay, k.mode.vdisplay, r + n, 1 + OVZ_RAMP_STEPS);
        if (nm <= 0) {
            fprintf(stderr, "ovz-plane: plane %u offers no AFBC modifier for XRGB8888\n", game_plane);
            return 1;
        }
        if (ovz_egl_window(&gegl, k.fd, k.mode.hdisplay, k.mode.vdisplay, GBM_FORMAT_XRGB8888, mods, (unsigned)nm,
                           err, sizeof(err)) != 0) {
            fprintf(stderr, "ovz-plane: the game's AFBC buffer: %s\n", err);
            return 1;
        }
        ovz_gl_paint(r, n, k.mode.hdisplay, k.mode.vdisplay, 1, 0xff000000u);
        if (ovz_egl_present(&gegl, k.fd, &gbo, &game_fb, &game_mod) != 0) {
            fprintf(stderr, "ovz-plane: the game's AFBC framebuffer was refused\n");
            return 1;
        }
    } else {
        ovz_image im;
        if (ovz_dumb_create(k.fd, k.mode.hdisplay, k.mode.vdisplay, DRM_FORMAT_XRGB8888, &game) != 0) {
            fprintf(stderr, "ovz-plane: dumb buffer: %s\n", strerror(errno));
            return 1;
        }
        im.px = (uint32_t*)game.map;
        im.stride = game.pitch / 4;
        im.w = game.w;
        im.h = game.h;
        ovz_game_z1(&im);
        game_fb = game.fb_id;
    }
    ovz_mod_name(game_mod, modname, sizeof(modname));
    printf("game plane %u: XRGB8888, %s\n", game_plane, modname);

    for (form = 1; form >= 0 && !g_stop; form--) {
        if (copt.alpha != 2 && copt.alpha != form) continue;
        ok &= run_commit(&k, game_plane, menu_plane, game_fb, form);
    }
    printf("\nresult: %s (the machine part: TEST_ONLY, the commit and the kernel log; the picture is yours to "
           "judge and record in table 4.3)\n",
           !ok ? "FAIL" : g_stop ? "NOT FINISHED, stopped early" : "PASS");
    if (gbo) gbm_surface_release_buffer(gegl.surf, gbo);
    if (gegl.gbm) ovz_egl_close(&gegl);
    if (game.handle) ovz_dumb_destroy(k.fd, &game);
    ovz_kms_close(&k);
    return ok && !g_stop ? 0 : 1;
}

int main(int argc, char** argv) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    if (argc >= 2 && !strcmp(argv[1], "dump")) return cmd_dump(argc - 2, argv + 2);
    if (argc >= 2 && !strcmp(argv[1], "commit")) return cmd_commit(argc - 2, argv + 2);
    usage();
    return 2;
}
