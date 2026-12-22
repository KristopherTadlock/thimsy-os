/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The turn the hook owns (docs/linux/DECISIONS.md CU-TURN-1), on the kernel's virtual display driver: a
 * program with the hook preloaded shows a known picture on a panel "mounted sideways", the display's
 * output is read back through a writeback connector, and every pixel is compared with a reference worked
 * out here on the CPU. run.sh runs it once per case, with the environment a launch would have.
 *
 *   turned_vkms <card> <shape> <path> <extra> <folder for pictures of a failure>
 *
 *   shape  mesa    a Vulkan driver's display (wsi_display): atomic, a TEST_ONLY commit per image, the
 *                  primary plane and the whole rectangle in every commit
 *          legacy  RetroArch: drmModeSetCrtc and drmModePageFlip
 *   path   plane, overlay, copy, or none (THIMSY_PANEL_ROTATION=0): what must have shown the frame
 *   extra  -        frames alone, then the descriptor given back
 *          menu     the Quick Menu over the frame, and gone again
 *          shader   a one-pass preset that inverts the colours
 *          live     the live orientation: half a turn on (exact), and a quarter (fitted, with bars)
 *          recreate new images in another format
 *          restore  what was on screen before is put back (legacy)
 *
 * The panel is 480x640 at 90 and 270 degrees and 640x480 at 0 and 180: vkms lists landscape modes only, so
 * the program passes the 640x480 it draws at and the hook must make the panel's own mode of it. The
 * writeback commits use ioctl(2) directly, which the hook does not see. */
#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <linux/dma-buf.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "thimsy/plane.h"

#define W 640
#define H 480
#define DIE(...) (fprintf(stderr, "turned_vkms: " __VA_ARGS__), fputc('\n', stderr), exit(1))
#define NEED(cond, ...) do { if (!(cond)) DIE(__VA_ARGS__); } while (0)

static int (*p_turn_fd)(int, int);
static void (*p_set_rotation)(int);

static int g_fd, g_deg /* clockwise, the launch's */, g_total /* with a live turn */;
static int g_pw, g_ph;  /* the panel */
static uint32_t g_conn, g_crtc, g_primary, g_wb;
static drmModeModeInfo g_mode; /* as the program sees it: 640x480 */
static const char* g_dir;

/* ---- ioctls behind the hook's back ---------------------------------------------------------------- */

static int raw(unsigned long req, void* arg) {
    int r;
    do r = ioctl(g_fd, req, arg);
    while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r == -1 ? -errno : r;
}

static uint32_t prop(uint32_t obj, uint32_t type, const char* name, uint64_t* value) {
    drmModeObjectPropertiesPtr o = drmModeObjectGetProperties(g_fd, obj, type);
    uint32_t i, id = 0;
    for (i = 0; o != NULL && i < o->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(g_fd, o->props[i]);
        if (p != NULL && strcmp(p->name, name) == 0) {
            id = p->prop_id;
            if (value != NULL) *value = o->prop_values[i];
        }
        if (p != NULL) drmModeFreeProperty(p);
    }
    if (o != NULL) drmModeFreeObjectProperties(o);
    return id;
}

typedef struct {
    uint32_t fb, handle, w, h, stride;
    uint32_t* px;
} image;

static image make_image(uint32_t w, uint32_t h, uint32_t format, int behind) {
    struct drm_mode_create_dumb cd = {.width = w, .height = h, .bpp = 32};
    struct drm_mode_map_dumb md = {0};
    image m = {.w = w, .h = h};
    NEED(raw(DRM_IOCTL_MODE_CREATE_DUMB, &cd) == 0, "no dumb buffer");
    m.handle = md.handle = cd.handle;
    m.stride = cd.pitch / 4;
    NEED(raw(DRM_IOCTL_MODE_MAP_DUMB, &md) == 0, "no map");
    m.px = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, g_fd, (off_t)md.offset);
    NEED(m.px != MAP_FAILED, "mmap: %s", strerror(errno));
    memset(m.px, 0, cd.size);
    if (behind) {
        struct drm_mode_fb_cmd2 f = {.width = w, .height = h, .pixel_format = format};
        f.handles[0] = cd.handle;
        f.pitches[0] = cd.pitch;
        NEED(raw(DRM_IOCTL_MODE_ADDFB2, &f) == 0, "no framebuffer");
        m.fb = f.fb_id;
    } else {
        uint32_t handles[4] = {cd.handle, 0, 0, 0}, pitches[4] = {cd.pitch, 0, 0, 0}, offsets[4] = {0};
        NEED(drmModeAddFB2(g_fd, w, h, format, handles, pitches, offsets, &m.fb, 0) == 0, "no framebuffer");
    }
    return m;
}

