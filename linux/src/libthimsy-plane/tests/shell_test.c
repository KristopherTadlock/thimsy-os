/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-plane's shell tests (make check-shell; docs/linux/overlay.md 11, phase O2's host unit
 * tests, and global-shaders.md 18's open video-reinit test). The real hook, built as a shared
 * library, runs against the fake libdrm, GBM, EGL and GLES of tests/fake/ (loaded after it, so its
 * RTLD_NEXT lookups find them), with this program as the game and as `nano --overlay` on a real
 * overlay.sock. Each scenario runs in its own process: the hook's state is per process, and the
 * parent never calls into it, so no fork handler is armed.
 *
 *   hidden          a hidden menu leaves the game's flip byte-identical (the fake's log)
 *   path_a          shown, a legacy flip becomes one atomic commit: TEST_ONLY first, the same
 *                   user_data, NONBLOCK with the event, no ASYNC; `shown` after the next commit;
 *                   `release` only after the replacing commit completed; `hidden`; pass-through again
 *   gate_solo       `pause on` stops the game's render thread; the hook commits alone, blocking and
 *                   with no event; `pause off` lets the game go; the heartbeat watchdog lifts the
 *                   gate and takes the plane down 2 s after the last line
 *   demotion        three TEST_ONLY refusals demote to (c), whose quad is drawn at the swap
 *   x_name          a process name starting with X: the atomic cap is refused, path (c)
 *   path_b          RK3326: the universal-planes cap and not the atomic cap; drmModeSetPlane on the
 *                   cursor plane; a vblank before `shown`
 *   path_d          S922X: `frozen` with the paused frame; Nano's frame on the primary; at hide the
 *                   game's frame is put back before `hidden` and before the game moves again
 *   modeset         a mode set while shown takes the plane down before the game's SetCrtc and sends
 *                   new buffers at the new size
 *   afbc            VOP2's Cluster0: `alloc`, Nano's AFBC buffers imported, the menu on Cluster0
 *                   above the primary with explicit zpos and the premultiplied blend
 *   reinit          a global shader on, the game destroys its GBM device and terminates its EGL
 *                   display and starts again: nothing of the old device is used, and the new one is
 *                   shaded
 *   gate_listener   Thimsy's SDL's gate listener (thimsy_plane_gate_listener, SDL-PATCH): told 1 at
 *                   `pause on`, nothing at a second one, 0 at `pause off`, on the hook's thread with
 *                   the hook's lock free; nothing once removed
 *   plane_rect      SHADE-CHAIN (slang-global-shaders.md 7.2): an atomic game whose plane scales
 *                   SRC (0,0,320,240) to CRTC (80,0,480,360), under a custom preset on Just Games:
 *                   the commit carries a 480x360 scanout buffer with SRC (0,0,480,360) and the
 *                   game's CRTC; with the shader off the first unshaded frame puts the game's SRC
 *                   back; after another rewrite, a built-in type while the game sends only FB_ID
 *                   puts it back with the first frame drawn at the game's size
 *   no_float        a custom preset on Just Games on a GPU without float colour buffers (the fake
 *                   GL has no extensions): the shader line says no_float_buffers (GRID-FLOATNOTE)
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <drm_fourcc.h>
#include <gbm.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "fake/fake.h"
#include "../include/thimsy/plane.h"

static int s_tests, s_failed;

#define CHECK(cond, ...)                                         \
    do {                                                         \
        s_tests++;                                               \
        if (!(cond)) {                                           \
            s_failed++;                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__);                        \
            fputc('\n', stderr);                                 \
        }                                                        \
    } while (0)

#define UD ((void*)0x1234)
#define EVENT DRM_MODE_PAGE_FLIP_EVENT
#define ASYNC DRM_MODE_PAGE_FLIP_ASYNC
#define CRTC 40u

static char s_dir[512];

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

/* ---- The fake overlay ------------------------------------------------------------------------- */

typedef struct {
    int listen_fd, fd;
} overlay;

static char s_got[512];
static int s_got_fds[4];
static int s_got_nfds;
static char s_skipped[8192];

static void ov_listen(overlay* o) {
    struct sockaddr_un addr;
    char path[600];
    o->fd = -1;
    snprintf(path, sizeof(path), "%s/overlay.sock", s_dir);
    setenv("THIMSY_OVERLAY_SOCK", path, 1);
    o->listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    unlink(path);
    if (o->listen_fd < 0 || bind(o->listen_fd, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(o->listen_fd, 4) != 0)
        fprintf(stderr, "cannot serve %s: %s\n", path, strerror(errno));
}

static int ov_accept(overlay* o, int timeout_ms) {
    struct pollfd p;
    p.fd = o->listen_fd;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, timeout_ms) <= 0) return 0;
    o->fd = accept4(o->listen_fd, NULL, NULL, SOCK_CLOEXEC);
    return o->fd >= 0;
}

/* One message: its length, 0 when the hook closed, -1 on a timeout. */
static int ov_recv(overlay* o, char* line, size_t cap, int* fds, int* nfds, int timeout_ms) {
    struct pollfd p;
    struct msghdr msg;
    struct iovec iov;
    union {
        char b[CMSG_SPACE(sizeof(int) * 4)];
        struct cmsghdr a;
    } u;
    struct cmsghdr* c;
    ssize_t n;
    *nfds = 0;
    p.fd = o->fd;
    p.events = POLLIN;
    p.revents = 0;
    if (o->fd < 0 || poll(&p, 1, timeout_ms) <= 0) return -1;
    memset(&msg, 0, sizeof(msg));
    iov.iov_base = line;
    iov.iov_len = cap - 1;
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = u.b;
    msg.msg_controllen = sizeof(u.b);
    n = recvmsg(o->fd, &msg, MSG_CMSG_CLOEXEC);
    if (n <= 0) return n == 0 ? 0 : -1;
    line[n] = '\0';
    for (c = CMSG_FIRSTHDR(&msg); c != NULL; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
            const int count = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            int i;
            for (i = 0; i < count && *nfds < 4; i++) memcpy(&fds[(*nfds)++], CMSG_DATA(c) + sizeof(int) * (size_t)i, sizeof(int));
        }
    }
    return (int)n;
}

