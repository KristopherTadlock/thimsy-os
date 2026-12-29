/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * ovz-game: the KMS test game of overlay.md section 12 (Z2, Z8, Z9, Z10, S2, S6).
 *
 * It flips an animation (a moving bar, the frame number, corner markers) with legacy page flips
 * or atomic commits, vsync on or off, drawn by the CPU into dumb buffers or by GLES on GBM (the
 * shape of SDL's KMSDRM back end). It counts what the game sees: flip events and their times,
 * missed vblanks, EBUSY and other errors, and events it never asked for.
 *
 * --inject-menu does in this process what the plane hook will do inside a game (overlay.md 2A.4
 * path (a)), so Z2 and Z8 can run before the hook exists: every MS milliseconds the menu plane is
 * shown or hidden; while shown, each legacy flip becomes one atomic commit with the game's buffer
 * on the primary and the menu on the menu plane, the same user_data, and no ASYNC; the menu is
 * redrawn at --menu-hz into three buffers, and a buffer is reused only after the commit that
 * replaced it completed. --inject-with setplane puts the menu up with legacy drmModeSetPlane from
 * a second thread instead (Z8's RK3326 win2 test). With the real hook preloaded, leave
 * --inject-menu off and summon the menu the hook's way.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>

#include "egl_gbm.h"
#include "kms.h"
#include "ovz_core.h"

#define GAME_BUFS 4
#define MENU_BUFS 3
#define SAMPLES 65536
#define LATENCIES 1024
/* menu_pending: the commit in flight takes the menu down */
#define MENU_OFF (-2)

typedef struct {
    int index;
    uint32_t fb_id;
    ovz_dumb dumb;      /* --draw cpu */
    struct gbm_bo* bo;  /* --draw gl */
    int used;
} game_buf;

static struct {
    const char* device;
    const char* connector;
    int atomic;           /* the game itself flips by atomic commits */
    int gl;
    int vsync;
    double secs;
    uint64_t max_frames;
    double inject_ms;     /* 0: no injected menu */
    int inject_setplane;
    uint32_t menu_plane;
    double menu_hz;
    double modeset_every;
    double freeze_after, freeze_for;
    const char* input;
    int flash;
    const char* save;
    const char* baseline;
    const char* check;
} opt = {NULL, NULL, 0, 0, 1, 30, 0, 0, 0, 0, 30, 0, 0, 0, NULL, 0, NULL, NULL, NULL};

static volatile sig_atomic_t g_stop;

static ovz_kms K;
static ovz_egl E;
static game_buf bufs[GAME_BUFS];
static game_buf* shown;   /* scanned out now */
static game_buf* pending; /* flipped to, event not yet seen */
static ovz_flips flips;
static double interval_buf[SAMPLES];
static ovz_stats latency;
static double latency_buf[LATENCIES];
static uint64_t ebusy, errors, frames, async_dropped, modesets, modeset_errors;
static int first_frame_marked;
static uint32_t primary_id;
static ovz_plane_props primary_props;
static double period_ms;

/* the injected menu */
static ovz_plane_props menu_props;
static ovz_dumb menu[MENU_BUFS];
static int menu_on = -1, menu_pending = -1, menu_drawn = -1;
static double menu_last_draw;
static uint32_t menu_phase;
static volatile int plane_shown; /* the plane carries the menu now (or after the pending commit) */
static int64_t menu_zpos = -1;
/* menu_errors and menu_ebusy: the set-plane thread's and the take-down around a mode set; a
 * converted flip that fails counts as the game's flip (ebusy, errors) and in convert_failures. */
static uint64_t menu_commits, menu_errors, menu_ebusy, convert_failures;
static uint64_t menu_solo_commits; /* the hook thread's stand-in: the menu alone, the game silent */
static pthread_mutex_t menu_lock = PTHREAD_MUTEX_INITIALIZER;
static int menu_asked; /* --inject-menu was given (inject_ms goes to 0 when the driver refuses) */
static double start_ms;

/* S2 and S6 */
static int input_fd = -1;
static int flash_next;          /* the next frame drawn is white */
static uint64_t flash_key_us;   /* the press it answers */
static game_buf* flash_buf;     /* the white frame in flight */

/* Z8 */
static int frozen_done;
static const char* after_freeze = "not run";
static int after_freeze_pending;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void usage(void) {
    fputs("usage: ovz-game [--legacy | --atomic] [--draw cpu|gl] [--vsync on|off] [--secs S] [--frames N]\n"
          "                [--inject-menu MS] [--inject-with atomic|setplane] [--menu-plane ID] [--menu-hz HZ]\n"
          "                [--modeset-every S] [--freeze-after S --freeze-for S]\n"
          "                [--input /dev/input/eventN] [--flash] [--save FILE] [--baseline FILE]\n"
          "                [--check ID] [--device /dev/dri/cardN] [--connector NAME]\n"
          "A KMS test game for docs/linux/overlay.md section 12 (Z2, Z8, Z9, Z10, S2, S6).\n",
          stderr);
}

static void kmsg_mark(const char* text) {
    int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (fd < 0) return;
    if (write(fd, text, strlen(text)) < 0) {
        /* best effort: a marker for S5's timing */
    }
    close(fd);
}

static void on_flip(int fd, unsigned int seq, unsigned int sec, unsigned int usec, unsigned int crtc, void* data) {
    uint64_t ts = (uint64_t)sec * 1000000u + usec;
    (void)fd;
    (void)crtc;
    /* Only the flip in flight is waited for: a second event for it is as foreign as a stranger's. */
    if (!pending || data != (void*)pending) {
        flips.foreign++;
        return;
    }
    ovz_flips_event(&flips, seq, ts, !opt.vsync && !plane_shown);
    frames++;
    if (!first_frame_marked) {
        first_frame_marked = 1;
        kmsg_mark("ovz-game: first frame\n");
    }
    if (data == (void*)flash_buf && flash_key_us) {
        ovz_stats_add(&latency, (double)(int64_t)(ts - flash_key_us) / 1000.0);
        flash_key_us = 0;
        flash_buf = NULL;
    }
    if (opt.gl && shown && shown != (game_buf*)data && shown->bo) {
        gbm_surface_release_buffer(E.surf, shown->bo);
        shown->bo = NULL;
        shown->used = 0;
    }
    shown = (game_buf*)data;
    pending = NULL;
    pthread_mutex_lock(&menu_lock);
    if (menu_pending != -1) {
        /* the buffer the plane showed before is free only now */
        menu_on = menu_pending == MENU_OFF ? -1 : menu_pending;
        menu_pending = -1;
    }
    pthread_mutex_unlock(&menu_lock);
}

/* Waits up to TIMEOUT_MS for a DRM or input event. */
static void pump(int timeout_ms) {
    struct pollfd pfd[2];
    int n = 1;
    drmEventContext ev;
    memset(&ev, 0, sizeof(ev));
    ev.version = 3;
    ev.page_flip_handler2 = on_flip;
    pfd[0].fd = K.fd;
    pfd[0].events = POLLIN;
    if (input_fd >= 0) {
        pfd[1].fd = input_fd;
        pfd[1].events = POLLIN;
        n = 2;
    }
    if (poll(pfd, (nfds_t)n, timeout_ms) <= 0) return;
    if (pfd[0].revents & POLLIN) drmHandleEvent(K.fd, &ev);
    if (n == 2 && (pfd[1].revents & POLLIN)) {
        struct input_event ie[16];
        ssize_t got = read(input_fd, ie, sizeof(ie));
        int i;
        for (i = 0; got > 0 && i < (int)(got / (ssize_t)sizeof(ie[0])); i++) {
            uint64_t t;
            if (ie[i].type != EV_KEY) continue;
#ifdef input_event_sec
            t = (uint64_t)ie[i].input_event_sec * 1000000u + (uint64_t)ie[i].input_event_usec;
#else
            t = (uint64_t)ie[i].time.tv_sec * 1000000u + (uint64_t)ie[i].time.tv_usec;
#endif
            printf("key %u %s at %.1f ms\n", ie[i].code, ie[i].value == 1 ? "down" : ie[i].value == 0 ? "up" : "repeat",
                   (double)t / 1000.0 - start_ms);
            if (opt.flash && ie[i].value == 1 && !flash_key_us && !flash_next) {
                flash_next = 1;
                flash_key_us = t;
            }
        }
    }
}

static void wait_idle(void) {
    double until = ovz_now_ms() + 1000;
    /* Also after Ctrl-C: the flip in flight then is no error. */
    while (pending && ovz_now_ms() < until) pump(50);
    if (pending) {
        /* An event that never came: count it and go on. */
        errors++;
        pending = NULL;
    }
}

static game_buf* next_cpu_buf(void) {
    int i;
    for (i = 0; i < GAME_BUFS; i++) {
        if (&bufs[i] != shown && &bufs[i] != pending) return &bufs[i];
    }
    return NULL;
}

/* Draws frame FRAMES into a free buffer and returns it. */
static game_buf* draw_frame(void) {
    int flash = flash_next;
    game_buf* b;
    if (!opt.gl) {
        ovz_image im;
        b = next_cpu_buf();
        if (!b) return NULL;
        im.px = (uint32_t*)b->dumb.map;
        im.stride = b->dumb.pitch / 4;
        im.w = b->dumb.w;
        im.h = b->dumb.h;
        ovz_game_frame(&im, (uint32_t)frames, flash);
    } else {
        ovz_rect r[OVZ_GAME_RECTS_MAX];
        int n = ovz_game_rects(E.w, E.h, (uint32_t)frames, flash, r, OVZ_GAME_RECTS_MAX), i;
        struct gbm_bo* bo = NULL;
        uint32_t fb = 0;
        if (n > OVZ_GAME_RECTS_MAX) n = OVZ_GAME_RECTS_MAX;
        ovz_gl_paint(r, n, E.w, E.h, 1, 0xff000000u);
        if (ovz_egl_present(&E, K.fd, &bo, &fb, NULL) != 0) return NULL;
        b = NULL;
        for (i = 0; i < GAME_BUFS && !b; i++) {
            if (bufs[i].used && bufs[i].bo == bo) b = &bufs[i];
        }
        for (i = 0; i < GAME_BUFS && !b; i++) {
            if (!bufs[i].used) b = &bufs[i];
        }
        if (!b) {
            gbm_surface_release_buffer(E.surf, bo);
            return NULL;
        }
        b->used = 1;
        b->bo = bo;
        b->fb_id = fb;
    }
    if (flash) {
        flash_next = 0;
        flash_buf = b;
    }
    return b;
}

/* ---- the injected menu ------------------------------------------------------------------- */

static int menu_wanted(double now) {
    if (opt.inject_ms <= 0) return 0;
    return ((uint64_t)((now - start_ms) / opt.inject_ms)) % 2 == 1;
}

/* Draws the next menu picture if it is due; returns the buffer to put up (or the one up now). */
static int menu_next(double now) {
    int i, pick = -1;
    pthread_mutex_lock(&menu_lock);
    if (menu_drawn >= 0 && now - menu_last_draw < 1000.0 / opt.menu_hz) {
        pick = menu_drawn;
    } else {
        for (i = 0; i < MENU_BUFS && pick < 0; i++) {
            if (i != menu_on && i != menu_pending) pick = i;
        }
    }
    pthread_mutex_unlock(&menu_lock);
    if (pick < 0) return menu_drawn;
    if (pick != menu_drawn) {
        ovz_image im;
        im.px = (uint32_t*)menu[pick].map;
        im.stride = menu[pick].pitch / 4;
        im.w = menu[pick].w;
        im.h = menu[pick].h;
        ovz_menu_frame(&im, 1, 230, menu_phase);
        menu_phase += 6;
        menu_last_draw = now;
        menu_drawn = pick;
    }
    return pick;
}

static void menu_state(ovz_plane_state* s, int idx) {
    memset(s, 0, sizeof(*s));
    s->plane_id = opt.menu_plane;
    s->fb_id = idx >= 0 ? menu[idx].fb_id : 0;
    s->w = K.mode.hdisplay;
    s->h = K.mode.vdisplay;
    s->src_w = K.mode.hdisplay;
    s->src_h = K.mode.vdisplay;
    s->zpos = menu_zpos;
    s->blend = 1; /* Nano's buffers are premultiplied */
}

static void* setplane_thread(void* arg) {
    (void)arg;
    while (!g_stop) {
        double now = ovz_now_ms();
        int want = menu_wanted(now), rc;
        if (want) {
            int idx = menu_next(now);
            rc = drmModeSetPlane(K.fd, opt.menu_plane, K.crtc_id, menu[idx].fb_id, 0, 0, 0, K.mode.hdisplay,
                                 K.mode.vdisplay, 0, 0, (uint32_t)K.mode.hdisplay << 16,
                                 (uint32_t)K.mode.vdisplay << 16);
            pthread_mutex_lock(&menu_lock);
            if (rc == 0) {
                /* drmModeSetPlane returns once the plane shows it: the old buffer is free. */
                menu_on = idx;
                menu_commits++;
                plane_shown = 1;
            } else if (rc == -EBUSY) {
                menu_ebusy++;
            } else {
                menu_errors++;
            }
            pthread_mutex_unlock(&menu_lock);
        } else if (plane_shown) {
            rc = drmModeSetPlane(K.fd, opt.menu_plane, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            pthread_mutex_lock(&menu_lock);
            if (rc == 0) {
                plane_shown = 0;
                menu_on = -1;
            } else {
                menu_errors++;
            }
            pthread_mutex_unlock(&menu_lock);
        }
        usleep((useconds_t)(1e6 / opt.menu_hz));
    }
    return NULL;
}

/* ---- flips ------------------------------------------------------------------------------- */

/* RC is what libdrm (or the hook in its place) returned: 0 or -errno. errno itself is only the
 * bare driver's: the hook goes on working after a refused call, and refuses some by itself. */
static int count_error(int rc) {
    if (rc == 0) return 0;
    if (rc == -EBUSY) {
        ebusy++;
    } else {
        errors++;
    }
    return -1;
}

/* The game's flip of B, converted while the injected menu is up (or coming down). */
static int flip(game_buf* b) {
    double now = ovz_now_ms();
    int want = !opt.inject_setplane && menu_wanted(now);
    int convert = !opt.inject_setplane && opt.inject_ms > 0 && (want || plane_shown);
    uint32_t flags = DRM_MODE_PAGE_FLIP_EVENT;
    int rc;
    if (!opt.vsync) {
        if (convert) {
            async_dropped++; /* the hook drops ASYNC while the menu is up (overlay.md 2A.4) */
        } else {
            flags |= DRM_MODE_PAGE_FLIP_ASYNC;
        }
    }
    if (!opt.atomic && !convert) {
        rc = drmModePageFlip(K.fd, K.crtc_id, b->fb_id, flags, b);
        if (rc != 0 && (flags & DRM_MODE_PAGE_FLIP_ASYNC) && rc == -EINVAL) {
            /* no DRM_CAP_ASYNC_PAGE_FLIP: note it and flip with vsync from now on */
            fprintf(stderr, "ovz-game: the driver refuses ASYNC page flips; vsync on from here\n");
            opt.vsync = 1;
            return flip(b);
        }
        if (count_error(rc) == 0) pending = b;
        return rc;
    }
    {
        drmModeAtomicReq* req = drmModeAtomicAlloc();
        ovz_plane_state ms;
        int menu_idx = -1;
        if (!req) return -1;
        if (convert && ovz_kms_enable_atomic(&K) != 0) {
            fprintf(stderr, "ovz-game: the driver refuses the atomic cap: no injected menu\n");
            opt.inject_ms = 0;
            drmModeAtomicFree(req);
            return flip(b);
        }
        if (drmModeAtomicAddProperty(req, primary_id, primary_props.fb_id, b->fb_id) < 0) {
            drmModeAtomicFree(req);
            return -1;
        }
        if (convert) {
            menu_idx = want ? menu_next(now) : -1;
            menu_state(&ms, menu_idx);
            if (ovz_atomic_plane(req, K.fd, &menu_props, &ms, K.crtc_id) != 0) {
                /* a half-built request is never committed: the game flips alone from here */
                fprintf(stderr, "ovz-game: plane %u lacks a property the menu needs: no injected menu\n",
                        opt.menu_plane);
                opt.inject_ms = 0;
                drmModeAtomicFree(req);
                return flip(b);
            }
        }
        rc = drmModeAtomicCommit(K.fd, req, DRM_MODE_ATOMIC_NONBLOCK | flags, b);
        drmModeAtomicFree(req);
        if (rc != 0 && !convert && !opt.vsync && rc == -EINVAL) {
            /* Atomic ASYNC is new (and per driver): note it and flip with vsync from now on. */
            fprintf(stderr, "ovz-game: the driver refuses atomic ASYNC; vsync on from here\n");
            opt.vsync = 1;
            return flip(b);
        }
        if (count_error(rc) == 0) {
            pending = b;
            if (convert) {
                menu_commits++;
                pthread_mutex_lock(&menu_lock);
                if (!want) {
                    menu_pending = MENU_OFF;
                } else if (menu_idx >= 0 && menu_idx != menu_on) {
                    menu_pending = menu_idx;
                }
                pthread_mutex_unlock(&menu_lock);
                plane_shown = want;
            }
        } else if (convert) {
            convert_failures++;
        }
        return rc;
    }
}

/* The hook's own thread when the game has not flipped for 2 frame periods (overlay.md 2A.4): the
 * menu plane alone, by a blocking commit with no event. It shows, redraws at --menu-hz and hides
 * the menu as the game's converted flips would. Called only while no game flip is in flight. */
static void menu_solo(double now) {
    drmModeAtomicReq* req;
    ovz_plane_state ms;
    int want = menu_wanted(now), idx = -1, rc;
    if (opt.inject_ms <= 0 || opt.inject_setplane) return;
    if (!want && !plane_shown) return;
    if (ovz_kms_enable_atomic(&K) != 0) {
        fprintf(stderr, "ovz-game: the driver refuses the atomic cap: no injected menu\n");
        opt.inject_ms = 0;
        return;
    }
    if (want) {
        idx = menu_next(now);
        if (idx < 0) return;
        if (plane_shown && idx == menu_on) return; /* no new picture due */
    }
    req = drmModeAtomicAlloc();
    if (!req) return;
    menu_state(&ms, idx);
    if (ovz_atomic_plane(req, K.fd, &menu_props, &ms, K.crtc_id) != 0) {
        /* a half-built request is never committed */
        drmModeAtomicFree(req);
        fprintf(stderr, "ovz-game: plane %u lacks a property the menu needs: no injected menu\n", opt.menu_plane);
        opt.inject_ms = 0;
        return;
    }
    rc = drmModeAtomicCommit(K.fd, req, 0, NULL);
    drmModeAtomicFree(req);
    if (rc == 0) {
        /* blocking: the plane shows IDX (or nothing) now, so the buffer it showed before is free */
        menu_commits++;
        menu_solo_commits++;
        pthread_mutex_lock(&menu_lock);
        menu_on = idx;
        menu_pending = -1;
        pthread_mutex_unlock(&menu_lock);
        plane_shown = want;
    } else if (rc == -EBUSY) {
        menu_ebusy++;
    } else {
        menu_errors++;
    }
}

/* Z2's "a mode set while shown": the hook takes the plane down around the game's mode set. */
static void modeset(game_buf* b) {
    int rc;
    wait_idle();
    if (plane_shown && !opt.inject_setplane) {
        drmModeAtomicReq* req = drmModeAtomicAlloc();
        ovz_plane_state ms;
        menu_state(&ms, -1);
        rc = -EINVAL;
        if (req && ovz_atomic_plane(req, K.fd, &menu_props, &ms, K.crtc_id) == 0) {
            rc = drmModeAtomicCommit(K.fd, req, 0, NULL);
        }
        if (rc == 0) {
            /* a blocking commit: the plane is off when it returns */
            plane_shown = 0;
            pthread_mutex_lock(&menu_lock);
            menu_on = -1;
            menu_pending = -1;
            pthread_mutex_unlock(&menu_lock);
        } else if (rc == -EBUSY) {
            menu_ebusy++;
        } else {
            menu_errors++;
        }
        if (req) drmModeAtomicFree(req);
    }
    if (opt.atomic) {
        drmModeAtomicReq* req = drmModeAtomicAlloc();
        uint32_t blob = 0;
        ovz_plane_state ps;
        /* The primary's whole state, as drmModeSetCrtc sets it: under ovz-run the home's buffers
         * went with it, so the kernel left the primary with no CRTC and no rectangles, and FB_ID
         * alone would be refused (EINVAL). Later flips change only FB_ID. */
        memset(&ps, 0, sizeof(ps));
        ps.plane_id = primary_id;
        ps.fb_id = b->fb_id;
        ps.w = ps.src_w = K.mode.hdisplay;
        ps.h = ps.src_h = K.mode.vdisplay;
        ps.zpos = -1;
        ps.blend = -1;
        rc = -EINVAL;
        if (req && ovz_atomic_modeset(req, &K, &K.mode, &blob) == 0 &&
            ovz_atomic_plane(req, K.fd, &primary_props, &ps, K.crtc_id) == 0) {
            rc = drmModeAtomicCommit(K.fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
        }
        if (req) drmModeAtomicFree(req);
        if (blob) drmModeDestroyPropertyBlob(K.fd, blob);
    } else {
        rc = drmModeSetCrtc(K.fd, K.crtc_id, b->fb_id, 0, 0, &K.conn_id, 1, &K.mode);
    }
    modesets++;
    if (rc != 0) {
        modeset_errors++;
        fprintf(stderr, "ovz-game: mode set failed: %s\n", strerror(-rc));
    } else {
        if (opt.gl && shown && shown != b && shown->bo) {
            gbm_surface_release_buffer(E.surf, shown->bo);
            shown->bo = NULL;
            shown->used = 0;
        }
        shown = b;
    }
    ovz_flips_break(&flips);
}

/* ---- set-up ------------------------------------------------------------------------------ */

static int parse(int argc, char** argv) {
    int i;
    for (i = 1; i < argc; i++) {
        const char* a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : NULL;
#define NEED()                                                    \
    do {                                                          \
        if (!v) {                                                 \
            fprintf(stderr, "ovz-game: %s needs a value\n", a);   \
            return -1;                                            \
        }                                                         \
        i++;                                                      \
    } while (0)
        if (!strcmp(a, "--legacy")) {
            opt.atomic = 0;
        } else if (!strcmp(a, "--atomic")) {
            opt.atomic = 1;
        } else if (!strcmp(a, "--draw")) {
            NEED();
            if (strcmp(v, "cpu") && strcmp(v, "gl")) return -1;
            opt.gl = !strcmp(v, "gl");
        } else if (!strcmp(a, "--vsync")) {
            NEED();
            if (strcmp(v, "on") && strcmp(v, "off")) return -1;
            opt.vsync = !strcmp(v, "on");
        } else if (!strcmp(a, "--secs")) {
            NEED();
            if (!ovz_parse_double(v, &opt.secs) || opt.secs <= 0) return -1;
        } else if (!strcmp(a, "--frames")) {
            uint32_t n;
            NEED();
            if (!ovz_parse_u32(v, &n)) return -1;
            opt.max_frames = n;
        } else if (!strcmp(a, "--inject-menu")) {
            NEED();
            if (!ovz_parse_double(v, &opt.inject_ms) || opt.inject_ms < 0) return -1;
        } else if (!strcmp(a, "--inject-with")) {
            NEED();
            if (strcmp(v, "atomic") && strcmp(v, "setplane")) return -1;
            opt.inject_setplane = !strcmp(v, "setplane");
        } else if (!strcmp(a, "--menu-plane")) {
            NEED();
            if (!ovz_parse_u32(v, &opt.menu_plane)) return -1;
        } else if (!strcmp(a, "--menu-hz")) {
            NEED();
            if (!ovz_parse_double(v, &opt.menu_hz) || opt.menu_hz <= 0 || opt.menu_hz > 240) return -1;
        } else if (!strcmp(a, "--modeset-every")) {
            NEED();
            if (!ovz_parse_double(v, &opt.modeset_every) || opt.modeset_every < 0) return -1;
        } else if (!strcmp(a, "--freeze-after")) {
            NEED();
            if (!ovz_parse_double(v, &opt.freeze_after) || opt.freeze_after < 0) return -1;
        } else if (!strcmp(a, "--freeze-for")) {
            NEED();
            if (!ovz_parse_double(v, &opt.freeze_for) || opt.freeze_for < 0) return -1;
        } else if (!strcmp(a, "--input")) {
            NEED();
            opt.input = v;
        } else if (!strcmp(a, "--flash")) {
            opt.flash = 1;
        } else if (!strcmp(a, "--save")) {
            NEED();
            opt.save = v;
        } else if (!strcmp(a, "--baseline")) {
            NEED();
            opt.baseline = v;
        } else if (!strcmp(a, "--check")) {
            const ovz_check* c;
            NEED();
            c = ovz_check_find(v);
            if (!c) {
                fprintf(stderr, "ovz-game: no check %s\n", v);
                return -1;
            }
            opt.check = c->id;
        } else if (!strcmp(a, "--device")) {
            NEED();
            opt.device = v;
        } else if (!strcmp(a, "--connector")) {
            NEED();
            opt.connector = v;
        } else {
            return -1;
        }
#undef NEED
    }
    if (opt.flash && !opt.input) {
        fprintf(stderr, "ovz-game: --flash needs --input\n");
        return -1;
    }
    if (!opt.check) {
        if (opt.flash) {
            opt.check = "S2";
        } else if (opt.input) {
            opt.check = "S6";
        } else if (opt.freeze_for > 0) {
            opt.check = "Z8";
        } else {
            opt.check = "Z2";
        }
    }
    return 0;
}

static int open_input(void) {
    unsigned char keys[KEY_MAX / 8 + 1];
    int clk = CLOCK_MONOTONIC, k, held = 0;
    input_fd = open(opt.input, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (input_fd < 0) {
        fprintf(stderr, "ovz-game: %s: %s\n", opt.input, strerror(errno));
        return -1;
    }
    /* Key times on the DRM events' clock, so S2's latency is one subtraction. */
    if (ioctl(input_fd, EVIOCSCLOCKID, &clk) != 0) {
        fprintf(stderr, "ovz-game: %s keeps the real-time clock: latencies are not measured\n", opt.input);
        opt.flash = 0;
    }
    memset(keys, 0, sizeof(keys));
    if (ioctl(input_fd, EVIOCGKEY(sizeof(keys)), keys) < 0) {
        fprintf(stderr, "ovz-game: %s: the held keys cannot be read: %s\n", opt.input, strerror(errno));
        return -1;
    }
    for (k = 0; k < KEY_MAX; k++) {
        if (keys[k / 8] & (1u << (k % 8))) {
            printf("held at start: key %d (S6 / Q4: none should be)\n", k);
            held++;
        }
    }
    printf("keys held at start: %d\n", held);
    return 0;
}

static int setup_menu(void) {
    int i;
    if (opt.inject_ms <= 0) return 0;
    menu_asked = 1;
    if (!opt.menu_plane) {
        opt.menu_plane = ovz_overlay_plane(&K, DRM_FORMAT_ARGB8888, 1, primary_id);
    }
    if (!opt.menu_plane) {
        fprintf(stderr, "ovz-game: no overlay plane takes linear ARGB8888 on this CRTC: give --menu-plane\n");
        return -1;
    }
    if (ovz_kms_plane_props(&K, opt.menu_plane, &menu_props) != 0) {
        fprintf(stderr, "ovz-game: plane %u has no FB_ID or CRTC_ID\n", opt.menu_plane);
        return -1;
    }
    if (menu_props.zpos && menu_props.zpos_mutable) {
        /* above the primary: its zpos now + 1, within the menu plane's range */
        uint64_t primary_z = 0;
        int64_t want;
        ovz_prop(K.fd, primary_id, DRM_MODE_OBJECT_PLANE, "zpos", &primary_z, NULL);
        want = (int64_t)primary_z + 1;
        if (want < (int64_t)menu_props.zpos_min) want = (int64_t)menu_props.zpos_min;
        if (want > (int64_t)menu_props.zpos_max) want = (int64_t)menu_props.zpos_max;
        menu_zpos = want;
    }
    for (i = 0; i < MENU_BUFS; i++) {
        if (ovz_dumb_create(K.fd, K.mode.hdisplay, K.mode.vdisplay, DRM_FORMAT_ARGB8888, &menu[i]) != 0) {
            fprintf(stderr, "ovz-game: no menu buffer: %s\n", strerror(errno));
            return -1;
        }
    }
    printf("menu: plane %u, zpos %lld, %s, shown and hidden every %.0f ms, drawn at %.0f Hz\n", opt.menu_plane,
           (long long)menu_zpos, opt.inject_setplane ? "drmModeSetPlane" : "atomic commits", opt.inject_ms,
           opt.menu_hz);
    return 0;
}

static int setup_buffers(char* err, size_t err_len) {
    int i;
    if (opt.gl) {
        return ovz_egl_window(&E, K.fd, K.mode.hdisplay, K.mode.vdisplay, GBM_FORMAT_XRGB8888, NULL, 0, err,
                              err_len);
    }
    for (i = 0; i < GAME_BUFS; i++) {
        bufs[i].index = i;
        if (ovz_dumb_create(K.fd, K.mode.hdisplay, K.mode.vdisplay, DRM_FORMAT_XRGB8888, &bufs[i].dumb) != 0) {
            snprintf(err, err_len, "dumb buffer: %s", strerror(errno));
            return -1;
        }
        bufs[i].fb_id = bufs[i].dumb.fb_id;
    }
    return 0;
}

/* Prints and saves the run. 0, or 1 when it fails against the baseline, cannot be compared or
 * cannot be saved. A run a signal STOPPED is neither compared nor saved, and returns 1: a few
 * clean seconds would pass, and as a baseline their few missed vblanks fail a whole run. */
static int summarise(int stopped) {
    ovz_summary s;
    int rc = 0;
    double elapsed = (ovz_now_ms() - start_ms) / 1000.0;
    ovz_summary_clear(&s);
    s.frames = (double)frames;
    s.missed = (double)flips.missed_vblanks;
    s.ebusy = (double)(ebusy + menu_ebusy);
    s.errors = (double)(errors + modeset_errors + menu_errors);
    s.foreign = (double)flips.foreign;
    s.mean_ms = ovz_stats_mean(&flips.intervals);
    s.stddev_ms = ovz_stats_stddev(&flips.intervals);
    s.p95_ms = ovz_stats_percentile(&flips.intervals, 95);
    s.max_ms = flips.intervals.max;
    s.fps = elapsed > 0 ? (double)frames / elapsed : 0;
    s.latency_count = (double)latency.n;
    s.latency_median_ms = latency.n ? ovz_stats_percentile(&latency, 50) : -1;

    printf("\n");
    ovz_check_banner(stdout, opt.check);
    printf("output: %s %ux%u@%.2f Hz on %s; %s flips, %s, vsync %s\n", K.conn_name, K.mode.hdisplay,
           K.mode.vdisplay, period_ms > 0 ? 1000.0 / period_ms : 0.0, K.path, opt.atomic ? "atomic" : "legacy",
           opt.gl ? "GLES on GBM" : "CPU into dumb buffers", opt.vsync ? "on" : "off");
    printf("frames %.0f in %.1f s (%.2f fps); missed vblanks %.0f; late %llu; EBUSY %.0f; errors %.0f; "
           "foreign events %.0f\n",
           s.frames, elapsed, s.fps, s.missed, (unsigned long long)flips.late, s.ebusy, s.errors, s.foreign);
    printf("flip interval: mean %.3f ms, spread %.3f ms, 95th %.3f ms, max %.3f ms\n", s.mean_ms, s.stddev_ms,
           s.p95_ms, s.max_ms);
    if (menu_asked) {
        printf("menu: %llu commits; converted flips refused %llu; set-plane or take-down EBUSY %llu, other errors "
               "%llu; ASYNC dropped on %llu flips while shown\n",
               (unsigned long long)menu_commits, (unsigned long long)convert_failures, (unsigned long long)menu_ebusy,
               (unsigned long long)menu_errors, (unsigned long long)async_dropped);
    }
    if (opt.modeset_every > 0) {
        printf("mode sets: %llu, %llu failed\n", (unsigned long long)modesets, (unsigned long long)modeset_errors);
    }
    if (opt.freeze_for > 0) {
        printf("the first flip after the freeze: %s\n", after_freeze);
        if (opt.inject_ms > 0 && !opt.inject_setplane) {
            printf("menu commits alone while the game was silent: %llu\n", (unsigned long long)menu_solo_commits);
        }
    }
    if (opt.flash) {
        printf("key to flip event of the white frame: %.0f presses, median %.2f ms\n", s.latency_count,
               s.latency_median_ms);
    }
    if (stopped) {
        printf("result: NOT FINISHED, stopped early: the numbers above do not cover the run%s\n",
               opt.save ? "; nothing saved" : "");
        return 1;
    }
    /* The baseline before the save: both may name one file. */
    if (opt.baseline) {
        FILE* f = fopen(opt.baseline, "r");
        char text[4096];
        ovz_summary base;
        char why[1024];
        size_t got;
        rc = 1;
        if (!f) {
            printf("result: no baseline (%s: %s)\n", opt.baseline, strerror(errno));
        } else {
            got = fread(text, 1, sizeof(text) - 1, f);
            text[got] = 0;
            fclose(f);
            if (ovz_summary_parse(text, &base) < 0) {
                printf("result: %s is not a saved run\n", opt.baseline);
            } else {
                int ok = !strcmp(opt.check, "S2") ? ovz_compare_s2(&base, &s, why, sizeof(why))
                                                  : ovz_compare_z2(&base, &s, why, sizeof(why));
                printf("%s\n", why);
                if (menu_asked && !menu_commits) {
                    printf("fail: the menu was never shown\n");
                    ok = 0;
                }
                if (ok) rc = 0;
                printf("result: %s\n", ok ? "PASS" : "FAIL");
            }
        }
    } else {
        printf("result: recorded; compare with a run without the menu or the hook (--save, then --baseline)\n");
    }
    if (opt.save) {
        FILE* f = fopen(opt.save, "w");
        if (f) {
            ovz_summary_write(f, opt.check, &s);
            fclose(f);
            printf("saved: %s\n", opt.save);
        } else {
            fprintf(stderr, "ovz-game: %s: %s\n", opt.save, strerror(errno));
            rc = 1;
        }
    }
    return rc;
}

int main(int argc, char** argv) {
    char err[256] = "";
    struct sigaction sa;
    pthread_t menu_thread;
    int have_thread = 0, stopped, rc;
    double last_modeset, freeze_at = -1, last_print;
    game_buf* first;

    memset(&menu_thread, 0, sizeof(menu_thread));
    if (parse(argc, argv) != 0) {
        usage();
        return 2;
    }
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    ovz_check_banner(stdout, opt.check);

    if (ovz_kms_open(&K, opt.device, opt.connector, opt.atomic, 1, err, sizeof(err)) != 0) {
        fprintf(stderr, "ovz-game: %s\n", err);
        return 1;
    }
    period_ms = ovz_mode_period_ms(&K.mode);
    primary_id = ovz_primary_plane(&K);
    /* A bare legacy run needs none of them, and may have the hook in its process: ask nothing there. */
    if (primary_id && (opt.atomic || opt.inject_ms > 0)) ovz_kms_plane_props(&K, primary_id, &primary_props);
    if ((opt.atomic || (opt.inject_ms > 0 && !opt.inject_setplane)) && !primary_props.fb_id) {
        fprintf(stderr, "ovz-game: no primary plane with FB_ID on this CRTC\n");
        return 1;
    }
    if (setup_buffers(err, sizeof(err)) != 0) {
        fprintf(stderr, "ovz-game: %s\n", err);
        return 1;
    }
    if (setup_menu() != 0) return 1;
    if (opt.input && open_input() != 0) return 1;
    ovz_flips_init(&flips, period_ms, interval_buf, SAMPLES);
    ovz_stats_init(&latency, latency_buf, LATENCIES);
    start_ms = ovz_now_ms();
    kmsg_mark("ovz-game: start\n");

    first = draw_frame();
    if (!first) {
        fprintf(stderr, "ovz-game: could not draw the first frame\n");
        return 1;
    }
    modeset(first);
    modesets = 0; /* the first one is the start, not Z2's */
    last_modeset = ovz_now_ms();
    last_print = last_modeset;
    if (opt.freeze_for > 0) freeze_at = start_ms + opt.freeze_after * 1000.0;
    if (opt.inject_ms > 0 && opt.inject_setplane) {
        if (pthread_create(&menu_thread, NULL, setplane_thread, NULL) == 0) have_thread = 1;
    }

    while (!g_stop) {
        double now = ovz_now_ms();
        game_buf* b;
        if (now - start_ms >= opt.secs * 1000.0) break;
        if (opt.max_frames && frames >= opt.max_frames) break;
        if (now - last_print >= 1000.0) {
            printf("t=%.0f s frames=%llu missed=%llu ebusy=%llu errors=%llu menu=%s\n", (now - start_ms) / 1000.0,
                   (unsigned long long)frames, (unsigned long long)flips.missed_vblanks,
                   (unsigned long long)(ebusy + menu_ebusy), (unsigned long long)errors,
                   plane_shown ? "shown" : "hidden");
            fflush(stdout);
            last_print = now;
        }
        if (freeze_at >= 0 && !frozen_done && now >= freeze_at) {
            /* Z8: the game stops flipping and sleeps in user space; the menu must still animate.
             * With the atomic stand-in, after 2 silent frame periods the menu is committed alone
             * (the hook's thread), so the first flip after the freeze follows solo commits. */
            double until, silent_from;
            int solo = opt.inject_ms > 0 && !opt.inject_setplane;
            wait_idle();
            printf("freeze: no flips for %.1f s%s\n", opt.freeze_for,
                   solo ? "; the menu is committed alone after 2 frame periods" : "");
            silent_from = ovz_now_ms();
            until = silent_from + opt.freeze_for * 1000.0;
            while (!g_stop && ovz_now_ms() < until) {
                double t = ovz_now_ms();
                if (solo && t - silent_from >= 2.0 * period_ms) menu_solo(t);
                usleep(solo ? 5000 : 20000);
            }
            frozen_done = 1;
            /* --secs is the time the game flips: 12.1's Z8 run (30 s, frozen from 10 to 30) would
             * otherwise end here, before the flip it is about. */
            opt.secs += opt.freeze_for;
            after_freeze_pending = 1;
            ovz_flips_break(&flips);
            continue;
        }
        b = draw_frame();
        if (!b) {
            pump(50);
            continue;
        }
        if (opt.modeset_every > 0 && now - last_modeset >= opt.modeset_every * 1000.0) {
            modeset(b);
            last_modeset = ovz_now_ms();
            continue;
        }
        rc = flip(b);
        if (rc == 0) {
            if (after_freeze_pending) {
                after_freeze = "accepted";
                after_freeze_pending = 0;
            }
            wait_idle();
        } else {
            if (after_freeze_pending) {
                after_freeze = rc == -EBUSY ? "EBUSY" : "failed";
                after_freeze_pending = 0;
            }
            if (b == flash_buf) {
                /* refused: the press is answered by the next frame, white too */
                flash_buf = NULL;
                flash_next = 1;
            }
            if (opt.gl && b->bo) {
                gbm_surface_release_buffer(E.surf, b->bo);
                b->bo = NULL;
                b->used = 0;
            }
            pump(5);
        }
    }
    stopped = g_stop; /* by a signal; --secs and --frames leave the loop without it */
    g_stop = 1;
    if (have_thread) pthread_join(menu_thread, NULL);
    wait_idle();
    rc = summarise(stopped);
    ovz_kms_restore(&K);
    if (opt.gl) ovz_egl_close(&E);
    ovz_kms_close(&K);
    return rc;
}
