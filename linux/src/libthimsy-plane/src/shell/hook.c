/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The hook's state, its start, and its thread (docs/linux/global-shaders.md 3.1, 3.5, 6.2;
 * overlay.md 2A.2 to 2A.6): the thread watches the store's files with inotify and publishes the
 * shader settings, compiles a bundle in the compile context when the frame path asks for one,
 * re-shades the last frame while the game is not flipping, and frees the shader's resources 10 s
 * after it went off. For the menu plane it connects to overlay.sock once the game has attached
 * (retrying once a second while the overlay is absent), reads the overlay's lines, makes the
 * menu's solo commits and runs the heartbeat watchdog. It also connects to rescue.sock, the CPU
 * Quick Menu's (overlay.md 8.1), and reads its lines. While the menu is hidden and both links are
 * connected it sleeps in poll() with no timeout of its own.
 *
 * For the display extras (PLANE-DISPLAY) it also watches the colour file Nano's Linux Display
 * writes (/run/thimsy/colour) and has it applied again on the game's CRTC when it changes, and it
 * sends the `target` line when a custom preset's resolved target changes. Both happen on a file
 * change, never per frame.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <time.h>
#include <unistd.h>

#include "shell/hook.h"
#include "thimsy/shade_store.h"

tp_hook tp_g = {
    .lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP,
    .settings_lock = PTHREAD_MUTEX_INITIALIZER,
    .dpy = EGL_NO_DISPLAY,
    .drm_fd = -1,
    .wake_fd = -1,
    .mk = {.caps_atomic = -1, .caps_universal = -1, .crtc_index = -1},
    .live_rotation = -1,
};

static pthread_once_t s_start_once = PTHREAD_ONCE_INIT;
static int s_shade_on; /* atomic: tp_shade_on_fast */
static int s_debug = -1;

