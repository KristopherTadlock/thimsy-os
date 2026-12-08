/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The fake GBM (fake.h): devices and buffer objects whose GEM handles come from the fake KMS, so
 * the hook's scanout ring adds framebuffers on them. A device destroyed while its buffer objects
 * live, or a buffer object used after its device went, is a violation: the hook must free its ring
 * before the game's gbm_device_destroy reaches GBM (global-shaders.md 18, the video reinit).
 */
#define _GNU_SOURCE

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <gbm.h>

#include "fake.h"

uint32_t fk_new_handle(void);
void fk_close_handle(uint32_t h);

struct gbm_device {
    int fd;
    int alive;
    int bos;
};

struct gbm_bo {
    struct gbm_device* dev;
    uint32_t w, h, format, stride, handle;
    uint64_t modifier;
};

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_live_bos;

int fk_gbm_live_bos(void) { return s_live_bos; }

struct gbm_device* gbm_create_device(int fd) {
    struct gbm_device* d = (struct gbm_device*)calloc(1, sizeof(*d));
    if (d == NULL) return NULL;
    d->fd = fd;
    d->alive = 1;
    fk_logf("gbm-device fd=%d", fd);
    return d;
}

void gbm_device_destroy(struct gbm_device* gbm) {
    if (gbm == NULL) return;
    pthread_mutex_lock(&s_lock);
    if (gbm->bos != 0) fk_violation("gbm_device_destroy with %d buffer objects still alive", gbm->bos);
    gbm->alive = 0;
    pthread_mutex_unlock(&s_lock);
    fk_logf("gbm-device-destroy fd=%d", gbm->fd);
    /* Kept, not freed: a later use of it is reported, not a crash. */
}

static struct gbm_bo* make_bo(struct gbm_device* gbm, uint32_t w, uint32_t h, uint32_t format, uint64_t modifier) {
    struct gbm_bo* bo;
    if (gbm == NULL || !gbm->alive) {
        fk_violation("a buffer object made on a destroyed GBM device");
        errno = EINVAL;
        return NULL;
    }
    bo = (struct gbm_bo*)calloc(1, sizeof(*bo));
    if (bo == NULL) return NULL;
    bo->dev = gbm;
    bo->w = w;
    bo->h = h;
    bo->format = format;
    bo->stride = w * 4;
    bo->modifier = modifier;
    bo->handle = fk_new_handle();
    pthread_mutex_lock(&s_lock);
    gbm->bos++;
    s_live_bos++;
    pthread_mutex_unlock(&s_lock);
    fk_logf("gbm-bo handle=%u %ux%u", bo->handle, w, h);
    return bo;
}

struct gbm_bo* gbm_bo_create(struct gbm_device* gbm, uint32_t width, uint32_t height, uint32_t format, uint32_t flags) {
    (void)flags;
    return make_bo(gbm, width, height, format, DRM_FORMAT_MOD_LINEAR);
}

struct gbm_bo* gbm_bo_create_with_modifiers(struct gbm_device* gbm, uint32_t width, uint32_t height, uint32_t format,
                                            const uint64_t* modifiers, const unsigned int count) {
    return make_bo(gbm, width, height, format, modifiers && count ? modifiers[0] : DRM_FORMAT_MOD_LINEAR);
}

static void check(struct gbm_bo* bo, const char* what) {
    if (bo == NULL || bo->dev == NULL || !bo->dev->alive) fk_violation("%s on a buffer object of a destroyed device", what);
}

void gbm_bo_destroy(struct gbm_bo* bo) {
    if (bo == NULL) return;
    check(bo, "gbm_bo_destroy");
    pthread_mutex_lock(&s_lock);
    bo->dev->bos--;
    s_live_bos--;
    pthread_mutex_unlock(&s_lock);
    fk_close_handle(bo->handle);
    fk_logf("gbm-bo-destroy handle=%u", bo->handle);
    free(bo);
}

union gbm_bo_handle gbm_bo_get_handle(struct gbm_bo* bo) {
    union gbm_bo_handle h;
    memset(&h, 0, sizeof(h));
    check(bo, "gbm_bo_get_handle");
    if (bo) h.u32 = bo->handle;
    return h;
}

uint32_t gbm_bo_get_stride(struct gbm_bo* bo) {
    check(bo, "gbm_bo_get_stride");
    return bo ? bo->stride : 0;
}

uint32_t gbm_bo_get_offset(struct gbm_bo* bo, int plane) {
    (void)plane;
    check(bo, "gbm_bo_get_offset");
    return 0;
}

uint64_t gbm_bo_get_modifier(struct gbm_bo* bo) {
    check(bo, "gbm_bo_get_modifier");
    return bo ? bo->modifier : DRM_FORMAT_MOD_INVALID;
}

int gbm_bo_get_plane_count(struct gbm_bo* bo) {
    check(bo, "gbm_bo_get_plane_count");
    return 1;
}

int gbm_bo_get_fd(struct gbm_bo* bo) {
    int fd;
    check(bo, "gbm_bo_get_fd");
    fd = memfd_create("fk-gbm", MFD_CLOEXEC);
    if (fd >= 0 && ftruncate(fd, 4096) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}
