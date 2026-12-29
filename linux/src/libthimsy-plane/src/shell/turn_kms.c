/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The turn the hook owns (docs/linux/DECISIONS.md CU-TURN-1; docs/linux/overlay.md 3.3): a program on a
 * panel mounted sideways, whose picture nothing in the program turns (a Vulkan window of Thimsy's SDL,
 * RetroArch), registers its DRM descriptor with thimsy_plane_turn_fd. It is then shown a landscape panel
 * and its commits are rewritten here, before the menu, the shader and Black Frame Insertion see them:
 *
 *   plane  where a plane of the panel's CRTC takes the program's buffer turned, that plane shows it with
 *          its rotation property (the program's own plane, or another one with the program's off). No GPU
 *          work, no copy, no added frame;
 *   copy   else the turned copy (shade_pass.c's tp_turn_frame_locked), one GPU pass, on the program's
 *          plane;
 *   never sideways: when neither works, the commit fails with EINVAL and the reason is logged.
 *
 * Which one is asked of the kernel with test commits, once per kind of buffer and again at each mode set.
 * On a panel that is not turned a registered program's requests go on as they are; on another screen than its
 * own (Keep Running, retarget.c) its frames go by the copy alone, as every game's do. The pure rules (which
 * planes, which modifiers, the rectangles) are core/turn_plane.c's. */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <drm_fourcc.h>

#include "core/turn_plane.h"
#include "shell/hook.h"
#include "thimsy/plane.h"

#define REGS 8
#define FORMATS 64

/* ---- Who turns what: the registered descriptors ------------------------------------------------ */

typedef struct {
    int used, fd, how;
    dev_t dev;
    ino_t ino;
    int modes_seen; /* a mode was read through the hook on this file */
} turn_reg;

static turn_reg s_regs[REGS]; /* tp_g.lock */
static int s_any;             /* atomic: how many are used, the interposers' one check */

int tp_turn_any(void) { return __atomic_load_n(&s_any, __ATOMIC_ACQUIRE) != 0; }

/* The file behind fd. Zeros when it cannot be read: two unreadable ones compare equal, and the number
 * decides alone. */
static void file_of(int fd, dev_t* dev, ino_t* ino) {
    struct stat st;
    *dev = 0;
    *ino = 0;
    if (fstat(fd, &st) == 0) {
        *dev = st.st_dev;
        *ino = st.st_ino;
    }
}

static turn_reg* reg_of(int fd) {
    int i;
    for (i = 0; i < REGS; i++)
        if (s_regs[i].used && s_regs[i].fd == fd) return &s_regs[i];
    return NULL;
}

static void reg_drop(turn_reg* r) {
    memset(r, 0, sizeof(*r));
    __atomic_sub_fetch(&s_any, 1, __ATOMIC_ACQ_REL);
}

/* The registration of fd, checked against the file it is now (queries and mode sets, never a flip): a
 * number closed without THIMSY_TURN_OFF and given to another file is not that program's card any more. */
static turn_reg* reg_checked(int fd) {
    turn_reg* r = reg_of(fd);
    dev_t dev;
    ino_t ino;
    if (r == NULL) return NULL;
    file_of(fd, &dev, &ino);
    if (dev == r->dev && ino == r->ino) return r;
    tp_log("turn: descriptor %d is another file now: its registration is dropped", fd);
    reg_drop(r);
    return NULL;
}

void tp_turn_moved_locked(const struct stat* old, int lease) {
    int i;
    for (i = 0; i < REGS; i++) {
        turn_reg* r = &s_regs[i];
        struct stat now;
        if (!r->used || r->dev != old->st_dev || r->ino != old->st_ino) continue;
        if (fstat(r->fd, &now) == 0 && now.st_dev == old->st_dev && now.st_ino == old->st_ino) {
            /* Another number of the old lease (SDL's beside its Vulkan driver's), or this one, where both
             * leases are opens of the same device node: the same to do. */
            const int flags = fcntl(r->fd, F_GETFD);
            if (dup3(lease, r->fd, (flags >= 0 && (flags & FD_CLOEXEC)) ? O_CLOEXEC : 0) < 0) {
                tp_log("turn: descriptor %d stays on the old lease: %s", r->fd, strerror(errno));
                continue;
            }
        }
        file_of(r->fd, &r->dev, &r->ino);
    }
}

static int owned(const turn_reg* r) {
    return r != NULL && (r->how == THIMSY_TURN_ON || r->how == THIMSY_TURN_PLANE_ONLY);
}

/* ---- The state of the one descriptor whose frames are turned ------------------------------------ */

typedef struct {
    tp_tp_plane t; /* its formats and in_formats point at the two below */
    tp_plane_props p;
    uint32_t in_fence, in_formats_id;
    uint32_t formats[FORMATS];
    uint32_t fb_id;
    drmModePropertyBlobPtr blob;
    uint64_t zpos_min;
    int zpos_set; /* zpos can be set */
} plane_info;

/* What the program shows, in its own view: the plane it names, its framebuffer, its CRTC and the eight
 * values of its rectangle. The kernel never holds these, so what a request leaves out is found here. */
typedef struct {
    uint32_t plane, crtc, fb;
    uint64_t rect[8];
    unsigned mask;
} prog_state;

typedef enum { PATH_NONE = 0, PATH_PLANE, PATH_COPY } turn_path;

static struct {
    int fd; /* -1: nothing known */
    plane_info planes[TP_TP_PLANES];
    int n;
    int crtc_index;
    uint32_t mode_w, mode_h; /* the panel's real mode */
    uint32_t seen_w;         /* the width of the mode the program was last shown */
    prog_state prog;
    uint32_t turned_plane;   /* the plane that holds a rotation of the hook's, 0 for none */
    int copying;             /* the last frame shown was a turned copy */
    int shows;               /* a frame of the program's went through here */
    /* The last answer, for one kind of buffer. */
    int decided;
    turn_path path;
    uint32_t choice;
    uint32_t d_format, d_w, d_h, d_pitch;
    uint64_t d_modifier;
    int d_total;
    int no_plane;            /* a plane was refused in a real commit: the copy until the next mode set */
    int logged_path;
    uint32_t foreign_fb;     /* what was on the CRTC before the program's first frame: Nano's */
    /* The last legacy mode set, for Keep Running's re-target. */
    uint32_t mode_blob;
    int menu_moves;          /* the menu was taken off its plane for this commit */
} T = {.fd = -1};

static int s_deg;       /* the launch's turn, clockwise */
static int s_deg_read;
static int s_delta;     /* the live turn on top of it, clockwise; kept across windows */
static tp_tp_path s_env;

static int launch_deg(void) {
    if (!s_deg_read) {
        s_deg = tp_panel_rotation(getenv("THIMSY_PANEL_ROTATION"));
        s_env = tp_tp_path_from(getenv("THIMSY_TURN_PATH"));
        s_deg_read = 1;
    }
    return s_deg;
}

