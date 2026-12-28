/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The fake libdrm (fake.h): the KMS calls libthimsy-plane makes, on a device the test describes.
 * Written from libdrm's public headers (xf86drm.h, xf86drmMode.h) and the kernel's documented
 * behaviour; it copies no libdrm code.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "fake.h"

enum {
    P_FB_ID = 1,
    P_CRTC_ID,
    P_SRC_X,
    P_SRC_Y,
    P_SRC_W,
    P_SRC_H,
    P_CRTC_X,
    P_CRTC_Y,
    P_CRTC_W,
    P_CRTC_H,
    P_TYPE,
    P_ALPHA,
    P_BLEND,
    P_IN_FORMATS,
    P_ZPOS, /* a slot in plane values; the property ids are P_ZPOS_BASE + the plane's slot */
    P_ROTATION, /* the same, P_ROTATION_BASE + the plane's slot */
    P_COUNT
};
#define P_ZPOS_BASE 100u
#define P_ROTATION_BASE 150u
#define BLOB_BASE 1000u
#define FB_BASE 200u

static const char* const kNames[P_COUNT] = {"",       "FB_ID",  "CRTC_ID",          "SRC_X",      "SRC_Y",
                                            "SRC_W",  "SRC_H",  "CRTC_X",           "CRTC_Y",     "CRTC_W",
                                            "CRTC_H", "type",   "alpha", "pixel blend mode", "IN_FORMATS", "zpos",
                                            "rotation"};

#define MAX_PLANES 16
#define MAX_CRTCS 4
#define MAX_FBS 64
#define MAX_HANDLES 512

typedef struct {
    fk_plane d;
    uint64_t val[P_COUNT];
    int refuse, refuse_off;
} plane_t;

#define MAX_GAMMA 4096
#define GAMMA_BLOB_BASE 0x40000000u /* + a CRTC's id: the blob that names the table on it */

typedef struct {
    uint32_t id, w, h, vrefresh;
    int colour;          /* has CTM, GAMMA_LUT and GAMMA_LUT_SIZE */
    int no_ctm;          /* and no CTM after all (fk_crtc_gamma_only) */
    uint32_t gamma_size;
    int has_ctm;
    uint64_t ctm[9];
    int gamma_n;
    uint16_t gamma[MAX_GAMMA * 3];
    int flip_busy; /* fk_flip_busy: page flips still to refuse */
    uint32_t mhz;  /* the refresh in millihertz (fk_crtc_refresh_mhz), the vblank clock's */
    int64_t latch_ns; /* fk_strict_flips: the vblank the last commit lands on */
} crtc_t;

/* Connectors (PLANE-DISPLAY's output filter and Refresh Rate Lock). */
#define MAX_CONNS 4
#define MAX_CONN_MODES 8

typedef struct {
    uint32_t id, type, type_id;
    int connected;
    int no_modes; /* fk_connector_no_modes */
    int nmodes;
    drmModeModeInfo modes[MAX_CONN_MODES];
} conn_t;

/* Blobs made by drmModeCreatePropertyBlob; ids USER_BLOB_BASE + index. */
#define MAX_BLOBS 64
#define USER_BLOB_BASE 2000u

typedef struct {
    int live;
    uint32_t len;
    unsigned char* data;
} ublob_t;

typedef struct {
    int live;   /* listed on the descriptor that added it */
    int closed; /* given up (drmModeCloseFB): there for as long as a plane shows it */
    uint32_t w, h, format, handle, pitch;
    uint64_t mod;
} fb_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
/* A file whose lease is gone (fk_revoke_file), by its device and inode: a lease's stand-in is a plain
 * file. */
typedef struct {
    dev_t dev;
    ino_t ino;
    int revoked;
    uint32_t crtc, conn; /* fk_lease_objects; 0: every one */
} file_t;

#define MAX_FILES 8
static file_t s_files[MAX_FILES];
static int s_nfiles;
static char s_driver[32] = "fake";
static plane_t s_planes[MAX_PLANES];
static int s_nplanes;
static crtc_t s_crtcs[MAX_CRTCS];
static int s_ncrtcs;
static fb_t s_fbs[MAX_FBS];
static int s_check_viewport; /* fk_check_viewport */
static unsigned char s_handles[MAX_HANDLES]; /* 1: open; handle n is index n (0 unused) */
/* The client caps, kept with the open file as the kernel keeps them: a kept game's new lease has none.
 * Files are told apart by device and inode; the numbers no file is behind (the tests' GAME_FD) are one. */
typedef struct {
    int used, atomic, universal;
    dev_t dev;
    ino_t ino;
} file_caps;
static file_caps s_caps[16];
static pthread_mutex_t s_caps_lock = PTHREAD_MUTEX_INITIALIZER;
static conn_t s_conns[MAX_CONNS];
static int s_nconns;
static int s_probes;
static ublob_t s_blobs[MAX_BLOBS];

/* The vblank clock (fk_crtc_refresh_mhz): vblank n of a CRTC is at s_vbl_base + n periods. Events
 * (page flips with DRM_MODE_PAGE_FLIP_EVENT, vblank events) wait in s_events until their vblank and
 * are delivered by drmHandleEvent or fk_read_events. */
#define MAX_EVENTS 128

typedef struct {
    int vblank; /* 1 a vblank event, 0 a page flip's */
    int64_t due_ns;
    unsigned seq;
    uint32_t crtc;
    void* ud;
} fk_event;

static int64_t s_vbl_base;
static fk_event s_events[MAX_EVENTS];
static int s_nevents;
static int s_strict; /* fk_strict_flips */
static int s_refuse_vblank; /* fk_refuse_vblank */
static uint32_t s_refuse_hz; /* fk_refuse_refresh */
static int s_dumb_after, s_dumb_fail; /* fk_refuse_dumb */
static int s_refuse_mods; /* fk_refuse_modifiers */
static int s_refuse_closefb; /* fk_refuse_closefb */

/* ---- The log and the violations --------------------------------------------------------------- */

static pthread_mutex_t s_log_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_log[1 << 20];
static int s_log_full; /* a line did not fit: the checks would read a log with a hole */
static size_t s_log_len;
static char s_viol[8192];
static size_t s_viol_len;
static int s_nviol;

void fk_logf(const char* fmt, ...) {
    va_list ap;
    int n;
    int full = 0;
    pthread_mutex_lock(&s_log_lock);
    if (s_log_len + 2 < sizeof(s_log)) {
        va_start(ap, fmt);
        n = vsnprintf(s_log + s_log_len, sizeof(s_log) - s_log_len - 1, fmt, ap);
        va_end(ap);
        if (n > 0) {
            s_log_len += (size_t)n;
            if (s_log_len > sizeof(s_log) - 2) {
                s_log_len = sizeof(s_log) - 2;
                full = 1;
            }
            s_log[s_log_len++] = '\n';
            s_log[s_log_len] = '\0';
        }
    } else {
        full = 1;
    }
    if (s_log_full) full = 0; /* said once */
    if (full) s_log_full = 1;
    pthread_mutex_unlock(&s_log_lock);
    if (full) fk_violation("the fake's log is full: the scenario has to clear it");
}

void fk_violation(const char* fmt, ...) {
    va_list ap;
    int n;
    pthread_mutex_lock(&s_log_lock);
    s_nviol++;
    if (s_viol_len + 2 < sizeof(s_viol)) {
        va_start(ap, fmt);
        n = vsnprintf(s_viol + s_viol_len, sizeof(s_viol) - s_viol_len - 1, fmt, ap);
        va_end(ap);
        if (n > 0) {
            s_viol_len += (size_t)n;
            if (s_viol_len > sizeof(s_viol) - 2) s_viol_len = sizeof(s_viol) - 2;
            s_viol[s_viol_len++] = '\n';
            s_viol[s_viol_len] = '\0';
        }
    }
    pthread_mutex_unlock(&s_log_lock);
}

int fk_violations(void) { return s_nviol; }
const char* fk_violation_text(void) { return s_viol; }
const char* fk_log(void) { return s_log; }

void fk_log_clear(void) {
    pthread_mutex_lock(&s_log_lock);
    s_log_len = 0;
    s_log[0] = '\0';
    pthread_mutex_unlock(&s_log_lock);
}

/* Line i of the log, copied (the log may grow while the test reads it). */
static char s_line[4096];

int fk_log_lines(void) {
    int n = 0;
    size_t i;
    pthread_mutex_lock(&s_log_lock);
    for (i = 0; i < s_log_len; i++)
        if (s_log[i] == '\n') n++;
    pthread_mutex_unlock(&s_log_lock);
    return n;
}

const char* fk_log_line(int want) {
    size_t i, start = 0;
    int n = 0;
    s_line[0] = '\0';
    pthread_mutex_lock(&s_log_lock);
    for (i = 0; i < s_log_len; i++) {
        if (s_log[i] != '\n') continue;
        if (n == want) {
            size_t len = i - start;
            if (len >= sizeof(s_line)) len = sizeof(s_line) - 1;
            memcpy(s_line, s_log + start, len);
            s_line[len] = '\0';
            break;
        }
        n++;
        start = i + 1;
    }
    pthread_mutex_unlock(&s_log_lock);
    return s_line;
}

static int starts_with_op(const char* line, const char* op) {
    const size_t n = strlen(op);
    return strncmp(line, op, n) == 0 && (line[n] == ' ' || line[n] == '\0');
}

int fk_log_index(const char* op, int from) {
    const int lines = fk_log_lines();
    int i;
    for (i = from < 0 ? 0 : from; i < lines; i++)
        if (starts_with_op(fk_log_line(i), op)) return i;
    return -1;
}

int fk_log_count(const char* op) {
    const int lines = fk_log_lines();
    int i, n = 0;
    for (i = 0; i < lines; i++)
        if (starts_with_op(fk_log_line(i), op)) n++;
    return n;
}

/* ---- The device ------------------------------------------------------------------------------- */

void fk_reset(const char* driver) {
    pthread_mutex_lock(&s_lock);
    memset(s_files, 0, sizeof(s_files));
    s_nfiles = 0;
    s_check_viewport = 0;
    __atomic_store_n(&s_log_full, 0, __ATOMIC_RELAXED);
    snprintf(s_driver, sizeof(s_driver), "%s", driver ? driver : "fake");
    memset(s_planes, 0, sizeof(s_planes));
    memset(s_crtcs, 0, sizeof(s_crtcs));
    memset(s_fbs, 0, sizeof(s_fbs));
    memset(s_handles, 0, sizeof(s_handles));
    s_nplanes = s_ncrtcs = 0;
    pthread_mutex_lock(&s_caps_lock);
    memset(s_caps, 0, sizeof(s_caps));
    pthread_mutex_unlock(&s_caps_lock);
    s_nevents = 0;
    s_strict = 0;
    s_refuse_vblank = 0;
    s_refuse_hz = 0;
    s_dumb_after = s_dumb_fail = s_refuse_mods = 0;
    {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        s_vbl_base = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
    }
    memset(s_conns, 0, sizeof(s_conns));
    s_nconns = 0;
    s_probes = 0;
    {
        int i;
        for (i = 0; i < MAX_BLOBS; i++) free(s_blobs[i].data);
        memset(s_blobs, 0, sizeof(s_blobs));
    }
    pthread_mutex_unlock(&s_lock);
    fk_gl_read_fill(0);
    fk_log_clear();
}

static plane_t* plane_by_id(uint32_t id);
static crtc_t* crtc_by_id(uint32_t id);

void fk_add_crtc(uint32_t id, uint32_t w, uint32_t h, uint32_t vrefresh) {
    int ok;
    pthread_mutex_lock(&s_lock);
    ok = s_ncrtcs < MAX_CRTCS && crtc_by_id(id) == NULL;
    if (ok) {
        memset(&s_crtcs[s_ncrtcs], 0, sizeof(s_crtcs[s_ncrtcs]));
        s_crtcs[s_ncrtcs].id = id;
        s_crtcs[s_ncrtcs].w = w;
        s_crtcs[s_ncrtcs].h = h;
        s_crtcs[s_ncrtcs].vrefresh = vrefresh;
        s_crtcs[s_ncrtcs].mhz = vrefresh * 1000u;
        s_ncrtcs++;
    }
    pthread_mutex_unlock(&s_lock);
    if (!ok) fk_violation("CRTC %u not added: one too many, or there already", id);
}

