/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The real functions behind the interposers (docs/linux/overlay.md 2A.2), and dlsym itself, so a
 * library SDL opens with SDL_LoadObject (dlopen, then dlsym) reaches the hook too, as MangoHud does.
 */
#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "shell/hook.h"

tp_real_fns tp_real;

/* glibc's oldest dlsym version per architecture; dlvsym finds it even where the default dlsym is
 * the newer GLIBC_2.34 one, because the old version stays exported for compatibility. */
#if defined(__aarch64__)
#define TP_DLSYM_VERSION "GLIBC_2.17"
#elif defined(__arm__)
#define TP_DLSYM_VERSION "GLIBC_2.4"
#elif defined(__x86_64__)
#define TP_DLSYM_VERSION "GLIBC_2.2.5"
#elif defined(__i386__)
#define TP_DLSYM_VERSION "GLIBC_2.0"
#else
#error "libthimsy-plane: add this architecture's glibc dlsym version"
#endif

static pthread_once_t s_once = PTHREAD_ONCE_INIT;

/* The libraries the hook links (libdrm, GBM, EGL; its own DT_NEEDED entries, so always loaded once
 * the hook is), opened by name without loading anything: the real functions for a linked hook. */
static const char* const kLibs[] = {"libdrm.so.2", "libgbm.so.1", "libEGL.so.1"};
static void* s_libs[sizeof(kLibs) / sizeof(kLibs[0])];

/* The next definition after the hook; failing that, the libraries' own. glibc's RTLD_NEXT searches
 * only the objects after the caller in the global search order (breadth first). A preloaded hook
 * comes right after the program, so everything follows it. A hook that arrives only as a DT_NEEDED
 * entry of Thimsy's SDL (no LD_PRELOAD: safe mode's program, Nano's own fork) comes after the
 * program's direct dependencies, which include libc and may include libEGL (PPSSPP, ScummVM). */
static void* next(const char* name) {
    void* p = tp_real.dlsym(RTLD_NEXT, name);
    size_t i;
    for (i = 0; p == NULL && i < sizeof(s_libs) / sizeof(s_libs[0]); i++)
        if (s_libs[i] != NULL) p = tp_real.dlsym(s_libs[i], name);
    return p;
}

/* A function pointer from dlsym's void*, as POSIX allows (a plain cast, not a type pun). */
#define LOAD(name) (tp_real.name = (__typeof__(tp_real.name))next(#name))

static void resolve_dlsym(void) {
    tp_real.dlsym = (void* (*)(void*, const char*))dlvsym(RTLD_NEXT, "dlsym", TP_DLSYM_VERSION);
    if (tp_real.dlsym == NULL) {
        /* A linked hook: libc precedes it (see next). libc is always loaded; ask it by handle. */
        void* libc = dlopen("libc.so.6", RTLD_NOW | RTLD_NOLOAD);
        if (libc != NULL) tp_real.dlsym = (void* (*)(void*, const char*))dlvsym(libc, "dlsym", TP_DLSYM_VERSION);
    }
}

/* The real dlsym alone. A library's constructor may be the caller (glvnd's libGLdispatch looks up
 * pthread_create in its own), before the libraries that need it are set up, so nothing is opened here. */
static void* (*real_dlsym(void))(void*, const char*) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, resolve_dlsym);
    return tp_real.dlsym;
}

static void resolve(void) {
    size_t i;
    if (real_dlsym() == NULL) return; /* every interposer then fails soft (ENOSYS); thimsy_plane_ready is 0 */
    /* Only a linked hook needs them: dlopen runs the constructors a library still has to run, and a
     * preloaded hook may be asked (an open) from one of those. */
    if (tp_real.dlsym(RTLD_NEXT, "drmModePageFlip") == NULL || tp_real.dlsym(RTLD_NEXT, "gbm_create_device") == NULL ||
        tp_real.dlsym(RTLD_NEXT, "eglSwapBuffers") == NULL)
        for (i = 0; i < sizeof(kLibs) / sizeof(kLibs[0]); i++) s_libs[i] = dlopen(kLibs[i], RTLD_NOW | RTLD_NOLOAD);
    LOAD(drmModePageFlip);
    LOAD(drmModeSetCrtc);
    LOAD(drmModeAtomicCommit);
    LOAD(drmModeAtomicAddProperty);
    LOAD(drmModeAtomicFree);
    LOAD(drmModeAddFB);
    LOAD(drmModeAddFB2);
    LOAD(drmModeAddFB2WithModifiers);
    LOAD(drmModeRmFB);
    LOAD(drmModeCloseFB); /* libdrm 2.4.117 and later; else NULL */
    LOAD(drmHandleEvent);
    LOAD(gbm_create_device);
    LOAD(gbm_device_destroy);
    LOAD(eglSwapBuffers);
    LOAD(eglTerminate);
    LOAD(eglDestroyContext);
    LOAD(drmModeGetResources);
    LOAD(drmModeGetConnector);
    LOAD(drmModeGetConnectorCurrent);
    LOAD(drmSetClientCap);
    LOAD(drmModeGetCrtc);
    LOAD(drmModeCreatePropertyBlob);
    LOAD(drmModeGetPropertyBlob);
    LOAD(open);
    LOAD(open64);
    LOAD(openat);
    LOAD(openat64);
    tp_real.open_2 = (int (*)(const char*, int))next("__open_2");
    tp_real.open64_2 = (int (*)(const char*, int))next("__open64_2");
}