static int total_deg(void) { return (launch_deg() + s_delta) % 360; }

/* Something to turn, or a turn of the hook's still on screen. */
static int busy(void) { return launch_deg() != 0 || s_delta != 0 || T.turned_plane != 0 || T.copying; }

static void forget_planes(void) {
    int i;
    for (i = 0; i < T.n; i++)
        if (T.planes[i].blob != NULL) drmModeFreePropertyBlob(T.planes[i].blob);
    memset(T.planes, 0, sizeof(T.planes));
    T.n = 0;
}

void tp_turn_forget_locked(void) {
    if (T.mode_blob != 0 && T.fd >= 0) drmModeDestroyPropertyBlob(T.fd, T.mode_blob);
    forget_planes();
    memset(&T, 0, sizeof(T));
    T.fd = -1;
    T.crtc_index = -1;
}

static plane_info* plane_of(uint32_t id) {
    int i;
    for (i = 0; id != 0 && i < T.n; i++)
        if (T.planes[i].t.id == id) return &T.planes[i];
    return NULL;
}

static void read_plane_props(int fd, plane_info* pi) {
    static const struct {
        const char* name;
        size_t at;
    } kIds[] = {
        {"FB_ID", offsetof(plane_info, p.fb_id)},     {"CRTC_ID", offsetof(plane_info, p.crtc_id)},
        {"SRC_X", offsetof(plane_info, p.src_x)},     {"SRC_Y", offsetof(plane_info, p.src_y)},
        {"SRC_W", offsetof(plane_info, p.src_w)},     {"SRC_H", offsetof(plane_info, p.src_h)},
        {"CRTC_X", offsetof(plane_info, p.crtc_x)},   {"CRTC_Y", offsetof(plane_info, p.crtc_y)},
        {"CRTC_W", offsetof(plane_info, p.crtc_w)},   {"CRTC_H", offsetof(plane_info, p.crtc_h)},
        {"zpos", offsetof(plane_info, p.zpos)},       {"rotation", offsetof(plane_info, p.rotation)},
        {"IN_FENCE_FD", offsetof(plane_info, in_fence)}, {"IN_FORMATS", offsetof(plane_info, in_formats_id)},
    };
    drmModeObjectPropertiesPtr props = drmModeObjectGetProperties(fd, pi->t.id, DRM_MODE_OBJECT_PLANE);
    uint32_t i;
    size_t k;
    int e;
    if (props == NULL) return;
    for (i = 0; i < props->count_props; i++) {
        drmModePropertyPtr p = drmModeGetProperty(fd, props->props[i]);
        const uint64_t value = props->prop_values[i];
        if (p == NULL) continue;
        for (k = 0; k < sizeof(kIds) / sizeof(kIds[0]); k++)
            if (strcmp(p->name, kIds[k].name) == 0) memcpy((char*)pi + kIds[k].at, &p->prop_id, sizeof(uint32_t));
        if (strcmp(p->name, "type") == 0) {
            pi->t.type = (int)value;
        } else if (strcmp(p->name, "rotation") == 0) {
            /* A bitmask property's enums name bit numbers. */
            for (e = 0; e < p->count_enums; e++)
                if (p->enums[e].value < 32) pi->t.rotations |= 1u << p->enums[e].value;
        } else if (strcmp(p->name, "zpos") == 0) {
            pi->t.zpos = value;
            pi->zpos_set = (p->flags & DRM_MODE_PROP_IMMUTABLE) == 0 && (p->flags & DRM_MODE_PROP_RANGE) != 0 &&
                           p->count_values >= 2;
            pi->zpos_min = pi->zpos_set ? p->values[0] : value;
        } else if (strcmp(p->name, "IN_FORMATS") == 0 && value != 0) {
            pi->in_formats_id = (uint32_t)value; /* the blob's id, by which the program asks for it */
            pi->blob = tp_real.drmModeGetPropertyBlob(fd, (uint32_t)value);
        }
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    if (pi->blob != NULL) {
        pi->t.in_formats = pi->blob->data;
        pi->t.in_formats_len = pi->blob->length;
    }
}

/* Every plane fd lists, with what it can do. The caps are set (register_locked). */
static void read_planes(int fd) {
    drmModePlaneResPtr res = drmModeGetPlaneResources(fd);
    uint32_t i, f;
    forget_planes();
    if (res == NULL) return;
    for (i = 0; i < res->count_planes && T.n < TP_TP_PLANES; i++) {
        drmModePlanePtr pl = drmModeGetPlane(fd, res->planes[i]);
        plane_info* pi = &T.planes[T.n];
        if (pl == NULL) continue;
        pi->t.id = pl->plane_id;
        pi->t.possible_crtcs = pl->possible_crtcs;
        pi->t.crtc_id = pl->crtc_id;
        pi->fb_id = pl->fb_id;
        for (f = 0; f < pl->count_formats && f < FORMATS; f++) pi->formats[f] = pl->formats[f];
        pi->t.formats = pi->formats;
        pi->t.format_count = (int)f;
        drmModeFreePlane(pl);
        read_plane_props(fd, pi);
        T.n++;
    }
    drmModeFreePlaneResources(res);
}

/* Where each plane is now: another program's lease, or the menu, may have taken one since. */
static void refresh_planes(int fd) {
    int i;
    for (i = 0; i < T.n; i++) {
        drmModePlanePtr pl = drmModeGetPlane(fd, T.planes[i].t.id);
        if (pl == NULL) {
            T.planes[i].t.possible_crtcs = 0; /* no longer this lease's */
            continue;
        }
        T.planes[i].t.possible_crtcs = pl->possible_crtcs;
        T.planes[i].t.crtc_id = pl->crtc_id;
        T.planes[i].fb_id = pl->fb_id;
        drmModeFreePlane(pl);
    }
}

static int crtc_index_of(int fd, uint32_t crtc_id) {
    drmModeResPtr res = tp_real.drmModeGetResources(fd);
    int i, at = -1;
    if (res == NULL) return -1;
    for (i = 0; i < res->count_crtcs; i++)
        if (res->crtcs[i] == crtc_id) at = i;
    drmModeFreeResources(res);
    return at;
}

/* The state for fd: kept when only the number differs (SDL hands Mesa one descriptor of the card and
 * keeps another), else read again. */
static void bind_fd(int fd) {
    if (T.fd == fd && T.n > 0) return;
    if (T.fd >= 0 && T.fd != fd && T.n > 0) {
        const turn_reg* a = reg_of(T.fd);
        const turn_reg* b = reg_of(fd);
        if (a != NULL && b != NULL && a->dev == b->dev && a->ino == b->ino) {
            T.fd = fd;
            return;
        }
        T.mode_blob = 0; /* the other file's: gone with it */
        tp_turn_forget_locked();
    }
    T.fd = fd;
    read_planes(fd);
}

/* 1 when some plane but a cursor offers the turn cw and lists a 32-bit colour format it can turn. */
static int some_plane_turns(int cw) {
    static const uint32_t kFormats[] = {DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888, DRM_FORMAT_XBGR8888,
                                        DRM_FORMAT_ABGR8888};
    int i;
    size_t f;
    if (s_env == TP_TP_PATH_COPY) return 0;
    for (i = 0; i < T.n; i++) {
        const tp_tp_plane* p = &T.planes[i].t;
        uint64_t mod;
        if (p->type == DRM_PLANE_TYPE_CURSOR || tp_tp_rotation(cw, p->rotations) == 0) continue;
        if (s_env == TP_TP_PATH_OVERLAY && p->type == DRM_PLANE_TYPE_PRIMARY) continue;
        for (f = 0; f < sizeof(kFormats) / sizeof(kFormats[0]); f++)
            if (tp_tp_modifiers(p, kFormats[f], cw, 64, &mod, 1) > 0) return 1;
    }
    return 0;
}

/* ---- The registration's API (include/thimsy/plane.h) -------------------------------------------- */

/* The rotating plane off, its rotation back, and the program's plane as it is: the end of a window, or
 * Nano's own picture about to be put back. Blocking, with no event. */
void tp_turn_release_locked(void) {
    drmModeAtomicReqPtr req;
    plane_info* pi = plane_of(T.turned_plane);
    int r = -1;
    T.turned_plane = 0;
    if (pi == NULL || T.fd < 0) return;
    req = drmModeAtomicAlloc();
    if (req == NULL) return;
    if (tp_real.drmModeAtomicAddProperty(req, pi->t.id, pi->p.fb_id, 0) >= 0 &&
        tp_real.drmModeAtomicAddProperty(req, pi->t.id, pi->p.crtc_id, 0) >= 0 &&
        tp_real.drmModeAtomicAddProperty(req, pi->t.id, pi->p.rotation, TP_TP_ROTATE_0) >= 0)
        r = tp_real.drmModeAtomicCommit(T.fd, req, 0, NULL);
    tp_real.drmModeAtomicFree(req);
    if (tp_g.show_plane == pi->t.id) {
        tp_g.show_plane = tp_g.show_fb_prop = tp_g.show_crtc_prop = 0;
        tp_g.plane_rotation = 0;
    }
    if (r != 0) tp_log("turn: plane %u could not be given back (%d)", (unsigned)pi->t.id, r);
}

TP_EXPORT int thimsy_plane_turn_fd(int fd, int how) {
    turn_reg* r;
    int i, ok;
    if (how == THIMSY_TURN_OFF && !tp_turn_any()) return 0; /* nothing registered: the hook need not start */
    tp_real_resolve();
    if (tp_g.forked || fd < 0 || !thimsy_plane_ready() || tp_real.drmModeGetPropertyBlob == NULL ||
        tp_real.drmSetClientCap == NULL)
        return -1;
    tp_hook_start();
    pthread_mutex_lock(&tp_g.lock);
    r = how == THIMSY_TURN_OFF ? reg_of(fd) : reg_checked(fd);
    if (how == THIMSY_TURN_OFF) {
        const int was = owned(r);
        const dev_t dev = was ? r->dev : 0; /* not fd's file now: the driver may have closed it */
        const ino_t ino = was ? r->ino : 0;
        if (r != NULL) reg_drop(r);
        if (was) {
            int left = 0, same = -1;
            for (i = 0; i < REGS; i++) {
                if (!owned(&s_regs[i])) continue;
                left++;
                if (T.fd == fd && s_regs[i].dev == dev && s_regs[i].ino == ino) same = s_regs[i].fd;
            }
            if (same >= 0) {
                T.fd = same; /* another number of the card goes on: its picture stays */
            } else if (T.fd == fd || left == 0) {
                tp_turn_release_locked();
                tp_turn_forget_locked();
                tp_turn_select_locked(-1);
            }
            if (left == 0) tp_shade_own_end_locked();
        }
        pthread_mutex_unlock(&tp_g.lock);
        return 0;
    }
    if (r != NULL && r->how == how) {
        /* Asked again: whether the program's modes come through the hook (SDL asks this once Mesa has
         * read the connector, before it opens a window). */
        ok = !owned(r) ? 0 : (r->modes_seen ? 1 : -1);
        pthread_mutex_unlock(&tp_g.lock);
        return ok;
    }
    if (r == NULL) {
        for (i = 0; i < REGS && s_regs[i].used; i++) {
        }
        if (i == REGS) {
            pthread_mutex_unlock(&tp_g.lock);
            return how == THIMSY_TURN_SELF ? 0 : -1;
        }
        r = &s_regs[i];
        r->used = 1;
        r->fd = fd;
        file_of(fd, &r->dev, &r->ino);
        __atomic_add_fetch(&s_any, 1, __ATOMIC_ACQ_REL);
    }
    r->how = how;
    if (how != THIMSY_TURN_ON && how != THIMSY_TURN_PLANE_ONLY) {
        r->how = THIMSY_TURN_SELF;
        if (tp_g.live_delta_rotation) /* it reads the live orientation itself (thimsy_plane_rotation) */
            tp_g.live_delta_rotation = tp_g.live_turn_delta = 0;
        pthread_mutex_unlock(&tp_g.lock);
        return 0;
    }
    if (launch_deg() == 0) {
        /* Nothing to turn, and the program's requests go on as they are: the registration is there for a
         * live orientation, which reads the planes then, and for a global shader, a screenshot or Black Frame
         * Insertion, which make the hook's own GL when they first need it. */
        if (how == THIMSY_TURN_ON) tp_shade_own_allow_locked();
        pthread_mutex_unlock(&tp_g.lock);
        return 1;
    }
    /* The caps the hook's own reads and commits need. A program refused them could not be turned. */
    ok = tp_real_set_client_cap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) == 0 &&
         tp_real_set_client_cap(fd, DRM_CLIENT_CAP_ATOMIC, 1) == 0;
    if (ok) {
        bind_fd(fd);
        if (!some_plane_turns(launch_deg())) {
            ok = how == THIMSY_TURN_ON && s_env != TP_TP_PATH_PLANE && tp_shade_own_begin_locked(fd);
            tp_log("turn: no plane turns %d degrees%s", launch_deg(),
                   ok ? ": each frame is copied turned" : "; the program is not turned by the hook");
        } else if (how == THIMSY_TURN_ON) {
            tp_shade_own_allow_locked(); /* made when a buffer first needs the copy, or a shader */
        }
    } else {
        tp_log("turn: the atomic cap was refused on descriptor %d", fd);
    }
    if (!ok) {
        tp_real_set_client_cap(fd, DRM_CLIENT_CAP_ATOMIC, 0);
        tp_real_set_client_cap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 0);
        reg_drop(r);
        if (T.fd == fd) tp_turn_forget_locked();
    }
    pthread_mutex_unlock(&tp_g.lock);
    return ok;
}