void fk_add_plane(const fk_plane* p) {
    int ok;
    pthread_mutex_lock(&s_lock);
    ok = s_nplanes < MAX_PLANES && plane_by_id(p->id) == NULL;
    if (ok) {
        plane_t* pl = &s_planes[s_nplanes++];
        memset(pl, 0, sizeof(*pl));
        pl->d = *p;
        pl->val[P_CRTC_ID] = p->crtc_id;
        pl->val[P_ZPOS] = p->zpos_value;
        pl->val[P_ALPHA] = 0xffff;
        pl->val[P_ROTATION] = DRM_MODE_ROTATE_0;
    }
    pthread_mutex_unlock(&s_lock);
    if (!ok) fk_violation("plane %u not added: one too many, or there already", p->id);
}

static plane_t* plane_by_id(uint32_t id) {
    int i;
    for (i = 0; i < s_nplanes; i++)
        if (s_planes[i].d.id == id) return &s_planes[i];
    return NULL;
}

static crtc_t* crtc_by_id(uint32_t id) {
    int i;
    for (i = 0; i < s_ncrtcs; i++)
        if (s_crtcs[i].id == id) return &s_crtcs[i];
    return NULL;
}

static int crtc_index(uint32_t id) {
    int i;
    for (i = 0; i < s_ncrtcs; i++)
        if (s_crtcs[i].id == id) return i;
    return -1;
}

/* The CRTC's primary: the one on it now, else the first that may be. */
static plane_t* primary_of(uint32_t crtc) {
    const int ci = crtc_index(crtc);
    int i;
    plane_t* any = NULL;
    if (ci < 0) return NULL;
    for (i = 0; i < s_nplanes; i++) {
        plane_t* p = &s_planes[i];
        if (p->d.type != 1 || !(p->d.possible_crtcs & (1u << ci))) continue;
        if (p->val[P_CRTC_ID] == crtc) return p;
        if (any == NULL) any = p;
    }
    return any;
}

/* With s_lock held: a plane still shows fb. */
static int fb_shown(uint32_t fb) {
    int i;
    for (i = 0; i < s_nplanes; i++)
        if (s_planes[i].val[P_FB_ID] == fb) return 1;
    return 0;
}

static int fb_live(uint32_t fb) {
    if (fb < FB_BASE || fb >= FB_BASE + MAX_FBS) return 0;
    return s_fbs[fb - FB_BASE].live || (s_fbs[fb - FB_BASE].closed && fb_shown(fb));
}

void fk_refuse_closefb(int on) {
    pthread_mutex_lock(&s_lock);
    s_refuse_closefb = on;
    pthread_mutex_unlock(&s_lock);
}

void fk_close_card(void) {
    int i, j;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < MAX_FBS; i++) {
        if (!s_fbs[i].live) continue;
        s_fbs[i].live = 0;
        for (j = 0; j < s_nplanes; j++) {
            if (s_planes[j].val[P_FB_ID] != FB_BASE + (uint32_t)i) continue;
            s_planes[j].val[P_FB_ID] = 0;
            s_planes[j].val[P_CRTC_ID] = 0;
        }
    }
    memset(s_handles, 0, sizeof(s_handles));
    pthread_mutex_unlock(&s_lock);
    fk_logf("close-card");
}

void fk_refuse_plane(uint32_t plane_id, int refuse) {
    plane_t* p;
    pthread_mutex_lock(&s_lock);
    p = plane_by_id(plane_id);
    if (p) p->refuse = refuse;
    pthread_mutex_unlock(&s_lock);
}

void fk_refuse_off(uint32_t plane_id, int refuse) {
    plane_t* p;
    pthread_mutex_lock(&s_lock);
    p = plane_by_id(plane_id);
    if (p) p->refuse_off = refuse;
    pthread_mutex_unlock(&s_lock);
}

void fk_set_plane_fb(uint32_t plane_id, uint32_t crtc_id, uint32_t fb_id) {
    plane_t* p;
    pthread_mutex_lock(&s_lock);
    p = plane_by_id(plane_id);
    if (p) {
        p->val[P_FB_ID] = fb_id;
        p->val[P_CRTC_ID] = crtc_id;
    }
    pthread_mutex_unlock(&s_lock);
}

void fk_flip_busy(uint32_t crtc_id, int count) {
    crtc_t* c;
    pthread_mutex_lock(&s_lock);
    c = crtc_by_id(crtc_id);
    if (c != NULL) c->flip_busy = count;
    pthread_mutex_unlock(&s_lock);
}

void fk_crtc_refresh_mhz(uint32_t crtc_id, uint32_t mhz) {
    crtc_t* c;
    pthread_mutex_lock(&s_lock);
    c = crtc_by_id(crtc_id);
    if (c != NULL && mhz != 0) {
        c->mhz = mhz;
        c->vrefresh = (mhz + 500u) / 1000u;
    }
    pthread_mutex_unlock(&s_lock);
}

void fk_strict_flips(int on) {
    pthread_mutex_lock(&s_lock);
    s_strict = on;
    pthread_mutex_unlock(&s_lock);
}

void fk_refuse_vblank(int on) {
    pthread_mutex_lock(&s_lock);
    s_refuse_vblank = on;
    pthread_mutex_unlock(&s_lock);
}

void fk_refuse_refresh(uint32_t vrefresh) {
    pthread_mutex_lock(&s_lock);
    s_refuse_hz = vrefresh;
    pthread_mutex_unlock(&s_lock);
}

void fk_refuse_dumb(int after, int count) {
    pthread_mutex_lock(&s_lock);
    s_dumb_after = after;
    s_dumb_fail = count;
    pthread_mutex_unlock(&s_lock);
}

void fk_refuse_modifiers(int on) {
    pthread_mutex_lock(&s_lock);
    s_refuse_mods = on;
    pthread_mutex_unlock(&s_lock);
}

int fk_events_queued(void) {
    int n;
    pthread_mutex_lock(&s_lock);
    n = s_nevents;
    pthread_mutex_unlock(&s_lock);
    return n;
}

/* With s_lock held: fd's entry in s_files, made when make is set; NULL for the one card. */
static file_t* file_of(int fd, int make) {
    struct stat st;
    int i;
    if ((s_nfiles == 0 && !make) || fd < 0 || fstat(fd, &st) != 0) return NULL;
    for (i = 0; i < s_nfiles; i++)
        if (s_files[i].dev == st.st_dev && s_files[i].ino == st.st_ino) return &s_files[i];
    if (!make || s_nfiles == MAX_FILES) return NULL;
    memset(&s_files[s_nfiles], 0, sizeof(s_files[0]));
    s_files[s_nfiles].dev = st.st_dev;
    s_files[s_nfiles].ino = st.st_ino;
    return &s_files[s_nfiles++];
}

void fk_revoke_file(int fd) {
    file_t* f;
    pthread_mutex_lock(&s_lock);
    f = file_of(fd, 1);
    if (f != NULL) f->revoked = 1;
    pthread_mutex_unlock(&s_lock);
    if (f == NULL) fk_violation("fk_revoke_file: descriptor %d is not open, or one too many", fd);
}

void fk_lease_objects(int fd, uint32_t crtc_id, uint32_t connector_id) {
    file_t* f;
    pthread_mutex_lock(&s_lock);
    f = file_of(fd, 1);
    if (f != NULL) {
        f->crtc = crtc_id;
        f->conn = connector_id;
    }
    pthread_mutex_unlock(&s_lock);
    if (f == NULL) fk_violation("fk_lease_objects: descriptor %d is not open, or one too many", fd);
}

/* fd's lease does not hold this CRTC, or (conn not 0) this connector. */
static int unleased(int fd, uint32_t crtc, uint32_t conn, const char* op) {
    file_t* f;
    int r;
    pthread_mutex_lock(&s_lock);
    f = file_of(fd, 0);
    r = f != NULL && f->crtc != 0 && (f->crtc != crtc || (conn != 0 && f->conn != conn));
    pthread_mutex_unlock(&s_lock);
    if (r) fk_logf("unleased %s", op);
    return r;
}

/* fd names a revoked lease's file: the call fails as a revoked lessee's does. */
static int revoked(int fd, const char* op) {
    file_t* f;
    int r;
    pthread_mutex_lock(&s_lock);
    f = file_of(fd, 0);
    r = f != NULL && f->revoked;
    pthread_mutex_unlock(&s_lock);
    if (r) fk_logf("revoked %s", op);
    return r;
}

void fk_check_viewport(int on) {
    pthread_mutex_lock(&s_lock);
    s_check_viewport = on;
    pthread_mutex_unlock(&s_lock);
}

int fk_fb_size(uint32_t fb_id, uint32_t* w, uint32_t* h) {
    int ok;
    pthread_mutex_lock(&s_lock);
    ok = fb_live(fb_id);
    if (ok) {
        *w = s_fbs[fb_id - FB_BASE].w;
        *h = s_fbs[fb_id - FB_BASE].h;
    }
    pthread_mutex_unlock(&s_lock);
    return ok;
}

/* fd's entry, made at its first use; under s_caps_lock. */
static file_caps* caps_of(int fd) {
    struct stat st;
    int i;
    memset(&st, 0, sizeof(st));
    if (fd < 0 || fstat(fd, &st) != 0) memset(&st, 0, sizeof(st));
    for (i = 0; i < 16 && s_caps[i].used; i++)
        if (s_caps[i].dev == st.st_dev && s_caps[i].ino == st.st_ino) return &s_caps[i];
    if (i == 16) i = 15;
    memset(&s_caps[i], 0, sizeof(s_caps[i]));
    s_caps[i].used = 1;
    s_caps[i].dev = st.st_dev;
    s_caps[i].ino = st.st_ino;
    return &s_caps[i];
}

static int cap_atomic(int fd) {
    int v;
    pthread_mutex_lock(&s_caps_lock);
    v = caps_of(fd)->atomic;
    pthread_mutex_unlock(&s_caps_lock);
    return v;
}

static int cap_universal(int fd) {
    int v;
    pthread_mutex_lock(&s_caps_lock);
    v = caps_of(fd)->universal;
    pthread_mutex_unlock(&s_caps_lock);
    return v;
}

int fk_cap_atomic(void) {
    int i, any = 0;
    pthread_mutex_lock(&s_caps_lock);
    for (i = 0; i < 16; i++) any |= s_caps[i].used && s_caps[i].atomic;
    pthread_mutex_unlock(&s_caps_lock);
    return any;
}

int fk_cap_universal(void) {
    int i, any = 0;
    pthread_mutex_lock(&s_caps_lock);
    for (i = 0; i < 16; i++) any |= s_caps[i].used && s_caps[i].universal;
    pthread_mutex_unlock(&s_caps_lock);
    return any;
}

uint32_t fk_plane_fb(uint32_t plane_id) {
    plane_t* p;
    uint32_t v = 0;
    pthread_mutex_lock(&s_lock);
    p = plane_by_id(plane_id);
    if (p) v = (uint32_t)p->val[P_FB_ID];
    pthread_mutex_unlock(&s_lock);
    return v;
}

uint32_t fk_plane_crtc(uint32_t plane_id) {
    plane_t* p;
    uint32_t v = 0;
    pthread_mutex_lock(&s_lock);
    p = plane_by_id(plane_id);
    if (p) v = (uint32_t)p->val[P_CRTC_ID];
    pthread_mutex_unlock(&s_lock);
    return v;
}

