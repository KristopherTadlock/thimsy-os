/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The fake EGL (fake.h): one display, contexts and EGLImages stamped with the display's
 * generation. eglTerminate starts a new generation, and a context or image of an older one used
 * after it (made current, destroyed, bound to a texture) is a violation: the hook must free what it
 * made on the game's display before the game's eglTerminate reaches EGL (global-shaders.md 18). So is a
 * context or image used on another display than the one it was made on, where the real calls fail.
 */
#define _GNU_SOURCE

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include "fake.h"

#define MAGIC_CTX 0x43545821
#define MAGIC_IMG 0x494d4721

typedef struct {
    int magic, gen, version, dead;
    EGLDisplay dpy;
} fk_ctx;

typedef struct {
    int magic, gen, dead;
    EGLDisplay dpy;
} fk_img;

static int s_display_obj, s_surface_obj, s_config_obj;
static int s_gen = 1;
static int s_no_surfaceless;
static __thread EGLDisplay t_dpy = EGL_NO_DISPLAY;
static __thread EGLContext t_ctx = EGL_NO_CONTEXT;
static __thread EGLSurface t_draw = EGL_NO_SURFACE, t_read = EGL_NO_SURFACE;
static __thread EGLenum t_api = EGL_OPENGL_ES_API;

static int s_own_display_obj, s_surfaceless = 1;

void* fk_egl_display(void) { return &s_display_obj; }
void fk_egl_surfaceless(int on) { s_surfaceless = on; }
static int s_dma_buf = 1;
void fk_egl_dma_buf(int on) { s_dma_buf = on; }
void* fk_egl_game_surface(void) { return &s_surface_obj; }
void fk_egl_no_surfaceless(void) { s_no_surfaceless = 1; }

static fk_ctx* new_ctx(EGLDisplay dpy, int version) {
    fk_ctx* c = (fk_ctx*)calloc(1, sizeof(*c));
    if (c == NULL) return NULL;
    c->magic = MAGIC_CTX;
    c->gen = s_gen;
    c->version = version;
    c->dpy = dpy;
    return c;
}

static void check_ctx(EGLContext ctx, const char* what) {
    const fk_ctx* c = (const fk_ctx*)ctx;
    if (ctx == EGL_NO_CONTEXT) return;
    if (c->magic != MAGIC_CTX) {
        fk_violation("%s with something that is not a context", what);
    } else if (c->dead) {
        fk_violation("%s with a destroyed context", what);
    } else if (c->gen != s_gen) {
        fk_violation("%s with a context of a terminated display", what);
    }
}

void fk_egl_make_game_current(void) {
    t_dpy = &s_display_obj;
    t_ctx = new_ctx(t_dpy, 3);
    t_draw = t_read = &s_surface_obj;
    t_api = EGL_OPENGL_ES_API;
}

EGLBoolean eglTerminate(EGLDisplay dpy) {
    (void)dpy;
    s_gen++;
    fk_logf("egl-terminate");
    return EGL_TRUE;
}

EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    (void)dpy;
    (void)surface;
    fk_logf("swap");
    return EGL_TRUE;
}

EGLContext eglGetCurrentContext(void) { return t_ctx; }
EGLDisplay eglGetCurrentDisplay(void) { return t_dpy; }
EGLSurface eglGetCurrentSurface(EGLint readdraw) { return readdraw == EGL_READ ? t_read : t_draw; }
EGLenum eglQueryAPI(void) { return t_api; }

EGLBoolean eglBindAPI(EGLenum api) {
    t_api = api;
    return EGL_TRUE;
}

EGLBoolean eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    check_ctx(ctx, "eglMakeCurrent");
    if (ctx != EGL_NO_CONTEXT && ((const fk_ctx*)ctx)->dpy != dpy) {
        fk_violation("eglMakeCurrent with a context of another display");
        return EGL_FALSE;
    }
    t_dpy = ctx == EGL_NO_CONTEXT ? EGL_NO_DISPLAY : dpy;
    t_ctx = ctx;
    t_draw = draw;
    t_read = read;
    return EGL_TRUE;
}

EGLBoolean eglInitialize(EGLDisplay dpy, EGLint* major, EGLint* minor) {
    (void)dpy;
    if (major) *major = 1;
    if (minor) *minor = 5;
    fk_logf("egl-initialize");
    return EGL_TRUE;
}

EGLint eglGetError(void) { return EGL_SUCCESS; }

const char* eglQueryString(EGLDisplay dpy, EGLint name) {
    if (dpy == EGL_NO_DISPLAY)
        return s_surfaceless ? "EGL_EXT_client_extensions EGL_MESA_platform_surfaceless" : "EGL_EXT_client_extensions";
    if (name == EGL_EXTENSIONS && s_no_surfaceless)
        return "EGL_EXT_image_dma_buf_import EGL_EXT_image_dma_buf_import_modifiers EGL_KHR_no_config_context";
    if (name == EGL_EXTENSIONS && !s_dma_buf) return "EGL_KHR_surfaceless_context EGL_KHR_no_config_context";
    if (name == EGL_EXTENSIONS)
        return "EGL_KHR_surfaceless_context EGL_EXT_image_dma_buf_import EGL_EXT_image_dma_buf_import_modifiers "
               "EGL_KHR_no_config_context";
    if (name == EGL_VERSION) return "1.5 fake";
    return "";
}

EGLBoolean eglChooseConfig(EGLDisplay dpy, const EGLint* attrib_list, EGLConfig* configs, EGLint config_size,
                           EGLint* num_config) {
    (void)dpy;
    (void)attrib_list;
    if (configs != NULL && config_size > 0) configs[0] = (EGLConfig)&s_config_obj;
    if (num_config) *num_config = 1;
    return EGL_TRUE;
}