TP_EXPORT int thimsy_plane_turn_modifiers(int fd, unsigned format, unsigned long long* out, int max) {
    int n = 0, i, k, m, got;
    uint64_t mods[64];
    if (tp_g.forked || out == NULL || max <= 0) return 0;
    pthread_mutex_lock(&tp_g.lock);
    if (owned(reg_of(fd)) && launch_deg() != 0) {
        bind_fd(fd);
        for (i = 0; i < T.n; i++) {
            const tp_tp_plane* p = &T.planes[i].t;
            if (p->type == DRM_PLANE_TYPE_CURSOR || tp_tp_rotation(launch_deg(), p->rotations) == 0) continue;
            got = tp_tp_modifiers(p, format, launch_deg(), T.seen_w ? T.seen_w : 64, mods, 64);
            for (k = 0; k < got && n < max; k++) {
                for (m = 0; m < n && out[m] != mods[k]; m++) {
                }
                if (m == n) out[n++] = mods[k];
            }
        }
    }
    pthread_mutex_unlock(&tp_g.lock);
    return n;
}

/* The live orientation (parity item 20): the frame on screen stays, the next one carries the new turn. */
static void set_total(int total) {
    s_delta = (total - launch_deg() + 360) % 360;
    T.decided = 0;
    tp_g.turn_frames = 0; /* log the copy's new angle once */
}

