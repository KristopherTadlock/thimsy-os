/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Nano's keyboard over a game (KEYBOARD; docs/linux/DECISIONS.md CU-KEYBOARD): the client of
 * nano-144's keyboard bridge (core/osk.h), for Thimsy's SDL. The bridge is one folder,
 * THIMSY_OSK_DIR, /run/thimsy/osk (S00base makes it nano's with group library, which games and apps
 * are in; made here when missing): its two text files, and its keys as libthimsy keeps a run key (one
 * file each: the value with no newline, replaced by rename, mode 0660; an empty value removes the
 * file). Nano reads those keys there and not in its property store, which a game or an app may not
 * write (DECISIONS.md ROOT-ORDERS-4). libc only, so the test builds without libdrm or GL. Any thread:
 * one mutex. Every call is short (a few small files on tmpfs), and none waits for Nano.
 */
#define _GNU_SOURCE

#include "shell/osk.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "core/osk.h"
#include "shell/export.h"
#include "thimsy/plane.h"

/* The store's longest value (libthimsy's kMaxValueLength), with room for the NUL. */
#define VALUE_MAX 92

static pthread_mutex_t s_mu = PTHREAD_MUTEX_INITIALIZER;
static tp_osk s_osk;
static unsigned s_tmp_counter;

static long long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static long long (*s_clock)(void) = mono_ms;

void tp_osk_set_clock(long long (*now_ms)(void)) { s_clock = now_ms ? now_ms : mono_ms; }

static const char* env_or(const char* name, const char* dflt) {
    const char* v = getenv(name);
    return v && *v ? v : dflt;
}

static const char* osk_dir(void) { return env_or("THIMSY_OSK_DIR", "/run/thimsy/osk"); }