EGLContext eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint* attrib_list) {
    int version = 1, i;
    (void)config;
    check_ctx(share_context, "eglCreateContext's share context");
    for (i = 0; attrib_list && attrib_list[i] != EGL_NONE; i += 2)
        if (attrib_list[i] == EGL_CONTEXT_CLIENT_VERSION) version = attrib_list[i + 1];
    return (EGLContext)new_ctx(dpy, version);
}

EGLBoolean eglDestroyContext(EGLDisplay dpy, EGLContext ctx) {
    fk_ctx* c = (fk_ctx*)ctx;
    (void)dpy;
    if (ctx == EGL_NO_CONTEXT) return EGL_FALSE;
    check_ctx(ctx, "eglDestroyContext");
    c->dead = 1; /* kept, so a later use is reported rather than a crash */
    return EGL_TRUE;
}

EGLBoolean eglQueryContext(EGLDisplay dpy, EGLContext ctx, EGLint attribute, EGLint* value) {
    const fk_ctx* c = (const fk_ctx*)ctx;
    (void)dpy;
    if (ctx == EGL_NO_CONTEXT || value == NULL) return EGL_FALSE;
    if (attribute == EGL_CONTEXT_CLIENT_TYPE) {
        *value = EGL_OPENGL_ES_API;
        return EGL_TRUE;
    }
    if (attribute == EGL_CONTEXT_CLIENT_VERSION) {
        *value = c->version;
        return EGL_TRUE;
    }
    return EGL_FALSE;
}

EGLBoolean eglQuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint* value) {
    (void)dpy;
    (void)surface;
    if (value == NULL) return EGL_FALSE;
    if (attribute == EGL_WIDTH) *value = 640;
    else if (attribute == EGL_HEIGHT) *value = 480;
    else return EGL_FALSE;
    return EGL_TRUE;
}

/* ---- Extension entry points ------------------------------------------------------------------- */

static EGLImageKHR fk_create_image(EGLDisplay dpy, EGLContext ctx, EGLenum target, EGLClientBuffer buffer,
                                   const EGLint* attrib_list) {
    fk_img* img;
    (void)ctx;
    (void)buffer;
    (void)attrib_list;
    if (target != EGL_LINUX_DMA_BUF_EXT) return EGL_NO_IMAGE_KHR;
    img = (fk_img*)calloc(1, sizeof(*img));
    if (img == NULL) return EGL_NO_IMAGE_KHR;
    img->magic = MAGIC_IMG;
    img->gen = s_gen;
    img->dpy = dpy;
    return (EGLImageKHR)img;
}

static void check_img(const void* image, EGLDisplay dpy, const char* what) {
    const fk_img* img = (const fk_img*)image;
    if (img == NULL || img->magic != MAGIC_IMG) {
        fk_violation("%s with something that is not an image", what);
    } else if (img->dead) {
        fk_violation("%s with a destroyed image", what);
    } else if (img->gen != s_gen) {
        fk_violation("%s with an image of a terminated display", what);
    } else if (img->dpy != dpy) {
        fk_violation("%s with an image of another display", what);
    }
}

static EGLBoolean fk_destroy_image(EGLDisplay dpy, EGLImageKHR image) {
    check_img(image, dpy, "eglDestroyImageKHR");
    if (image != EGL_NO_IMAGE_KHR) ((fk_img*)image)->dead = 1;
    return EGL_TRUE;
}

static void fk_image_target_texture(GLenum target, GLeglImageOES image) {
    (void)target;
    check_img(image, t_dpy, "glEGLImageTargetTexture2DOES");
}

static void fk_image_target_renderbuffer(GLenum target, GLeglImageOES image) {
    (void)target;
    check_img(image, t_dpy, "glEGLImageTargetRenderbufferStorageOES");
}

static EGLDisplay fk_platform_display(EGLenum platform, void* native, const EGLint* attrib_list) {
    (void)native;
    (void)attrib_list;
    return platform == 0x31DD && s_surfaceless ? (EGLDisplay)&s_own_display_obj : EGL_NO_DISPLAY;
}

/* What the fake GPU reads: linear and the fake AFBC modifier. */
static EGLBoolean fk_query_modifiers(EGLDisplay dpy, EGLint format, EGLint max, EGLuint64KHR* mods, EGLBoolean* external,
                                     EGLint* count) {
    static const EGLuint64KHR kMods[2] = {0, FK_AFBC_MOD};
    EGLint i;
    (void)dpy;
    (void)format;
    for (i = 0; i < 2 && i < max; i++) {
        mods[i] = kMods[i];
        if (external) external[i] = EGL_FALSE;
    }
    *count = 2;
    return EGL_TRUE;
}

__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* procname) {
    if (procname == NULL) return NULL;
    if (strcmp(procname, "eglGetPlatformDisplayEXT") == 0)
        return (__eglMustCastToProperFunctionPointerType)fk_platform_display;
    if (strcmp(procname, "eglQueryDmaBufModifiersEXT") == 0)
        return (__eglMustCastToProperFunctionPointerType)fk_query_modifiers;
    if (strcmp(procname, "eglCreateImageKHR") == 0) return (__eglMustCastToProperFunctionPointerType)fk_create_image;
    if (strcmp(procname, "eglDestroyImageKHR") == 0) return (__eglMustCastToProperFunctionPointerType)fk_destroy_image;
    if (strcmp(procname, "glEGLImageTargetTexture2DOES") == 0)
        return (__eglMustCastToProperFunctionPointerType)fk_image_target_texture;
    if (strcmp(procname, "glEGLImageTargetRenderbufferStorageOES") == 0)
        return (__eglMustCastToProperFunctionPointerType)fk_image_target_renderbuffer;
    return NULL;
}