int tp_turn_live_locked(int session_degrees, int is_delta) {
    int i, any = 0;
    for (i = 0; i < REGS; i++) any |= owned(&s_regs[i]);
    if (!any) return 0;
    set_total(is_delta ? (launch_deg() + tp_turn_clockwise(session_degrees)) % 360 : tp_turn_clockwise(session_degrees));
    if (s_delta != 0) tp_shade_own_allow_locked();
    tp_log("turn: %d degrees clockwise from the next frame (launch %d)", total_deg(), launch_deg());
    return 1;
}

TP_EXPORT void thimsy_plane_set_rotation(int session_degrees) {
    if (tp_g.forked) return;
    tp_hook_start();
    pthread_mutex_lock(&tp_g.lock);
    if (tp_turn_live_locked(session_degrees, 0)) __atomic_store_n(&tp_g.live_rotation, session_degrees, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&tp_g.lock);
}

/* ---- What the program is shown ------------------------------------------------------------------- */

int tp_turn_view_locked(int fd, int env_deg, int env_auto) {
    turn_reg* r = reg_checked(fd);
    int i;
    if (r == NULL) return env_deg;
    if (!owned(r)) return env_auto ? 0 : env_deg;
    for (i = 0; i < REGS; i++)
        if (owned(&s_regs[i]) && s_regs[i].dev == r->dev && s_regs[i].ino == r->ino) s_regs[i].modes_seen = 1;
    return launch_deg();
}

void tp_turn_note_width_locked(int fd, uint32_t w) {
    if (owned(reg_of(fd)) && w != 0) T.seen_w = w;
}

int tp_turn_owns_locked(int fd) { return !tp_g.moved.on && owned(reg_of(fd)) && busy(); }
int tp_turn_registered_locked(int fd) { return owned(reg_of(fd)); }

/* The program's own framebuffer for drmModeGetCrtc's answer: the CRTC holds a copy, or nothing (the frame
 * is on another plane), and a program that looks for its buffer there must find it (SDL's check that its
 * swapchain is still on screen). */
void tp_turn_view_crtc_locked(int fd, drmModeCrtcPtr c) {
    if (!owned(reg_of(fd)) || T.fd < 0) return;
    if (!T.shows) {
        if (T.foreign_fb == 0) T.foreign_fb = c->buffer_id;
        return;
    }
    if (busy() && T.prog.crtc == c->crtc_id) c->buffer_id = T.prog.fb;
}

void tp_turn_fb_removed_locked(uint32_t fb_id) {
    if (T.prog.fb == fb_id) T.prog.fb = 0;
}

/* The program's plane's IN_FORMATS as it may use them turned: for each format the plane lists, the
 * modifiers a plane can turn, then linear, which the copy reads and writes everywhere. Without a plane
 * that turns, the program's plane's own modifiers that the hook's GL can read. The first is the best, but
 * a driver picks by its own order. NULL for every blob but those. */
drmModePropertyBlobPtr tp_turn_view_blob_locked(int fd, uint32_t blob_id) {
    tp_tp_pair pairs[256];
    uint32_t formats[FORMATS];
    uint64_t mods[64], readable[64];
    const plane_info* prog = NULL;
    drmModePropertyBlobPtr out;
    int i, f, k, n = 0, nf, nm, cw, turns;
    size_t size;
    if (blob_id == 0 || !owned(reg_of(fd)) || (cw = launch_deg()) == 0) return NULL;
    bind_fd(fd);
    for (i = 0; i < T.n; i++)
        if (T.planes[i].in_formats_id == blob_id && T.planes[i].t.type == DRM_PLANE_TYPE_PRIMARY) prog = &T.planes[i];
    if (prog == NULL) return NULL;
    turns = some_plane_turns(cw);
    nf = tp_tp_formats(&prog->t, formats, FORMATS);
    for (f = 0; f < nf; f++) {
        for (i = 0; turns && i < T.n; i++) {
            const tp_tp_plane* p = &T.planes[i].t;
            if (p->type == DRM_PLANE_TYPE_CURSOR || (p->possible_crtcs & prog->t.possible_crtcs) == 0 ||
                tp_tp_rotation(cw, p->rotations) == 0)
                continue;
            nm = tp_tp_modifiers(p, formats[f], cw, T.seen_w ? T.seen_w : 64, mods, 64);
            for (k = 0; k < nm && n < 256; k++) {
                pairs[n].format = formats[f];
                pairs[n++].modifier = mods[k];
            }
        }
        if (!turns) {
            const int nr = tp_shade_import_mods_locked(formats[f], readable, 64);
            nm = tp_tp_modifiers(&prog->t, formats[f], 0, 0, mods, 64);
            for (k = 0; k < nm; k++)
                for (i = 0; i < nr; i++)
                    if (mods[k] == readable[i] && n < 256) {
                        pairs[n].format = formats[f];
                        pairs[n++].modifier = mods[k];
                    }
        }
        if (n < 256) {
            pairs[n].format = formats[f];
            pairs[n++].modifier = DRM_FORMAT_MOD_LINEAR;
        }
    }
    size = tp_tp_in_formats(pairs, n, NULL, 0);
    /* As libdrm's drmModeGetPropertyBlob makes it (two allocations), for its drmModeFreePropertyBlob. */
    out = (drmModePropertyBlobPtr)calloc(1, sizeof(*out));
    if (out == NULL) return NULL;
    out->id = blob_id;
    out->length = (uint32_t)size;
    out->data = calloc(1, size);
    if (out->data == NULL) {
        free(out);
        return NULL;
    }
    tp_tp_in_formats(pairs, n, out->data, size);
    return out;
}

/* ---- The commits --------------------------------------------------------------------------------- */