/* Reads until a line starting with prefix; keeps it and its fds in s_got and s_got_fds. */
static int ov_expect(overlay* o, const char* prefix, int timeout_ms) {
    int waited = 0, i;
    for (i = 0; i < s_got_nfds; i++) close(s_got_fds[i]);
    s_got_nfds = 0;
    s_got[0] = '\0';
    while (waited < timeout_ms) {
        char line[512];
        int fds[4], nfds, n;
        n = ov_recv(o, line, sizeof(line), fds, &nfds, 50);
        if (n == 0) return 0;
        if (n < 0) {
            waited += 50;
            continue;
        }
        if (strncmp(line, prefix, strlen(prefix)) == 0) {
            snprintf(s_got, sizeof(s_got), "%s", line);
            memcpy(s_got_fds, fds, sizeof(int) * (size_t)nfds);
            s_got_nfds = nfds;
            return 1;
        }
        for (i = 0; i < nfds; i++) close(fds[i]);
        if (strlen(s_skipped) + strlen(line) + 2 < sizeof(s_skipped)) strcat(s_skipped, line);
    }
    fprintf(stderr, "no '%s' line; read instead:\n%s", prefix, s_skipped);
    return 0;
}

static void ov_send(overlay* o, const char* line) {
    if (send(o->fd, line, strlen(line), MSG_NOSIGNAL) < 0) fprintf(stderr, "send '%s': %s\n", line, strerror(errno));
}

static void ov_send_fds(overlay* o, const char* line, const int* fds, int n) {
    struct msghdr msg;
    struct iovec iov;
    union {
        char b[CMSG_SPACE(sizeof(int) * 4)];
        struct cmsghdr a;
    } u;
    struct cmsghdr* c;
    memset(&msg, 0, sizeof(msg));
    memset(&u, 0, sizeof(u));
    iov.iov_base = (void*)line;
    iov.iov_len = strlen(line);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = u.b;
    msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)n);
    c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)n);
    memcpy(CMSG_DATA(c), fds, sizeof(int) * (size_t)n);
    if (sendmsg(o->fd, &msg, MSG_NOSIGNAL) < 0) fprintf(stderr, "sendmsg '%s': %s\n", line, strerror(errno));
}

/* ---- The devices ------------------------------------------------------------------------------ */

static fk_plane plane(uint32_t id, int type, int argb, int xrgb) {
    fk_plane p;
    memset(&p, 0, sizeof(p));
    p.id = id;
    p.type = type;
    p.possible_crtcs = 1;
    p.argb_linear = argb;
    p.xrgb_linear = xrgb;
    return p;
}

/* H700: UI0 the primary, UI1 an overlay; no pixel blend mode (straight alpha). */
static void dev_h700(void) {
    fk_plane p;
    fk_reset("sun4i-drm");
    fk_add_crtc(CRTC, 640, 480, 60);
    p = plane(30, 1, 1, 1);
    p.zpos = 1;
    p.zpos_max = 3;
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(31, 0, 1, 1);
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 1;
    p.alpha = 1;
    fk_add_plane(&p);
}

/* S922X: OSD1 the only RGB plane (zpos fixed at 1); VD1 takes no ARGB. */
static void dev_s922x(void) {
    fk_plane p;
    fk_reset("meson");
    fk_add_crtc(CRTC, 480, 854, 60);
    p = plane(30, 1, 1, 1);
    p.zpos = 2;
    p.zpos_min = p.zpos_max = p.zpos_value = 1;
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(33, 0, 0, 0);
    p.zpos = 2;
    fk_add_plane(&p);
}

/* RK3326 (px30 vopb): win0 primary, win1 overlay, win2 cursor; no zpos at all. */
static void dev_rk3326(void) {
    fk_plane p;
    fk_reset("rockchip");
    fk_add_crtc(CRTC, 640, 480, 60);
    p = plane(30, 1, 1, 1);
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(35, 0, 1, 1);
    fk_add_plane(&p);
    p = plane(37, 2, 1, 0);
    fk_add_plane(&p);
}

/* The ARC (VOP2): Esmart0 the primary (linear), Cluster0 AFBC only with pixel blend mode. */
static void dev_arc(void) {
    fk_plane p;
    fk_reset("rockchip");
    fk_add_crtc(CRTC, 640, 480, 60);
    p = plane(41, 1, 1, 1);
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 1;
    p.crtc_id = CRTC;
    fk_add_plane(&p);
    p = plane(51, 0, 0, 0);
    p.argb_afbc = 1;
    p.zpos = 1;
    p.zpos_max = 3;
    p.zpos_value = 3;
    p.blend = 1;
    fk_add_plane(&p);
}

/* ---- The game --------------------------------------------------------------------------------- */

typedef struct {
    int fd;
    struct gbm_device* gbm;
    uint32_t fbs[2];
    uint32_t w, h;
    volatile int run;
    int frames;  /* atomic */
    uint32_t flags;
    pthread_t thread;
} game;