int64_t tp_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void tp_log(const char* fmt, ...) {
    va_list ap;
    if (s_debug < 0) {
        const char* d = getenv("THIMSY_PLANE_DEBUG");
        s_debug = d && *d && strcmp(d, "0") != 0;
    }
    if (!s_debug) return;
    fputs("libthimsy-plane: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

int tp_shade_on_fast(void) { return __atomic_load_n(&s_shade_on, __ATOMIC_ACQUIRE); }

/* ---- Settings --------------------------------------------------------------------------------- */

/* `target <surface|composition>` for sys.gammaos.shader.custom.target_now (PLANE-DISPLAY): sent
 * while a custom type is chosen, and only when it changes. Android's gammaCustomTarget() publishes
 * the resolved target the same way: the menu's Apply To, else the preset's own. Since SHADE-CHAIN
 * the hook resolves it as the runner does (ts_target_effective): Apply To, then the target Nano
 * published with the bundle key (sys.thimsy.shader.bundle, already the preset's own), then surface
 * (wave 3 merge, CU-WAVE3-2). The watch thread has the store's settings only, so a bundle whose own
 * target differs from the published one is sent as published until the next change. Called on the
 * watch thread, and once at the start before it runs. */
static void publish_target(const ts_settings* st) {
    static char last[16];
    gs_target_resolved t;
    const char* name;
    if (!gs_type_is_custom(st->type)) return;
    t = ts_target_effective(st);
    name = gs_target_name(t.target);
    if (name[0] == '\0' || strcmp(name, last) == 0) return;
    snprintf(last, sizeof(last), "%s", name);
    tp_overlay_send_target(name);
}

#define READ_AGAIN_NS 1000000000LL
/* When the settings are read again, after a read that failed or once the thread has its watches; 0: they
 * were read. The watch thread's, and the start's before that thread runs. */
static int64_t s_read_again;

/* Reads the store and the parameter file, and publishes them if anything changed. A file that is there
 * but cannot be read now (the game has used up its file descriptors, or memory is short) changes
 * nothing: what was read before stays, not the defaults, which would turn the shader and Black Frame
 * Insertion off in the middle of the game, and it is read again a second later. */
static void load_settings(const char* persist_file, const char* run_dir) {
    static ts_store fresh; /* the watch thread's only; large, so not on its stack */
    static char params[sizeof(tp_g.param_file)];
    static int read_once;
    ts_settings st;
    const char* why;
    size_t plen = 0;
    char* p;
    int changed;
    memset(&fresh, 0, sizeof(fresh)); /* the comparison below covers whole items, padding included */
    s_read_again = 0;
    if (ts_store_load(&fresh, persist_file, run_dir)) {
        read_once = 1;
    } else {
        tp_log("cannot read %s, or a key in %s", persist_file, run_dir);
        s_read_again = tp_now_ns() + READ_AGAIN_NS;
        if (read_once) return;
    }
    p = ts_read_param_file(TS_SHADER_DIR, &plen);
    if (p && plen < sizeof(params)) {
        memcpy(params, p, plen);
    } else if (p == NULL && (errno == EMFILE || errno == ENFILE || errno == ENOMEM)) {
        s_read_again = tp_now_ns() + READ_AGAIN_NS;
        plen = tp_g.param_file_len; /* written by this function alone */
        memcpy(params, tp_g.param_file, plen);
    } else {
        plen = 0;
    }
    free(p);
    pthread_mutex_lock(&tp_g.settings_lock);
    changed = tp_g.store_staged.count != fresh.count || plen != tp_g.param_file_len ||
              memcmp(&tp_g.store_staged.items, &fresh.items, sizeof(ts_kv) * (size_t)fresh.count) != 0 ||
              memcmp(tp_g.param_file, params, plen) != 0;
    if (changed) {
        tp_g.store_staged = fresh;
        memcpy(tp_g.param_file, params, plen);
        tp_g.param_file_len = plen;
        tp_g.settings_gen++;
    }
    pthread_mutex_unlock(&tp_g.settings_lock);
    ts_settings_read(&fresh, &st);
    __atomic_store_n(&s_shade_on, tp_shade_wanted(&st, &why), __ATOMIC_RELEASE);
    tp_bfi_publish_settings(&fresh);
    publish_target(&st);
}

/* ---- The thread ------------------------------------------------------------------------------- */

static int add_watch_dir(int ifd, const char* path_of_file_or_dir, int is_file) {
    char dir[PATH_MAX];
    size_t n = strlen(path_of_file_or_dir);
    if (n >= sizeof(dir)) return -1;
    memcpy(dir, path_of_file_or_dir, n + 1);
    if (is_file) {
        char* slash = strrchr(dir, '/');
        if (slash == NULL) return -1;
        *slash = '\0';
    }
    /* The store replaces files by rename, so the folder is watched, not the file. */
    return inotify_add_watch(ifd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_ATTRIB | IN_MOVE_SELF);
}

/* The watches and the names under them the runner reads. Every other sys.* key, the store's temp
 * files and the rest of GammaShader/ are written often and change nothing here, so their events
 * do not re-read persist.props. The colour file's folder (/run/thimsy) is watched for that one
 * name; two watches on one folder share a descriptor, so each name is checked on its own. */
typedef struct {
    int persist, run, shader, colour; /* watch descriptors; -1 when not watched */
    const char* persist_base;         /* persist.props' file name */
    const char* colour_base;          /* the colour file's name */
} watches;

#define W_SETTINGS 1 /* persist.props, a sys.* key the runner reads, or .shader_params */
#define W_COLOUR 2   /* the colour file */

static int sys_key_read(const char* name) {
    int i;
    for (i = 0; ts_store_sys_keys[i]; i++)
        if (strcmp(name, ts_store_sys_keys[i]) == 0) return 1;
    return 0;
}

/* W_SETTINGS, W_COLOUR or both for one event; 0 when it names nothing the hook reads. */
static int event_matters(watches* w, const struct inotify_event* ev) {
    int what = 0;
    /* GammaShader/ was deleted or renamed, and its watch ended: the thread watches it again once it is back. */
    if ((ev->mask & IN_IGNORED) && ev->wd == w->shader) w->shader = -1;
    /* Events lost, or a folder went: read everything again (the colour is applied again only if
     * its text changed). */
    if (ev->mask & (IN_Q_OVERFLOW | IN_IGNORED)) return W_SETTINGS | W_COLOUR;
    if (ev->len == 0 || ev->name[0] == '\0') { /* the folder itself changed */
        if (ev->wd == w->persist || ev->wd == w->run || ev->wd == w->shader) what |= W_SETTINGS;
        if (ev->wd == w->colour) what |= W_COLOUR;
        return what;
    }
    if ((ev->wd == w->persist && strcmp(ev->name, w->persist_base) == 0) ||
        (ev->wd == w->run && sys_key_read(ev->name)) ||
        (ev->wd == w->shader && strcmp(ev->name, ".shader_params") == 0))
        what |= W_SETTINGS;
    if (ev->wd == w->colour && strcmp(ev->name, w->colour_base) == 0) what |= W_COLOUR;
    return what;
}

/* Drains the inotify queue; W_SETTINGS and W_COLOUR for what its events name. */
static int drain_events(int ifd, watches* w) {
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    ssize_t n;
    int matters = 0;
    while ((n = read(ifd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off + (ssize_t)sizeof(struct inotify_event) <= n) {
            const struct inotify_event* ev = (const struct inotify_event*)(const void*)(buf + off);
            /* GammaShader/ was renamed, and its watch went with it. Given up here, the watch ends in
             * IN_IGNORED, read by this same loop, as it does when the folder is deleted. */
            if ((ev->mask & IN_MOVE_SELF) && ev->wd == w->shader) inotify_rm_watch(ifd, ev->wd);
            matters |= event_matters(w, ev);
            off += (ssize_t)sizeof(struct inotify_event) + (ssize_t)ev->len;
        }
    }
    return matters;
}

/* Shortens timeout_ms so poll() returns by at (monotonic ns); at 0 means nothing is due. */
static void wake_by(int* timeout_ms, int64_t at, int64_t now) {
    int64_t ms;
    if (at == 0) return;
    ms = at <= now ? 0 : (at - now + 999999) / 1000000;
    if (ms > 60000) ms = 60000;
    if (*timeout_ms < 0 || ms < *timeout_ms) *timeout_ms = (int)ms;
}

/* How long the thread ticks at the menu's cap for one settings change. A change the screen never comes
 * to show (a preset that does not compile, a commit the kernel refuses) is looked at once a second
 * after that, not 30 times a second for the rest of the game. */
#define RESHADE_FAST_NS 2000000000LL

static void* thread_main(void* arg) {
    const char* persist_file;
    const char* run_dir;
    const char* slash;
    int ifd;
    int pending_reshade = 0; /* settings not yet on screen that a re-shade may still have to show */
    int64_t pending_since = 0; /* since when, for the settings generation pending_gen */
    uint32_t pending_gen = 0;
    int64_t menu_next = 0;   /* when the menu's watchdog or solo commit is next due; 0: never */
    int64_t sample_next = 0; /* when Follow Screen's next sample is due; 0: not sampling */
    int64_t stack_next = 0;  /* when a refused lower-panel flip is sent again (interpose.c); 0: none */
    /* Black Frame Insertion (bfi_kms.c): TP_BFI_WAIT_VBLANK while it runs (the thread ticks at each
     * vblank), a time while it ticks by the clock, 0 when off (no wake at all). */
    int64_t bfi_next = 0;
    unsigned bfi_seq = 0;
    watches w;
    const char* colour_file = tp_colour_path();
    (void)arg;
    ts_store_roots(NULL, &persist_file, &run_dir);
    slash = strrchr(persist_file, '/');
    w.persist_base = slash ? slash + 1 : persist_file;
    slash = strrchr(colour_file, '/');
    w.colour_base = slash ? slash + 1 : colour_file;
    w.persist = w.run = w.shader = w.colour = -1;
    ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (ifd >= 0) {
        w.persist = add_watch_dir(ifd, persist_file, 1);
        w.run = add_watch_dir(ifd, run_dir, 0);
        w.shader = add_watch_dir(ifd, TS_SHADER_DIR, 0);
        w.colour = add_watch_dir(ifd, colour_file, 1);
        if (w.colour < 0) tp_log("cannot watch %s: a colour change during the game waits for its next mode set", colour_file);
    }
    /* The start read the settings before the watches were there, and a change between the two gave no
     * event: they are read once more, in the first round below. */
    s_read_again = tp_now_ns();
    for (;;) {
        struct pollfd pfd[4];
        int timeout_ms, n, npfd = 2, ofd, rfd, oi = -1, ri = -1;
        int rescue_connectable;
        int64_t now;
        char want[sizeof(tp_g.wanted_dir)];
        pfd[0].fd = ifd;
        pfd[0].events = POLLIN;
        pfd[1].fd = tp_g.wake_fd;
        pfd[1].events = POLLIN;
        ofd = tp_overlay_fd();
        if (ofd >= 0) {
            oi = npfd++;
            pfd[oi].fd = ofd;
            pfd[oi].events = POLLIN;
            pfd[oi].revents = 0;
        }
        rfd = tp_rescue_fd();
        if (rfd >= 0) {
            ri = npfd++;
            pfd[ri].fd = rfd;
            pfd[ri].events = POLLIN;
            pfd[ri].revents = 0;
        }
        /* Tick at the menu's cap while a re-shade may be due, and once a second while the free is
         * (the shader is off). Otherwise, a shader that is on included, sleep until a file the
         * runner reads changes or the frame path asks for a compile; with no inotify (or no
         * GammaShader/ now), once a second. */
        now = tp_now_ns();
        if (pending_reshade && now - pending_since < RESHADE_FAST_NS)
            timeout_ms = (int)(tp_g.shade.reshade_interval_ns / 1000000);
        else if (pending_reshade || (tp_g.shade.resources_live && tp_g.shade.disabled_since_ns != 0))
            timeout_ms = 1000;
        else
            timeout_ms = (ifd >= 0 && w.shader >= 0) ? -1 : 1000;
        wake_by(&timeout_ms, s_read_again, now);
        /* The menu: its watchdog and solo commits, and the overlay's connect once the game has
         * attached. Hidden and connected, neither sets a timeout. */
        wake_by(&timeout_ms, menu_next, now);
        wake_by(&timeout_ms, sample_next, now);
        wake_by(&timeout_ms, stack_next, now);
        wake_by(&timeout_ms, bfi_next > 0 ? bfi_next : 0, now);
        if (tp_g.attached && ofd < 0 && !tp_menu_live()) wake_by(&timeout_ms, tp_overlay_next_try(), now);
        rescue_connectable = 0;
        if (rfd < 0 && tp_g.attached && tp_rescue_wanted()) {
            pthread_mutex_lock(&tp_g.lock);
            rescue_connectable = tp_menu_rescue_may_connect_locked();
            pthread_mutex_unlock(&tp_g.lock);
        }
        if (rescue_connectable) wake_by(&timeout_ms, tp_rescue_next_try(), now);
        if (bfi_next == TP_BFI_WAIT_VBLANK) timeout_ms = 0; /* the vblank wait below is the sleep */
        n = poll(pfd, (nfds_t)npfd, timeout_ms);
        if (n < 0 && errno != EINTR) break;
        if (n > 0 && (pfd[0].revents & POLLIN)) {
            const int what = drain_events(ifd, &w);
            if (what & W_SETTINGS) load_settings(persist_file, run_dir);
            if (what & W_COLOUR) { /* Night Light, calibration or DC dimming changed during the game */
                pthread_mutex_lock(&tp_g.lock);
                tp_colour_changed_locked();
                pthread_mutex_unlock(&tp_g.lock);
            }
        }
        if (ifd >= 0 && w.shader < 0) { /* GammaShader/ may be made after the game starts, or again */
            w.shader = add_watch_dir(ifd, TS_SHADER_DIR, 0);
            if (w.shader >= 0) load_settings(persist_file, run_dir); /* its .shader_params may be there already */
        }
        if (s_read_again != 0 && tp_now_ns() >= s_read_again) load_settings(persist_file, run_dir);
        if (n > 0 && (pfd[1].revents & POLLIN)) {
            uint64_t v;
            if (read(tp_g.wake_fd, &v, sizeof(v)) < 0) {
            }
        }
        now = tp_now_ns();
        if (oi >= 0 && n > 0 && (pfd[oi].revents & (POLLIN | POLLHUP | POLLERR))) tp_overlay_read(now);
        if (ri >= 0 && n > 0 && (pfd[ri].revents & (POLLIN | POLLHUP | POLLERR))) tp_rescue_read(now);
        /* A new connection only once the menu is down, so a set is never replaced on screen. */
        if (tp_g.attached && tp_overlay_fd() < 0 && !tp_menu_live()) tp_overlay_try_connect(now);
        /* rescue.sock: again after a mode change or a new display (a new `hello`); a new link only
         * once the last link's buffers are off screen and freed. */
        if (tp_rescue_wanted()) {
            int hang_up;
            pthread_mutex_lock(&tp_g.lock);
            hang_up = tp_menu_rescue_wants_hang_up_locked();
            pthread_mutex_unlock(&tp_g.lock);
            if (hang_up) tp_rescue_hang_up(now, hang_up == 2);
            rescue_connectable = 0;
            if (tp_rescue_fd() < 0 && tp_g.attached) {
                pthread_mutex_lock(&tp_g.lock);
                rescue_connectable = tp_menu_rescue_may_connect_locked();
                pthread_mutex_unlock(&tp_g.lock);
            }
            if (rescue_connectable) tp_rescue_try_connect(now);
        }

        /* A compile the frame path asked for. */
        pthread_mutex_lock(&tp_g.lock);
        memcpy(want, tp_g.wanted_dir, sizeof(want));
        pthread_mutex_unlock(&tp_g.lock);
        if (want[0]) {
            tp_shade_compile_on_thread(want);
            /* A large preset compiles for seconds, and the overlay's heartbeats waited unread: they are
             * read before the watchdog below judges it, or it takes the Quick Menu down and lets the
             * paused game go. An overlay that really fell silent sent nothing to read. */
            if (tp_overlay_fd() >= 0) tp_overlay_read(tp_now_ns());
        }

        /* Black Frame Insertion: the next vblank, waited for without the lock; the refresh after
         * it is committed first thing under the lock. */
        {
            int64_t bfi_vbl = 0;
            if (bfi_next == TP_BFI_WAIT_VBLANK) bfi_vbl = tp_bfi_wait_vblank_unlocked(&bfi_seq);
            pthread_mutex_lock(&tp_g.lock);
            bfi_next = tp_bfi_thread_locked(tp_now_ns(), bfi_vbl, bfi_seq);
        }

        /* Re-shade and free, under the commit mutex. */
        now = tp_now_ns();
        {
            uint32_t gen;
            const int was_pending = pending_reshade;
            int on = tp_shade_on_fast();
            pthread_mutex_lock(&tp_g.settings_lock);
            gen = tp_g.settings_gen;
            pthread_mutex_unlock(&tp_g.settings_lock);
            tp_shade_note_settings(&tp_g.shade, now, on);
            if (tp_shade_should_reshade(&tp_g.shade, now, gen, on) && tp_g.last_game_fb != 0 &&
                ((tp_g.have_setcrtc && tp_real.drmModeSetCrtc != NULL) || tp_menu_can_solo_primary())) {
                /* The game is paused or stalled: show the new settings on its last frame with a
                 * blocking, event-free commit, so the game gets no event it did not ask for (3.5).
                 * O2's atomic solo commit of the primary where the atomic cap is set (the menu
                 * plane, if up, stays as it is; under path (d) the frame becomes Nano's frozen
                 * picture instead, since Nano's frame covers the primary); else the game's own
                 * mode set repeated, which the KMS helpers apply as a plane update when the mode is
                 * the same (guess; SH-8 checks there is no blank). */
                uint32_t fb = 0;
                tp_g.shade.last_reshade_ns = now;
                if (tp_shade_refresh_locked()) fb = tp_shade_s1_locked(tp_g.drm_fd, tp_g.last_game_fb, 0);
                if (fb == 0) fb = tp_g.last_game_fb; /* off now: the game's own frame goes back */
                if (tp_turn_active()) { /* a turned frame stays turned (ORIENT D4c, parity item 20's live turn) */
                    const uint32_t turned = tp_turn_frame_locked(tp_g.drm_fd, fb);
                    if (turned != 0) fb = turned;
                }
                /* While Black Frame Insertion runs, its thread is the only one that commits: the
                 * re-shaded frame is the one BFI shows again at its next repeat (a stalled game),
                 * from a copy as every frame BFI shows. */
                if (tp_bfi_active_locked() && fb == tp_g.last_game_fb) {
                    const uint32_t copied = tp_bfi_copy_frame_locked(tp_g.drm_fd, fb);
                    if (copied != 0) fb = copied;
                }
                if (tp_g.turn_must && fb == tp_g.last_game_fb) {
                    /* Its copy failed: what is on screen stays, never the frame sideways. */
                } else if (tp_bfi_active_locked() || tp_menu_reshade_locked(fb) ||
                    (tp_g.have_setcrtc && tp_real.drmModeSetCrtc != NULL &&
                     tp_real.drmModeSetCrtc(tp_g.drm_fd, tp_g.crtc_id, fb, 0, 0, tp_g.setcrtc_conn,
                                            tp_g.setcrtc_conn_count, &tp_g.setcrtc_mode) == 0)) {
                    tp_g.shade.ring_on_screen = fb != tp_g.last_game_fb;
                    tp_g.shade.settings_shown = gen;
                    tp_g.last_shown_fb = fb;
                }
            }
            if (!tp_sample_active_locked() && tp_shade_should_free(&tp_g.shade, now)) tp_shade_free_locked();
            /* Only what the re-shade above could act on: a game with neither a kept SetCrtc nor an
             * atomic cap waits, and ticking for it would wake the thread for nothing; so does one
             * whose SDL draws the shader itself. */
            pending_reshade = tp_g.shade.path == TP_PATH_S1 && !tp_g.shade.owned_by_sdl && tp_g.shade.last_flip_ns != 0 &&
                              tp_g.shade.settings_shown != gen && (on || tp_g.shade.ring_on_screen) &&
                              tp_g.last_game_fb != 0 && (tp_g.have_setcrtc || tp_menu_can_solo_primary());
            if (!was_pending || gen != pending_gen) pending_since = now;
            pending_gen = gen;
        }
        menu_next = tp_menu_thread_locked(tp_now_ns());
        /* Follow Screen over the game (sample.c): after the frame's own work, at its own rate. */
        tp_sample_run_locked(tp_now_ns());
        sample_next = tp_sample_due_locked();
        /* Dual-Stack Display: a lower-panel frame the kernel refused, once the game has stopped. */
        stack_next = tp_stack_thread_locked(tp_now_ns());
        pthread_mutex_unlock(&tp_g.lock);
        tp_menu_gate_notify(); /* the gate listener, outside the lock (SDL-PATCH, CU-SDL-PATCH-9) */
        tp_menu_thread_unlocked(); /* path (b)'s vblank, without the lock */
    }
    if (ifd >= 0) close(ifd);
    return NULL;
}

/* After fork the child has no hook thread and shares nothing it may rely on: pass everything
 * through there. */
static void atfork_child(void) { tp_g.forked = 1; }

static int mali_g31(void) {
    /* The menu's cap is 20 Hz on Mali-G31 (overlay.md 7). The session names the GPU in the game's
     * environment as THIMSY_GPU; unset means not G31 (guess at the variable; SH4 settles it with
     * the session's GpuEnv). */
    const char* g = getenv("THIMSY_GPU");
    return g && strstr(g, "G31") != NULL;
}

static void start(void) {
    const char* persist_file;
    const char* run_dir;
    pthread_attr_t attr;
    tp_real_resolve();
    tp_fbtable_init(&tp_g.fbs);
    tp_shade_init(&tp_g.shade, mali_g31());
    tp_menu_init(&tp_g.menu);
    tp_g.panel_rotation = tp_panel_rotation(getenv("THIMSY_PANEL_ROTATION"));
    tp_turn_init(); /* usually done already, at the game's first query */
    pthread_atfork(NULL, NULL, atfork_child);
    /* The first frame already knows the settings. */
    ts_store_roots(NULL, &persist_file, &run_dir);
    load_settings(persist_file, run_dir);
    tp_g.wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    tp_g.thread_started = pthread_create(&tp_g.thread, &attr, thread_main, NULL) == 0;
    pthread_attr_destroy(&attr);
    if (!tp_g.thread_started) tp_log("no hook thread: settings are read once, and no re-shade runs");
}

void tp_hook_start(void) { pthread_once(&s_start_once, start); }