static int add(drmModeAtomicReqPtr req, uint32_t obj, uint32_t prop, uint64_t v) {
    if (obj == 0 || prop == 0) return -1;
    return tp_real.drmModeAtomicAddProperty(req, obj, prop, v) < 0 ? -1 : 0;
}

static int add_opt(drmModeAtomicReqPtr req, uint32_t obj, uint32_t prop, uint64_t v) {
    return prop == 0 ? 0 : add(req, obj, prop, v);
}

static void rect_ids(const plane_info* pi, uint32_t ids[8]) {
    const uint32_t v[8] = {pi->p.src_x,  pi->p.src_y,  pi->p.src_w,  pi->p.src_h,
                           pi->p.crtc_x, pi->p.crtc_y, pi->p.crtc_w, pi->p.crtc_h};
    memcpy(ids, v, sizeof(v));
}

/* The whole frame over the whole of the mode the program sees. */
static void full_rect(uint32_t w, uint32_t h, uint64_t rect[8]) {
    const int swaps = tp_turn_swaps(launch_deg());
    memset(rect, 0, 8 * sizeof(rect[0]));
    rect[2] = (uint64_t)w << 16;
    rect[3] = (uint64_t)h << 16;
    rect[6] = swaps ? T.mode_h : T.mode_w;
    rect[7] = swaps ? T.mode_w : T.mode_h;
}

/* The program's request with the frame where the turn puts it. target: the plane that turns it, or NULL
 * for the program's own plane unturned (the copy's buffer goes in its place at the commit, or, out_fb set,
 * here). rect is the target's rectangle. NULL when no memory or a property is missing. */
static drmModeAtomicReqPtr build(drmModeAtomicReqPtr base, const prog_state* now, const plane_info* target, int cw,
                                 uint32_t fb, const uint64_t rect[8], const tp_turn_req* v) {
    plane_info* prog = plane_of(now->plane);
    const plane_info* show = target != NULL ? target : prog;
    plane_info* old = plane_of(T.turned_plane);
    drmModeAtomicReqPtr req = drmModeAtomicDuplicate(base);
    uint32_t ids[8];
    int bad = 0, i;
    if (req == NULL) return NULL;
    if (prog == NULL || show == NULL) bad = 1;
    if (!bad && show != prog) {
        bad |= add(req, prog->t.id, prog->p.fb_id, 0);
        bad |= add(req, prog->t.id, prog->p.crtc_id, 0);
        bad |= tp_menu_keep_plane_locked(req, prog->t.id); /* the program names it with every frame */
        if (v->fence_fd >= 0) {
            bad |= add_opt(req, prog->t.id, prog->in_fence, (uint64_t)-1);
            bad |= add_opt(req, show->t.id, show->in_fence, (uint64_t)(int64_t)v->fence_fd);
        }
    }
    if (!bad && old != NULL && old != show) {
        bad |= add(req, old->t.id, old->p.fb_id, 0);
        bad |= add(req, old->t.id, old->p.crtc_id, 0);
        bad |= add(req, old->t.id, old->p.rotation, TP_TP_ROTATE_0);
    }
    if (!bad) {
        bad |= add(req, show->t.id, show->p.fb_id, fb);
        bad |= add(req, show->t.id, show->p.crtc_id, now->crtc);
        rect_ids(show, ids);
        for (i = 0; i < 8; i++) bad |= add(req, show->t.id, ids[i], rect[i]);
        if (target != NULL) {
            bad |= add(req, show->t.id, show->p.rotation, tp_tp_rotation(cw, show->t.rotations));
            /* Under every other plane, so the Quick Menu has one above it. */
            if (show != prog && show->zpos_set) bad |= add_opt(req, show->t.id, show->p.zpos, show->zpos_min);
        } else {
            bad |= add_opt(req, show->t.id, show->p.rotation, TP_TP_ROTATE_0);
            if (v->fence_fd >= 0) bad |= add_opt(req, show->t.id, show->in_fence, (uint64_t)-1);
        }
    }
    if (!bad) return req;
    tp_real.drmModeAtomicFree(req);
    return NULL;
}

static int retry_later(int r) { return r == -EBUSY || r == -EINTR; }

/* Refused for what the plane was asked, not for who asks (a revoked lease, no master, a bad descriptor). */
static int tp_turn_refusal(int r) {
    return r != 0 && !retry_later(r) && r != -EACCES && r != -EPERM && r != -ENOENT && r != -ENODEV && r != -EBADF;
}

static uint32_t pitch_px(const tp_fb* fb) {
    const uint32_t bytes = fb->format == DRM_FORMAT_RGB565 ? 2 : 4;
    return fb->pitches[0] != 0 ? fb->pitches[0] / bytes : fb->width;
}

/* What shows this buffer turned: a plane, else the copy. Asked with test commits when the last answer was
 * for another kind of buffer. 0, or the error to give the program. */
static int decide(int fd, drmModeAtomicReqPtr base, const tp_turn_req* v, const prog_state* now, const tp_fb* like,
                  uint32_t flags) {
    const int cw = total_deg();
    const turn_reg* r = reg_of(fd);
    const uint32_t pitch = pitch_px(like);
    const uint64_t mod = like->has_modifier ? like->modifier : DRM_FORMAT_MOD_INVALID;
    tp_tp_plane planes[TP_TP_PLANES];
    int order[TP_TP_PLANES], n = 0, i;
    if (T.decided && T.d_format == like->format && T.d_modifier == mod && T.d_w == like->width &&
        T.d_h == like->height && T.d_pitch == pitch && T.d_total == cw)
        return 0;
    if (!T.no_plane && s_env != TP_TP_PATH_COPY) {
        refresh_planes(fd);
        for (i = 0; i < T.n && !T.menu_moves; i++) {
            if (!tp_menu_is_ours_locked(T.planes[i].fb_id) || tp_tp_rotation(cw, T.planes[i].t.rotations) == 0) continue;
            /* The menu holds a plane that turns: it goes down, and picks again after this commit. */
            tp_menu_plane_moves_locked();
            T.menu_moves = 1;
        }
        if (T.menu_moves) refresh_planes(fd);
        for (i = 0; i < T.n; i++) {
            planes[i] = T.planes[i].t;
            if (tp_menu_is_ours_locked(T.planes[i].fb_id) ||
                (s_env == TP_TP_PATH_OVERLAY && planes[i].type == DRM_PLANE_TYPE_PRIMARY))
                planes[i].possible_crtcs = 0;
        }
        n = tp_tp_rank(planes, T.n, T.crtc_index, now->crtc, cw, like->format, like->modifier, like->has_modifier, pitch,
                       order, TP_TP_PLANES);
    }
    T.path = PATH_NONE;
    for (i = 0; i < n && T.path == PATH_NONE; i++) {
        const plane_info* pi = &T.planes[order[i]];
        uint64_t rect[8];
        drmModeAtomicReqPtr req;
        int ret = -ENOMEM;
        tp_tp_rects(launch_deg(), s_delta, like->width, like->height, T.mode_w, T.mode_h, now->rect, 1, rect);
        req = build(base, now, pi, cw, now->fb, rect, v);
        if (req != NULL) {
            ret = tp_real.drmModeAtomicCommit(
                fd, req, DRM_MODE_ATOMIC_TEST_ONLY | (flags & DRM_MODE_ATOMIC_ALLOW_MODESET), NULL);
            tp_real.drmModeAtomicFree(req);
        }
        if (ret == 0) {
            T.path = PATH_PLANE;
            T.choice = pi->t.id;
        } else if (!tp_turn_refusal(ret)) {
            return ret; /* nothing said about the plane */
        }
    }
    if (T.path == PATH_NONE) {
        if (r->how == THIMSY_TURN_PLANE_ONLY || s_env == TP_TP_PATH_PLANE) {
            tp_log("turn: no plane shows a %ux%u buffer (format %08x, modifier %llx) turned %d degrees", like->width,
                   like->height, like->format, (unsigned long long)mod, cw);
            return -EINVAL;
        }
        T.path = PATH_COPY;
        T.choice = 0;
    }
    T.decided = 1;
    T.d_format = like->format;
    T.d_modifier = mod;
    T.d_w = like->width;
    T.d_h = like->height;
    T.d_pitch = pitch;
    T.d_total = cw;
    if (T.logged_path != 1 + (int)T.path + 8 * cw) {
        T.logged_path = 1 + (int)T.path + 8 * cw;
        if (T.path == PATH_PLANE)
            tp_log("turn: plane %u shows the program's %ux%u frames turned %d degrees", (unsigned)T.choice, like->width,
                   like->height, cw);
        else
            tp_log("turn: the program's %ux%u frames are copied turned %d degrees (no plane takes them)", like->width,
                   like->height, cw);
    }
    return 0;
}