static void game_start(game* g, uint32_t w, uint32_t h) {
    drmModeModeInfo mode;
    uint32_t conn = 70;
    int i;
    memset(g, 0, sizeof(*g));
    g->fd = 10; /* the fake device answers any fd */
    g->w = w;
    g->h = h;
    g->gbm = gbm_create_device(g->fd);
    fk_egl_make_game_current();
    eglSwapBuffers(fk_egl_display(), fk_egl_game_surface()); /* the hook learns the display */
    for (i = 0; i < 2; i++) {
        struct drm_mode_create_dumb cd;
        uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
        memset(&cd, 0, sizeof(cd));
        cd.width = w;
        cd.height = h;
        cd.bpp = 32;
        drmIoctl(g->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd);
        handles[0] = cd.handle;
        pitches[0] = cd.pitch;
        drmModeAddFB2(g->fd, w, h, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &g->fbs[i], 0);
    }
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = (uint16_t)w;
    mode.vdisplay = (uint16_t)h;
    mode.vrefresh = 60;
    drmModeSetCrtc(g->fd, CRTC, g->fbs[0], 0, 0, &conn, 1, &mode);
}

static int game_flip(game* g, int i, uint32_t flags) {
    eglSwapBuffers(fk_egl_display(), fk_egl_game_surface());
    return drmModePageFlip(g->fd, CRTC, g->fbs[i & 1], flags, UD);
}

static void* game_loop(void* arg) {
    game* g = (game*)arg;
    int i = 0;
    fk_egl_make_game_current();
    while (g->run) {
        game_flip(g, i++, g->flags);
        __atomic_add_fetch(&g->frames, 1, __ATOMIC_RELAXED);
        sleep_ms(8);
    }
    return NULL;
}

static void game_run(game* g, uint32_t flags) {
    g->flags = flags;
    g->run = 1;
    pthread_create(&g->thread, NULL, game_loop, g);
}

static void game_stop(game* g) {
    if (!g->run) return;
    g->run = 0;
    pthread_join(g->thread, NULL);
}

static int frames(game* g) { return __atomic_load_n(&g->frames, __ATOMIC_RELAXED); }

/* The game attaches, the hook connects and sends its first lines. */
static int connect_game(overlay* o, game* g, uint32_t w, uint32_t h) {
    ov_listen(o);
    game_start(g, w, h);
    game_flip(g, 1, EVENT);
    if (!ov_accept(o, 3000)) return 0;
    return ov_expect(o, "hello 1 ", 1000);
}

/* The first log line at or after from that starts with op and contains every needle. */
static int log_find(const char* op, int from, const char* n1, const char* n2) {
    int i = from;
    while ((i = fk_log_index(op, i)) >= 0) {
        const char* l = fk_log_line(i);
        if ((n1 == NULL || strstr(l, n1)) && (n2 == NULL || strstr(l, n2))) return i;
        i++;
    }
    return -1;
}

static void no_violations(void) { CHECK(fk_violations() == 0, "misuse of the fakes:\n%s", fk_violation_text()); }

/* ---- Scenarios -------------------------------------------------------------------------------- */

static void scenario_hidden(void) {
    overlay o;
    game g;
    char want[128];
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480), "the hook connects");
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 640 480 2560 straight", 1000) && s_got_nfds == 3,
          "three linear ARGB dumb buffers, straight alpha on sun4i: '%s' (%d fds)", s_got, s_got_nfds);
    CHECK(ov_expect(&o, "path a ", 1000), "path (a): '%s'", s_got);
    sleep_ms(50);
    fk_log_clear();
    game_flip(&g, 0, EVENT | ASYNC);
    snprintf(want, sizeof(want), "flip crtc=%u fb=%u flags=0x3 ud=%p", CRTC, g.fbs[0], UD);
    CHECK(fk_log_lines() == 2 && strcmp(fk_log_line(0), "swap") == 0 && strcmp(fk_log_line(1), want) == 0,
          "hidden: the game's flip passes through byte for byte:\n%s", fk_log());
    CHECK(fk_cap_atomic() == 0 && fk_cap_universal() == 0, "no cap is set before the first summon");
    no_violations();
}

static void scenario_path_a(void) {
    overlay o;
    game g;
    int i, mark, test, atomic;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "buffers 0 3 ", 1000), "connected");
    game_run(&g, EVENT | ASYNC);
    fk_log_clear();
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 2000), "shown");
    test = log_find("test", 0, "flags=0x100 ", "31.FB_ID=");
    atomic = log_find("atomic", 0, "flags=0x201 ", "31.FB_ID=");
    CHECK(fk_cap_universal() && fk_cap_atomic(), "the caps are set at the first summon");
    CHECK(test >= 0 && atomic > test, "a TEST_ONLY of the new configuration, then the commit:\n%s", fk_log());
    CHECK(atomic >= 0 && strstr(fk_log_line(atomic), "ud=0x1234") && strstr(fk_log_line(atomic), "31.CRTC_ID=40") &&
              strstr(fk_log_line(atomic), "31.zpos=3") && strstr(fk_log_line(atomic), "30.zpos=0") &&
              strstr(fk_log_line(atomic), "30.FB_ID="),
          "the converted flip: the game's user_data, the primary's frame, the menu plane above it: '%s'",
          atomic >= 0 ? fk_log_line(atomic) : "");
    CHECK(log_find("atomic", 0, "flags=0x203 ", NULL) < 0, "no ASYNC while the menu is up");
    mark = fk_log_lines();
    sleep_ms(60);
    CHECK(log_find("flip", mark, "flags=0x1 ", NULL) >= 0 && log_find("flip", mark, "flags=0x3 ", NULL) < 0,
          "flips with nothing new for the menu pass through, without ASYNC");
    ov_send(&o, "frame 1");
    CHECK(ov_expect(&o, "release 0", 1000), "buffer 0 back once the commit that replaced it completed");
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    CHECK(fk_plane_fb(31) == 0, "the plane is disabled");
    sleep_ms(50);
    mark = fk_log_lines();
    sleep_ms(60);
    CHECK(log_find("atomic", mark, NULL, NULL) < 0 && log_find("flip", mark, "flags=0x3 ", NULL) >= 0,
          "pass-through again, ASYNC as the game asked");
    game_stop(&g);
    for (i = 0; i < s_got_nfds; i++) close(s_got_fds[i]);
    no_violations();
}