uint64_t fk_plane_prop(uint32_t plane_id, const char* name) {
    plane_t* p;
    uint64_t v = 0;
    int k;
    pthread_mutex_lock(&s_lock);
    p = plane_by_id(plane_id);
    for (k = 1; p && k < P_COUNT; k++)
        if (strcmp(kNames[k], name) == 0) v = p->val[k];
    pthread_mutex_unlock(&s_lock);
    return v;
}

void fk_set_plane_prop(uint32_t plane_id, const char* name, uint64_t value) {
    plane_t* p;
    int k;
    pthread_mutex_lock(&s_lock);
    p = plane_by_id(plane_id);
    for (k = 1; p && k < P_COUNT; k++)
        if (strcmp(kNames[k], name) == 0) p->val[k] = value;
    pthread_mutex_unlock(&s_lock);
}

int fk_handles_open(void) {
    int i, n = 0;
    pthread_mutex_lock(&s_lock);
    for (i = 1; i < MAX_HANDLES; i++) n += s_handles[i];
    pthread_mutex_unlock(&s_lock);
    return n;
}

int fk_fbs_live(void) {
    int i, n = 0;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < MAX_FBS; i++) n += s_fbs[i].live;
    pthread_mutex_unlock(&s_lock);
    return n;
}

/* ---- Connectors, blobs and the CRTCs' properties ------------------------------------------------- */

static conn_t* conn_by_id(uint32_t id) {
    int i;
    for (i = 0; i < s_nconns; i++)
        if (s_conns[i].id == id) return &s_conns[i];
    return NULL;
}

void fk_add_connector(uint32_t id, uint32_t type, uint32_t type_id, int connected) {
    int ok;
    pthread_mutex_lock(&s_lock);
    ok = s_nconns < MAX_CONNS && conn_by_id(id) == NULL;
    if (ok) {
        conn_t* c = &s_conns[s_nconns++];
        memset(c, 0, sizeof(*c));
        c->id = id;
        c->type = type;
        c->type_id = type_id;
        c->connected = connected;
    }
    pthread_mutex_unlock(&s_lock);
    if (!ok) fk_violation("connector %u not added: one too many, or there already", id);
}

void fk_add_connector_mode(uint32_t id, uint32_t w, uint32_t h, uint32_t vrefresh, int preferred) {
    conn_t* c;
    int ok;
    pthread_mutex_lock(&s_lock);
    c = conn_by_id(id);
    ok = c != NULL && c->nmodes < MAX_CONN_MODES;
    if (ok) {
        drmModeModeInfo* m = &c->modes[c->nmodes++];
        memset(m, 0, sizeof(*m));
        m->hdisplay = (uint16_t)w;
        m->hsync_start = (uint16_t)(w + 16);
        m->hsync_end = (uint16_t)(w + 64);
        m->htotal = (uint16_t)(w + 160);
        m->vdisplay = (uint16_t)h;
        m->vsync_start = (uint16_t)(h + 3);
        m->vsync_end = (uint16_t)(h + 8);
        m->vtotal = (uint16_t)(h + 45);
        m->vrefresh = vrefresh;
        m->clock = (uint32_t)((uint64_t)m->htotal * m->vtotal * vrefresh / 1000u);
        m->flags = DRM_MODE_FLAG_PHSYNC | DRM_MODE_FLAG_PVSYNC;
        m->type = DRM_MODE_TYPE_DRIVER | (preferred ? DRM_MODE_TYPE_PREFERRED : 0);
        snprintf(m->name, sizeof(m->name), "%ux%u", w, h);
    }
    pthread_mutex_unlock(&s_lock);
    if (!ok) fk_violation("mode %ux%u not added: no connector %u, or one too many", w, h, id);
}

void fk_drop_connector_mode(uint32_t id, uint32_t w, uint32_t h) {
    conn_t* c;
    int i, kept = 0;
    pthread_mutex_lock(&s_lock);
    c = conn_by_id(id);
    for (i = 0; c != NULL && i < c->nmodes; i++)
        if (c->modes[i].hdisplay != w || c->modes[i].vdisplay != h) c->modes[kept++] = c->modes[i];
    if (c != NULL) c->nmodes = kept;
    pthread_mutex_unlock(&s_lock);
}

void fk_set_connector_connected(uint32_t id, int connected) {
    conn_t* c;
    pthread_mutex_lock(&s_lock);
    c = conn_by_id(id);
    if (c != NULL) c->connected = connected;
    pthread_mutex_unlock(&s_lock);
}

void fk_connector_no_modes(uint32_t id, int on) {
    conn_t* c;
    pthread_mutex_lock(&s_lock);
    c = conn_by_id(id);
    if (c != NULL) c->no_modes = on;
    pthread_mutex_unlock(&s_lock);
}

int fk_connector_probes(void) { return s_probes; }

void fk_crtc_colour(uint32_t crtc_id, uint32_t gamma_size) {
    int i;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < s_ncrtcs; i++) {
        if (s_crtcs[i].id != crtc_id) continue;
        s_crtcs[i].colour = 1;
        s_crtcs[i].gamma_size = gamma_size;
    }
    pthread_mutex_unlock(&s_lock);
}

void fk_crtc_gamma_only(uint32_t crtc_id, uint32_t gamma_size) {
    crtc_t* c;
    fk_crtc_colour(crtc_id, gamma_size);
    pthread_mutex_lock(&s_lock);
    c = crtc_by_id(crtc_id);
    if (c != NULL) c->no_ctm = 1;
    pthread_mutex_unlock(&s_lock);
}

int fk_crtc_ctm(uint32_t crtc_id, uint64_t m[9]) {
    crtc_t* c;
    int set = 0;
    pthread_mutex_lock(&s_lock);
    c = crtc_by_id(crtc_id);
    if (c != NULL && c->has_ctm) {
        memcpy(m, c->ctm, sizeof(c->ctm));
        set = 1;
    }
    pthread_mutex_unlock(&s_lock);
    return set;
}

int fk_crtc_gamma(uint32_t crtc_id, uint16_t* rgb, int cap) {
    crtc_t* c;
    int n = 0;
    pthread_mutex_lock(&s_lock);
    c = crtc_by_id(crtc_id);
    if (c != NULL) {
        n = c->gamma_n;
        memcpy(rgb, c->gamma, sizeof(uint16_t) * 3u * (size_t)(n < cap ? n : cap));
    }
    pthread_mutex_unlock(&s_lock);
    return n;
}

uint32_t fk_crtc_vrefresh(uint32_t crtc_id) {
    crtc_t* c;
    uint32_t v = 0;
    pthread_mutex_lock(&s_lock);
    c = crtc_by_id(crtc_id);
    if (c != NULL) v = c->vrefresh;
    pthread_mutex_unlock(&s_lock);
    return v;
}

int fk_blobs_live(void) {
    int i, n = 0;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < MAX_BLOBS; i++) n += s_blobs[i].live;
    pthread_mutex_unlock(&s_lock);
    return n;
}

/* With s_lock held: a live user blob, or NULL. */
static ublob_t* blob_by_id(uint64_t id) {
    if (id < USER_BLOB_BASE || id >= USER_BLOB_BASE + MAX_BLOBS) return NULL;
    return s_blobs[id - USER_BLOB_BASE].live ? &s_blobs[id - USER_BLOB_BASE] : NULL;
}

/* With s_lock held: whether a CRTC takes prop = v (flags: the commit's; 0 for a property set). */
static int crtc_item_ok(const crtc_t* c, uint32_t prop, uint64_t v, uint32_t flags) {
    const ublob_t* b = v != 0 ? blob_by_id(v) : NULL;
    if (prop == FK_PROP_CTM) return c->colour && !c->no_ctm && (v == 0 || (b != NULL && b->len == sizeof(uint64_t) * 9u));
    if (prop == FK_PROP_GAMMA_LUT) {
        if (!c->colour) return 0;
        if (v == 0) return 1;
        if (b == NULL || b->len == 0 || b->len % 8u != 0 || b->len / 8u > MAX_GAMMA) return 0;
        return c->gamma_size == 0 || b->len / 8u == c->gamma_size; /* vop2 wants exactly its size */
    }
    if (prop == FK_PROP_MODE_ID) {
        drmModeModeInfo m;
        if (v == 0) return (flags & DRM_MODE_ATOMIC_ALLOW_MODESET) != 0;
        if (b == NULL || b->len != sizeof(m)) return 0;
        memcpy(&m, b->data, sizeof(m));
        if (s_refuse_hz != 0 && m.vrefresh == s_refuse_hz) return 0;
        /* A change of mode needs ALLOW_MODESET (drm_atomic_helper_check_modeset). */
        if ((m.hdisplay != c->w || m.vdisplay != c->h || m.vrefresh != c->vrefresh) &&
            !(flags & DRM_MODE_ATOMIC_ALLOW_MODESET))
            return 0;
        return 1;
    }
    if (prop == FK_PROP_OUT_FENCE_PTR) return (flags & DRM_MODE_ATOMIC_TEST_ONLY) == 0; /* no fence for a test */
    return prop == FK_PROP_ACTIVE && v <= 1;
}

/* With s_lock held, after crtc_item_ok. */
static void crtc_item_apply(crtc_t* c, uint32_t prop, uint64_t v) {
    const ublob_t* b = v != 0 && prop != FK_PROP_OUT_FENCE_PTR ? blob_by_id(v) : NULL;
    if (prop == FK_PROP_OUT_FENCE_PTR) {
        /* The kernel writes the commit's out-fence fd into the caller's s32 at the commit; the fake
         * writes -1 (no fence object), so a test sees whether the commit was made at the call. */
        if (v != 0) *(int32_t*)(uintptr_t)v = -1;
    } else if (prop == FK_PROP_CTM) {
        c->has_ctm = b != NULL;
        if (b != NULL) memcpy(c->ctm, b->data, sizeof(c->ctm));
    } else if (prop == FK_PROP_GAMMA_LUT) {
        uint32_t i;
        c->gamma_n = b != NULL ? (int)(b->len / 8u) : 0;
        for (i = 0; b != NULL && i < b->len / 8u; i++) {
            const struct drm_color_lut* e = (const struct drm_color_lut*)(const void*)(b->data + i * 8u);
            c->gamma[i * 3u] = e->red;
            c->gamma[i * 3u + 1] = e->green;
            c->gamma[i * 3u + 2] = e->blue;
        }
    } else if (prop == FK_PROP_MODE_ID && b != NULL) {
        drmModeModeInfo m;
        memcpy(&m, b->data, sizeof(m));
        c->w = m.hdisplay;
        c->h = m.vdisplay;
        c->vrefresh = m.vrefresh;
        c->mhz = m.vrefresh * 1000u;
    }
}

/* With s_lock held. */
static uint32_t new_handle(void) {
    uint32_t i;
    for (i = 1; i < MAX_HANDLES; i++) {
        if (!s_handles[i]) {
            s_handles[i] = 1;
            return i;
        }
    }
    return 0;
}

/* Called by the fake GBM for its buffer objects. */
uint32_t fk_new_handle(void);
void fk_close_handle(uint32_t h);

uint32_t fk_new_handle(void) {
    uint32_t h;
    pthread_mutex_lock(&s_lock);
    h = new_handle();
    pthread_mutex_unlock(&s_lock);
    return h;
}

void fk_close_handle(uint32_t h) {
    pthread_mutex_lock(&s_lock);
    if (h > 0 && h < MAX_HANDLES) s_handles[h] = 0;
    pthread_mutex_unlock(&s_lock);
}

/* ---- The vblank clock and the events ----------------------------------------------------------- */

static int64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void sleep_until(int64_t t) {
    for (;;) {
        const int64_t d = t - now_ns();
        struct timespec ts;
        if (d <= 0) return;
        ts.tv_sec = (time_t)(d / 1000000000LL);
        ts.tv_nsec = (long)(d % 1000000000LL);
        nanosleep(&ts, NULL);
    }
}