static int write_all(int fd, const char* p, size_t n) {
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

/* path replaced by rename from ".<name>.tmp.<pid>.<n>" in its folder (libthimsy's temporary name,
 * which the store's watchers skip), with mode set exactly. */
static int write_file(const char* dir, const char* name, const char* data, size_t len, mode_t mode) {
    char path[1024], tmp[1100];
    int fd, n;
    n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (n <= 0 || (size_t)n >= sizeof(path)) return -1;
    n = snprintf(tmp, sizeof(tmp), "%s/.%s.tmp.%d.%u", dir, name, (int)getpid(), s_tmp_counter++);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
    fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    if (fd < 0) return -1;
    if (fchmod(fd, mode) != 0 || write_all(fd, data, len) != 0) {
        close(fd);
        unlink(tmp);
        return -1;
    }
    if (close(fd) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static int key_set(const char* key, const char* value) {
    if (value == NULL || value[0] == '\0') {
        char path[1024];
        int n = snprintf(path, sizeof(path), "%s/%s", osk_dir(), key);
        if (n <= 0 || (size_t)n >= sizeof(path)) return -1;
        return unlink(path) == 0 || errno == ENOENT ? 0 : -1;
    }
    if (strlen(value) >= VALUE_MAX) return -1;
    return write_file(osk_dir(), key, value, strlen(value), 0660);
}

/* Up to cap - 1 bytes of the file, NUL-terminated (empty when it is missing); the length. */
static size_t read_file(const char* dir, const char* name, char* out, size_t cap) {
    char path[1024];
    size_t got = 0;
    int fd, n;
    if (cap == 0) return 0;
    out[0] = '\0';
    n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (n <= 0 || (size_t)n >= sizeof(path)) return 0;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    while (got < cap - 1) {
        ssize_t r = read(fd, out + got, cap - 1 - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    out[got] = '\0';
    return got;
}

static void key_get(const char* key, char out[VALUE_MAX]) { read_file(osk_dir(), key, out, VALUE_MAX); }

static void unlink_in(const char* dir, const char* name) {
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (n > 0 && (size_t)n < sizeof(path)) unlink(path);
}

/* The bridge's texts gone. What a field holds, or what was typed into one, may be a password: it
 * stays in the folder no longer than the request it belongs to. */
static void clear_texts(void) {
    const char* dir = osk_dir();
    unlink_in(dir, TP_OSK_IN_FILE);
    unlink_in(dir, TP_OSK_OUT_FILE);
    unlink_in(dir, TP_OSK_LIVE_FILE); /* an overlay that was killed left it */
}

/* The request withdrawn: osk_abort names it (Nano closes its keyboard, or drops the request when
 * it comes to it), and a request Nano has not taken is cleared too. osk_abort is left set: Nano
 * may take the request between the read and the clear, and it closes on seeing the abort. */
static void withdraw_locked(void) {
    const int asked = s_osk.phase == TP_OSK_ASKED;
    char id[TP_OSK_ID_MAX];
    if (!tp_osk_withdraw(&s_osk, id, sizeof(id))) return;
    key_set(TP_OSK_KEY_ABORT, id);
    if (asked) {
        char req[VALUE_MAX];
        key_get(TP_OSK_KEY_REQ, req);
        if (strcmp(req, id) == 0) key_set(TP_OSK_KEY_REQ, "");
    }
    clear_texts();
}

/* The longest prefill handed to Nano, in bytes (cut on a character; Nano reads 8 KB at a time). */
#define TP_OSK_PREFILL_MAX 8192

static int osk_open(int type, const char* text) {
    const char* dir = osk_dir();
    size_t len = text != NULL ? strlen(text) : 0;
    int ok = 0;
    if (len > 0) len = tp_osk_fit(text, len, TP_OSK_PREFILL_MAX + 1);
    pthread_mutex_lock(&s_mu);
    /* One request at a time, and its answer is for whoever made it. Cog has two askers, a page's
     * field and the address prompt: told 1 here, both would poll the one request, and what was typed
     * for the one (a password) could go to the other (the search engine). */
    if (s_osk.phase == TP_OSK_IDLE && (mkdir(dir, 0700) == 0 || errno == EEXIST)) {
        clear_texts(); /* what a game that was killed left */
        if (write_file(dir, TP_OSK_IN_FILE, len > 0 ? text : "", len, 0660) == 0 && /* the prefill */
            key_set(TP_OSK_KEY_TYPE, tp_osk_type_name(type == THIMSY_PLANE_OSK_PASSWORD)) == 0 &&
            key_set(TP_OSK_KEY_HINT, "") == 0) {
            tp_osk_begin(&s_osk, s_clock());
            ok = key_set(TP_OSK_KEY_REQ, s_osk.id) == 0;
            if (!ok) tp_osk_withdraw(&s_osk, NULL, 0);
        }
        if (!ok) clear_texts();
    }
    pthread_mutex_unlock(&s_mu);
    return ok;
}

/* SDL has no field text to prefill. */
TP_EXPORT int thimsy_plane_osk_open(int type) { return osk_open(type, NULL); }

TP_EXPORT int thimsy_plane_osk_open_text(int type, const char* text) { return osk_open(type, text); }

TP_EXPORT int thimsy_plane_osk_poll(char* text, unsigned long cap) {
    char req[VALUE_MAX], done[VALUE_MAX], id[TP_OSK_ID_MAX];
    int result = THIMSY_PLANE_OSK_SHOWN;
    if (text != NULL && cap > 0) text[0] = '\0';
    pthread_mutex_lock(&s_mu);
    if (s_osk.phase == TP_OSK_IDLE) {
        pthread_mutex_unlock(&s_mu);
        return THIMSY_PLANE_OSK_NONE;
    }
    snprintf(id, sizeof(id), "%s", s_osk.id);
    key_get(TP_OSK_KEY_REQ, req);
    key_get(TP_OSK_KEY_DONE, done);
    switch (tp_osk_advance(&s_osk, req, done, s_clock())) {
        case TP_OSK_WAIT:
            break;
        case TP_OSK_COMMIT:
            if (text != NULL && cap > 0) {
                size_t len = read_file(osk_dir(), TP_OSK_OUT_FILE, text, cap);
                text[tp_osk_fit(text, len, cap)] = '\0';
            }
            clear_texts();
            key_set(TP_OSK_KEY_DONE, "");
            result = THIMSY_PLANE_OSK_COMMIT;
            break;
        case TP_OSK_CANCEL:
            clear_texts();
            key_set(TP_OSK_KEY_DONE, "");
            result = THIMSY_PLANE_OSK_CANCEL;
            break;
        case TP_OSK_GIVE_UP:
            /* Never taken in time, or taken by an overlay that then went away (tp_osk_lost): either
             * way withdrawn, so an overlay that still has it, or comes to it, closes or drops it.
             * Abort first: Nano drops a request it takes with the abort already naming it. */
            key_set(TP_OSK_KEY_ABORT, id);
            key_get(TP_OSK_KEY_REQ, req);
            if (strcmp(req, id) == 0) key_set(TP_OSK_KEY_REQ, "");
            clear_texts();
            result = THIMSY_PLANE_OSK_CANCEL;
            break;
    }
    pthread_mutex_unlock(&s_mu);
    return result;
}

void tp_osk_overlay_lost(void) {
    pthread_mutex_lock(&s_mu);
    tp_osk_lost(&s_osk);
    pthread_mutex_unlock(&s_mu);
}

TP_EXPORT void thimsy_plane_osk_close(void) {
    pthread_mutex_lock(&s_mu);
    withdraw_locked();
    pthread_mutex_unlock(&s_mu);
}

/* A game that exits with the keyboard up: Nano closes it rather than typing into nothing. */
__attribute__((destructor)) static void tp_osk_at_exit(void) {
    if (pthread_mutex_trylock(&s_mu) != 0) return;
    withdraw_locked();
    pthread_mutex_unlock(&s_mu);
}