static void scenario_gate_solo(void) {
    overlay o;
    game g;
    int f, i;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    game_run(&g, EVENT);
    sleep_ms(50);
    ov_send(&o, "pause on");
    sleep_ms(100);
    f = frames(&g);
    sleep_ms(150);
    CHECK(frames(&g) <= f + 1, "the gate holds the game's render thread (%d -> %d)", f, frames(&g));
    fk_log_clear();
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown over the paused game");
    CHECK(log_find("atomic", 0, "flags=0x0 ud=(nil)", "31.FB_ID=") >= 0,
          "the hook's own commit: blocking, no event, no user_data:\n%s", fk_log());
    for (i = 0; i < 3; i++) {
        ov_send(&o, "heartbeat");
        sleep_ms(200);
    }
    CHECK(frames(&g) <= f + 1, "still paused with the heartbeat coming");
    ov_send(&o, "pause off");
    sleep_ms(150);
    CHECK(frames(&g) > f + 2, "pause off lets the game go");
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    /* The watchdog: shown and paused, then silence. */
    ov_send(&o, "pause on");
    ov_send(&o, "frame 1");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown again");
    sleep_ms(100);
    f = frames(&g);
    sleep_ms(1400);
    CHECK(frames(&g) <= f + 1, "1.5 s without a heartbeat: still held");
    sleep_ms(1000);
    CHECK(frames(&g) > f + 2, "2 s without a heartbeat: the gate lifts");
    CHECK(fk_plane_fb(31) == 0, "and the plane goes down");
    game_stop(&g);
    no_violations();
}

static void scenario_demotion(void) {
    overlay o;
    game g;
    dev_h700();
    fk_refuse_plane(31, 1);
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    game_run(&g, EVENT);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "path c ", 2000) && strstr(s_got, "refused"), "three refusals demote to (c): '%s'", s_got);
    CHECK(fk_log_count("test") >= 3, "each was a TEST_ONLY:\n%s", fk_log());
    CHECK(ov_expect(&o, "shown", 1000), "(c): shown once drawn into the game's frame");
    CHECK(fk_log_count("gl-draw") > 0, "the quad was drawn");
    game_stop(&g);
    no_violations();
}

static void scenario_x_name(void) {
    overlay o;
    game g;
    prctl(PR_SET_NAME, "Xgame", 0, 0, 0); /* before the hook's thread exists: it inherits the name */
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480), "connected");
    CHECK(ov_expect(&o, "path c ", 1000) && strstr(s_got, "atomic"), "a name starting with X: path (c): '%s'", s_got);
    game_run(&g, EVENT);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    CHECK(fk_log_count("cap atomic") == 0, "the hook does not ask for the atomic cap");
    game_stop(&g);
    no_violations();
}

static void scenario_path_b(void) {
    overlay o;
    game g;
    int set, vb;
    dev_rk3326();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "buffers 0 3 0x34325241 0x0 640 480 2560 premult", 1000),
          "connected, premultiplied on the VOP");
    ov_send(&o, "pause on");
    CHECK(ov_expect(&o, "path b ", 1000), "path (b) at the first summon: '%s'", s_got);
    CHECK(fk_cap_universal() && !fk_cap_atomic() && fk_log_count("cap atomic") == 0,
          "the universal-planes cap, not the atomic cap");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    set = log_find("setplane", 0, "plane=37 crtc=40 ", "640x480");
    vb = fk_log_index("vblank", set);
    CHECK(set >= 0 && vb > set, "drmModeSetPlane on win2, then one vblank:\n%s", fk_log());
    CHECK(fk_log_count("atomic") == 0, "no atomic commit on (b)");
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    CHECK(log_find("setplane", 0, "plane=37 crtc=0 fb=0", NULL) >= 0, "win2 disabled");
    no_violations();
}

static void scenario_path_d(void) {
    overlay o;
    game g;
    int mark, put_back, swap;
    char fb0[32], fb1[32];
    dev_s922x();
    CHECK(connect_game(&o, &g, 480, 854) && ov_expect(&o, "buffers 0 3 0x34325241 0x0 480 854 1920 premult", 1000),
          "connected at the panel's size");
    CHECK(ov_expect(&o, "path c ", 1000), "no plane, the gate off: (c)");
    game_run(&g, EVENT);
    sleep_ms(50);
    ov_send(&o, "pause on");
    CHECK(ov_expect(&o, "path d ", 1000), "paused: (d)");
    CHECK(ov_expect(&o, "frozen 0x34325258 0x0 480 854 1920 0", 1000) && s_got_nfds == 1,
          "the paused frame with its dma-buf: '%s' (%d fds)", s_got, s_got_nfds);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    CHECK(log_find("atomic", 0, "flags=0x0 ", "30.SRC_W=31457280") >= 0, "Nano's frame on the primary:\n%s", fk_log());
    sleep_ms(50);
    mark = fk_log_lines();
    ov_send(&o, "hide");
    CHECK(ov_expect(&o, "hidden", 1000), "hidden");
    snprintf(fb0, sizeof(fb0), "30.FB_ID=%u ", g.fbs[0]);
    snprintf(fb1, sizeof(fb1), "30.FB_ID=%u ", g.fbs[1]);
    put_back = log_find("atomic", mark, "flags=0x0 ", "30.FB_ID=");
    CHECK(put_back >= 0 && (strstr(fk_log_line(put_back), fb0) || strstr(fk_log_line(put_back), fb1)),
          "the game's own frame goes back: '%s'", put_back >= 0 ? fk_log_line(put_back) : "");
    sleep_ms(100);
    swap = fk_log_index("swap", mark);
    CHECK(swap > put_back, "the game moves only after the put-back (put-back %d, swap %d)", put_back, swap);
    game_stop(&g);
    no_violations();
}