/* With s_lock held: CRTC index i's refresh period (ns). */
static int64_t period_of(int i) {
    const uint32_t mhz = i >= 0 && i < s_ncrtcs && s_crtcs[i].mhz != 0 ? s_crtcs[i].mhz : 60000u;
    if (s_vbl_base == 0) s_vbl_base = now_ns();
    return 1000000000000LL / (int64_t)mhz;
}

/* With s_lock held: the number of the last vblank of CRTC index i at or before t. */
static int64_t vbl_at(int i, int64_t t) { return t <= s_vbl_base ? 0 : (t - s_vbl_base) / period_of(i); }

/* With s_lock held: the time of the first vblank after t. */
static int64_t next_vbl(int i, int64_t t) { return s_vbl_base + (vbl_at(i, t) + 1) * period_of(i); }

/* With s_lock held. */
static void queue_event(int vblank, int64_t due, unsigned seq, uint32_t crtc, void* ud) {
    if (s_nevents >= MAX_EVENTS) { /* a game that reads none (most scenarios): the oldest goes */
        memmove(&s_events[0], &s_events[1], sizeof(s_events[0]) * (size_t)(MAX_EVENTS - 1));
        s_nevents--;
    }
    s_events[s_nevents].vblank = vblank;
    s_events[s_nevents].due_ns = due;
    s_events[s_nevents].seq = seq;
    s_events[s_nevents].crtc = crtc;
    s_events[s_nevents].ud = ud;
    s_nevents++;
}

/* With s_lock held, a page flip or an atomic commit about to change crtc (index ci): 0 to go on, or
 * -EBUSY under fk_strict_flips while the last commit on it has not landed. A blocking commit waits
 * for it instead (the lock is dropped meanwhile). Notes the vblank this commit lands on. */
static int latch(crtc_t* c, int ci, int nonblock) {
    int64_t t = now_ns();
    if (c == NULL || !s_strict) return 0;
    while (c->latch_ns > t) { /* again after the wait: another commit may have gone in meanwhile */
        if (nonblock) return -EBUSY;
        pthread_mutex_unlock(&s_lock);
        sleep_until(c->latch_ns);
        pthread_mutex_lock(&s_lock);
        t = now_ns();
    }
    c->latch_ns = next_vbl(ci, t);
    return 0;
}

/* Delivers the queued events that are due as libdrm's drmHandleEvent does (by evctx's version), the
 * earliest first; when none is due yet, sleeps until the earliest is (a read of the fd blocks). */
static int handle_events(int fd, drmEventContextPtr evctx) {
    int delivered = 0;
    int64_t first = 0;
    int i;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < s_nevents; i++)
        if (first == 0 || s_events[i].due_ns < first) first = s_events[i].due_ns;
    pthread_mutex_unlock(&s_lock);
    if (first == 0) return 0;
    sleep_until(first);
    for (;;) {
        fk_event e;
        int k = -1;
        const int64_t t = now_ns();
        pthread_mutex_lock(&s_lock);
        for (i = 0; i < s_nevents; i++)
            if (s_events[i].due_ns <= t && (k < 0 || s_events[i].due_ns < s_events[k].due_ns)) k = i;
        if (k < 0) {
            pthread_mutex_unlock(&s_lock);
            break;
        }
        e = s_events[k];
        memmove(&s_events[k], &s_events[k + 1], sizeof(s_events[0]) * (size_t)(s_nevents - k - 1));
        s_nevents--;
        pthread_mutex_unlock(&s_lock);
        {
            const unsigned sec = (unsigned)(e.due_ns / 1000000000LL), usec = (unsigned)((e.due_ns % 1000000000LL) / 1000);
            if (e.vblank) {
                if (evctx->version >= 1 && evctx->vblank_handler != NULL) evctx->vblank_handler(fd, e.seq, sec, usec, e.ud);
            } else if (evctx->version >= 3 && evctx->page_flip_handler2 != NULL) {
                evctx->page_flip_handler2(fd, e.seq, sec, usec, e.crtc, e.ud);
            } else if (evctx->version >= 2 && evctx->page_flip_handler != NULL) {
                evctx->page_flip_handler(fd, e.seq, sec, usec, e.ud);
            }
        }
        delivered++;
    }
    return delivered;
}

int fk_read_events(int fd, void* evctx) { return handle_events(fd, (drmEventContextPtr)evctx); }

/* ---- xf86drm.h -------------------------------------------------------------------------------- */

int drmIoctl(int fd, unsigned long request, void* arg) {
    (void)fd;
    if (request == DRM_IOCTL_MODE_CREATE_DUMB) {
        struct drm_mode_create_dumb* cd = (struct drm_mode_create_dumb*)arg;
        int refused = 0;
        pthread_mutex_lock(&s_lock);
        if (s_dumb_after > 0) {
            s_dumb_after--;
        } else if (s_dumb_fail > 0) {
            s_dumb_fail--;
            refused = 1;
        }
        cd->handle = refused ? 0 : new_handle();
        pthread_mutex_unlock(&s_lock);
        if (refused) {
            fk_logf("no-dumb %ux%u", cd->width, cd->height);
            errno = ENOMEM;
            return -1;
        }
        if (cd->handle == 0) return -1;
        cd->pitch = cd->width * ((cd->bpp + 7) / 8);
        cd->size = (uint64_t)cd->pitch * cd->height;
        fk_logf("dumb handle=%u %ux%u", cd->handle, cd->width, cd->height);
        return 0;
    }
    if (request == DRM_IOCTL_MODE_DESTROY_DUMB || request == DRM_IOCTL_GEM_CLOSE) {
        const uint32_t h = request == DRM_IOCTL_GEM_CLOSE ? ((struct drm_gem_close*)arg)->handle
                                                          : ((struct drm_mode_destroy_dumb*)arg)->handle;
        int was;
        pthread_mutex_lock(&s_lock);
        was = h > 0 && h < MAX_HANDLES && s_handles[h];
        if (was) s_handles[h] = 0;
        pthread_mutex_unlock(&s_lock);
        fk_logf("%s handle=%u", request == DRM_IOCTL_GEM_CLOSE ? "gem-close" : "destroy-dumb", h);
        if (!was) {
            fk_violation("closed GEM handle %u, which is not open", h);
            errno = EINVAL;
            return -1;
        }
        return 0;
    }
    if (request == DRM_IOCTL_MODE_MAP_DUMB) {
        /* Each handle's own window of FK_DUMB_MAP_STRIDE bytes: a test that gives the game a memfd
         * of FK_DUMB_MAP_STRIDE * 512 bytes as its fd sees what the hook writes there. */
        struct drm_mode_map_dumb* md = (struct drm_mode_map_dumb*)arg;
        md->offset = (uint64_t)md->handle * FK_DUMB_MAP_STRIDE;
        fk_logf("map-dumb handle=%u", md->handle);
        return 0;
    }
    return 0;
}

int drmHandleEvent(int fd, drmEventContextPtr evctx) {
    if (evctx == NULL) return -EINVAL;
    handle_events(fd, evctx);
    return 0;
}

/* As libdrm's: -1 with errno, unlike the drmMode calls' -errno. */
int drmSetClientCap(int fd, uint64_t capability, uint64_t value) {
    if (capability == DRM_CLIENT_CAP_UNIVERSAL_PLANES) {
        pthread_mutex_lock(&s_caps_lock);
        caps_of(fd)->universal = value != 0;
        pthread_mutex_unlock(&s_caps_lock);
        fk_logf("cap universal");
        return 0;
    }
    if (capability == DRM_CLIENT_CAP_ATOMIC) {
        char comm[17];
        memset(comm, 0, sizeof(comm));
        prctl(PR_GET_NAME, comm, 0, 0, 0);
        if (comm[0] == 'X') { /* drm_ioctl.c refuses it to such a process (old X servers) */
            fk_logf("cap atomic refused");
            errno = EOPNOTSUPP;
            return -1;
        }
        pthread_mutex_lock(&s_caps_lock);
        caps_of(fd)->atomic = value != 0;
        if (value) caps_of(fd)->universal = 1;
        pthread_mutex_unlock(&s_caps_lock);
        fk_logf("cap atomic");
        return 0;
    }
    return 0;
}

/* Any fd is the card; the node it names is one that opens and does nothing. */
char* drmGetDeviceNameFromFd2(int fd) {
    (void)fd;
    return strdup("/dev/null");
}

int drmDropMaster(int fd) {
    (void)fd;
    fk_logf("drop-master");
    return 0;
}

drmVersionPtr drmGetVersion(int fd) {
    drmVersionPtr v = (drmVersionPtr)calloc(1, sizeof(*v));
    (void)fd;
    if (v == NULL) return NULL;
    v->name = strdup(s_driver);
    v->name_len = (int)strlen(s_driver);
    return v;
}

void drmFreeVersion(drmVersionPtr v) {
    if (v == NULL) return;
    free(v->name);
    free(v->date);
    free(v->desc);
    free(v);
}

int drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int* prime_fd) {
    int open_, mfd;
    (void)fd;
    (void)flags;
    pthread_mutex_lock(&s_lock);
    open_ = handle > 0 && handle < MAX_HANDLES && s_handles[handle];
    pthread_mutex_unlock(&s_lock);
    if (!open_) {
        fk_violation("exported GEM handle %u, which is not open", handle);
        errno = ENOENT;
        return -1;
    }
    mfd = memfd_create("fk-dmabuf", MFD_CLOEXEC);
    if (mfd < 0) return -1;
    if (ftruncate(mfd, 4096) != 0) {
        close(mfd);
        errno = EIO;
        return -1;
    }
    *prime_fd = mfd;
    return 0;
}

int drmPrimeFDToHandle(int fd, int prime_fd, uint32_t* handle) {
    (void)fd;
    if (prime_fd < 0) {
        errno = EBADF;
        return -1;
    }
    pthread_mutex_lock(&s_lock);
    *handle = new_handle();
    pthread_mutex_unlock(&s_lock);
    fk_logf("import handle=%u", *handle);
    if (*handle != 0) return 0;
    errno = ENOMEM;
    return -1;
}

int drmWaitVBlank(int fd, drmVBlankPtr vbl) {
    const unsigned type = (unsigned)vbl->request.type;
    const int ci = (type & DRM_VBLANK_SECONDARY) ? 1 : (int)((type & DRM_VBLANK_HIGH_CRTC_MASK) >> DRM_VBLANK_HIGH_CRTC_SHIFT);
    int64_t cur, target, due;
    uint32_t crtc;
    if (revoked(fd, "vblank")) {
        errno = EINVAL;
        return -1;
    }
    pthread_mutex_lock(&s_lock);
    if (ci >= s_ncrtcs) {
        pthread_mutex_unlock(&s_lock);
        fk_logf("vblank refused: no CRTC %d", ci);
        errno = EINVAL;
        return -1;
    }
    if (s_refuse_vblank) {
        pthread_mutex_unlock(&s_lock);
        fk_logf("no-vblank type=0x%x", type);
        errno = EINVAL;
        return -1;
    }
    cur = vbl_at(ci, now_ns());
    target = (type & DRM_VBLANK_RELATIVE) ? cur + (int64_t)vbl->request.sequence : (int64_t)vbl->request.sequence;
    if (target <= cur) target = cur + 1;
    due = s_vbl_base + target * period_of(ci);
    crtc = s_crtcs[ci].id;
    if (type & DRM_VBLANK_EVENT) {
        queue_event(1, due, (unsigned)target, crtc, (void*)(uintptr_t)vbl->request.signal);
        pthread_mutex_unlock(&s_lock);
        fk_logf("vblank-event seq=%u", (unsigned)target);
        vbl->reply.sequence = (unsigned)target;
        return 0;
    }
    pthread_mutex_unlock(&s_lock);
    fk_logf("vblank type=0x%x seq=%u", type, vbl->request.sequence);
    sleep_until(due);
    vbl->reply.sequence = (unsigned)target;
    vbl->reply.tval_sec = (long)(due / 1000000000LL);
    vbl->reply.tval_usec = (long)((due % 1000000000LL) / 1000);
    return 0;
}