/* The panel's mode: the program's MODE_ID blob (which holds the real one, interpose.c), else the CRTC's. */
static void read_mode(int fd, const tp_turn_req* v, uint32_t crtc) {
    if (v->mode_blob != 0) {
        drmModePropertyBlobPtr b = tp_real.drmModeGetPropertyBlob(fd, (uint32_t)v->mode_blob);
        drmModeModeInfo m;
        if (b != NULL && b->length == sizeof(m)) {
            memcpy(&m, b->data, sizeof(m));
            T.mode_w = m.hdisplay;
            T.mode_h = m.vdisplay;
        }
        if (b != NULL) drmModeFreePropertyBlob(b);
    }
    if (T.mode_w == 0 && crtc != 0) {
        drmModeCrtcPtr c = tp_real_get_crtc(fd, crtc);
        if (c != NULL && c->mode_valid) {
            T.mode_w = c->mode.hdisplay;
            T.mode_h = c->mode.vdisplay;
        }
        if (c != NULL) drmModeFreeCrtc(c);
    }
}

int tp_turn_mode_locked(uint32_t* w, uint32_t* h) {
    if (!tp_g.turn_must || T.mode_w == 0) return 0;
    *w = T.mode_w;
    *h = T.mode_h;
    return 1;
}

int tp_turn_copy_mods_locked(uint32_t format, uint64_t like, uint64_t* out, int max) {
    const plane_info* prog = plane_of(T.prog.plane);
    uint64_t mods[64];
    int n, i, k = 0, linear = 0;
    if (!tp_g.turn_must || prog == NULL) return 0;
    n = tp_tp_modifiers(&prog->t, format, 0, 0, mods, 64);
    for (i = 0; i < n; i++)
        if (mods[i] == like && k < max) out[k++] = like;
    for (i = 0; i < n; i++) {
        if (mods[i] == DRM_FORMAT_MOD_LINEAR) linear = 1;
        else if (mods[i] != like && k < max) out[k++] = mods[i];
    }
    if (linear && like != DRM_FORMAT_MOD_LINEAR && k < max) out[k++] = DRM_FORMAT_MOD_LINEAR;
    return k;
}

/* The program's primary plane on crtc, for a legacy call, which names none. */
static uint32_t primary_on(int index) {
    int i;
    for (i = 0; i < T.n; i++)
        if (T.planes[i].t.type == DRM_PLANE_TYPE_PRIMARY && index >= 0 && (T.planes[i].t.possible_crtcs & (1u << index)))
            return T.planes[i].t.id;
    return 0;
}

void tp_turn_select_locked(int fd) {
    const int own = fd >= 0 && owned(reg_of(fd));
    if (own && tp_g.moved.on) { /* the picture is upright in its frames, and the copy turns it all the way */
        tp_g.turn_own = 1;
        tp_g.turn_must = 0;
        tp_g.turn_deg = tp_g.panel_rotation = launch_deg();
        tp_g.live_turn_delta = s_delta;
        return;
    }
    if (own || !tp_g.turn_own) {
        if (!own && fd >= 0 && tp_g.turn_env_auto) tp_g.turn_deg = reg_of(fd) != NULL ? 0 : tp_g.turn_env;
        return;
    }
    /* The frames are another descriptor's again: the launch's own turn. */
    tp_g.turn_own = tp_g.turn_must = 0;
    tp_g.turn_deg = tp_g.turn_env;
    tp_g.live_turn_delta = 0;
    tp_g.panel_rotation = tp_panel_rotation(getenv("THIMSY_PANEL_ROTATION"));
    tp_g.turn_failed = 0;
}

/* The state a test commit found, for the frames that go on after it (the lock is held in between). */
static struct {
    uint32_t mode_w, mode_h;
    int crtc_index, no_plane;
} s_asked;