static void scenario_modeset(void) {
    overlay o;
    game g;
    drmModeModeInfo mode;
    uint32_t conn = 70;
    int mark, down, set;
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    game_run(&g, EVENT);
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    game_stop(&g);
    mark = fk_log_lines();
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 800;
    mode.vdisplay = 600;
    mode.vrefresh = 60;
    drmModeSetCrtc(g.fd, CRTC, g.fbs[0], 0, 0, &conn, 1, &mode);
    down = log_find("atomic", mark, "flags=0x0 ", "31.FB_ID=0");
    set = fk_log_index("setcrtc", mark);
    CHECK(down >= 0 && set > down, "the plane goes down before the game's mode set:\n%s", fk_log());
    CHECK(ov_expect(&o, "buffers 0 3 0x34325241 0x0 800 600 3200 ", 1000), "new buffers at the new size: '%s'", s_got);
    no_violations();
}

static void scenario_afbc(void) {
    overlay o;
    game g;
    int fds[3], i, atomic;
    char line[256];
    dev_arc();
    CHECK(connect_game(&o, &g, 640, 480), "connected");
    CHECK(ov_expect(&o, "alloc 0 3 0x34325241 640 480 premult 0x800000000000071", 1000),
          "Cluster0 takes only AFBC: Nano allocates: '%s'", s_got);
    for (i = 0; i < 3; i++) {
        fds[i] = memfd_create("nano-afbc", MFD_CLOEXEC);
        if (fds[i] >= 0 && ftruncate(fds[i], 4096) != 0) fprintf(stderr, "ftruncate: %s\n", strerror(errno));
    }
    snprintf(line, sizeof(line), "buffers 0 3 0x34325241 0x%llx 640 480 2560 premult", (unsigned long long)FK_AFBC_MOD);
    ov_send_fds(&o, line, fds, 3);
    for (i = 0; i < 3; i++) close(fds[i]);
    sleep_ms(100);
    CHECK(fk_log_count("import") == 3 && log_find("addfb", 0, "mod=0x800000000000071", NULL) >= 0,
          "Nano's buffers imported and added with their modifier:\n%s", fk_log());
    ov_send(&o, "pause on");
    ov_send(&o, "frame 0");
    ov_send(&o, "show");
    CHECK(ov_expect(&o, "shown", 1000), "shown");
    atomic = log_find("atomic", 0, "51.FB_ID=", "51.zpos=3");
    CHECK(atomic >= 0 && strstr(fk_log_line(atomic), "41.zpos=0") && strstr(fk_log_line(atomic), "51.pixel blend mode=1"),
          "on Cluster0 above Esmart0, premultiplied: '%s'", atomic >= 0 ? fk_log_line(atomic) : fk_log());
    no_violations();
}

static int shaded_flip_seen(const game* g, int from) {
    int i = from;
    while ((i = fk_log_index("flip", i)) >= 0) {
        unsigned crtc = 0, fb = 0;
        if (sscanf(fk_log_line(i), "flip crtc=%u fb=%u", &crtc, &fb) == 2 && fb != g->fbs[0] && fb != g->fbs[1]) return 1;
        i++;
    }
    return 0;
}

static void scenario_reinit(void) {
    game g;
    char path[600];
    FILE* f;
    int i, round;
    unsetenv("THIMSY_OVERLAY_SOCK"); /* the shader alone */
    snprintf(path, sizeof(path), "%s/persist.props", s_dir);
    f = fopen(path, "w");
    if (f) {
        fputs("persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=crt-simple\n", f);
        fclose(f);
    }
    dev_h700();
    for (round = 0; round < 2; round++) {
        int mark;
        game_start(&g, 640, 480);
        mark = fk_log_lines();
        for (i = 0; i < 100 && !shaded_flip_seen(&g, mark); i++) {
            game_flip(&g, i, EVENT);
            sleep_ms(20);
        }
        CHECK(shaded_flip_seen(&g, mark), "round %d: the shader's scanout buffer is flipped:\n%s", round, fk_log());
        /* RetroArch's video reinit: its framebuffers, its GBM device and its EGL display go. */
        drmModeRmFB(g.fd, g.fbs[0]);
        drmModeRmFB(g.fd, g.fbs[1]);
        gbm_device_destroy(g.gbm);
        eglTerminate(fk_egl_display());
        CHECK(fk_gbm_live_bos() == 0, "round %d: the ring was freed before the device", round);
        no_violations();
    }
}

/* What the gate listener saw. Written on the hook's thread, read by the test after a wait. */
typedef struct {
    int calls; /* atomic */
    int held[8];
    int lock_busy;    /* atomic: calls during which another thread could not take the hook's lock */
    int on_game;      /* atomic: calls on the game's render thread */
    pthread_t game_thread;
} gate_seen;

static int s_lock_taken; /* atomic */

/* thimsy_plane_shade_owned takes the hook's lock (tp_g.lock); 0 is its state already. */
static void* take_hook_lock(void* arg) {
    (void)arg;
    thimsy_plane_shade_owned(0);
    __atomic_store_n(&s_lock_taken, 1, __ATOMIC_RELEASE);
    return NULL;
}