/* ---- Resources -------------------------------------------------------------------------------- */

drmModeResPtr drmModeGetResources(int fd) {
    drmModeResPtr r = (drmModeResPtr)calloc(1, sizeof(*r));
    const file_t* f;
    int i;
    if (r == NULL) return NULL;
    pthread_mutex_lock(&s_lock);
    r->count_crtcs = s_ncrtcs;
    r->crtcs = (uint32_t*)calloc((size_t)(s_ncrtcs ? s_ncrtcs : 1), sizeof(uint32_t));
    for (i = 0; i < s_ncrtcs && r->crtcs; i++) r->crtcs[i] = s_crtcs[i].id;
    r->connectors = (uint32_t*)calloc((size_t)(s_nconns ? s_nconns : 1), sizeof(uint32_t));
    for (i = 0; i < s_nconns && r->connectors; i++) r->connectors[r->count_connectors++] = s_conns[i].id;
    f = file_of(fd, 0);
    if (f != NULL && f->crtc != 0 && r->crtcs && r->connectors && s_ncrtcs > 0 && s_nconns > 0) {
        r->count_crtcs = r->count_connectors = 1;
        r->crtcs[0] = f->crtc;
        r->connectors[0] = f->conn;
    }
    if (f != NULL && f->revoked) r->count_crtcs = r->count_connectors = 0; /* as the kernel's lists */
    pthread_mutex_unlock(&s_lock);
    return r;
}

static drmModeConnectorPtr get_connector(uint32_t id, int probe) {
    drmModeConnectorPtr c = NULL;
    conn_t* k;
    pthread_mutex_lock(&s_lock);
    if (probe) s_probes++;
    k = conn_by_id(id);
    if (k != NULL && (c = (drmModeConnectorPtr)calloc(1, sizeof(*c))) != NULL) {
        c->connector_id = k->id;
        c->connector_type = k->type;
        c->connector_type_id = k->type_id;
        c->connection = k->connected ? DRM_MODE_CONNECTED : DRM_MODE_DISCONNECTED;
        c->count_modes = k->connected ? k->nmodes : 0;
        if (k->no_modes) { /* libdrm copies no array for a count of 0 */
            c->count_modes = 0;
            c->modes = NULL;
        } else {
            c->modes = (drmModeModeInfoPtr)calloc((size_t)(k->nmodes ? k->nmodes : 1), sizeof(drmModeModeInfo));
            if (c->modes != NULL && k->nmodes) memcpy(c->modes, k->modes, sizeof(drmModeModeInfo) * (size_t)k->nmodes);
        }
        c->encoders = (uint32_t*)calloc(1, sizeof(uint32_t));
        if (c->encoders != NULL) {
            c->encoders[0] = c->encoder_id = k->id + 1000u;
            c->count_encoders = 1;
        }
    }
    pthread_mutex_unlock(&s_lock);
    if (c != NULL) fk_logf("%s id=%u", probe ? "getconnector" : "getconnector-current", id);
    return c;
}

drmModeConnectorPtr drmModeGetConnector(int fd, uint32_t connector_id) {
    (void)fd;
    return get_connector(connector_id, 1);
}

drmModeConnectorPtr drmModeGetConnectorCurrent(int fd, uint32_t connector_id) {
    (void)fd;
    return get_connector(connector_id, 0);
}

void drmModeFreeConnector(drmModeConnectorPtr c) {
    if (c == NULL) return;
    free(c->modes);
    free(c->encoders);
    free(c->props);
    free(c->prop_values);
    free(c);
}

void drmModeFreeResources(drmModeResPtr r) {
    if (r == NULL) return;
    free(r->fbs);
    free(r->crtcs);
    free(r->connectors);
    free(r->encoders);
    free(r);
}

drmModeCrtcPtr drmModeGetCrtc(int fd, uint32_t crtc_id) {
    drmModeCrtcPtr c;
    const plane_t* shown;
    crtc_t* k;
    (void)fd;
    pthread_mutex_lock(&s_lock);
    k = crtc_by_id(crtc_id);
    if (k == NULL) {
        pthread_mutex_unlock(&s_lock);
        return NULL;
    }
    c = (drmModeCrtcPtr)calloc(1, sizeof(*c));
    if (c) {
        c->crtc_id = crtc_id;
        shown = primary_of(crtc_id);
        c->buffer_id = shown != NULL && shown->val[P_CRTC_ID] == crtc_id ? (uint32_t)shown->val[P_FB_ID] : 0;
        c->width = k->w;
        c->height = k->h;
        c->mode_valid = 1;
        c->mode.hdisplay = (uint16_t)k->w;
        c->mode.vdisplay = (uint16_t)k->h;
        c->mode.vrefresh = k->vrefresh;
        c->mode.htotal = (uint16_t)(k->w + 160);
        c->mode.vtotal = (uint16_t)(k->h + 45);
        c->mode.clock = (uint32_t)((uint64_t)c->mode.htotal * c->mode.vtotal * (k->mhz ? k->mhz : k->vrefresh * 1000u) / 1000000u);
    }
    pthread_mutex_unlock(&s_lock);
    return c;
}

void drmModeFreeCrtc(drmModeCrtcPtr c) { free(c); }

drmModePlaneResPtr drmModeGetPlaneResources(int fd) {
    drmModePlaneResPtr r = (drmModePlaneResPtr)calloc(1, sizeof(*r));
    int i;
    if (r == NULL) return NULL;
    pthread_mutex_lock(&s_lock);
    r->planes = (uint32_t*)calloc((size_t)(s_nplanes ? s_nplanes : 1), sizeof(uint32_t));
    for (i = 0; i < s_nplanes && r->planes; i++)
        if (s_planes[i].d.type == 0 || cap_universal(fd)) r->planes[r->count_planes++] = s_planes[i].d.id;
    pthread_mutex_unlock(&s_lock);
    return r;
}

void drmModeFreePlaneResources(drmModePlaneResPtr r) {
    if (r == NULL) return;
    free(r->planes);
    free(r);
}

drmModePlanePtr drmModeGetPlane(int fd, uint32_t plane_id) {
    drmModePlanePtr pl;
    plane_t* p;
    pthread_mutex_lock(&s_lock);
    p = plane_by_id(plane_id);
    if (p == NULL || (p->d.type != 0 && !cap_universal(fd))) {
        pthread_mutex_unlock(&s_lock);
        return NULL;
    }
    pl = (drmModePlanePtr)calloc(1, sizeof(*pl));
    if (pl) {
        pl->plane_id = p->d.id;
        pl->crtc_id = (uint32_t)p->val[P_CRTC_ID];
        pl->fb_id = (uint32_t)p->val[P_FB_ID];
        pl->possible_crtcs = p->d.possible_crtcs;
        pl->formats = (uint32_t*)calloc(2, sizeof(uint32_t));
        if (pl->formats) {
            if (p->d.argb_linear || p->d.argb_afbc) pl->formats[pl->count_formats++] = DRM_FORMAT_ARGB8888;
            if (p->d.xrgb_linear) pl->formats[pl->count_formats++] = DRM_FORMAT_XRGB8888;
        }
    }
    pthread_mutex_unlock(&s_lock);
    return pl;
}

void drmModeFreePlane(drmModePlanePtr pl) {
    if (pl == NULL) return;
    free(pl->formats);
    free(pl);
}

/* ---- Properties ------------------------------------------------------------------------------- */

static int s_in_fence;

void fk_in_fence(int on) { s_in_fence = on; }

drmModeObjectPropertiesPtr drmModeObjectGetProperties(int fd, uint32_t object_id, uint32_t object_type) {
    drmModeObjectPropertiesPtr o = (drmModeObjectPropertiesPtr)calloc(1, sizeof(*o));
    plane_t* p;
    int k, slot, known;
    if (o == NULL) return NULL;
    o->props = (uint32_t*)calloc(P_COUNT + 1, sizeof(uint32_t));
    o->prop_values = (uint64_t*)calloc(P_COUNT + 1, sizeof(uint64_t));
    if (o->props == NULL || o->prop_values == NULL) return o;
    if (object_type == DRM_MODE_OBJECT_CRTC) {
        crtc_t* c;
        pthread_mutex_lock(&s_lock);
        c = crtc_by_id(object_id);
        known = c != NULL;
        if (c != NULL && cap_atomic(fd)) { /* DRM_MODE_PROP_ATOMIC: atomic clients only */
            o->props[o->count_props] = FK_PROP_MODE_ID;
            o->prop_values[o->count_props++] = 0;
            o->props[o->count_props] = FK_PROP_ACTIVE;
            o->prop_values[o->count_props++] = 1;
        }
        if (c != NULL && c->colour) {
            if (!c->no_ctm) {
                o->props[o->count_props] = FK_PROP_CTM;
                o->prop_values[o->count_props++] = 0;
            }
            o->props[o->count_props] = FK_PROP_GAMMA_LUT;
            o->prop_values[o->count_props++] = c->gamma_n > 0 ? GAMMA_BLOB_BASE + c->id : 0;
            if (c->gamma_size) {
                o->props[o->count_props] = FK_PROP_GAMMA_LUT_SIZE;
                o->prop_values[o->count_props++] = c->gamma_size;
            }
        }
        pthread_mutex_unlock(&s_lock);
        if (known) return o;
        drmModeFreeObjectProperties(o); /* the kernel knows no such object */
        return NULL;
    }
    if (object_type == DRM_MODE_OBJECT_CONNECTOR && cap_atomic(fd)) {
        o->props[o->count_props++] = P_CRTC_ID; /* the same property as a plane's, as in the kernel */
        return o;
    }
    if (object_type != DRM_MODE_OBJECT_PLANE) return o;
    pthread_mutex_lock(&s_lock);
    p = plane_by_id(object_id);
    known = p != NULL;
    if (p) {
        slot = (int)(p - s_planes);
        for (k = 1; k < P_COUNT; k++) {
            uint32_t id = (uint32_t)k;
            uint64_t v = p->val[k];
            if (k <= P_CRTC_H && !cap_atomic(fd)) continue; /* DRM_MODE_PROP_ATOMIC: atomic clients only */
            if (k == P_ALPHA && !p->d.alpha) continue;
            if (k == P_BLEND && !p->d.blend) continue;
            if (k == P_ZPOS && !p->d.zpos) continue;
            if (k == P_ROTATION && !p->d.rotations) continue;
            if (k == P_TYPE) v = (uint64_t)p->d.type;
            if (k == P_IN_FORMATS) v = BLOB_BASE + (uint64_t)slot;
            if (k == P_ZPOS) id = P_ZPOS_BASE + (uint32_t)slot;
            if (k == P_ROTATION) id = P_ROTATION_BASE + (uint32_t)slot;
            o->props[o->count_props] = id;
            o->prop_values[o->count_props] = v;
            o->count_props++;
        }
        if (s_in_fence && cap_atomic(fd)) {
            o->props[o->count_props] = FK_PROP_IN_FENCE_FD;
            o->prop_values[o->count_props++] = (uint64_t)-1;
        }
    }
    pthread_mutex_unlock(&s_lock);
    if (known) return o;
    drmModeFreeObjectProperties(o);
    return NULL;
}

void drmModeFreeObjectProperties(drmModeObjectPropertiesPtr o) {
    if (o == NULL) return;
    free(o->props);
    free(o->prop_values);
    free(o);
}

