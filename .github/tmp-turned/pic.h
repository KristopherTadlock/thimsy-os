/* Temporary: the picture, and what the output shows, by a writeback commit on whichever descriptor is DRM master. */
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <drm_fourcc.h>
static int g_bad_mode;
static uint32_t picture(int x, int y, int w, int h, int set)
{
    const int b = 64;
    if (x < b && y < b) return 0xff0000u;
    if (x >= w - b && y < b) return 0x00ff00u;
    if (x < b && y >= h - b) return 0x0000ffu;
    if (x >= w - b && y >= h - b) return 0xffffffu;
    if (x == 100 + set * 7 || y == 90 + set * 3) return 0xffff00u;
    if (x >= 200 && x < 220 && y >= 120 && y < 360) return 0xff00ffu;
    return (uint32_t)(((x * 255 / (w - 1)) & 0xff) << 16) | (uint32_t)(((y * 255 / (h - 1)) & 0xff) << 8) | (uint32_t)((x * 3 + y * 5 + set * 40) & 0xff);
}
static int raw(int fd, unsigned long req, void *arg) { int r; do r = ioctl(fd, req, arg); while (r == -1 && (errno == EINTR || errno == EAGAIN)); return r == -1 ? -errno : r; }
static uint32_t prop(int fd, uint32_t obj, const char *name)
{
    uint32_t ids[128], id = 0, i; uint64_t vals[128]; struct drm_mode_obj_get_properties o = { .props_ptr = (uintptr_t)ids, .prop_values_ptr = (uintptr_t)vals, .count_props = 128, .obj_id = obj };
    if (raw(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &o)) return 0;
    for (i = 0; i < o.count_props && !id; i++) { struct drm_mode_get_property p = { .prop_id = ids[i] }; if (!raw(fd, DRM_IOCTL_MODE_GETPROPERTY, &p) && !strcmp(p.name, name)) id = ids[i]; }
    return id;
}
static int wb_commit(int fd, uint32_t wb, uint32_t crtc, uint32_t fb, int32_t *fence)
{
    uint32_t props[3] = { prop(fd, wb, "CRTC_ID"), prop(fd, wb, "WRITEBACK_FB_ID"), prop(fd, wb, "WRITEBACK_OUT_FENCE_PTR") }, n = crtc ? 3 : 1;
    uint64_t vals[3] = { crtc, fb, (uintptr_t)fence };
    struct drm_mode_atomic a = { .flags = DRM_MODE_ATOMIC_ALLOW_MODESET, .count_objs = 1, .objs_ptr = (uintptr_t)&wb, .count_props_ptr = (uintptr_t)&n, .props_ptr = (uintptr_t)props, .prop_values_ptr = (uintptr_t)vals };
    return raw(fd, DRM_IOCTL_MODE_ATOMIC, &a);
}
static int cap(int fd, uint64_t c, uint64_t v) { struct drm_set_client_cap s = { c, v }; return raw(fd, DRM_IOCTL_SET_CLIENT_CAP, &s); }
/* The output's w x h pixels, to be freed; NULL when there are none to be had. fd is DRM master. */
static uint32_t *grab(int fd, int w, int h)
{
    uint32_t wb = 0, crtcs[8], conns[8], i, *px, *out = 0; int32_t fence = -1; struct pollfd pf; int r, y;
    struct drm_mode_atomic none = { .flags = DRM_MODE_ATOMIC_TEST_ONLY }; struct drm_mode_card_res res = { .crtc_id_ptr = (uintptr_t)crtcs, .connector_id_ptr = (uintptr_t)conns, .count_crtcs = 8, .count_connectors = 8 };
    struct drm_mode_create_dumb cd = { .width = w, .height = h, .bpp = 32 }; struct drm_mode_map_dumb md = { 0 }; struct drm_mode_fb_cmd2 f = { .width = w, .height = h, .pixel_format = DRM_FORMAT_XRGB8888 };
    const int atomic = raw(fd, DRM_IOCTL_MODE_ATOMIC, &none) == 0;
    cap(fd, DRM_CLIENT_CAP_ATOMIC, 1); cap(fd, DRM_CLIENT_CAP_WRITEBACK_CONNECTORS, 1);
    if (raw(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) return 0;
    for (i = 0; i < res.count_connectors; i++) { struct drm_mode_get_connector c = { .connector_id = conns[i], .count_modes = 1 }; struct drm_mode_modeinfo mi; c.modes_ptr = (uintptr_t)&mi; if (!raw(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) && c.connector_type == DRM_MODE_CONNECTOR_WRITEBACK) wb = conns[i]; }
    raw(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd); md.handle = f.handles[0] = cd.handle; f.pitches[0] = cd.pitch; raw(fd, DRM_IOCTL_MODE_ADDFB2, &f); raw(fd, DRM_IOCTL_MODE_MAP_DUMB, &md);
    px = mmap(0, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
    r = px == MAP_FAILED || !wb ? -1 : wb_commit(fd, wb, crtcs[0], f.fb_id, &fence); pf.fd = fence; pf.events = POLLIN;
    if (r) SAY("writeback %u: %s", wb, strerror(-r));
    else if (fence < 0 || poll(&pf, 1, 3000) != 1) { SAY("writeback never finished"); r = -1; }
    if (fence >= 0) close(fence);
    wb_commit(fd, wb, 0, 0, 0);
    if (!r && (out = malloc((size_t)w * h * 4))) for (y = 0; y < h; y++) memcpy(out + y * w, px + y * (cd.pitch / 4), (size_t)w * 4);
    if (px != MAP_FAILED) munmap(px, cd.size);
    raw(fd, DRM_IOCTL_MODE_RMFB, &f.fb_id); { struct drm_mode_destroy_dumb dd = { cd.handle }; raw(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd); }
    cap(fd, DRM_CLIENT_CAP_WRITEBACK_CONNECTORS, 0); if (!atomic) cap(fd, DRM_CLIENT_CAP_ATOMIC, 0);
    return out;
}
/* The output shows picture `set`, drawn at the program's w x h, turned PROBE_TURN degrees clockwise. */
static void shows(const char *what, int w, int h, int set)
{
    const char *t = getenv("PROBE_TURN"), *card = getenv("CARD"); const int cw = t ? atoi(t) : 0, pw = cw % 180 ? h : w, ph = cw % 180 ? w : h;
    int fd, r = -1, x, y; char p[64], want[64]; long bad = 0; uint32_t *px;
    snprintf(want, sizeof(want), "/dev/dri/card%s", card ? card : "0");
    for (fd = 3; fd < 256; fd++) {
        char l[64]; ssize_t n; struct drm_auth au = { 0 };
        snprintf(p, sizeof(p), "/proc/self/fd/%d", fd); n = readlink(p, l, sizeof(l) - 1); if (n < 0) continue; l[n] = 0;
        if (strcmp(l, want) || raw(fd, DRM_IOCTL_AUTH_MAGIC, &au) == -EACCES) continue;
        if (!(px = grab(fd, pw, ph))) break;
        r = 0;
        for (y = 0; y < ph; y++) for (x = 0; x < pw; x++) {
            const uint32_t v = px[y * pw + x] & 0xffffff, k = cw == 90 ? picture(y, h - 1 - x, w, h, set) : cw == 180 ? picture(w - 1 - x, h - 1 - y, w, h, set) : cw == 270 ? picture(w - 1 - y, x, w, h, set) : picture(x, y, w, h, set);
            if (v != k && bad++ == 0) SAY("%s: (%d,%d) is %06x, not %06x", what, x, y, v, k);
        }
        free(px);
        break;
    }
    if (r || bad) { g_bad_mode = 1; SAY("WRONG PICTURE %s: %ld of %d pixels", what, bad, pw * ph); }
    else SAY("PICTURE %s: %d pixels right at %d degrees", what, pw * ph, cw);
}