static void on_gate(int held, void* user) {
    gate_seen* s = (gate_seen*)user;
    const int n = __atomic_load_n(&s->calls, __ATOMIC_ACQUIRE);
    pthread_t t;
    int i;
    if (n < 8) s->held[n] = held;
    if (pthread_equal(pthread_self(), s->game_thread)) __atomic_add_fetch(&s->on_game, 1, __ATOMIC_RELAXED);
    /* The hook's lock is free during the call: another thread takes it while this one waits. It is
     * detached, so a held lock shows as a failure here, not as a deadlock. */
    __atomic_store_n(&s_lock_taken, 0, __ATOMIC_RELEASE);
    if (pthread_create(&t, NULL, take_hook_lock, NULL) == 0) {
        pthread_detach(t);
        for (i = 0; i < 100 && !__atomic_load_n(&s_lock_taken, __ATOMIC_ACQUIRE); i++) sleep_ms(5);
        if (!__atomic_load_n(&s_lock_taken, __ATOMIC_ACQUIRE)) __atomic_add_fetch(&s->lock_busy, 1, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&s->calls, n + 1, __ATOMIC_RELEASE);
}

static int gate_calls(gate_seen* s) { return __atomic_load_n(&s->calls, __ATOMIC_ACQUIRE); }

static void scenario_gate_listener(void) {
    overlay o;
    game g;
    gate_seen seen;
    memset(&seen, 0, sizeof(seen));
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480) && ov_expect(&o, "path a", 1000), "connected");
    game_run(&g, EVENT);
    seen.game_thread = g.thread;
    thimsy_plane_gate_listener(on_gate, &seen);
    sleep_ms(50);
    CHECK(gate_calls(&seen) == 0, "no call while the gate is open");
    ov_send(&o, "pause on");
    sleep_ms(300);
    CHECK(gate_calls(&seen) == 1 && seen.held[0] == 1, "pause on: told held=1 once (%d calls)", gate_calls(&seen));
    ov_send(&o, "pause on");
    sleep_ms(300);
    CHECK(gate_calls(&seen) == 1, "a second pause on: no call (%d calls)", gate_calls(&seen));
    ov_send(&o, "pause off");
    sleep_ms(300);
    CHECK(gate_calls(&seen) == 2 && seen.held[1] == 0, "pause off: told held=0 (%d calls)", gate_calls(&seen));
    CHECK(__atomic_load_n(&seen.lock_busy, __ATOMIC_RELAXED) == 0, "the listener runs with the hook's lock free");
    CHECK(__atomic_load_n(&seen.on_game, __ATOMIC_RELAXED) == 0, "never on the game's render thread");
    thimsy_plane_gate_listener(NULL, NULL);
    ov_send(&o, "pause on");
    sleep_ms(300);
    ov_send(&o, "pause off");
    sleep_ms(300);
    CHECK(gate_calls(&seen) == 2, "removed: no more calls (%d calls)", gate_calls(&seen));
    game_stop(&g);
    no_violations();
}

/* ---- A plane's rectangle (SHADE-CHAIN, slang-global-shaders.md 7.2) ---------------------------- */

#define PRIMARY 30u
/* The fake's property ids (tests/fake/fake_kms.c): FB_ID 1, CRTC_ID 2, SRC_X 3 ... CRTC_H 10. */
#define PROP_FB_ID 1u
#define PROP_CRTC_ID 2u
#define PROP_SRC_X 3u
#define BUNDLE_KEY "0123456789abcdef0123456789abcdef"

static const char kCustomOn[] =
    "persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=custom-gl\npersist.gammaos.shader.custom.target=surface\n";
static const char kShaderOff[] = "persist.gammaos.shader.enable=0\npersist.gammaos.shader.type=custom-gl\n";
static const char kBuiltinOn[] = "persist.gammaos.shader.enable=1\npersist.gammaos.shader.type=crt-simple\n";

/* A one-pass format-1 copy (the fake GL compiles anything; this is what a real one would run). */
static const char kCopyPass[] =
    "#if defined(VERTEX)\n"
    "TS_ATTR vec2 aPosition;\n"
    "TS_ATTR vec2 TexCoord;\n"
    "TS_VARY vec2 vTex;\n"
    "void main() {\n"
    "    vTex = TexCoord;\n"
    "    gl_Position = vec4(aPosition, 0.0, 1.0);\n"
    "}\n"
    "#elif defined(FRAGMENT)\n"
    "uniform sampler2D Source;\n"
    "TS_VARY vec2 vTex;\n"
    "void main() {\n"
    "    TS_FRAG_COLOR = TS_TEX(Source, vTex);\n"
    "}\n"
    "#endif\n";

/* Written whole and renamed into place, so the hook's inotify watch reads it once, complete. */
static void write_text_file(const char* path, const char* text) {
    char tmp[800];
    FILE* f;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "w");
    if (f == NULL) {
        fprintf(stderr, "cannot write %s: %s\n", tmp, strerror(errno));
        return;
    }
    fputs(text, f);
    fclose(f);
    if (rename(tmp, path) != 0) fprintf(stderr, "cannot rename %s: %s\n", tmp, strerror(errno));
}

static void write_settings(const char* text) {
    char path[600];
    snprintf(path, sizeof(path), "%s/persist.props", s_dir);
    write_text_file(path, text);
}