void tp_real_resolve(void) { pthread_once(&s_once, resolve); }

drmModeCrtcPtr tp_real_get_crtc(int fd, uint32_t crtc_id) {
    tp_real_resolve();
    return tp_real.drmModeGetCrtc ? tp_real.drmModeGetCrtc(fd, crtc_id) : NULL;
}

/* The caps last set, by the program or by the hook, for a kept game's next lease (tp_real_caps_again). */
#define CAPS 8 /* DRM_CLIENT_CAP_STEREO_3D (1) to DRM_CLIENT_CAP_CURSOR_PLANE_HOTSPOT (6) */
static uint64_t s_caps[CAPS];

int tp_real_set_client_cap(int fd, uint64_t capability, uint64_t value) {
    int r;
    tp_real_resolve();
    if (tp_real.drmSetClientCap == NULL) {
        errno = ENOSYS;
        return -1;
    }
    r = tp_real.drmSetClientCap(fd, capability, value);
    if (r == 0 && capability < CAPS) __atomic_store_n(&s_caps[capability], value, __ATOMIC_RELAXED);
    return r;
}

int tp_real_caps_again(int fd) {
    uint64_t c;
    int ok = 1;
    for (c = 0; c < CAPS; c++) {
        const uint64_t v = __atomic_load_n(&s_caps[c], __ATOMIC_RELAXED);
        if (v != 0 && tp_real.drmSetClientCap(fd, c, v) != 0) ok = 0;
    }
    return ok;
}

int tp_real_create_blob(int fd, const void* data, size_t size, uint32_t* id) {
    tp_real_resolve();
    return tp_real.drmModeCreatePropertyBlob ? tp_real.drmModeCreatePropertyBlob(fd, data, size, id) : -ENOSYS;
}

/* plane.h: whether a program that links the hook may hand its libdrm, GBM and EGL calls to the
 * interposers. 0 when a real function the interposers forward to is missing (each would fail soft,
 * and the program would lose its video), or when the session turned the hook off for this launch
 * (THIMSY_HOOK=none: the definition's "hook: none", or safe mode; linux/docs/session.md). Any
 * thread; SDL asks once. drmModeCloseFB is optional (libdrm 2.4.117 and later). PLANE-DISPLAY's
 * output filter forwards drmModeGetResources, drmModeGetConnector and drmModeGetConnectorCurrent,
 * so they are required too (wave 3 merge, CU-WAVE3-3), and so are drmModeGetCrtc and
 * drmModeCreatePropertyBlob, which the turned copy's landscape view forwards (ORIENT D4c), and
 * drmModeGetPropertyBlob, which the turn the hook owns answers itself (CU-TURN-1). */
TP_EXPORT int thimsy_plane_ready(void) {
    const char* off = getenv("THIMSY_HOOK");
    tp_real_resolve();
    if (off != NULL && strcmp(off, "none") == 0) return 0;
    return tp_real.dlsym != NULL && tp_real.drmModePageFlip != NULL && tp_real.drmModeSetCrtc != NULL &&
           tp_real.drmModeAtomicCommit != NULL && tp_real.drmModeAtomicAddProperty != NULL &&
           tp_real.drmModeAtomicFree != NULL && tp_real.drmModeAddFB != NULL && tp_real.drmModeAddFB2 != NULL &&
           tp_real.drmModeAddFB2WithModifiers != NULL && tp_real.drmModeRmFB != NULL &&
           tp_real.gbm_create_device != NULL && tp_real.gbm_device_destroy != NULL &&
           tp_real.eglSwapBuffers != NULL && tp_real.eglTerminate != NULL &&
           tp_real.drmModeGetResources != NULL && tp_real.drmModeGetConnector != NULL &&
           tp_real.drmModeGetConnectorCurrent != NULL && tp_real.drmModeGetCrtc != NULL &&
           tp_real.drmModeCreatePropertyBlob != NULL && tp_real.drmModeGetPropertyBlob != NULL;
}