typedef struct {
    uint32_t obj[4], prop[4];
    uint64_t value[4];
    int n;
} raw_req;

static void radd(raw_req* q, uint32_t obj, uint32_t p, uint64_t v) {
    NEED(p != 0 && q->n < 4, "a writeback property is missing");
    q->obj[q->n] = obj;
    q->prop[q->n] = p;
    q->value[q->n++] = v;
}

/* q's items are grouped by object. */
static int raw_commit(raw_req* q, uint32_t flags) {
    uint32_t objs[4], counts[4];
    struct drm_mode_atomic a = {.flags = flags};
    int i, n = 0;
    for (i = 0; i < q->n; i++) {
        if (n == 0 || objs[n - 1] != q->obj[i]) {
            objs[n] = q->obj[i];
            counts[n++] = 0;
        }
        counts[n - 1]++;
    }
    a.count_objs = (uint32_t)n;
    a.objs_ptr = (uintptr_t)objs;
    a.count_props_ptr = (uintptr_t)counts;
    a.props_ptr = (uintptr_t)q->prop;
    a.prop_values_ptr = (uintptr_t)q->value;
    return raw(DRM_IOCTL_MODE_ATOMIC, &a);
}

/* What the panel shows, in a buffer of its own mode. */
static const image* capture(void) {
    static image out;
    raw_req q = {.n = 0};
    int32_t fence = -1;
    struct pollfd p;
    int r;
    if (out.fb == 0) out = make_image((uint32_t)g_pw, (uint32_t)g_ph, DRM_FORMAT_XRGB8888, 1);
    memset(out.px, 0x5a, (size_t)out.stride * 4 * out.h);
    radd(&q, g_wb, prop(g_wb, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", NULL), g_crtc);
    radd(&q, g_wb, prop(g_wb, DRM_MODE_OBJECT_CONNECTOR, "WRITEBACK_FB_ID", NULL), out.fb);
    radd(&q, g_wb, prop(g_wb, DRM_MODE_OBJECT_CONNECTOR, "WRITEBACK_OUT_FENCE_PTR", NULL), (uintptr_t)&fence);
    r = raw_commit(&q, DRM_MODE_ATOMIC_ALLOW_MODESET);
    NEED(r == 0, "writeback: %s", strerror(-r));
    p.fd = fence;
    p.events = POLLIN;
    NEED(fence >= 0 && poll(&p, 1, 3000) == 1, "the writeback never finished");
    close(fence);
    q.n = 0;
    radd(&q, g_wb, prop(g_wb, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", NULL), 0);
    r = raw_commit(&q, DRM_MODE_ATOMIC_ALLOW_MODESET);
    NEED(r == 0, "the writeback connector off: %s", strerror(-r));
    return &out;
}

/* ---- The picture and what the panel must show ------------------------------------------------------- */

/* Asymmetric in every turn and mirror: four corner blocks of their own colour, a gradient that is another
 * value at each pixel, one-pixel lines, and a letter F. set makes two images of a swapchain differ. */
static uint32_t picture(int x, int y, int w, int h, int set) {
    const int b = 64;
    if (x < b && y < b) return 0xff0000u;
    if (x >= w - b && y < b) return 0x00ff00u;
    if (x < b && y >= h - b) return 0x0000ffu;
    if (x >= w - b && y >= h - b) return 0xffffffu;
    if (x == 100 + set * 7 || y == 90 + set * 3) return 0xffff00u;
    if (x >= 200 && x < 220 && y >= 120 && y < 360) return 0xff00ffu;
    if (x >= 200 && x < 340 && y >= 120 && y < 140) return 0xff00ffu;
    if (x >= 200 && x < 300 && y >= 220 && y < 240) return 0xff00ffu;
    return (uint32_t)(((x * 255 / (w - 1)) & 0xff) << 16) | (uint32_t)(((y * 255 / (h - 1)) & 0xff) << 8) |
           (uint32_t)((x * 3 + y * 5 + set * 40) & 0xff);
}

static void draw(image* m, int set) {
    uint32_t x, y;
    for (y = 0; y < m->h; y++)
        for (x = 0; x < m->w; x++)
            m->px[y * m->stride + x] = 0xff000000u | picture((int)x, (int)y, (int)m->w, (int)m->h, set);
}

/* The program's pixel at (X, Y) of a panel the picture fills, turned clockwise. */
static uint32_t turned(int X, int Y, int cw, int set) {
    switch (cw) {
        case 90: return picture(Y, H - 1 - X, W, H, set);
        case 180: return picture(W - 1 - X, H - 1 - Y, W, H, set);
        case 270: return picture(W - 1 - Y, X, W, H, set);
        default: return picture(X, Y, W, H, set);
    }
}

static int g_box; /* the menu's box is up */
static int g_invert;
#define BOX 0x204080u

static int in_box(int X, int Y) { return X >= 40 && X < 240 && Y >= 100 && Y < 200; }

static uint32_t want(int X, int Y, int cw, int set) {
    uint32_t v;
    if (g_box && in_box(X, Y)) return BOX;
    v = turned(X, Y, cw, set);
    return g_invert ? v ^ 0xffffffu : v;
}

static void save(const image* m, const char* what) {
    char path[600];
    FILE* f;
    uint32_t x, y;
    snprintf(path, sizeof(path), "%s/%s.ppm", g_dir, what);
    f = fopen(path, "wb");
    if (f == NULL) return;
    fprintf(f, "P6\n%u %u\n255\n", m->w, m->h);
    for (y = 0; y < m->h; y++)
        for (x = 0; x < m->w; x++) {
            const uint32_t v = m->px[y * m->stride + x];
            const unsigned char c[3] = {(unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v};
            fwrite(c, 1, 3, f);
        }
    fclose(f);
}

static long differs(const image* m, int cw, int set, int* at_x, int* at_y) {
    long n = 0;
    int x, y;
    for (y = 0; y < g_ph; y++)
        for (x = 0; x < g_pw; x++)
            if ((m->px[(uint32_t)y * m->stride + (uint32_t)x] & 0xffffffu) != want(x, y, cw, set) && n++ == 0) {
                *at_x = x;
                *at_y = y;
            }
    return n;
}

/* The panel shows picture set at g_total degrees, every pixel; and it is not one of the other turns. */
static void check(const char* what, int set) {
    const image* m = capture();
    int cw, x = 0, y = 0;
    long n = differs(m, g_total, set, &x, &y);
    if (n != 0) {
        save(m, what);
        DIE("%s: %ld of %d pixels differ, first (%d,%d) %06x, not %06x", what, n, g_pw * g_ph, x, y,
            m->px[(uint32_t)y * m->stride + (uint32_t)x] & 0xffffffu, want(x, y, g_total, set));
    }
    for (cw = g_total % 180; cw < 360; cw += 180) { /* the turns with the panel's shape */
        if (cw != g_total && differs(m, cw, set, &x, &y) < g_pw * g_ph / 4) DIE("%s: the check cannot tell %d degrees apart", what, cw);
    }
    printf("  %s: all %d pixels as they must be\n", what, g_pw * g_ph);
}

/* What shows the frame: the program's own buffer on the primary or another plane, or another buffer. */
static const char* shown_by(const uint32_t fbs[2]) {
    drmModePlaneResPtr res = drmModeGetPlaneResources(g_fd);
    const char* by = "nothing";
    uint32_t i;
    for (i = 0; res != NULL && i < res->count_planes; i++) {
        drmModePlanePtr p = drmModeGetPlane(g_fd, res->planes[i]);
        if (p != NULL && p->crtc_id == g_crtc && p->fb_id != 0) {
            const int own = p->fb_id == fbs[0] || p->fb_id == fbs[1];
            if (own) by = p->plane_id == g_primary ? "plane" : "overlay";
            else if (p->plane_id == g_primary && strcmp(by, "nothing") == 0) by = "copy";
        }
        if (p != NULL) drmModeFreePlane(p);
    }
    if (res != NULL) drmModeFreePlaneResources(res);
    return by;
}

/* ---- The program -------------------------------------------------------------------------------------- */

static image g_img[2];
static uint32_t g_blob;
static int g_atomic;
static volatile int g_events;

static void on_flip(int fd, unsigned seq, unsigned sec, unsigned usec, void* ud) {
    (void)fd, (void)seq, (void)sec, (void)usec;
    if (ud == (void*)&g_events) g_events++;
}

static int commit(int i, uint32_t flags) {
    static const char* const kNames[8] = {"SRC_X", "SRC_Y", "SRC_W", "SRC_H", "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H"};
    const uint64_t rect[8] = {0, 0, (uint64_t)g_img[i].w << 16, (uint64_t)g_img[i].h << 16, 0, 0, W, H};
    drmModeAtomicReqPtr req = drmModeAtomicAlloc();
    int k, r;
    if (flags & DRM_MODE_ATOMIC_ALLOW_MODESET) {
        drmModeAtomicAddProperty(req, g_conn, prop(g_conn, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", NULL), g_crtc);
        drmModeAtomicAddProperty(req, g_crtc, prop(g_crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", NULL), g_blob);
        drmModeAtomicAddProperty(req, g_crtc, prop(g_crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", NULL), 1);
    }
    drmModeAtomicAddProperty(req, g_primary, prop(g_primary, DRM_MODE_OBJECT_PLANE, "FB_ID", NULL), g_img[i].fb);
    drmModeAtomicAddProperty(req, g_primary, prop(g_primary, DRM_MODE_OBJECT_PLANE, "CRTC_ID", NULL), g_crtc);
    for (k = 0; k < 8; k++)
        drmModeAtomicAddProperty(req, g_primary, prop(g_primary, DRM_MODE_OBJECT_PLANE, kNames[k], NULL), rect[k]);
    r = drmModeAtomicCommit(g_fd, req, flags, (void*)&g_events);
    drmModeAtomicFree(req);
    return r;
}

static void start(void) {
    int r;
    if (g_atomic) {
        r = commit(0, DRM_MODE_ATOMIC_TEST_ONLY | DRM_MODE_ATOMIC_ALLOW_MODESET);
        NEED(r == 0, "the first image's test: %s", strerror(-r));
        r = commit(1, DRM_MODE_ATOMIC_TEST_ONLY | DRM_MODE_ATOMIC_ALLOW_MODESET);
        NEED(r == 0, "the second image's test: %s", strerror(-r));
        r = commit(0, DRM_MODE_ATOMIC_ALLOW_MODESET);
    } else {
        r = drmModeSetCrtc(g_fd, g_crtc, g_img[0].fb, 0, 0, &g_conn, 1, &g_mode);
    }
    NEED(r == 0, "the mode set: %s", strerror(r < 0 ? -r : errno));
}

static void flip(int i) {
    drmEventContext ctx = {.version = 2, .page_flip_handler = on_flip};
    const int before = g_events;
    int r, waited = 0;
    if (g_atomic) r = commit(i, DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT);
    else r = drmModePageFlip(g_fd, g_crtc, g_img[i].fb, DRM_MODE_PAGE_FLIP_EVENT, (void*)&g_events);
    NEED(r == 0, "a flip: %s", strerror(r < 0 ? -r : errno));
    while (g_events == before) {
        struct pollfd p = {.fd = g_fd, .events = POLLIN};
        NEED((waited += 100) < 3000, "a flip's event never came");
        if (poll(&p, 1, 100) == 1) drmHandleEvent(g_fd, &ctx);
    }
}

static void frames(int n) {
    int i;
    for (i = 0; i < n; i++) flip((i + 1) & 1); /* the last of an even count is image 0 */
}

static void find_output(void) {
    drmModeResPtr res;
    drmModePlaneResPtr pr;
    int i, k;
    uint32_t j;
    struct drm_set_client_cap cap = {DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1};
    raw(DRM_IOCTL_SET_CLIENT_CAP, &cap);
    cap.capability = DRM_CLIENT_CAP_ATOMIC;
    NEED(raw(DRM_IOCTL_SET_CLIENT_CAP, &cap) == 0, "no atomic cap");
    cap.capability = DRM_CLIENT_CAP_WRITEBACK_CONNECTORS;
    NEED(raw(DRM_IOCTL_SET_CLIENT_CAP, &cap) == 0, "no writeback cap");
    res = drmModeGetResources(g_fd);
    NEED(res != NULL && res->count_crtcs > 0, "no CRTC");
    g_crtc = res->crtcs[0];
    for (i = 0; i < res->count_connectors; i++) {
        drmModeConnectorPtr c = drmModeGetConnector(g_fd, res->connectors[i]);
        if (c == NULL) continue;
        if (c->connector_type == DRM_MODE_CONNECTOR_WRITEBACK) {
            g_wb = c->connector_id;
        } else if (g_conn == 0 && c->connection == DRM_MODE_CONNECTED) {
            for (k = 0; k < c->count_modes && g_conn == 0; k++)
                if (c->modes[k].hdisplay == W && c->modes[k].vdisplay == H) {
                    g_mode = c->modes[k];
                    g_conn = c->connector_id;
                }
        }
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(res);
    NEED(g_conn != 0 && g_wb != 0, "no %ux%u output with a writeback connector", W, H);
    pr = drmModeGetPlaneResources(g_fd);
    for (j = 0; pr != NULL && j < pr->count_planes; j++) {
        uint64_t type = 99;
        drmModePlanePtr p = drmModeGetPlane(g_fd, pr->planes[j]);
        prop(pr->planes[j], DRM_MODE_OBJECT_PLANE, "type", &type);
        if (p != NULL && (p->possible_crtcs & 1u) && type == DRM_PLANE_TYPE_PRIMARY) g_primary = p->plane_id;
        if (p != NULL) drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(pr);
    NEED(g_primary != 0, "no primary plane");
}

/* The connector's 640x480 mode as the program sees it: 480x640 where its panel's turn swaps them. */
static void modes_are_turned(void) {
    drmModeConnectorPtr c = drmModeGetConnector(g_fd, g_conn);
    const int swaps = g_deg == 90 || g_deg == 270;
    int i, found = 0;
    for (i = 0; c != NULL && i < c->count_modes; i++)
        found |= c->modes[i].hdisplay == (swaps ? H : W) && c->modes[i].vdisplay == (swaps ? W : H);
    NEED(found, "the program does not see the panel's modes turned");
    drmModeFreeConnector(c);
}

/* ---- The Quick Menu's side of overlay.sock ------------------------------------------------------------ */

static int g_listen = -1, g_ov = -1;

static void overlay_listen(void) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    const char* path = getenv("THIMSY_OVERLAY_SOCK");
    NEED(path != NULL, "no THIMSY_OVERLAY_SOCK");
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", path);
    unlink(path);
    g_listen = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    NEED(bind(g_listen, (struct sockaddr*)&a, sizeof(a)) == 0 && listen(g_listen, 1) == 0, "overlay.sock: %s", strerror(errno));
}

/* Flips frames until a line that starts with prefix comes; its first descriptor in *fd. */
static void overlay_wait(const char* prefix, char* line, size_t cap, int* fd) {
    int i;
    for (i = 0; i < 300; i++) {
        struct pollfd p = {.fd = g_ov >= 0 ? g_ov : g_listen, .events = POLLIN};
        union {
            char b[CMSG_SPACE(sizeof(int) * 4)];
            struct cmsghdr a;
        } u;
        struct iovec iov = {line, cap - 1};
        struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = u.b, .msg_controllen = sizeof(u.b)};
        struct cmsghdr* c;
        ssize_t n;
        flip(1);
        flip(0);
        if (poll(&p, 1, 0) != 1) continue;
        if (g_ov < 0) {
            g_ov = accept(g_listen, NULL, NULL);
            continue;
        }
        n = recvmsg(g_ov, &m, MSG_CMSG_CLOEXEC);
        NEED(n > 0, "the hook closed the overlay's connection");
        line[n] = '\0';
        c = CMSG_FIRSTHDR(&m);
        if (strncmp(line, prefix, strlen(prefix)) != 0) continue;
        if (fd != NULL && c != NULL && c->cmsg_type == SCM_RIGHTS) memcpy(fd, CMSG_DATA(c), sizeof(int));
        return;
    }
    DIE("the hook never said '%s' (last: '%s')", prefix, line);
}

static void overlay_send(const char* line) { NEED(send(g_ov, line, strlen(line), 0) > 0, "send: %s", strerror(errno)); }

static void case_menu(void) {
    char line[512] = "", alpha[32] = "";
    unsigned set, count, format, w, h, stride, x, y;
    unsigned long long mod;
    int fd = -1;
    uint32_t* px;
    struct dma_buf_sync s = {DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE};
    overlay_wait("buffers 0 ", line, sizeof(line), &fd);
    NEED(sscanf(line, "buffers %u %u %x %llx %u %u %u %31s", &set, &count, &format, &mod, &w, &h, &stride, alpha) == 8, "'%s'", line);
    NEED(fd >= 0 && (int)w == g_pw && (int)h == g_ph, "the menu's buffers are the panel's size: '%s'", line);
    px = mmap(NULL, (size_t)stride * h, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    NEED(px != MAP_FAILED, "the menu's buffer: %s", strerror(errno));
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &s);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) px[y * (stride / 4) + x] = in_box((int)x, (int)y) ? 0xff000000u | BOX : 0;
    s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE;
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &s);
    overlay_wait("path ", line, sizeof(line), NULL);
    printf("  %s\n", line);
    overlay_send("frame 0");
    overlay_send("show");
    overlay_wait("shown", line, sizeof(line), NULL);
    frames(4);
    g_box = 1;
    check("menu", 0);
    overlay_send("hide");
    overlay_wait("hidden", line, sizeof(line), NULL);
    frames(4);
    g_box = 0;
    check("menu-hidden", 0);
}

static void write_file(const char* dir, const char* name, const char* text) {
    char path[700];
    FILE* f;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "w");
    NEED(f != NULL, "%s: %s", path, strerror(errno));
    fputs(text, f);
    fclose(f);
}

static void shader_files(void) {
#define KEY "0123456789abcdef0123456789abcdef"
    char dir[600];
    const char *persist = getenv("THIMSY_PERSIST_FILE"), *cache = getenv("THIMSY_SHADER_CACHE"), *run = getenv("THIMSY_RUN_DIR");
    NEED(persist && cache && run, "the shader's folders");
    write_file("", persist, "persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=custom-gl\n"
                            "persist.gammaos.shader.custom.target=surface\n");
    mkdir(cache, 0700);
    snprintf(dir, sizeof(dir), "%s/" KEY, cache);
    mkdir(dir, 0700);
    write_file(dir, "manifest", "needs es100\npass 0 invert.glsl scale=viewport:1 filter=nearest wrap=clamp\n");
    write_file(dir, "invert.glsl",
               "#if defined(VERTEX)\nTS_ATTR vec2 aPosition;\nTS_ATTR vec2 TexCoord;\nTS_VARY vec2 vTex;\n"
               "void main() {\n    vTex = TexCoord;\n    gl_Position = vec4(aPosition, 0.0, 1.0);\n}\n"
               "#elif defined(FRAGMENT)\nuniform sampler2D Source;\nTS_VARY vec2 vTex;\n"
               "void main() {\n    TS_FRAG_COLOR = vec4(vec3(1.0) - TS_TEX(Source, vTex).rgb, 1.0);\n}\n#endif\n");
    write_file(run, "sys.thimsy.shader.bundle", "surface:" KEY);
}

static void case_shader(void) {
    int i, x, y;
    for (i = 0; i < 200; i++) {
        frames(2);
        if (i % 10 == 9) {
            g_invert = 1;
            if (differs(capture(), g_total, 0, &x, &y) == 0) break;
            g_invert = 0;
        }
        usleep(5000);
    }
    g_invert = 1;
    check("shader", 0);
}

/* A quarter turn from the launch's: the landscape picture fitted to the portrait panel, or the other way. */
static void check_fitted(const char* what) {
    const image* m = capture();
    const int swaps = g_total == 90 || g_total == 270;
    const int pic_w = swaps ? H : W, pic_h = swaps ? W : H; /* the turned picture's shape */
    int bw = g_pw, bh = g_pw * pic_h / pic_w, x, y, c;
    long bad = 0;
    if (bh > g_ph) {
        bh = g_ph;
        bw = g_ph * pic_w / pic_h;
    }
    for (y = 0; y < g_ph; y++)
        for (x = 0; x < g_pw; x++) {
            const int in = x >= (g_pw - bw) / 2 && x < (g_pw + bw) / 2 && y >= (g_ph - bh) / 2 && y < (g_ph + bh) / 2;
            if (!in && (m->px[(uint32_t)y * m->stride + (uint32_t)x] & 0xffffffu) != 0) bad++;
        }
    if (bad) {
        save(m, what);
        DIE("%s: %ld pixels of the bars are not black", what, bad);
    }
    for (c = 0; c < 4; c++) { /* the four corner blocks, at a quarter block from the box's corners */
        const int off = 32 * bw / pic_w;
        const int bx = (c & 1) ? bw - 1 - off : off, by = (c & 2) ? bh - 1 - off : off;
        const int px = (c & 1) ? pic_w - 1 - 32 : 32, py = (c & 2) ? pic_h - 1 - 32 : 32;
        const uint32_t got = m->px[(uint32_t)((g_ph - bh) / 2 + by) * m->stride + (uint32_t)((g_pw - bw) / 2 + bx)] & 0xffffffu;
        if (got != turned(px, py, g_total, 0)) {
            save(m, what);
            DIE("%s: corner %d is %06x, not %06x", what, c, got, turned(px, py, g_total, 0));
        }
    }
    printf("  %s: fitted to %dx%d with black bars, the four corners where they must be\n", what, bw, bh);
}

static void case_live(void) {
    const int launch = g_total;
    int step;
    for (step = 180; step >= 0; step -= 90) { /* half a turn, a quarter, and back as it was launched */
        g_total = (launch + step) % 360;
        p_set_rotation((360 - g_total) % 360);
        frames(4);
        if (step == 90) check_fitted("live-quarter");
        else check(step == 180 ? "live-half" : "live-back", 0);
    }
}

static void drop_images(void) {
    int i;
    for (i = 0; i < 2; i++) drmModeRmFB(g_fd, g_img[i].fb);
}

int main(int argc, char** argv) {
    const char *shape, *path, *extra, *deg = getenv("THIMSY_PANEL_ROTATION");
    drmModeCrtcPtr saved = NULL;
    image native = {0};
    uint32_t fbs[2];
    int how, r;
    if (argc != 6) return 2;
    shape = argv[2];
    path = argv[3];
    extra = argv[4];
    g_dir = argv[5];
    g_atomic = strcmp(shape, "mesa") == 0;
    g_total = g_deg = (360 - (deg ? atoi(deg) : 0)) % 360;
    g_pw = g_deg % 180 ? H : W;
    g_ph = g_deg % 180 ? W : H;
    p_turn_fd = (int (*)(int, int))dlsym(RTLD_DEFAULT, "thimsy_plane_turn_fd");
    p_set_rotation = (void (*)(int))dlsym(RTLD_DEFAULT, "thimsy_plane_set_rotation");
    NEED(p_turn_fd != NULL && p_set_rotation != NULL, "the hook is not loaded");
    g_fd = open(argv[1], O_RDWR | O_CLOEXEC);
    NEED(g_fd >= 0, "%s: %s", argv[1], strerror(errno));
    find_output();
    if (strcmp(extra, "restore") == 0) { /* Nano's own frame, in the panel's shape */
        drmModeModeInfo real = g_mode;
        if (g_deg % 180) {
            real.hdisplay = g_mode.vdisplay, real.hsync_start = g_mode.vsync_start, real.hsync_end = g_mode.vsync_end;
            real.htotal = g_mode.vtotal, real.vdisplay = g_mode.hdisplay, real.vsync_start = g_mode.hsync_start;
            real.vsync_end = g_mode.hsync_end, real.vtotal = g_mode.htotal;
        }
        native = make_image((uint32_t)g_pw, (uint32_t)g_ph, DRM_FORMAT_XRGB8888, 0);
        draw(&native, 3);
        NEED(drmModeSetCrtc(g_fd, g_crtc, native.fb, 0, 0, &g_conn, 1, &real) == 0, "Nano's mode: %s", strerror(errno));
    }
    if (strcmp(extra, "menu") == 0) overlay_listen();
    if (strcmp(extra, "shader") == 0) shader_files();
    if (g_atomic) {
        drmSetClientCap(g_fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
        drmSetClientCap(g_fd, DRM_CLIENT_CAP_ATOMIC, 1);
    }
    how = g_atomic || strcmp(path, "copy") == 0 ? THIMSY_TURN_ON : THIMSY_TURN_PLANE_ONLY;
    r = p_turn_fd(g_fd, how);
    NEED(r == 1, "thimsy_plane_turn_fd: %d", r);
    modes_are_turned();
    NEED(p_turn_fd(g_fd, how) == 1, "the hook did not see the modes being read");
    if (native.fb != 0) {
        saved = drmModeGetCrtc(g_fd, g_crtc);
        NEED(saved != NULL && saved->buffer_id == native.fb && saved->mode.hdisplay == W, "what was on screen before");
    }
    g_img[0] = make_image(W, H, DRM_FORMAT_XRGB8888, 0);
    g_img[1] = make_image(W, H, DRM_FORMAT_XRGB8888, 0);
    draw(&g_img[0], 0);
    draw(&g_img[1], 1);
    fbs[0] = g_img[0].fb;
    fbs[1] = g_img[1].fb;
    if (g_atomic) NEED(drmModeCreatePropertyBlob(g_fd, &g_mode, sizeof(g_mode), &g_blob) == 0, "no mode blob");
    start();
    if (strcmp(extra, "shader") != 0) check("first", 0);
    NEED(strcmp(shown_by(fbs), strcmp(path, "none") == 0 ? "plane" : path) == 0, "the frame is shown by %s, not %s", shown_by(fbs), path);
    if (strcmp(extra, "shader") != 0) {
        flip(1);
        check("second", 1);
        frames(10);
        check("frames", 0);
    }
    if (strcmp(extra, "menu") == 0) case_menu();
    if (strcmp(extra, "shader") == 0) case_shader();
    if (strcmp(extra, "live") == 0) case_live();
    if (strcmp(extra, "recreate") == 0) {
        const image old[2] = {g_img[0], g_img[1]};
        g_img[0] = make_image(W, H, DRM_FORMAT_ARGB8888, 0);
        g_img[1] = make_image(W, H, DRM_FORMAT_ARGB8888, 0);
        draw(&g_img[0], 2);
        draw(&g_img[1], 1);
        if (g_atomic) NEED(commit(0, DRM_MODE_ATOMIC_TEST_ONLY | DRM_MODE_ATOMIC_ALLOW_MODESET) == 0, "the new image's test");
        flip(0);
        drmModeRmFB(g_fd, old[0].fb);
        drmModeRmFB(g_fd, old[1].fb);
        frames(4);
        check("recreated", 2);
    }
    if (saved != NULL) {
        int x, y;
        long bad = 0;
        const image* m;
        NEED(drmModeSetCrtc(g_fd, g_crtc, saved->buffer_id, 0, 0, &g_conn, 1, &saved->mode) == 0, "put back: %s", strerror(errno));
        m = capture();
        for (y = 0; y < g_ph; y++)
            for (x = 0; x < g_pw; x++)
                bad += (m->px[(uint32_t)y * m->stride + (uint32_t)x] & 0xffffffu) != picture(x, y, g_pw, g_ph, 3);
        if (bad) {
            save(m, "restored");
            DIE("restored: %ld pixels of the panel's own picture differ", bad);
        }
        printf("  restored: the panel's own picture, untouched\n");
        drmModeFreeCrtc(saved);
    }
    NEED(p_turn_fd(g_fd, THIMSY_TURN_OFF) == 0, "OFF");
    drop_images();
    printf("ok %s %s %s at %s\n", shape, path, extra, deg ? deg : "0");
    return 0;
}