/* A one-pass format-1 bundle in the scenario's own shader cache, published for target. */
static void write_custom_bundle(const char* target) {
    char dir[600], path[700], value[64];
    snprintf(dir, sizeof(dir), "%s/cache", s_dir);
    mkdir(dir, 0700);
    setenv("THIMSY_SHADER_CACHE", dir, 1);
    snprintf(dir, sizeof(dir), "%s/cache/%s", s_dir, BUNDLE_KEY);
    mkdir(dir, 0700);
    snprintf(path, sizeof(path), "%s/manifest", dir);
    write_text_file(path, "needs es100\npass 0 copy.glsl scale=viewport:1 filter=nearest wrap=clamp\n");
    snprintf(path, sizeof(path), "%s/copy.glsl", dir);
    write_text_file(path, kCopyPass);
    snprintf(path, sizeof(path), "%s/run/sys.thimsy.shader.bundle", s_dir);
    snprintf(value, sizeof(value), "%s:%s", target, BUNDLE_KEY);
    write_text_file(path, value);
}

/* An atomic game: its buffers at w x h on the 640x480 mode the device starts with (no mode set of
 * its own), the atomic cap set. */
static void atomic_game_start(game* g, uint32_t w, uint32_t h) {
    int i;
    memset(g, 0, sizeof(*g));
    g->fd = 10;
    g->w = w;
    g->h = h;
    g->gbm = gbm_create_device(g->fd);
    fk_egl_make_game_current();
    eglSwapBuffers(fk_egl_display(), fk_egl_game_surface()); /* the hook learns the display */
    for (i = 0; i < 2; i++) {
        struct drm_mode_create_dumb cd;
        uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
        memset(&cd, 0, sizeof(cd));
        cd.width = w;
        cd.height = h;
        cd.bpp = 32;
        drmIoctl(g->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd);
        handles[0] = cd.handle;
        pitches[0] = cd.pitch;
        drmModeAddFB2(g->fd, w, h, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &g->fbs[i], 0);
    }
    drmSetClientCap(g->fd, DRM_CLIENT_CAP_ATOMIC, 1);
}

/* One frame: FB_ID and CRTC_ID on the primary and, with rect (SRC x y w h in pixels, CRTC x y w h),
 * the plane's rectangle as SDL3-style plane scaling sets it. */
static int atomic_flip(game* g, int i, const uint32_t* rect) {
    drmModeAtomicReqPtr req;
    int k, r;
    eglSwapBuffers(fk_egl_display(), fk_egl_game_surface());
    req = drmModeAtomicAlloc();
    if (req == NULL) return -ENOMEM;
    drmModeAtomicAddProperty(req, PRIMARY, PROP_FB_ID, g->fbs[i & 1]);
    drmModeAtomicAddProperty(req, PRIMARY, PROP_CRTC_ID, CRTC);
    for (k = 0; rect != NULL && k < 8; k++)
        drmModeAtomicAddProperty(req, PRIMARY, PROP_SRC_X + (uint32_t)k, k < 4 ? (uint64_t)rect[k] << 16 : (uint64_t)rect[k]);
    r = drmModeAtomicCommit(g->fd, req, EVENT | DRM_MODE_ATOMIC_NONBLOCK, UD);
    drmModeAtomicFree(req);
    return r;
}

static int shows_game(const game* g) {
    const uint32_t fb = fk_plane_fb(PRIMARY);
    return fb == g->fbs[0] || fb == g->fbs[1];
}

/* The size of the buffer the primary shows, 0x0 for none. */
static void shown_size(uint32_t* w, uint32_t* h) {
    *w = *h = 0;
    if (!fk_fb_size(fk_plane_fb(PRIMARY), w, h)) *w = *h = 0;
}

/* The primary's rectangle: SRC (0, 0, sw, sh) and CRTC (cx, cy, cw, ch). */
static int plane_rect_is(uint32_t sw, uint32_t sh, uint32_t cx, uint32_t cy, uint32_t cw, uint32_t ch) {
    return fk_plane_prop(PRIMARY, "SRC_X") == 0 && fk_plane_prop(PRIMARY, "SRC_Y") == 0 &&
           fk_plane_prop(PRIMARY, "SRC_W") == ((uint64_t)sw << 16) && fk_plane_prop(PRIMARY, "SRC_H") == ((uint64_t)sh << 16) &&
           fk_plane_prop(PRIMARY, "CRTC_X") == cx && fk_plane_prop(PRIMARY, "CRTC_Y") == cy &&
           fk_plane_prop(PRIMARY, "CRTC_W") == cw && fk_plane_prop(PRIMARY, "CRTC_H") == ch;
}

static const char* plane_rect_text(void) {
    static char text[160];
    snprintf(text, sizeof(text), "fb %u SRC (%llu,%llu,%llu,%llu) CRTC (%llu,%llu,%llu,%llu)", fk_plane_fb(PRIMARY),
             (unsigned long long)(fk_plane_prop(PRIMARY, "SRC_X") >> 16), (unsigned long long)(fk_plane_prop(PRIMARY, "SRC_Y") >> 16),
             (unsigned long long)(fk_plane_prop(PRIMARY, "SRC_W") >> 16), (unsigned long long)(fk_plane_prop(PRIMARY, "SRC_H") >> 16),
             (unsigned long long)fk_plane_prop(PRIMARY, "CRTC_X"), (unsigned long long)fk_plane_prop(PRIMARY, "CRTC_Y"),
             (unsigned long long)fk_plane_prop(PRIMARY, "CRTC_W"), (unsigned long long)fk_plane_prop(PRIMARY, "CRTC_H"));
    return text;
}

