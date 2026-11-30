/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The hook's state, its start, and its thread (docs/linux/global-shaders.md 3.1, 3.5, 6.2): the
 * thread watches the store's files with inotify and publishes the shader settings, compiles a
 * bundle in the compile context when the frame path asks for one, re-shades the last frame while
 * the game is not flipping, and frees the shader's resources 10 s after it went off.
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

/* Reads the store and the parameter file, and publishes them if anything changed. */
static void load_settings(const char* persist_file, const char* run_dir) {
    static ts_store fresh; /* the watch thread's only; large, so not on its stack */
    static char params[sizeof(tp_g.param_file)];
    ts_settings st;
    const char* why;
    size_t plen = 0;
    char* p;
    int changed;
    memset(&fresh, 0, sizeof(fresh)); /* the comparison below covers whole items, padding included */
    if (!ts_store_load(&fresh, persist_file, run_dir)) tp_log("cannot read %s", persist_file);
    p = ts_read_param_file(TS_SHADER_DIR, &plen);
    if (p && plen < sizeof(params)) {
        memcpy(params, p, plen);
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
    return inotify_add_watch(ifd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_ATTRIB);
}

static void* thread_main(void* arg) {
    const char* persist_file;
    const char* run_dir;
    int ifd;
    int shader_dir_watched = 0;
    (void)arg;
    ts_store_roots(NULL, &persist_file, &run_dir);
    ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (ifd >= 0) {
        add_watch_dir(ifd, persist_file, 1);
        add_watch_dir(ifd, run_dir, 0);
        shader_dir_watched = add_watch_dir(ifd, TS_SHADER_DIR, 0) >= 0;
    }
    for (;;) {
        struct pollfd pfd[2];
        int timeout_ms, n;
        int64_t now;
        char want[sizeof(tp_g.wanted_dir)];
        pfd[0].fd = ifd;
        pfd[0].events = POLLIN;
        pfd[1].fd = tp_g.wake_fd;
        pfd[1].events = POLLIN;
        /* Tick at the menu's cap while a re-shade or a free may be due, else once a second. */
        timeout_ms = tp_g.shade.resources_live ? (int)(tp_g.shade.reshade_interval_ns / 1000000) : 1000;
        n = poll(pfd, 2, timeout_ms);
        if (n < 0 && errno != EINTR) break;
        if (n > 0 && (pfd[0].revents & POLLIN)) {
            char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
            while (read(ifd, buf, sizeof(buf)) > 0) {
            }
            load_settings(persist_file, run_dir);
        }
        if (ifd >= 0 && !shader_dir_watched) /* GammaShader/ may be made after the game starts */
            shader_dir_watched = add_watch_dir(ifd, TS_SHADER_DIR, 0) >= 0;
        if (n > 0 && (pfd[1].revents & POLLIN)) {
            uint64_t v;
            if (read(tp_g.wake_fd, &v, sizeof(v)) < 0) {
            }
        }

        /* A compile the frame path asked for. */
        pthread_mutex_lock(&tp_g.lock);
        memcpy(want, tp_g.wanted_dir, sizeof(want));
        pthread_mutex_unlock(&tp_g.lock);
        if (want[0]) tp_shade_compile_on_thread(want);

        /* Re-shade and free, under the commit mutex. */
        now = tp_now_ns();
        pthread_mutex_lock(&tp_g.lock);
        {
            uint32_t gen;
            int on = tp_shade_on_fast();
            pthread_mutex_lock(&tp_g.settings_lock);
            gen = tp_g.settings_gen;
            pthread_mutex_unlock(&tp_g.settings_lock);
            tp_shade_note_settings(&tp_g.shade, now, on);
            if (tp_shade_should_reshade(&tp_g.shade, now, gen, on) && tp_g.last_game_fb != 0 && tp_g.have_setcrtc &&
                tp_real.drmModeSetCrtc != NULL) {
                /* The game is paused or stalled: show the new settings on its last frame with a
                 * blocking, event-free commit, so the game gets no event it did not ask for (3.5).
                 * Until phase O2 brings the atomic solo commit, that commit is the game's own mode
                 * set repeated, which the KMS helpers apply as a plane update when the mode is the
                 * same (guess; SH-8 checks there is no blank). */
                uint32_t fb = 0;
                tp_g.shade.last_reshade_ns = now;
                if (tp_shade_refresh_locked()) fb = tp_shade_s1_locked(tp_g.drm_fd, tp_g.last_game_fb, 0);
                if (fb == 0) fb = tp_g.last_game_fb; /* off now: the game's own frame goes back */
                if (tp_real.drmModeSetCrtc(tp_g.drm_fd, tp_g.crtc_id, fb, 0, 0, tp_g.setcrtc_conn,
                                           tp_g.setcrtc_conn_count, &tp_g.setcrtc_mode) == 0) {
                    tp_g.shade.ring_on_screen = fb != tp_g.last_game_fb;
                    tp_g.shade.settings_shown = gen;
                }
            }
            if (tp_shade_should_free(&tp_g.shade, now)) tp_shade_free_locked();
        }
        pthread_mutex_unlock(&tp_g.lock);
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
    tp_g.panel_rotation = tp_panel_rotation(getenv("THIMSY_PANEL_ROTATION"));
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