drmModePropertyPtr drmModeGetProperty(int fd, uint32_t id) {
    drmModePropertyPtr p;
    int k = (int)id;
    plane_t* zp = NULL;
    (void)fd;
    if (id == FK_PROP_IN_FENCE_FD) {
        p = (drmModePropertyPtr)calloc(1, sizeof(*p));
        if (p == NULL) return NULL;
        p->prop_id = id;
        p->flags = DRM_MODE_PROP_ATOMIC | DRM_MODE_PROP_SIGNED_RANGE;
        snprintf(p->name, sizeof(p->name), "IN_FENCE_FD");
        return p;
    }
    if (id >= FK_PROP_CTM && id <= FK_PROP_OUT_FENCE_PTR) {
        static const char* const kCrtcNames[6] = {"CTM", "GAMMA_LUT", "GAMMA_LUT_SIZE", "MODE_ID", "ACTIVE", "OUT_FENCE_PTR"};
        p = (drmModePropertyPtr)calloc(1, sizeof(*p));
        if (p == NULL) return NULL;
        p->prop_id = id;
        snprintf(p->name, sizeof(p->name), "%s", kCrtcNames[id - FK_PROP_CTM]);
        if (id == FK_PROP_CTM || id == FK_PROP_GAMMA_LUT) {
            p->flags = DRM_MODE_PROP_BLOB;
        } else if (id == FK_PROP_MODE_ID) {
            p->flags = DRM_MODE_PROP_BLOB | DRM_MODE_PROP_ATOMIC;
        } else {
            const int settable = id == FK_PROP_ACTIVE || id == FK_PROP_OUT_FENCE_PTR;
            p->flags = DRM_MODE_PROP_RANGE | (settable ? DRM_MODE_PROP_ATOMIC : DRM_MODE_PROP_IMMUTABLE);
            p->values = (uint64_t*)calloc(2, sizeof(uint64_t));
            p->count_values = p->values ? 2 : 0;
            if (p->values) p->values[1] = id == FK_PROP_ACTIVE ? 1 : 0xffffffffu;
        }
        return p;
    }
    if (id >= P_ZPOS_BASE && id < P_ZPOS_BASE + MAX_PLANES) {
        pthread_mutex_lock(&s_lock);
        if ((int)(id - P_ZPOS_BASE) < s_nplanes) zp = &s_planes[id - P_ZPOS_BASE];
        pthread_mutex_unlock(&s_lock);
        if (zp == NULL) return NULL;
        k = P_ZPOS;
    } else if (id >= P_ROTATION_BASE && id < P_ROTATION_BASE + MAX_PLANES) {
        pthread_mutex_lock(&s_lock);
        if ((int)(id - P_ROTATION_BASE) < s_nplanes) zp = &s_planes[id - P_ROTATION_BASE];
        pthread_mutex_unlock(&s_lock);
        if (zp == NULL || zp->d.rotations == 0) return NULL;
        k = P_ROTATION;
    } else if (id < 1 || id >= P_ZPOS) {
        return NULL;
    }
    p = (drmModePropertyPtr)calloc(1, sizeof(*p));
    if (p == NULL) return NULL;
    p->prop_id = id;
    snprintf(p->name, sizeof(p->name), "%s", kNames[k]);
    if (k <= P_CRTC_H) {
        p->flags = DRM_MODE_PROP_ATOMIC | (k <= P_CRTC_ID ? DRM_MODE_PROP_OBJECT : DRM_MODE_PROP_RANGE);
    } else if (k == P_TYPE) {
        p->flags = DRM_MODE_PROP_ENUM | DRM_MODE_PROP_IMMUTABLE;
    } else if (k == P_IN_FORMATS) {
        p->flags = DRM_MODE_PROP_BLOB | DRM_MODE_PROP_IMMUTABLE;
    } else if (k == P_ALPHA || k == P_ZPOS) {
        p->flags = DRM_MODE_PROP_RANGE;
        p->values = (uint64_t*)calloc(2, sizeof(uint64_t));
        p->count_values = p->values ? 2 : 0;
        if (p->values && k == P_ALPHA) p->values[1] = 0xffff;
        if (p->values && k == P_ZPOS) {
            p->values[0] = zp->d.zpos_min;
            p->values[1] = zp->d.zpos_max;
            if (zp->d.zpos == 2) p->flags |= DRM_MODE_PROP_IMMUTABLE;
        }
    } else if (k == P_ROTATION) { /* a bitmask property's values are bit numbers (drm_blend.c) */
        static const char* const kTurns[6] = {"rotate-0", "rotate-90", "rotate-180", "rotate-270", "reflect-x", "reflect-y"};
        int i;
        p->flags = DRM_MODE_PROP_BITMASK;
        p->enums = (struct drm_mode_property_enum*)calloc(6, sizeof(struct drm_mode_property_enum));
        for (i = 0; p->enums != NULL && i < 6; i++) {
            if (!(zp->d.rotations & (1u << i))) continue;
            p->enums[p->count_enums].value = (uint64_t)i;
            snprintf(p->enums[p->count_enums].name, sizeof(p->enums[0].name), "%s", kTurns[i]);
            p->count_enums++;
        }
    } else if (k == P_BLEND) {
        static const char* const kModes[3] = {"None", "Pre-multiplied", "Coverage"};
        int i;
        p->flags = DRM_MODE_PROP_ENUM;
        p->enums = (struct drm_mode_property_enum*)calloc(3, sizeof(struct drm_mode_property_enum));
        p->count_enums = p->enums ? 3 : 0;
        for (i = 0; i < p->count_enums; i++) {
            p->enums[i].value = (uint64_t)i;
            snprintf(p->enums[i].name, sizeof(p->enums[i].name), "%s", kModes[i]);
        }
    }
    return p;
}

void drmModeFreeProperty(drmModePropertyPtr p) {
    if (p == NULL) return;
    free(p->values);
    free(p->enums);
    free(p->blob_ids);
    free(p);
}

/* IN_FORMATS for one plane: XR24 and AR24, the linear modifier where offered, and FK_AFBC_MOD
 * for AR24 when offered (struct drm_format_modifier_blob, drm_mode.h). */
drmModePropertyBlobPtr drmModeGetPropertyBlob(int fd, uint32_t blob_id) {
    drmModePropertyBlobPtr b;
    plane_t* p = NULL;
    struct drm_format_modifier_blob head;
    struct drm_format_modifier mods[2];
    uint32_t formats[2] = {DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888};
    uint32_t nmods = 0;
    unsigned char* data;
    size_t len;
    (void)fd;
    pthread_mutex_lock(&s_lock);
    {
        const ublob_t* u = blob_by_id(blob_id);
        const crtc_t* c = blob_id >= GAMMA_BLOB_BASE ? crtc_by_id(blob_id - GAMMA_BLOB_BASE) : NULL;
        if (c != NULL && c->gamma_n > 0) { /* the CRTC's own reference to its table */
            struct drm_color_lut* e = (struct drm_color_lut*)calloc((size_t)c->gamma_n, sizeof(*e));
            uint32_t i;
            b = (drmModePropertyBlobPtr)calloc(1, sizeof(*b));
            if (b == NULL || e == NULL) {
                free(b);
                free(e);
                pthread_mutex_unlock(&s_lock);
                return NULL;
            }
            for (i = 0; i < (uint32_t)c->gamma_n; i++) {
                e[i].red = c->gamma[i * 3u];
                e[i].green = c->gamma[i * 3u + 1];
                e[i].blue = c->gamma[i * 3u + 2];
            }
            b->id = blob_id;
            b->length = (uint32_t)(sizeof(*e) * (size_t)c->gamma_n);
            b->data = e;
            pthread_mutex_unlock(&s_lock);
            return b;
        }
        if (u != NULL) { /* one drmModeCreatePropertyBlob made */
            b = (drmModePropertyBlobPtr)calloc(1, sizeof(*b));
            data = (unsigned char*)malloc(u->len ? u->len : 1);
            if (b == NULL || data == NULL) {
                free(b);
                free(data);
                pthread_mutex_unlock(&s_lock);
                return NULL;
            }
            memcpy(data, u->data, u->len);
            b->id = blob_id;
            b->length = u->len;
            b->data = data;
            pthread_mutex_unlock(&s_lock);
            return b;
        }
    }
    if (blob_id >= BLOB_BASE && blob_id - BLOB_BASE < (uint32_t)s_nplanes) p = &s_planes[blob_id - BLOB_BASE];
    if (p == NULL) {
        pthread_mutex_unlock(&s_lock);
        return NULL;
    }
    memset(mods, 0, sizeof(mods));
    if (p->d.xrgb_linear || p->d.argb_linear) {
        mods[nmods].formats = (p->d.xrgb_linear ? 1u : 0u) | (p->d.argb_linear ? 2u : 0u);
        mods[nmods].modifier = DRM_FORMAT_MOD_LINEAR;
        nmods++;
    }
    if (p->d.argb_afbc) {
        mods[nmods].formats = 2u;
        mods[nmods].modifier = FK_AFBC_MOD;
        nmods++;
    }
    pthread_mutex_unlock(&s_lock);
    memset(&head, 0, sizeof(head));
    head.version = FORMAT_BLOB_CURRENT;
    head.count_formats = 2;
    head.formats_offset = sizeof(head);
    head.count_modifiers = nmods;
    head.modifiers_offset = (uint32_t)(sizeof(head) + sizeof(formats));
    len = sizeof(head) + sizeof(formats) + sizeof(struct drm_format_modifier) * nmods;
    b = (drmModePropertyBlobPtr)calloc(1, sizeof(*b));
    data = (unsigned char*)calloc(1, len);
    if (b == NULL || data == NULL) {
        free(b);
        free(data);
        return NULL;
    }
    memcpy(data, &head, sizeof(head));
    memcpy(data + sizeof(head), formats, sizeof(formats));
    memcpy(data + head.modifiers_offset, mods, sizeof(struct drm_format_modifier) * nmods);
    b->id = blob_id;
    b->length = (uint32_t)len;
    b->data = data;
    return b;
}

void drmModeFreePropertyBlob(drmModePropertyBlobPtr b) {
    if (b == NULL) return;
    free(b->data);
    free(b);
}

int drmModeCreatePropertyBlob(int fd, const void* data, size_t size, uint32_t* id) {
    int i;
    (void)fd;
    if (data == NULL || size == 0 || id == NULL) return -EINVAL;
    pthread_mutex_lock(&s_lock);
    for (i = 0; i < MAX_BLOBS; i++) {
        if (s_blobs[i].live) continue;
        s_blobs[i].data = (unsigned char*)malloc(size);
        if (s_blobs[i].data == NULL) {
            pthread_mutex_unlock(&s_lock);
            return -ENOMEM;
        }
        memcpy(s_blobs[i].data, data, size);
        s_blobs[i].len = (uint32_t)size;
        s_blobs[i].live = 1;
        *id = USER_BLOB_BASE + (uint32_t)i;
        break;
    }
    pthread_mutex_unlock(&s_lock);
    if (i == MAX_BLOBS) return -ENOSPC;
    fk_logf("createblob id=%u len=%zu", *id, size);
    return 0;
}

int drmModeDestroyPropertyBlob(int fd, uint32_t id) {
    ublob_t* b;
    (void)fd;
    pthread_mutex_lock(&s_lock);
    b = blob_by_id(id);
    if (b != NULL) {
        free(b->data);
        memset(b, 0, sizeof(*b));
    }
    pthread_mutex_unlock(&s_lock);
    if (b == NULL) {
        fk_violation("destroyed blob %u, which does not exist", id);
        return -ENOENT;
    }
    fk_logf("destroyblob id=%u", id);
    return 0;
}

int drmModeObjectSetProperty(int fd, uint32_t object_id, uint32_t object_type, uint32_t property_id, uint64_t value) {
    crtc_t* c;
    int ok = 0;
    if (revoked(fd, "setprop")) return -ENOENT;
    pthread_mutex_lock(&s_lock);
    c = object_type == DRM_MODE_OBJECT_CRTC ? crtc_by_id(object_id) : NULL;
    /* A legacy property set is a blocking commit of that one property: never a mode change. */
    if (c != NULL && property_id != FK_PROP_MODE_ID && property_id != FK_PROP_OUT_FENCE_PTR &&
        crtc_item_ok(c, property_id, value, 0)) {
        crtc_item_apply(c, property_id, value);
        ok = 1;
    }
    pthread_mutex_unlock(&s_lock);
    fk_logf("setprop obj=%u %s=%llu%s", object_id,
            property_id >= FK_PROP_CTM && property_id <= FK_PROP_ACTIVE
                ? (property_id == FK_PROP_CTM ? "CTM" : property_id == FK_PROP_GAMMA_LUT ? "GAMMA_LUT" : "other")
                : "?",
            (unsigned long long)value, ok ? "" : " refused");
    return ok ? 0 : -EINVAL;
}