static void scenario_plane_rect(void) {
    static const uint32_t kRect[8] = {0, 0, 320, 240, 80, 0, 480, 360};
    game g;
    uint32_t w = 0, h = 0;
    int i = 0, n, ok;
    unsetenv("THIMSY_OVERLAY_SOCK"); /* the shader alone */
    write_custom_bundle("surface");
    write_settings(kCustomOn);
    dev_h700();
    atomic_game_start(&g, 320, 240);

    /* (a) The preset draws the plane's scaling: a CRTC-sized buffer, SRC its whole, the game's CRTC. */
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        CHECK(atomic_flip(&g, i++, kRect) == 0, "frame %d is committed", i);
        ok = !shows_game(&g) && fk_plane_fb(PRIMARY) != 0;
        if (!ok) sleep_ms(20);
    }
    shown_size(&w, &h);
    CHECK(ok && w == 480 && h == 360, "the custom preset's scanout buffer is CRTC-sized: %ux%u\n%s", w, h, fk_log());
    CHECK(plane_rect_is(480, 360, 80, 0, 480, 360), "SRC (0,0,480,360) and the game's CRTC: %s", plane_rect_text());

    /* (b) Shader off; the game now sends only FB_ID: its first unshaded frame has its own SRC back. */
    write_settings(kShaderOff);
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        atomic_flip(&g, i++, NULL);
        ok = shows_game(&g);
        if (!ok) sleep_ms(20);
    }
    CHECK(ok, "the shader goes off");
    CHECK(plane_rect_is(320, 240, 80, 0, 480, 360), "the first unshaded frame carries the game's rectangle: %s",
          plane_rect_text());
    atomic_flip(&g, i++, NULL);
    CHECK(shows_game(&g) && plane_rect_is(320, 240, 80, 0, 480, 360), "and it stays: %s", plane_rect_text());

    /* (c) The preset again (the hook still knows the rectangle), then a built-in type, FB_ID alone. */
    write_settings(kCustomOn);
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        atomic_flip(&g, i++, NULL);
        shown_size(&w, &h);
        ok = !shows_game(&g) && w == 480 && h == 360 && plane_rect_is(480, 360, 80, 0, 480, 360);
        if (!ok) sleep_ms(20);
    }
    CHECK(ok, "the rewrite again with FB_ID alone: %s", plane_rect_text());
    write_settings(kBuiltinOn);
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        atomic_flip(&g, i++, NULL);
        shown_size(&w, &h);
        ok = !(w == 480 && h == 360);
        if (!ok) sleep_ms(20);
    }
    CHECK(ok && w == 320 && h == 240, "a frame at the game's size: %ux%u", w, h);
    CHECK(plane_rect_is(320, 240, 80, 0, 480, 360), "its commit put the game's rectangle back: %s", plane_rect_text());
    for (n = 0, ok = 0; n < 150 && !ok; n++) {
        atomic_flip(&g, i++, NULL);
        ok = !shows_game(&g) && fk_plane_fb(PRIMARY) != 0;
        if (!ok) sleep_ms(20);
    }
    shown_size(&w, &h);
    CHECK(ok && w == 320 && h == 240 && plane_rect_is(320, 240, 80, 0, 480, 360),
          "shaded at the game's size on the game's rectangle: %ux%u, %s", w, h, plane_rect_text());
    no_violations();
}

static void scenario_no_float(void) {
    overlay o;
    game g;
    write_custom_bundle("surface");
    dev_h700();
    CHECK(connect_game(&o, &g, 640, 480), "connected");
    write_settings(kCustomOn);
    game_run(&g, EVENT);
    CHECK(ov_expect(&o, "shader no_float_buffers ", 5000), "a preset on Just Games without float colour buffers: '%s'",
          s_got);
    game_stop(&g);
    no_violations();
}

/* ---- Running them ----------------------------------------------------------------------------- */

typedef struct {
    const char* name;
    void (*run)(void);
} scenario;

static const scenario kScenarios[] = {
    {"hidden", scenario_hidden},   {"path_a", scenario_path_a}, {"gate_solo", scenario_gate_solo},
    {"demotion", scenario_demotion}, {"x_name", scenario_x_name}, {"path_b", scenario_path_b},
    {"path_d", scenario_path_d},   {"modeset", scenario_modeset}, {"afbc", scenario_afbc},
    {"reinit", scenario_reinit},   {"gate_listener", scenario_gate_listener},
    {"plane_rect", scenario_plane_rect}, {"no_float", scenario_no_float},
};

int main(int argc, char** argv) {
    char base[] = "/tmp/tp-shell-XXXXXX";
    size_t i;
    int failed = 0, run = 0;
    if (mkdtemp(base) == NULL) {
        perror("mkdtemp");
        return 1;
    }
    for (i = 0; i < sizeof(kScenarios) / sizeof(kScenarios[0]); i++) {
        pid_t pid;
        int status = 0;
        if (argc > 1 && strcmp(argv[1], kScenarios[i].name) != 0) continue;
        run++;
        pid = fork();
        if (pid == 0) {
            char run_dir[600], persist[600];
            snprintf(s_dir, sizeof(s_dir), "%s/%s", base, kScenarios[i].name);
            mkdir(s_dir, 0700);
            snprintf(run_dir, sizeof(run_dir), "%s/run", s_dir);
            mkdir(run_dir, 0700);
            snprintf(persist, sizeof(persist), "%s/persist.props", s_dir);
            setenv("THIMSY_RUN_DIR", run_dir, 1);
            setenv("THIMSY_PERSIST_FILE", persist, 1);
            alarm(30);
            kScenarios[i].run();
            fprintf(stderr, "%s: %d checks, %d failed\n", kScenarios[i].name, s_tests, s_failed);
            fflush(stderr);
            _exit(s_failed ? 1 : 0);
        }
        if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            failed++;
            fprintf(stderr, "scenario %s FAILED (status 0x%x)\n", kScenarios[i].name, (unsigned)status);
        }
    }
    printf("%d scenarios, %d failed\n", run, failed);
    return failed ? 1 : 0;
}