int tp_turn_begin_locked(int fd, drmModeAtomicReqPtr base, const tp_turn_req* v, uint32_t flags, int first,
                         tp_turn_made* m) {
    const int test = (flags & DRM_MODE_ATOMIC_TEST_ONLY) != 0;
    const int modeset = (flags & DRM_MODE_ATOMIC_ALLOW_MODESET) != 0 && v->mode_blob != 0;
    prog_state now;
    const plane_info *show, *prog;
    uint64_t rect[8];
    uint32_t ids[8];
    tp_fb like;
    int cw, i, r;
    memset(m, 0, sizeof(*m));
    bind_fd(fd);
    if (test) { /* put back by tp_turn_end_locked */
        s_asked.mode_w = T.mode_w;
        s_asked.mode_h = T.mode_h;
        s_asked.crtc_index = T.crtc_index;
        s_asked.no_plane = T.no_plane;
        m->s_failed = tp_g.turn_failed;
    }
    if (first && (modeset || (flags & DRM_MODE_ATOMIC_ALLOW_MODESET))) {
        T.decided = 0;
        T.no_plane = 0;
        if (modeset) T.mode_w = T.mode_h = 0;
        tp_g.turn_failed = 0;
    }
    now = T.prog;
    if (v->plane != 0 && v->plane != now.plane) {
        memset(&now, 0, sizeof(now));
        now.plane = v->plane;
    }
    if (v->legacy && now.plane == 0) now.plane = primary_on(crtc_index_of(fd, v->crtc));
    if (v->has_fb) now.fb = v->fb;
    if (v->has_crtc) now.crtc = v->crtc;
    for (i = 0; i < 8; i++) {
        if (!(v->rect_mask & (1u << i))) continue;
        now.rect[i] = v->rect[i];
        now.mask |= 1u << i;
    }
    m->sc.mode_crtc = v->mode_crtc;
    m->sc.mode_prop = v->mode_prop;
    m->sc.mode_blob = v->mode_blob;
    m->sc.fence = v->fence;
    prog = plane_of(now.plane);
    if (now.plane == 0 || (!v->has_fb && !v->has_crtc && v->rect_mask == 0)) {
        /* Nothing about the frame (a CRTC's colour, a cursor): as it is. */
        m->req = drmModeAtomicDuplicate(base);
        return m->req != NULL ? 0 : -ENOMEM;
    }
    if (prog == NULL) return -EINVAL;
    m->prog = now.plane;
    m->fb = now.fb;
    m->crtc = now.crtc;
    memcpy(m->rect, now.rect, sizeof(m->rect));
    m->rect_mask = now.mask;
    if (now.fb == 0 || now.crtc == 0) {
        /* The program takes its picture off: the plane that turned it goes too. */
        plane_info* old = plane_of(T.turned_plane);
        m->fb = 0;
        m->sc.plane_off = tp_g.show_plane != 0;
        m->req = drmModeAtomicDuplicate(base);
        if (m->req != NULL && old != NULL && old != prog &&
            (add(m->req, old->t.id, old->p.fb_id, 0) != 0 || add(m->req, old->t.id, old->p.crtc_id, 0) != 0)) {
            tp_real.drmModeAtomicFree(m->req);
            m->req = NULL;
        }
        if (m->req != NULL && old != NULL) add(m->req, old->t.id, old->p.rotation, TP_TP_ROTATE_0);
        if (m->req != NULL && tp_menu_keeps_crtc_locked(tp_g.crtc_id)) /* not the launcher's, on the same plane */
            tp_menu_keep_plane_locked(m->req, prog->t.id);
        return m->req != NULL ? 0 : -ENOMEM;
    }
    if (T.mode_w == 0) read_mode(fd, v, now.crtc);
    if (T.crtc_index < 0 || now.crtc != T.prog.crtc) T.crtc_index = crtc_index_of(fd, now.crtc);
    if (T.mode_w == 0 || T.crtc_index < 0) {
        tp_log("turn: CRTC %u has no mode to turn a frame for", (unsigned)now.crtc);
        return -EINVAL;
    }
    if (!tp_shade_fb_like_locked(fd, now.fb, &like)) {
        tp_log("turn: the framebuffer %u is unknown", (unsigned)now.fb);
        return -EINVAL;
    }
    if ((now.mask & 0xffu) != 0xffu) full_rect(like.width, like.height, now.rect);
    cw = total_deg();
    if (cw == 0 && launch_deg() == 0) {
        m->path = PATH_NONE; /* a live turn went back to none: the program's own request again */
    } else {
        r = decide(fd, base, v, &now, &like, flags);
        if (r != 0) return r;
        m->path = T.path;
    }
    show = m->path == PATH_PLANE ? plane_of(T.choice) : prog;
    if (m->path == PATH_PLANE)
        tp_tp_rects(launch_deg(), s_delta, like.width, like.height, T.mode_w, T.mode_h, now.rect, 1, rect);
    else
        memcpy(rect, now.rect, sizeof(rect)); /* the copy's own replaces it (tp_shade_rect_add_locked) */
    /* From here on the shader, the copy, the menu and the screenshot see a program that shows its frames
     * on this plane so. */
    if (test) {
        /* Only a question: what is on screen, and the hook's thread, keep their state (tp_turn_end_locked). */
        m->saved = 1;
        m->s_own = tp_g.turn_own;
        m->s_must = tp_g.turn_must;
        m->s_deg = tp_g.turn_deg;
        m->s_delta = tp_g.live_turn_delta;
        m->s_panel = tp_g.panel_rotation;
        m->s_rewrite = tp_g.rect_rewrite;
        memcpy(m->s_rect, tp_g.rect_out, sizeof(m->s_rect));
        m->s_plane = T.prog.plane;
        m->s_rect_plane = tp_g.plane_rect_plane;
        m->s_rect_mask = tp_g.plane_rect_mask;
        memcpy(m->s_rect_props, tp_g.plane_rect_props, sizeof(m->s_rect_props));
        memcpy(m->s_plane_rect, tp_g.plane_rect, sizeof(m->s_plane_rect));
    }
    tp_g.turn_own = 1;
    tp_g.turn_must = m->path == PATH_COPY;
    tp_g.turn_deg = m->path == PATH_COPY ? launch_deg() : 0;
    tp_g.live_turn_delta = m->path == PATH_COPY ? s_delta : 0;
    tp_g.panel_rotation = m->path == PATH_COPY ? launch_deg() : cw;
    tp_g.turn_fence = m->path == PATH_COPY ? v->fence_fd : -1;
    T.prog.plane = now.plane; /* tp_turn_copy_mods_locked's */
    rect_ids(show, ids);
    for (i = 0; i < 8; i++) tp_shade_note_rect_locked(show->t.id, i, ids[i], rect[i]);
    if (m->path == PATH_COPY && test) {
        /* The answer for a buffer the copy will show: the copy's own, tested on the program's plane. */
        const uint32_t out = tp_turn_ask_locked(fd, now.fb);
        if (out == 0) return -EINVAL;
        if (!tp_g.rect_rewrite) return -EINVAL;
        m->req = build(base, &now, NULL, 0, out, tp_g.rect_out, v);
        return m->req != NULL ? 0 : -ENOMEM;
    }
    m->req = build(base, &now, m->path == PATH_PLANE ? show : NULL, cw, now.fb, rect, v);
    if (m->req == NULL) return -ENOMEM;
    if (test) return 0;
    m->sc.plane = show->t.id;
    m->sc.fb_prop = show->p.fb_id;
    m->sc.game_fb = now.fb;
    m->sc.crtc_prop = show->p.crtc_id;
    m->sc.game_crtc = now.crtc;
    m->sc.req_rect_plane = show->t.id;
    m->sc.req_rect = 0xffu;
    tp_g.plane_rotation = m->path == PATH_PLANE ? cw : 0;
    if (tp_g.show_plane != show->t.id) {
        tp_menu_plane_moves_locked();
        m->moved = 1;
    }
    return 0;
}