/* The interposers (interpose.c). */
int drmModePageFlip(int, uint32_t, uint32_t, uint32_t, void*);
int drmModeSetCrtc(int, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t*, int, drmModeModeInfoPtr);
int drmModeAtomicCommit(int, drmModeAtomicReqPtr, uint32_t, void*);
int drmModeAtomicAddProperty(drmModeAtomicReqPtr, uint32_t, uint32_t, uint64_t);
void drmModeAtomicFree(drmModeAtomicReqPtr);
int drmModeAddFB(int, uint32_t, uint32_t, uint8_t, uint8_t, uint32_t, uint32_t, uint32_t*);
int drmModeAddFB2(int, uint32_t, uint32_t, uint32_t, const uint32_t[4], const uint32_t[4], const uint32_t[4], uint32_t*,
                  uint32_t);
int drmModeAddFB2WithModifiers(int, uint32_t, uint32_t, uint32_t, const uint32_t[4], const uint32_t[4],
                               const uint32_t[4], const uint64_t[4], uint32_t*, uint32_t);
int drmModeRmFB(int, uint32_t);
int drmModeCloseFB(int, uint32_t);
int drmHandleEvent(int, drmEventContextPtr);
struct gbm_device* gbm_create_device(int);
void gbm_device_destroy(struct gbm_device*);
EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface);
EGLBoolean eglTerminate(EGLDisplay);
EGLBoolean eglDestroyContext(EGLDisplay, EGLContext);
drmModeResPtr drmModeGetResources(int);
drmModeConnectorPtr drmModeGetConnector(int, uint32_t);
drmModeConnectorPtr drmModeGetConnectorCurrent(int, uint32_t);
int drmSetClientCap(int, uint64_t, uint64_t);
drmModeCrtcPtr drmModeGetCrtc(int, uint32_t);
int drmModeCreatePropertyBlob(int, const void*, size_t, uint32_t*);
drmModePropertyBlobPtr drmModeGetPropertyBlob(int, uint32_t);

void* tp_interposer_for(const char* name) {
    static const struct {
        const char* name;
        void* fn;
    } kTable[] = {
        {"drmModePageFlip", (void*)drmModePageFlip},
        {"drmModeSetCrtc", (void*)drmModeSetCrtc},
        {"drmModeAtomicCommit", (void*)drmModeAtomicCommit},
        {"drmModeAtomicAddProperty", (void*)drmModeAtomicAddProperty},
        {"drmModeAtomicFree", (void*)drmModeAtomicFree},
        {"drmModeAddFB", (void*)drmModeAddFB},
        {"drmModeAddFB2", (void*)drmModeAddFB2},
        {"drmModeAddFB2WithModifiers", (void*)drmModeAddFB2WithModifiers},
        {"drmModeRmFB", (void*)drmModeRmFB},
        {"drmModeCloseFB", (void*)drmModeCloseFB},
        {"drmHandleEvent", (void*)drmHandleEvent},
        {"gbm_create_device", (void*)gbm_create_device},
        {"gbm_device_destroy", (void*)gbm_device_destroy},
        {"eglSwapBuffers", (void*)eglSwapBuffers},
        {"eglTerminate", (void*)eglTerminate},
        {"eglDestroyContext", (void*)eglDestroyContext},
        {"drmModeGetResources", (void*)drmModeGetResources},
        {"drmModeGetConnector", (void*)drmModeGetConnector},
        {"drmModeGetConnectorCurrent", (void*)drmModeGetConnectorCurrent},
        {"drmSetClientCap", (void*)drmSetClientCap},
        {"drmModeGetCrtc", (void*)drmModeGetCrtc},
        {"drmModeCreatePropertyBlob", (void*)drmModeCreatePropertyBlob},
        {"drmModeGetPropertyBlob", (void*)drmModeGetPropertyBlob},
    };
    size_t i;
    if (name == NULL) return NULL;
    for (i = 0; i < sizeof(kTable) / sizeof(kTable[0]); i++)
        if (strcmp(kTable[i].name, name) == 0) return kTable[i].fn;
    return NULL;
}

/* dlsym itself. A real handle gets the hook's function for the names above, so a library loaded
 * with dlopen calls through the hook. RTLD_NEXT and RTLD_DEFAULT go to the real dlsym unchanged:
 * glibc resolves RTLD_NEXT from its caller's address, which through this wrapper is the hook, so
 * the lookup then starts after the hook. That is right for the names above (the hook forwards to
 * the next definition itself) and only shifts the search start for others, which no game the hook
 * targets depends on (guess; MangoHud ships the same compromise). */
TP_EXPORT void* dlsym(void* handle, const char* name) {
    void* mine;
    if (real_dlsym() == NULL) return NULL;
    if (handle != RTLD_NEXT && handle != RTLD_DEFAULT && (mine = tp_interposer_for(name)) != NULL) {
        /* Only for a library that really defines the name, so a probe for a missing symbol still
         * fails as it would. */
        if (tp_real.dlsym(handle, name) != NULL) return mine;
    }
    return tp_real.dlsym(handle, name);
}