/* ---- Framebuffers ----------------------------------------------------------------------------- */

static int add_fb(uint32_t w, uint32_t h, uint32_t format, uint32_t handle, uint32_t pitch, uint64_t mod,
                  uint32_t* id) {
    int i;
    pthread_mutex_lock(&s_lock);
    if (handle == 0 || handle >= MAX_HANDLES || !s_handles[handle]) {
        pthread_mutex_unlock(&s_lock);
        fk_violation("ADDFB2 with GEM handle %u, which is not open", handle);
        return -EINVAL;
    }
    for (i = 0; i < MAX_FBS; i++) {
        if (s_fbs[i].live || fb_shown(FB_BASE + (uint32_t)i)) continue; /* a closed one lives on while shown */
        s_fbs[i].live = 1;
        s_fbs[i].closed = 0;
        s_fbs[i].w = w;
        s_fbs[i].h = h;
        s_fbs[i].format = format;
        s_fbs[i].handle = handle;
        s_fbs[i].pitch = pitch;
        s_fbs[i].mod = mod;
        *id = FB_BASE + (uint32_t)i; /* the lowest free id: the kernel reuses ids too */
        break;
    }
    pthread_mutex_unlock(&s_lock);
    if (i == MAX_FBS) return -ENOSPC;
    fk_logf("addfb fb=%u fmt=%.4s mod=0x%llx handle=%u %ux%u", *id, (const char*)&format, (unsigned long long)mod,
            handle, w, h);
    return 0;
}

int drmModeAddFB(int fd, uint32_t width, uint32_t height, uint8_t depth, uint8_t bpp, uint32_t pitch,
                 uint32_t bo_handle, uint32_t* buf_id) {
    (void)fd;
    return add_fb(width, height, depth == 24 && bpp == 32 ? DRM_FORMAT_XRGB8888 : DRM_FORMAT_RGB565, bo_handle, pitch,
                  DRM_FORMAT_MOD_LINEAR, buf_id);
}

int drmModeAddFB2(int fd, uint32_t width, uint32_t height, uint32_t pixel_format, const uint32_t bo_handles[4],
                  const uint32_t pitches[4], const uint32_t offsets[4], uint32_t* buf_id, uint32_t flags) {
    (void)fd;
    (void)offsets;
    (void)flags;
    return add_fb(width, height, pixel_format, bo_handles[0], pitches[0], DRM_FORMAT_MOD_LINEAR, buf_id);
}

int drmModeAddFB2WithModifiers(int fd, uint32_t width, uint32_t height, uint32_t pixel_format,
                               const uint32_t bo_handles[4], const uint32_t pitches[4], const uint32_t offsets[4],
                               const uint64_t modifier[4], uint32_t* buf_id, uint32_t flags) {
    int refused;
    (void)fd;
    (void)offsets;
    pthread_mutex_lock(&s_lock);
    refused = s_refuse_mods && (flags & DRM_MODE_FB_MODIFIERS) && modifier[0] != DRM_FORMAT_MOD_LINEAR;
    pthread_mutex_unlock(&s_lock);
    if (refused) return -EINVAL;
    return add_fb(width, height, pixel_format, bo_handles[0], pitches[0],
                  (flags & DRM_MODE_FB_MODIFIERS) ? modifier[0] : DRM_FORMAT_MOD_LINEAR, buf_id);
}

static int rm_fb(uint32_t id, const char* op, int off_planes) {
    int i;
    pthread_mutex_lock(&s_lock);
    if (id < FB_BASE || id >= FB_BASE + MAX_FBS || !s_fbs[id - FB_BASE].live) { /* nor one given up: ENOENT too */
        pthread_mutex_unlock(&s_lock);
        fk_violation("%s of framebuffer %u, which does not exist", op, id);
        return -ENOENT;
    }
    s_fbs[id - FB_BASE].live = 0;
    s_fbs[id - FB_BASE].closed = !off_planes;
    for (i = 0; i < s_nplanes && off_planes; i++) {
        if (s_planes[i].val[P_FB_ID] == id) { /* removing a shown framebuffer disables its plane */
            s_planes[i].val[P_FB_ID] = 0;
            s_planes[i].val[P_CRTC_ID] = 0;
        }
    }
    pthread_mutex_unlock(&s_lock);
    fk_logf("%s fb=%u", op, id);
    return 0;
}

int drmModeRmFB(int fd, uint32_t buffer_id) {
    (void)fd;
    return rm_fb(buffer_id, "rmfb", 1);
}

int drmModeCloseFB(int fd, uint32_t buffer_id) {
    int refused;
    (void)fd;
    pthread_mutex_lock(&s_lock);
    refused = s_refuse_closefb;
    pthread_mutex_unlock(&s_lock);
    if (refused) {
        fk_logf("no-closefb fb=%u", buffer_id);
        return -EINVAL;
    }
    return rm_fb(buffer_id, "closefb", 0); /* the planes keep what they show (drm_mode_closefb_ioctl) */
}

drmModeFB2Ptr drmModeGetFB2(int fd, uint32_t fb_id) {
    drmModeFB2Ptr f;
    fb_t* b;
    (void)fd;
    pthread_mutex_lock(&s_lock);
    if (!fb_live(fb_id)) {
        pthread_mutex_unlock(&s_lock);
        return NULL;
    }
    b = &s_fbs[fb_id - FB_BASE];
    f = (drmModeFB2Ptr)calloc(1, sizeof(*f));
    if (f) {
        f->fb_id = fb_id;
        f->width = b->w;
        f->height = b->h;
        f->pixel_format = b->format;
        f->modifier = b->mod;
        f->flags = b->mod != DRM_FORMAT_MOD_LINEAR ? DRM_MODE_FB_MODIFIERS : 0;
        f->handles[0] = new_handle(); /* GETFB2 gives the caller a handle of its own */
        f->pitches[0] = b->pitch;
    }
    pthread_mutex_unlock(&s_lock);
    fk_logf("getfb2 fb=%u", fb_id);
    return f;
}

void drmModeFreeFB2(drmModeFB2Ptr f) { free(f); }

/* ---- Commits ---------------------------------------------------------------------------------- */

typedef struct {
    uint32_t obj, prop;
    uint64_t value;
} item_t;

struct _drmModeAtomicReq {
    item_t* items;
    int count, cap;
};

drmModeAtomicReqPtr drmModeAtomicAlloc(void) { return (drmModeAtomicReqPtr)calloc(1, sizeof(struct _drmModeAtomicReq)); }

drmModeAtomicReqPtr drmModeAtomicDuplicate(const drmModeAtomicReqPtr req) {
    drmModeAtomicReqPtr d;
    if (req == NULL) return NULL;
    d = drmModeAtomicAlloc();
    if (d == NULL) return NULL;
    if (req->count > 0) {
        d->items = (item_t*)malloc(sizeof(item_t) * (size_t)req->count);
        if (d->items == NULL) {
            free(d);
            return NULL;
        }
        memcpy(d->items, req->items, sizeof(item_t) * (size_t)req->count);
        d->count = d->cap = req->count;
    }
    return d;
}

void drmModeAtomicFree(drmModeAtomicReqPtr req) {
    if (req == NULL) return;
    free(req->items);
    free(req);
}

/* augment's items appended to base's, in order (libdrm's drmModeAtomicMerge). */
int drmModeAtomicMerge(drmModeAtomicReqPtr base, const drmModeAtomicReqPtr augment) {
    int i;
    if (base == NULL) return -EINVAL;
    if (augment == NULL) return 0;
    for (i = 0; i < augment->count; i++) {
        if (base->count == base->cap) {
            const int cap = base->cap ? base->cap * 2 : 16;
            item_t* n = (item_t*)realloc(base->items, sizeof(item_t) * (size_t)cap);
            if (n == NULL) return -ENOMEM;
            base->items = n;
            base->cap = cap;
        }
        base->items[base->count++] = augment->items[i];
    }
    return 0;
}

int drmModeAtomicAddProperty(drmModeAtomicReqPtr req, uint32_t object_id, uint32_t property_id, uint64_t value) {
    if (req == NULL) return -EINVAL;
    if (req->count == req->cap) {
        const int cap = req->cap ? req->cap * 2 : 16;
        item_t* n = (item_t*)realloc(req->items, sizeof(item_t) * (size_t)cap);
        if (n == NULL) return -ENOMEM;
        req->items = n;
        req->cap = cap;
    }
    req->items[req->count].obj = object_id;
    req->items[req->count].prop = property_id;
    req->items[req->count].value = value;
    req->count++;
    return req->count;
}

static int item_cmp(const void* a, const void* b) {
    const item_t* x = (const item_t*)a;
    const item_t* y = (const item_t*)b;
    if (x->obj != y->obj) return x->obj < y->obj ? -1 : 1;
    if (x->prop != y->prop) return x->prop < y->prop ? -1 : 1;
    return 0;
}

static const char* prop_name(uint32_t id) {
    static const char* const kCrtcNames[6] = {"CTM", "GAMMA_LUT", "GAMMA_LUT_SIZE", "MODE_ID", "ACTIVE", "OUT_FENCE_PTR"};
    if (id >= FK_PROP_CTM && id <= FK_PROP_OUT_FENCE_PTR) return kCrtcNames[id - FK_PROP_CTM];
    if (id == FK_PROP_IN_FENCE_FD) return "IN_FENCE_FD";
    if (id >= P_ZPOS_BASE && id < P_ZPOS_BASE + MAX_PLANES) return "zpos";
    if (id >= P_ROTATION_BASE && id < P_ROTATION_BASE + MAX_PLANES) return "rotation";
    if (id >= 1 && id < P_ZPOS) return kNames[id];
    return "?";
}

static int prop_slot(uint32_t id) {
    if (id >= P_ZPOS_BASE && id < P_ZPOS_BASE + MAX_PLANES) return P_ZPOS;
    if (id >= P_ROTATION_BASE && id < P_ROTATION_BASE + MAX_PLANES) return P_ROTATION;
    if (id >= 1 && id <= P_CRTC_H) return (int)id;
    if (id == P_ALPHA || id == P_BLEND) return (int)id;
    return -1;
}

/* With s_lock held: whether plane p takes property id = v, as the kernel checks a commit's items: the
 * plane has the property, and the value is in its range. */
static int plane_item_ok(const plane_t* p, uint32_t id, uint64_t v) {
    const int slot = prop_slot(id);
    switch (slot) {
        case P_FB_ID: return v == 0 ? !p->refuse_off : fb_live((uint32_t)v) && !p->refuse;
        case P_CRTC_ID: {
            const int ci = crtc_index((uint32_t)v);
            return v == 0 || (ci >= 0 && (p->d.possible_crtcs & (1u << ci)) != 0);
        }
        case P_ZPOS:
            if (p->d.zpos == 0 || id != P_ZPOS_BASE + (uint32_t)(p - s_planes)) return 0;
            if (p->d.zpos == 2) return v == p->d.zpos_value; /* immutable */
            return v >= p->d.zpos_min && v <= p->d.zpos_max;
        case P_ALPHA: return p->d.alpha && v <= 0xffff;
        case P_BLEND: return p->d.blend && v <= 2;
        case P_ROTATION: /* a bitmask of what the plane has, with one angle in it */
            if (p->d.rotations == 0 || id != P_ROTATION_BASE + (uint32_t)(p - s_planes)) return 0;
            return (v & DRM_MODE_ROTATE_MASK) != 0 && (v & ~(uint64_t)p->d.rotations) == 0;
        default: return slot > 0 || (id == FK_PROP_IN_FENCE_FD && s_in_fence); /* the rectangle; nothing else */
    }
}