int tp_turn_end_locked(tp_turn_made* m, int r, int test) {
    int again = 0;
    if (m->req != NULL) tp_real.drmModeAtomicFree(m->req);
    m->req = NULL;
    tp_g.turn_fence = -1;
    if (m->saved) {
        tp_g.turn_own = m->s_own;
        tp_g.turn_must = m->s_must;
        tp_g.turn_deg = m->s_deg;
        tp_g.live_turn_delta = m->s_delta;
        tp_g.panel_rotation = m->s_panel;
        tp_g.rect_rewrite = m->s_rewrite;
        memcpy(tp_g.rect_out, m->s_rect, sizeof(m->s_rect));
        T.prog.plane = m->s_plane;
        tp_g.plane_rect_plane = m->s_rect_plane;
        tp_g.plane_rect_mask = m->s_rect_mask;
        memcpy(tp_g.plane_rect_props, m->s_rect_props, sizeof(m->s_rect_props));
        memcpy(tp_g.plane_rect, m->s_plane_rect, sizeof(m->s_plane_rect));
    }
    if (test) {
        tp_g.turn_failed = m->s_failed;
        if (T.mode_w != s_asked.mode_w || T.mode_h != s_asked.mode_h || T.crtc_index != s_asked.crtc_index ||
            T.no_plane != s_asked.no_plane) {
            /* The answer was for another mode than the one the frames go to: asked again for those. */
            T.mode_w = s_asked.mode_w;
            T.mode_h = s_asked.mode_h;
            T.crtc_index = s_asked.crtc_index;
            T.no_plane = s_asked.no_plane;
            T.decided = 0;
        }
        if (T.menu_moves) tp_menu_plane_moved_locked();
        T.menu_moves = 0;
        return 0;
    }
    if (r == 0 && m->prog != 0) {
        T.prog.plane = m->prog;
        T.prog.fb = m->fb;
        T.prog.crtc = m->crtc;
        memcpy(T.prog.rect, m->rect, sizeof(T.prog.rect));
        T.prog.mask = m->rect_mask;
        T.turned_plane = m->path == PATH_PLANE ? m->sc.plane : 0;
        T.copying = m->path == PATH_COPY;
        if (m->fb != 0) T.shows = 1;
    } else if (r != 0 && m->path == PATH_PLANE && tp_turn_refusal(r) && s_env != TP_TP_PATH_PLANE) {
        tp_log("turn: plane %u refused a frame it had taken in a test (%d): the copy until the next mode set",
               (unsigned)m->sc.plane, r);
        T.decided = 0;
        T.no_plane = 1;
        again = 1;
    }
    if ((m->moved || T.menu_moves) && !again) {
        tp_menu_plane_moved_locked();
        T.menu_moves = 0;
    }
    return again;
}

/* ---- Legacy calls --------------------------------------------------------------------------------- */

static uint32_t object_prop(int fd, uint32_t obj, uint32_t type, const char* name) {
    drmModeObjectPropertiesPtr props = drmModeObjectGetProperties(fd, obj, type);
    uint32_t i, id = 0;
    if (props == NULL) return 0;
    for (i = 0; i < props->count_props && id == 0; i++) {
        drmModePropertyPtr p = drmModeGetProperty(fd, props->props[i]);
        if (p != NULL && strcmp(p->name, name) == 0) id = p->prop_id;
        if (p != NULL) drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(props);
    return id;
}

void tp_turn_plain_locked(void) {
    tp_turn_release_locked();
    memset(&T.prog, 0, sizeof(T.prog));
    T.copying = 0;
    tp_g.turn_must = tp_g.turn_deg = tp_g.live_turn_delta = 0;
    tp_g.plane_rotation = 0;
}

uint32_t tp_turn_prog_plane_locked(void) { return T.prog.plane; }

int tp_turn_restores_locked(int fd, uint32_t fb_id, const drmModeModeInfo* mode) {
    tp_fb like;
    if (fb_id == 0 || (T.foreign_fb != 0 && fb_id == T.foreign_fb)) return 1;
    /* A quarter turn: the program's own frames are landscape, so one in the panel's shape is Nano's. */
    return mode != NULL && mode->hdisplay != mode->vdisplay && tp_turn_swaps(launch_deg()) &&
           tp_shade_fb_like_locked(fd, fb_id, &like) && like.width == mode->hdisplay && like.height == mode->vdisplay;
}

drmModeAtomicReqPtr tp_turn_set_request_locked(int fd, uint32_t crtc, uint32_t fb_id, uint32_t x, uint32_t y,
                                               const uint32_t* conns, int count, const drmModeModeInfo* mode,
                                               int whole, tp_turn_req* v) {
    drmModeAtomicReqPtr req;
    uint32_t blob = 0;
    const int swaps = tp_turn_swaps(launch_deg());
    int bad = 0, i;
    memset(v, 0, sizeof(*v));
    v->fence_fd = -1;
    if (mode == NULL || conns == NULL || count <= 0 || tp_real_create_blob(fd, mode, sizeof(*mode), &blob) != 0)
        return NULL;
    req = drmModeAtomicAlloc();
    bind_fd(fd);
    v->legacy = 1;
    v->plane = primary_on(crtc_index_of(fd, crtc));
    v->has_fb = v->has_crtc = 1;
    v->fb = fb_id;
    v->crtc = crtc;
    v->rect_mask = whole ? 0 : 0xffu; /* none set: tp_turn_begin_locked's full_rect */
    v->rect[0] = (uint64_t)x << 16;
    v->rect[1] = (uint64_t)y << 16;
    v->rect[6] = swaps ? mode->vdisplay : mode->hdisplay;
    v->rect[7] = swaps ? mode->hdisplay : mode->vdisplay;
    v->rect[2] = v->rect[6] << 16;
    v->rect[3] = v->rect[7] << 16;
    v->mode_crtc = crtc;
    v->mode_prop = object_prop(fd, crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID");
    v->mode_blob = blob;
    if (req == NULL || v->plane == 0) bad = 1;
    if (!bad) bad |= add(req, crtc, v->mode_prop, blob);
    if (!bad) bad |= add(req, crtc, object_prop(fd, crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE"), 1);
    for (i = 0; i < count && !bad; i++)
        bad |= add(req, conns[i], object_prop(fd, conns[i], DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID"), crtc);
    if (bad) {
        if (req != NULL) tp_real.drmModeAtomicFree(req);
        drmModeDestroyPropertyBlob(fd, blob);
        return NULL;
    }
    /* The CRTC's state keeps its own reference; the last one is dropped here, so a held copy of this
     * request still names a live blob. */
    if (T.mode_blob != 0) drmModeDestroyPropertyBlob(fd, T.mode_blob);
    T.mode_blob = blob;
    tp_retarget_note_mode(blob, mode); /* Keep Running lights the screen with it on a new lease */
    tp_retarget_note_listed_locked(fd, mode);
    return req;
}

void tp_turn_flip_request_locked(int fd, uint32_t crtc, uint32_t fb_id, tp_turn_req* v) {
    memset(v, 0, sizeof(*v));
    v->fence_fd = -1;
    bind_fd(fd);
    v->legacy = 1;
    v->plane = T.prog.plane; /* 0 before a mode set: found from the CRTC */
    v->has_fb = v->has_crtc = 1;
    v->fb = fb_id;
    v->crtc = crtc;
}