/* With s_lock held: a strict plane's state after a commit (fake.h), as a driver's atomic_check takes it. */
static int strict_ok(const fk_plane* d, const uint64_t v[P_COUNT]) {
    const uint32_t rot = (uint32_t)v[P_ROTATION] & 0xfu;
    const int quarter = rot == DRM_MODE_ROTATE_90 || rot == DRM_MODE_ROTATE_270;
    const fb_t* fb;
    uint64_t sw, sh;
    if ((v[P_FB_ID] == 0) != (v[P_CRTC_ID] == 0)) return 0;
    if (d->rotations != 0 && (v[P_ROTATION] & ~(uint64_t)d->rotations) != 0) return 0;
    if (v[P_FB_ID] == 0) return 1;
    if (!fb_live((uint32_t)v[P_FB_ID])) return 0;
    fb = &s_fbs[v[P_FB_ID] - FB_BASE];
    if (fb->mod == DRM_FORMAT_MOD_LINEAR
            ? !(fb->format == DRM_FORMAT_XRGB8888 ? d->xrgb_linear : d->argb_linear)
            : !(fb->mod == FK_AFBC_MOD && fb->format == DRM_FORMAT_ARGB8888 && d->argb_afbc))
        return 0;
    sw = v[P_SRC_W] >> 16;
    sh = v[P_SRC_H] >> 16;
    if (sw == 0 || sh == 0 || (v[P_SRC_X] >> 16) + sw > fb->w || (v[P_SRC_Y] >> 16) + sh > fb->h) return 0;
    if (quarter && d->pitch64_rotated && fb->w % 64 != 0) return 0;
    if (!d->can_scale && (v[P_CRTC_W] != (quarter ? sh : sw) || v[P_CRTC_H] != (quarter ? sw : sh))) return 0;
    return v[P_CRTC_W] != 0 && v[P_CRTC_H] != 0;
}

int drmModeAtomicCommit(int fd, const drmModeAtomicReqPtr req, uint32_t flags, void* user_data) {
    item_t* items;
    int n = 0, i, j, bad = 0;
    char text[2048];
    size_t len = 0;
    const int test = (flags & DRM_MODE_ATOMIC_TEST_ONLY) != 0;
    if (revoked(fd, "commit")) return -ENOENT;
    if (req == NULL) return -EINVAL;
    items = (item_t*)malloc(sizeof(item_t) * (size_t)(req->count ? req->count : 1));
    if (items == NULL) return -ENOMEM;
    /* Sorted by object and property, the last value of a pair kept (as libdrm does). */
    for (i = 0; i < req->count; i++) {
        for (j = 0; j < n; j++) {
            if (items[j].obj == req->items[i].obj && items[j].prop == req->items[i].prop) {
                items[j].value = req->items[i].value;
                break;
            }
        }
        if (j == n) items[n++] = req->items[i];
    }
    qsort(items, (size_t)n, sizeof(item_t), item_cmp);
    text[0] = '\0';
    for (i = 0; i < n && len + 64 < sizeof(text); i++)
        len += (size_t)snprintf(text + len, sizeof(text) - len, " %u.%s=%llu", items[i].obj, prop_name(items[i].prop),
                                (unsigned long long)items[i].value);
    pthread_mutex_lock(&s_lock); /* the line and the state it says change together */
    fk_logf("%s flags=0x%x ud=%p%s", test ? "test" : "atomic", flags, user_data, text);
    if (!cap_atomic(fd)) bad = 1;
    if (test && (flags & DRM_MODE_PAGE_FLIP_EVENT)) bad = 1; /* the kernel refuses an event with TEST_ONLY */
    for (i = 0; i < n && !bad; i++) {
        const plane_t* p = plane_by_id(items[i].obj);
        const crtc_t* c = crtc_by_id(items[i].obj);
        if (c != NULL) { /* a CRTC's property: colour, mode, active */
            if (!crtc_item_ok(c, items[i].prop, items[i].value, flags)) bad = 1;
        } else if (conn_by_id(items[i].obj) != NULL) {
            if (items[i].prop != FK_PROP_CRTC_ID) bad = 1;
        } else if (p == NULL || !plane_item_ok(p, items[i].prop, items[i].value)) {
            bad = 1;
        }
    }
    for (j = 0; j < s_nplanes && !bad; j++) {
        uint64_t v[P_COUNT];
        int touched = 0;
        if (!s_planes[j].d.strict) continue;
        memcpy(v, s_planes[j].val, sizeof(v));
        for (i = 0; i < n; i++) {
            const int slot = items[i].obj == s_planes[j].d.id ? prop_slot(items[i].prop) : -1;
            if (slot <= 0) continue;
            v[slot] = items[i].value;
            touched = 1;
        }
        if (touched && !strict_ok(&s_planes[j].d, v)) bad = 1;
    }
    if (!bad && !test) {
        /* The CRTC the commit touches: one of its own items, else a plane's. */
        uint32_t crtc = 0;
        crtc_t* c0;
        for (i = 0; i < n && crtc == 0; i++)
            if (crtc_by_id(items[i].obj) != NULL) crtc = items[i].obj;
        for (i = 0; i < n && crtc == 0; i++) {
            plane_t* p = plane_by_id(items[i].obj);
            if (p != NULL && prop_slot(items[i].prop) == P_CRTC_ID) crtc = (uint32_t)items[i].value;
            else if (p != NULL) crtc = (uint32_t)p->val[P_CRTC_ID];
        }
        c0 = crtc_by_id(crtc);
        if (latch(c0, crtc_index(crtc), (flags & DRM_MODE_ATOMIC_NONBLOCK) != 0) != 0) {
            pthread_mutex_unlock(&s_lock);
            free(items);
            fk_logf("busy crtc=%u", crtc);
            return -EBUSY;
        }
        for (i = 0; i < n; i++) {
            plane_t* p = plane_by_id(items[i].obj);
            const int slot = prop_slot(items[i].prop);
            crtc_t* c = crtc_by_id(items[i].obj);
            if (c != NULL) crtc_item_apply(c, items[i].prop, items[i].value);
            else if (p != NULL && slot > 0) p->val[slot] = items[i].value;
        }
        if ((flags & DRM_MODE_PAGE_FLIP_EVENT) && c0 != NULL) {
            const int ci = crtc_index(crtc);
            const int64_t due = next_vbl(ci, now_ns());
            queue_event(0, due, (unsigned)vbl_at(ci, due), crtc, user_data);
        }
    }
    pthread_mutex_unlock(&s_lock);
    free(items);
    if (bad) {
        fk_logf("refused");
        return -EINVAL;
    }
    return 0;
}

int drmModePageFlip(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void* user_data) {
    plane_t* p;
    crtc_t* c;
    int ok, busy = 0;
    if (revoked(fd, "flip") || unleased(fd, crtc_id, 0, "flip")) return -ENOENT;
    pthread_mutex_lock(&s_lock);
    fk_logf("flip crtc=%u fb=%u flags=0x%x ud=%p", crtc_id, fb_id, flags, user_data);
    p = primary_of(crtc_id);
    c = crtc_by_id(crtc_id);
    ok = p != NULL && fb_live(fb_id);
    if (ok && c != NULL && c->flip_busy > 0) { /* the CRTC's last flip has not completed */
        c->flip_busy--;
        busy = 1;
    } else if (ok && latch(c, crtc_index(crtc_id), 1) != 0) { /* fk_strict_flips */
        busy = 1;
    } else if (ok) {
        p->val[P_FB_ID] = fb_id;
        if (flags & DRM_MODE_PAGE_FLIP_EVENT) {
            const int ci = crtc_index(crtc_id);
            const int64_t due = next_vbl(ci, now_ns());
            queue_event(0, due, (unsigned)vbl_at(ci, due), crtc_id, user_data);
        }
    }
    pthread_mutex_unlock(&s_lock);
    if (busy) {
        fk_logf("busy crtc=%u", crtc_id);
        return -EBUSY;
    }
    return ok ? 0 : -EINVAL;
}

int drmModeSetCrtc(int fd, uint32_t crtc_id, uint32_t buffer_id, uint32_t x, uint32_t y, uint32_t* connectors,
                   int count, drmModeModeInfoPtr mode) {
    plane_t* p;
    crtc_t* c;
    int ok;
    if (revoked(fd, "setcrtc") || unleased(fd, crtc_id, connectors != NULL && count > 0 ? connectors[0] : 0, "setcrtc"))
        return -ENOENT;
    pthread_mutex_lock(&s_lock);
    if (y)
        fk_logf("setcrtc crtc=%u fb=%u %ux%u @%u y=%u", crtc_id, buffer_id, mode ? mode->hdisplay : 0,
                mode ? mode->vdisplay : 0, mode ? mode->vrefresh : 0, y);
    else
        fk_logf("setcrtc crtc=%u fb=%u %ux%u @%u", crtc_id, buffer_id, mode ? mode->hdisplay : 0,
                mode ? mode->vdisplay : 0, mode ? mode->vrefresh : 0);
    c = crtc_by_id(crtc_id);
    p = primary_of(crtc_id);
    ok = c != NULL && p != NULL && (buffer_id == 0 || fb_live(buffer_id));
    if (mode && s_refuse_hz != 0 && mode->vrefresh == s_refuse_hz) ok = 0;
    /* The kernel refuses a viewport that runs off the buffer (drm_crtc_check_viewport). */
    if (ok && s_check_viewport && buffer_id && mode) {
        const fb_t* f = &s_fbs[buffer_id - FB_BASE];
        if ((uint64_t)x + mode->hdisplay > f->w || (uint64_t)y + mode->vdisplay > f->h) ok = 0;
    }
    if (ok) {
        if (mode) {
            c->w = mode->hdisplay;
            c->h = mode->vdisplay;
            if (mode->vrefresh) {
                c->vrefresh = mode->vrefresh;
                c->mhz = mode->vrefresh * 1000u;
            }
        }
        p->val[P_FB_ID] = buffer_id;
        p->val[P_CRTC_ID] = buffer_id ? crtc_id : 0;
    }
    pthread_mutex_unlock(&s_lock);
    return ok ? 0 : -EINVAL;
}

int drmModeSetPlane(int fd, uint32_t plane_id, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, int32_t crtc_x,
                    int32_t crtc_y, uint32_t crtc_w, uint32_t crtc_h, uint32_t src_x, uint32_t src_y, uint32_t src_w,
                    uint32_t src_h) {
    plane_t* p;
    int ok;
    (void)flags;
    if (revoked(fd, "setplane")) return -ENOENT;
    pthread_mutex_lock(&s_lock);
    fk_logf("setplane plane=%u crtc=%u fb=%u %ux%u src=%ux%u", plane_id, crtc_id, fb_id, crtc_w, crtc_h, src_w >> 16,
            src_h >> 16);
    p = plane_by_id(plane_id);
    /* Without the universal-planes cap a cursor or primary plane cannot be named (2A.4 b). */
    ok = p != NULL && (p->d.type == 0 || cap_universal(fd)) && (fb_id == 0 || fb_live(fb_id)) &&
         !(fb_id ? p->refuse : p->refuse_off);
    if (ok) {
        p->val[P_FB_ID] = fb_id;
        p->val[P_CRTC_ID] = fb_id ? crtc_id : 0;
        p->val[P_SRC_X] = src_x;
        p->val[P_SRC_Y] = src_y;
        p->val[P_SRC_W] = src_w;
        p->val[P_SRC_H] = src_h;
        p->val[P_CRTC_X] = (uint64_t)(int64_t)crtc_x;
        p->val[P_CRTC_Y] = (uint64_t)(int64_t)crtc_y;
        p->val[P_CRTC_W] = crtc_w;
        p->val[P_CRTC_H] = crtc_h;
    }
    pthread_mutex_unlock(&s_lock);
    return ok ? 0 : -EINVAL;
}
