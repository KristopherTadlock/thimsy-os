/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The global shader pass inside the game (docs/linux/global-shaders.md 3.1, 3.3, 5.1).
 *
 * Path S1, at the game's flip: the game's framebuffer is imported as a texture (EGLImage from its
 * dma-buf, cached per framebuffer); the hook's own surfaceless GLES context on the game's
 * EGLDisplay runs the bundle into one of three scanout buffers allocated on the game's GBM device
 * in the game buffer's format and modifier; the flip goes out with that buffer. The game's EGL
 * context and surfaces are saved before and made current again after, so no game GL state is
 * touched. No CPU wait: glFlush, and the dma-buf's implicit fences order the work.
 *
 * Path S2, at the game's eglSwapBuffers, in the game's context: framebuffer 0 is copied into a
 * texture, the bundle draws back into framebuffer 0, and every piece of GL state touched is put
 * back, as MangoHud does.
 *
 * The pixel grid's passes (slang-global-shaders.md 7.3.2) run on both paths: on S1 in the hook's
 * frame context, on S2 in the game's context on the copy, with the same non-blocking readback and the
 * same worker (CU-GRID-1). On GLES 2 only Pass C's resampling runs (CU-GRID-2).
 *
 * SHADE-CHAIN: a custom bundle is sys.thimsy.shader.bundle's "<target>:<key>" under the shader cache
 * (slang-global-shaders.md 4.11); the effective target is the shared rule's (Apply To, the bundle's
 * own target, surface), and a change of it starts the chain's state over (9.7). On path S1 a custom
 * preset follows the game's plane (7.2): surface takes the SRC rectangle and draws it at the CRTC
 * size, composition draws the picture as the display shows it over the whole mode, and the commit's
 * SRC and CRTC are rewritten for the scanout buffer (interpose.c adds them). A preset on Just Games on
 * a GPU with no float colour buffers is published as no_float_buffers, not only logged.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h> /* O_RDWR, which xf86drm.h's DRM_RDWR names */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <drm_fourcc.h>

#include "shell/hook.h"
#include "thimsy/shade_store.h"

/* ---- Extension entry points ------------------------------------------------------------------- */

static PFNEGLCREATEIMAGEKHRPROC p_eglCreateImageKHR;
static PFNEGLDESTROYIMAGEKHRPROC p_eglDestroyImageKHR;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC p_glEGLImageTargetTexture2DOES;
static PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC p_glEGLImageTargetRenderbufferStorageOES;
static int s_have_modifiers; /* EGL_EXT_image_dma_buf_import_modifiers */

static int has_word(const char* list, const char* word) {
    size_t n = strlen(word);
    const char* p = list;
    if (list == NULL) return 0;
    while ((p = strstr(p, word)) != NULL) {
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0')) return 1;
        p += n;
    }
    return 0;
}

/* ---- State the frame path keeps --------------------------------------------------------------- */

static char s_params[sizeof(tp_g.param_file)]; /* the frame path's copy of .shader_params */
static size_t s_params_len;
static char s_failed_dir[512];                 /* a bundle that failed; not retried until settings change */
static char s_last_report[256];
static ts_chain* s_dead_chains[4];             /* destroyed when the frame context is next current */
static GLuint s_dead_textures[TP_FB_MAX * 2];
static int s_dead_texture_count;
static tp_scanout s_retired[TP_RING];          /* an old ring, freed after the next flip */
static int s_retired_count;
static EGLDisplay s_context_failed = EGL_NO_DISPLAY; /* no hook context on it: not tried again until a teardown */
static int s_unknown_fbs;    /* path S1: the game's frames in a row whose framebuffer cannot be read */
#define UNKNOWN_FBS_MAX 30
/* The turned copy's old ring, in slots of its own: sharing the shader's, a size change with both on
 * found them full and removed the turned buffer the plane was still showing. */
static tp_scanout s_turn_retired[TP_RING];
static int s_turn_retired_count;
static int64_t s_retired_at;
static long s_budget_px = -1;
/* The pixel grid on path S2: its passes in the game's context (tp_g.s2_ctx), made there. */
static ts_grid* s_s2_grid;
static int s_s2_grid_unavailable;
static int s_grid_y_up = -1; /* the path the detector's state is for: 0 S1, 1 S2 */
static uint32_t s_grid_paced; /* the generation tp_g.grid_pace and grid_frame count for */
/* The effective target the chain last ran for (custom types); a change resets the chain (9.7). */
static gs_target_choice s_target_used = GS_TARGET_PRESET;
/* The geometry the last shaded game frame was drawn with (7.2): a re-shade keeps it, since its
 * commit changes only the plane's framebuffer. */
static int s_geom_valid;
static scp_geometry s_geom_committed;
/* The mode behind the game's plane, read once per plane and rectangle (drmModeGetPlane and
 * drmModeGetCrtc), never per frame. */
static uint32_t s_mode_plane;
static uint64_t s_mode_rect[4];
static int s_mode_w, s_mode_h;
static int64_t s_mode_retry_ns; /* a failed read is tried again from here */
static int s_rotated_rect_logged;
static const char* s_cache_root;

static long budget_px(void) {
    /* A custom chain's targets are capped per device (global-shaders.md 10.1): 32 MB of RGBA8 on
     * devices with up to 1.5 GiB, four times that above (guess until SH-10). */
    if (s_budget_px < 0) {
        FILE* f = fopen("/proc/meminfo", "r");
        long kb = 0;
        if (f) {
            if (fscanf(f, "MemTotal: %ld kB", &kb) != 1) kb = 0;
            fclose(f);
        }
        s_budget_px = (kb > 0 && kb <= 1572864) ? (32L << 20) / 4 : (128L << 20) / 4;
    }
    return s_budget_px;
}

/* ---- Contexts --------------------------------------------------------------------------------- */

typedef struct {
    EGLDisplay dpy;
    EGLContext ctx;
    EGLSurface draw, read;
    EGLenum api;
} egl_saved;

static void free_dead_locked(void);

/* Makes the hook's frame context current, saving the game's. */
static int make_current(egl_saved* sv) {
    sv->api = eglQueryAPI();
    sv->dpy = eglGetCurrentDisplay();
    sv->ctx = eglGetCurrentContext();
    sv->draw = eglGetCurrentSurface(EGL_DRAW);
    sv->read = eglGetCurrentSurface(EGL_READ);
    eglBindAPI(EGL_OPENGL_ES_API);
    if (!eglMakeCurrent(tp_g.gl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, tp_g.ctx)) {
        eglBindAPI(sv->api);
        return 0;
    }
    free_dead_locked();
    return 1;
}

static void restore_current(const egl_saved* sv) {
    if (sv->ctx != EGL_NO_CONTEXT)
        eglMakeCurrent(sv->dpy, sv->draw, sv->read, sv->ctx);
    else
        eglMakeCurrent(tp_g.gl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglBindAPI(sv->api);
}

/* Nothing is left half made: every caller (the shader, the turned copy, a sample, a shot) may rely on a
 * context that exists, with its entry points and caps. */
static int context_failed(const char* why) {
    if (tp_g.compile_ctx != EGL_NO_CONTEXT) eglDestroyContext(tp_g.gl_dpy, tp_g.compile_ctx);
    if (tp_g.ctx != EGL_NO_CONTEXT) eglDestroyContext(tp_g.gl_dpy, tp_g.ctx);
    tp_g.ctx = tp_g.compile_ctx = EGL_NO_CONTEXT;
    s_context_failed = tp_g.gl_dpy;
    tp_shade_demote(&tp_g.shade, TP_PATH_S2, why);
    return 0;
}

/* ---- The hook's own display ------------------------------------------------------------------------
 *
 * A Vulkan program has no EGL display to share. Where the hook turns its frames by a copy, shades them or
 * takes a screenshot of them, it makes a display with no window system (EGL_MESA_platform_surfaceless) for
 * its contexts, and a GBM device on an open of the card of its own for its buffers: nothing is made on the
 * program's descriptor but the framebuffers. Made when first needed; tp_g.dpy stays the game's own, so what
 * depends on the game having one (path (c), path S2) is unchanged. */

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif

static EGLDisplay s_own_dpy = EGL_NO_DISPLAY; /* kept once made: a program may share it by now */
static int s_own_failed;
static int s_own_card = -1;
static struct gbm_device* s_own_gbm;

static EGLDisplay own_display(void) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC get;
    EGLint major = 0, minor = 0;
    EGLDisplay d;
    if (s_own_dpy != EGL_NO_DISPLAY || s_own_failed) return s_own_dpy;
    s_own_failed = 1;
    if (!has_word(eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS), "EGL_MESA_platform_surfaceless")) {
        tp_log("the hook's own GL: EGL has no surfaceless platform");
        return EGL_NO_DISPLAY;
    }
    get = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    d = get != NULL ? get(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
    if (d == EGL_NO_DISPLAY || !eglInitialize(d, &major, &minor)) {
        tp_log("the hook's own GL: no surfaceless display (0x%x)", (unsigned)eglGetError());
        return EGL_NO_DISPLAY;
    }
    s_own_failed = 0;
    s_own_dpy = d;
    return d;
}

/* The hook's GBM device: on its own open of the card fd is a descriptor of, which is never the master.
 * NULL where the card cannot be opened (a lease whose node is not there): dumb buffers then. */
static struct gbm_device* own_gbm(int fd) {
    char* name;
    if (s_own_gbm != NULL) return s_own_gbm;
    if (!tp_g.own_gl || s_own_card == -2 || tp_real.gbm_create_device == NULL) return NULL;
    name = drmGetDeviceNameFromFd2(fd);
    s_own_card = name != NULL && tp_real.open != NULL ? tp_real.open(name, O_RDWR | O_CLOEXEC) : -1;
    free(name);
    if (s_own_card >= 0) {
        drmDropMaster(s_own_card); /* an open with no master about would have made it one */
        s_own_gbm = tp_real.gbm_create_device(s_own_card);
        if (s_own_gbm == NULL) {
            close(s_own_card);
            s_own_card = -1;
        }
    }
    if (s_own_gbm == NULL) {
        s_own_card = -2; /* not tried again until the next program */
        tp_log("the hook's own GL: no GBM device on the card: linear buffers");
    }
    return s_own_gbm;
}

static void own_gbm_free(void) {
    if (s_own_gbm != NULL && tp_real.gbm_device_destroy != NULL) tp_real.gbm_device_destroy(s_own_gbm);
    if (s_own_card >= 0) close(s_own_card);
    s_own_gbm = NULL;
    s_own_card = -1;
}

static void wake_thread(void) {
    uint64_t one = 1;
    if (tp_g.wake_fd >= 0 && write(tp_g.wake_fd, &one, sizeof(one)) < 0) {
    }
}

static int ensure_context(void) {
    static const EGLint kAttribs3[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    static const EGLint kAttribs2[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    const char* exts;
    EGLenum api;
    egl_saved sv;
    if (tp_g.ctx != EGL_NO_CONTEXT) return 1;
    tp_g.gl_dpy = tp_g.dpy != EGL_NO_DISPLAY || !tp_g.own_gl ? tp_g.dpy : own_display();
    if (tp_g.gl_dpy == EGL_NO_DISPLAY || tp_g.gl_dpy == s_context_failed) return 0;
    exts = eglQueryString(tp_g.gl_dpy, EGL_EXTENSIONS);
    if (!has_word(exts, "EGL_KHR_surfaceless_context") || !has_word(exts, "EGL_EXT_image_dma_buf_import"))
        return context_failed("EGL lacks surfaceless contexts or dma-buf import");
    p_eglCreateImageKHR = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    p_eglDestroyImageKHR = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    p_glEGLImageTargetTexture2DOES =
        (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    p_glEGLImageTargetRenderbufferStorageOES =
        (PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC)eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES");
    if (!p_eglCreateImageKHR || !p_eglDestroyImageKHR || !p_glEGLImageTargetTexture2DOES ||
        !p_glEGLImageTargetRenderbufferStorageOES)
        return context_failed("EGLImage entry points missing");
    s_have_modifiers = has_word(exts, "EGL_EXT_image_dma_buf_import_modifiers");
    if (has_word(exts, "EGL_KHR_no_config_context")) {
        tp_g.config = (EGLConfig)0; /* EGL_NO_CONFIG_KHR */
    } else {
        static const EGLint kChoose[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
        EGLint n = 0;
        if (!eglChooseConfig(tp_g.gl_dpy, kChoose, &tp_g.config, 1, &n) || n < 1)
            return context_failed("no EGL config for the hook's context");
    }
    api = eglQueryAPI();
    eglBindAPI(EGL_OPENGL_ES_API);
    tp_g.ctx = eglCreateContext(tp_g.gl_dpy, tp_g.config, EGL_NO_CONTEXT, kAttribs3);
    if (tp_g.ctx == EGL_NO_CONTEXT) tp_g.ctx = eglCreateContext(tp_g.gl_dpy, tp_g.config, EGL_NO_CONTEXT, kAttribs2);
    if (tp_g.ctx != EGL_NO_CONTEXT) {
        tp_g.compile_ctx = eglCreateContext(tp_g.gl_dpy, tp_g.config, tp_g.ctx, kAttribs3);
        if (tp_g.compile_ctx == EGL_NO_CONTEXT)
            tp_g.compile_ctx = eglCreateContext(tp_g.gl_dpy, tp_g.config, tp_g.ctx, kAttribs2);
    }
    eglBindAPI(api);
    if (tp_g.ctx == EGL_NO_CONTEXT || tp_g.compile_ctx == EGL_NO_CONTEXT)
        return context_failed("cannot create the hook's GLES context");
    if (!make_current(&sv)) return context_failed("cannot make the hook's context current");
    ts_gl_caps_query(&tp_g.caps);
    restore_current(&sv);
    tp_g.shade.resources_live = 1;
    /* The game's first swap asked for the preset before there was a context to compile it in: the thread
     * found none and went back to sleep, and a frame asks only once. */
    if (tp_g.wanted_dir[0]) wake_thread();
    tp_log("context: GLES %d.%d", tp_g.caps.gles_major, tp_g.caps.gles_minor);
    return 1;
}

void tp_shade_own_allow_locked(void) { tp_g.own_gl = 1; }

int tp_shade_own_begin_locked(int fd) {
    (void)fd;
    tp_g.own_gl = 1;
    return ensure_context();
}

void tp_shade_own_end_locked(void) {
    if (tp_g.ctx != EGL_NO_CONTEXT && tp_g.gl_dpy == s_own_dpy) tp_shade_free_locked();
    tp_g.own_gl = 0;
}

int tp_shade_import_mods_locked(uint32_t format, uint64_t* out, int max) {
    PFNEGLQUERYDMABUFMODIFIERSEXTPROC query;
    EGLuint64KHR mods[64];
    EGLBoolean external[64];
    EGLint n = 0;
    int i, k = 0;
    if (!ensure_context() || !s_have_modifiers) return 0;
    query = (PFNEGLQUERYDMABUFMODIFIERSEXTPROC)eglGetProcAddress("eglQueryDmaBufModifiersEXT");
    if (query == NULL || !query(tp_g.gl_dpy, (EGLint)format, 64, mods, external, &n)) return 0;
    for (i = 0; i < n && i < 64 && k < max; i++)
        if (!external[i]) out[k++] = mods[i];
    return k;
}

/* ---- Deferred frees (they need the frame context) --------------------------------------------- */

static void free_scanout(tp_scanout* s);

static void free_dead_locked(void) {
    int i;
    for (i = 0; i < 4; i++) {
        if (s_dead_chains[i]) ts_chain_destroy(s_dead_chains[i]);
        s_dead_chains[i] = NULL;
    }
    if (s_dead_texture_count) glDeleteTextures(s_dead_texture_count, s_dead_textures);
    s_dead_texture_count = 0;
}

static void bury_chain(ts_chain* c) {
    int i;
    if (c == NULL) return;
    for (i = 0; i < 4; i++) {
        if (s_dead_chains[i] == NULL) {
            s_dead_chains[i] = c;
            return;
        }
    }
    ts_chain_forget(c); /* never expected: four chains replaced between two frames */
}

/* ---- Settings and the wanted bundle ----------------------------------------------------------- */

static const char* builtin_root(void) {
    const char* d = getenv("THIMSY_SHADERS_DIR");
    return d && *d ? d : "/usr/share/thimsy/shaders/builtin";
}

/* The folder the settings name: a built-in's in the image, a custom preset's bundle in the cache. */
static void wanted_dir(char* out, size_t cap) {
    if (gs_type_is_custom(tp_g.settings.type)) {
        if (s_cache_root == NULL) s_cache_root = ts_shader_cache_root(NULL); /* read once, not per frame */
        ts_bundle_dir(&tp_g.settings, s_cache_root, out, cap);
    } else {
        snprintf(out, cap, "%s/%s", builtin_root(), gs_type_name(tp_g.settings.type));
    }
}

/* The chain that draws the game's frames: S2's in the game's context, else S1's. NULL before it is
 * built. */
static const ts_chain* running_chain(void) { return tp_g.shade.path == TP_PATH_S2 ? tp_g.s2_chain : tp_g.chain; }

/* The bundle's own target into the settings (the effective target's second place, 3.6), from the
 * chain that runs, or none. */
static void apply_own_target_locked(void) {
    const ts_chain* chain = running_chain();
    gs_target_resolved own;
    if (gs_type_is_custom(tp_g.settings.type) && chain && ts_manifest_own_target(ts_chain_manifest(chain), &own))
        ts_settings_set_own_target(&tp_g.settings, &own);
    else
        ts_settings_set_own_target(&tp_g.settings, NULL);
}

/* A change of the effective target starts the chain's history, feedback and timing over (9.7): its
 * Original and viewport mean something else now. The programs stay. The chain's context is current. */
static void follow_target_locked(ts_chain* chain) {
    const gs_target_choice t = gs_type_is_custom(tp_g.settings.type) ? ts_target_effective(&tp_g.settings).target
                                                                     : GS_TARGET_PRESET;
    if (t == s_target_used) return;
    if (s_target_used != GS_TARGET_PRESET && chain) ts_chain_reset(chain);
    s_target_used = t;
}

static void report_locked(void);

/* GRID-FLOATNOTE: a custom preset on Just Games where the native pixels cannot be detected because the
 * GPU has no float colour buffers (or is GLES 2) runs on the game's own pixels and says so in its
 * status (no_float_buffers, CU-SHADERC-8), not only in the log. Cleared when that no longer holds. */
static void native_status_locked(int unavailable, const ts_gl_caps* caps) {
    if (unavailable) {
        if (tp_g.shade.status != GS_STATUS_OK) return;
        tp_g.shade.status = GS_STATUS_NO_FLOAT_BUFFERS;
        snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "%s",
                 caps->gles_major < 3 ? "GLES 2: the game's own pixels" : "no float colour buffers: the game's own pixels");
        report_locked();
    } else if (tp_g.shade.status == GS_STATUS_NO_FLOAT_BUFFERS) {
        tp_g.shade.status = GS_STATUS_OK;
        snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "%s", tp_g.chain ? ts_chain_note(tp_g.chain) : "");
        report_locked();
    }
}

static void report_locked(void) {
    char line[256];
    tp_shade_report_line(&tp_g.shade, line, sizeof(line));
    if (strcmp(line, s_last_report) != 0) {
        snprintf(s_last_report, sizeof(s_last_report), "%s", line);
        tp_overlay_send(line);
        tp_log("%s", line);
    }
}

/* chain draws the bundle that is chosen: an earlier failure is not its. */
static void status_ok_locked(const ts_chain* chain) {
    if (tp_g.shade.status == GS_STATUS_OK) return;
    tp_g.shade.status = GS_STATUS_OK;
    snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "%s", ts_chain_note(chain));
}

/* A frame was drawn: a chain that was over the budget at another size is not any more. */
static void budget_status_clear_locked(const ts_chain* chain) {
    if (tp_g.shade.status != GS_STATUS_PASSES) return;
    status_ok_locked(chain);
    report_locked();
}

static void update_params_locked(void) {
    const ts_chain* chain = running_chain();
    const ts_manifest* m;
    if (chain == NULL) return;
    m = ts_chain_manifest(chain);
    ts_param_values_from_store(m, &tp_g.store, tp_g.param_values);
    ts_param_file_apply(m, s_params, s_params_len, tp_g.param_values);
}

int tp_shade_refresh_locked(void) {
    const char* why;
    char want[sizeof(tp_g.wanted_dir)];
    int on, changed = 0;
    pthread_mutex_lock(&tp_g.settings_lock);
    if (tp_g.settings_used != tp_g.settings_gen) {
        tp_g.store = tp_g.store_staged;
        memcpy(s_params, tp_g.param_file, tp_g.param_file_len);
        s_params_len = tp_g.param_file_len;
        tp_g.settings_used = tp_g.settings_gen;
        pthread_mutex_unlock(&tp_g.settings_lock);
        ts_settings_read(&tp_g.store, &tp_g.settings);
        apply_own_target_locked();
        s_failed_dir[0] = '\0';
        update_params_locked();
        changed = 1;
    } else {
        pthread_mutex_unlock(&tp_g.settings_lock);
    }
    on = tp_shade_wanted(&tp_g.settings, &why);
    want[0] = '\0';
    if (on) {
        wanted_dir(want, sizeof(want));
    } else if (gs_type_is_custom(tp_g.settings.type) && tp_g.settings.enabled) {
        snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "%s", why);
    }
    if (strcmp(want, tp_g.chain_dir) != 0 && strcmp(want, tp_g.pending_dir) != 0 && strcmp(want, s_failed_dir) != 0) {
        if (strcmp(want, tp_g.wanted_dir) != 0) {
            snprintf(tp_g.wanted_dir, sizeof(tp_g.wanted_dir), "%s", want);
            if (want[0]) wake_thread();
        }
    } else if (!want[0] || strcmp(want, tp_g.chain_dir) == 0) {
        /* Off as well: "" is also the empty pending_dir and s_failed_dir, and a preset that failed would
         * be compiled again at every wake of the thread. */
        tp_g.wanted_dir[0] = '\0';
    }
    /* Back from a bundle that failed to the one that still draws. */
    if (changed && want[0] && running_chain() != NULL &&
        (tp_g.shade.status == GS_STATUS_COMPILE_FAIL || tp_g.shade.status == GS_STATUS_PARSE_FAIL ||
         tp_g.shade.status == GS_STATUS_UNSUPPORTED) &&
        strcmp(want, tp_g.shade.path == TP_PATH_S2 ? tp_g.s2_dir : tp_g.chain_dir) == 0)
        status_ok_locked(running_chain());
    report_locked();
    return on;
}

/* Takes a chain the watch thread compiled for the bundle now wanted (frame context current). */
static void adopt_pending_locked(void) {
    char want[sizeof(tp_g.wanted_dir)];
    if (tp_g.pending_chain == NULL) return;
    wanted_dir(want, sizeof(want));
    if (strcmp(tp_g.pending_dir, want) != 0) return; /* compiled for a type no longer chosen */
    bury_chain(tp_g.chain);
    tp_g.chain = tp_g.pending_chain;
    snprintf(tp_g.chain_dir, sizeof(tp_g.chain_dir), "%s", tp_g.pending_dir);
    tp_g.pending_chain = NULL;
    tp_g.pending_dir[0] = '\0';
    free_dead_locked();
    apply_own_target_locked();
    s_target_used = gs_type_is_custom(tp_g.settings.type) ? ts_target_effective(&tp_g.settings).target : GS_TARGET_PRESET;
    update_params_locked();
}

/* tp_g.lock held: the settings still name dir, for path S1's chain. A bundle left behind while it
 * compiled says nothing about the one chosen now. */
static int still_wanted(const char* dir) {
    char want[sizeof(tp_g.wanted_dir)];
    if (tp_g.shade.path != TP_PATH_S1) return 0;
    wanted_dir(want, sizeof(want));
    return strcmp(want, dir) == 0;
}

void tp_shade_compile_on_thread(const char* dir) {
    EGLContext cctx;
    EGLDisplay dpy;
    ts_gl_caps caps;
    ts_bundle* b;
    ts_chain* chain;
    char err[512];
    const char* debug_dir = NULL;
    gs_status load_status = GS_STATUS_OK, create_status = GS_STATUS_OK;
    uint32_t gen;
    pthread_mutex_lock(&tp_g.lock);
    if (strcmp(dir, tp_g.chain_dir) == 0 || strcmp(dir, tp_g.pending_dir) == 0 || strcmp(dir, s_failed_dir) == 0 ||
        tp_g.compile_ctx == EGL_NO_CONTEXT || tp_g.shade.path != TP_PATH_S1) { /* S2 builds its own at the swap */
        pthread_mutex_unlock(&tp_g.lock);
        return;
    }
    gen = tp_g.ctx_gen;
    cctx = tp_g.compile_ctx;
    dpy = tp_g.gl_dpy;
    caps = tp_g.caps;
    if (tp_g.settings.debug) {
        debug_dir = "/tmp/thimsy-shader-debug";
        mkdir(debug_dir, 0700);
    }
    pthread_mutex_unlock(&tp_g.lock);

    b = ts_bundle_load_ex(dir, &load_status, err, sizeof(err));
    if (b == NULL) {
        pthread_mutex_lock(&tp_g.lock);
        if (gen != tp_g.ctx_gen || !still_wanted(dir)) { /* the contexts went meanwhile: the next frame asks again */
            pthread_mutex_unlock(&tp_g.lock);
            return;
        }
        snprintf(s_failed_dir, sizeof(s_failed_dir), "%s", dir);
        /* parse_fail, or unsupported for a bundle format this build does not know (5.2). */
        tp_g.shade.status = load_status == GS_STATUS_UNSUPPORTED ? GS_STATUS_UNSUPPORTED : GS_STATUS_PARSE_FAIL;
        snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "%.*s", (int)sizeof(tp_g.shade.reason) - 1, err);
        report_locked();
        pthread_mutex_unlock(&tp_g.lock);
        return;
    }
    eglBindAPI(EGL_OPENGL_ES_API);
    chain = NULL;
    if (eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, cctx)) {
        chain = ts_chain_create_ex(b, &caps, debug_dir, &create_status, err, sizeof(err));
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    } else {
        snprintf(err, sizeof(err), "cannot make the compile context current");
    }
    pthread_mutex_lock(&tp_g.lock);
    if (gen != tp_g.ctx_gen) {
        /* The hook's contexts were destroyed while this compiled (the 10 s free, or the game tore its
         * display down): the chain's programs went with them, and a failure here is theirs, not the
         * bundle's. Nothing is published; the next frame asks again in the new contexts. */
        if (chain) ts_chain_forget(chain);
        pthread_mutex_unlock(&tp_g.lock);
        ts_bundle_free(b);
        return;
    }
    if (!still_wanted(dir)) {
        bury_chain(chain);
        pthread_mutex_unlock(&tp_g.lock);
        ts_bundle_free(b);
        return;
    }
    if (chain == NULL) {
        snprintf(s_failed_dir, sizeof(s_failed_dir), "%s", dir);
        /* compile_fail, or unsupported: no GLSL ES variant this context runs (4.7). */
        tp_g.shade.status = create_status == GS_STATUS_UNSUPPORTED ? GS_STATUS_UNSUPPORTED : GS_STATUS_COMPILE_FAIL;
        snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "%.*s", (int)sizeof(tp_g.shade.reason) - 1, err);
    } else {
        bury_chain(tp_g.pending_chain);
        tp_g.pending_chain = chain;
        snprintf(tp_g.pending_dir, sizeof(tp_g.pending_dir), "%s", dir);
        tp_g.shade.status = GS_STATUS_OK;
        tp_g.shade.status_passes = ts_bundle_manifest(b)->sb.pass_count;
        snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "%s", ts_chain_note(chain));
        if (strcmp(tp_g.wanted_dir, dir) == 0) tp_g.wanted_dir[0] = '\0';
        tp_shade_note_compiled(&tp_g.shade, tp_g.settings_used);
    }
    report_locked();
    pthread_mutex_unlock(&tp_g.lock);
    ts_bundle_free(b);
}

/* ---- Importing the game's framebuffers -------------------------------------------------------- */

static int tiled(int has_modifier, uint64_t modifier) {
    return has_modifier && modifier != DRM_FORMAT_MOD_LINEAR && modifier != DRM_FORMAT_MOD_INVALID;
}

/* An EGLImage of a dma-buf layout. fds[p] < 0 ends the planes. None for a tiled layout that this EGL
 * cannot be told of: it would be read, or drawn, as linear. */
static EGLImageKHR create_image(const int fds[4], uint32_t w, uint32_t h, uint32_t format, const uint32_t pitches[4],
                                const uint32_t offsets[4], uint64_t modifier, int has_modifier) {
    static const EGLint kFd[4] = {EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE2_FD_EXT,
                                  EGL_DMA_BUF_PLANE3_FD_EXT};
    static const EGLint kOffset[4] = {EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT,
                                      EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT};
    static const EGLint kPitch[4] = {EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT,
                                     EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT};
    static const EGLint kModLo[4] = {EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
                                     EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT};
    static const EGLint kModHi[4] = {EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT,
                                     EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT};
    EGLint a[64];
    int n = 0, p;
    if (tiled(has_modifier, modifier) && !s_have_modifiers) return EGL_NO_IMAGE_KHR;
    a[n++] = EGL_WIDTH;
    a[n++] = (EGLint)w;
    a[n++] = EGL_HEIGHT;
    a[n++] = (EGLint)h;
    a[n++] = EGL_LINUX_DRM_FOURCC_EXT;
    a[n++] = (EGLint)format;
    for (p = 0; p < 4 && fds[p] >= 0; p++) {
        a[n++] = kFd[p];
        a[n++] = fds[p];
        a[n++] = kOffset[p];
        a[n++] = (EGLint)offsets[p];
        a[n++] = kPitch[p];
        a[n++] = (EGLint)pitches[p];
        if (has_modifier && s_have_modifiers && modifier != DRM_FORMAT_MOD_INVALID) {
            a[n++] = kModLo[p];
            a[n++] = (EGLint)(modifier & 0xffffffffu);
            a[n++] = kModHi[p];
            a[n++] = (EGLint)(modifier >> 32);
        }
    }
    a[n++] = EGL_NONE;
    return p_eglCreateImageKHR(tp_g.gl_dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, (EGLClientBuffer)NULL, a);
}

static void close_handles(int fd, const tp_fb* fb) {
    int i, j;
    for (i = 0; i < 4; i++) {
        struct drm_gem_close gc;
        int dup = 0;
        if (fb->handles[i] == 0) continue;
        for (j = 0; j < i; j++) dup |= fb->handles[j] == fb->handles[i];
        if (dup) continue;
        memset(&gc, 0, sizeof(gc));
        gc.handle = fb->handles[i];
        drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &gc);
    }
}

/* The EGLImage and texture of a record; its GEM handles stay. */
static void drop_image(const tp_fb* fb) {
    if (fb->cookie != 0) {
        const int slot = (int)fb->cookie - 1;
        if (tp_g.fb_images[slot] != EGL_NO_IMAGE_KHR && p_eglDestroyImageKHR)
            p_eglDestroyImageKHR(tp_g.gl_dpy, tp_g.fb_images[slot]);
        tp_g.fb_images[slot] = EGL_NO_IMAGE_KHR;
        if (tp_g.fb_textures[slot] && s_dead_texture_count < (int)(sizeof(s_dead_textures) / sizeof(s_dead_textures[0])))
            s_dead_textures[s_dead_texture_count++] = tp_g.fb_textures[slot];
        tp_g.fb_textures[slot] = 0;
    }
}

void tp_shade_drop_import_locked(const tp_fb* fb) {
    drop_image(fb);
    if (fb->own_handles && tp_g.drm_fd >= 0) close_handles(tp_g.drm_fd, fb);
}

/* A framebuffer the game made before the hook saw it: DRM_IOCTL_MODE_GETFB2 gives its layout and
 * handles to the DRM master, which the game is (guess; SH-1 checks). */
static tp_fb* lookup_fb(int fd, uint32_t fb_id) {
    drmModeFB2Ptr info = drmModeGetFB2(fd, fb_id);
    tp_fb fb, dropped;
    tp_fb* rec;
    int i;
    if (info == NULL) return NULL;
    memset(&fb, 0, sizeof(fb));
    fb.fb_id = fb_id;
    fb.width = info->width;
    fb.height = info->height;
    fb.format = info->pixel_format;
    fb.has_modifier = (info->flags & DRM_MODE_FB_MODIFIERS) != 0;
    fb.modifier = info->modifier;
    for (i = 0; i < 4; i++) {
        fb.handles[i] = info->handles[i];
        fb.pitches[i] = info->pitches[i];
        fb.offsets[i] = info->offsets[i];
    }
    fb.own_handles = 1;
    drmModeFreeFB2(info);
    if (fb.handles[0] == 0) return NULL; /* not the master: no handles */
    rec = tp_fbtable_add(&tp_g.fbs, &fb, &dropped);
    if (dropped.in_use) tp_shade_drop_import_locked(&dropped);
    return rec;
}

/* The game framebuffer's texture in the frame context (current), importing it at first use. */
static GLuint fb_texture(int fd, tp_fb* fb) {
    int fds[4] = {-1, -1, -1, -1};
    int slot, p, q, whole = 1;
    EGLImageKHR img;
    GLuint tex = 0;
    if (fb->cookie != 0) return tp_g.fb_textures[fb->cookie - 1];
    slot = (int)(fb - tp_g.fbs.fbs);
    if (tp_g.own_gl && !fb->own_handles) {
        /* A Vulkan driver may have closed the handles it made the framebuffer with, and a closed handle's
         * number may name another buffer by now: the card gives new ones. */
        drmModeFB2Ptr info = drmModeGetFB2(fd, fb->fb_id);
        if (info != NULL && info->handles[0] != 0) {
            for (p = 0; p < 4; p++) fb->handles[p] = info->handles[p];
            fb->own_handles = 1;
        }
        if (info != NULL) drmModeFreeFB2(info);
    }
    for (p = 0; p < 4 && fb->handles[p] != 0 && whole; p++) {
        for (q = 0; q < p; q++) { /* planes of one buffer share its fd */
            if (fb->handles[q] != fb->handles[p]) continue;
            fds[p] = dup(fds[q]);
            break;
        }
        if (fds[p] < 0 && drmPrimeHandleToFD(fd, fb->handles[p], DRM_CLOEXEC | DRM_RDWR, &fds[p]) != 0) fds[p] = -1;
        whole = fds[p] >= 0; /* never a part of its planes */
    }
    img = whole && fds[0] >= 0 ? create_image(fds, fb->width, fb->height, fb->format, fb->pitches, fb->offsets,
                                              fb->modifier, fb->has_modifier)
                               : EGL_NO_IMAGE_KHR;
    for (p = 0; p < 4; p++)
        if (fds[p] >= 0) close(fds[p]); /* EGL holds its own reference */
    if (img == EGL_NO_IMAGE_KHR) return 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    p_glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, (GLeglImageOES)img);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (glGetError() != GL_NO_ERROR) {
        glDeleteTextures(1, &tex);
        p_eglDestroyImageKHR(tp_g.gl_dpy, img);
        return 0;
    }
    tp_g.fb_images[slot] = img;
    tp_g.fb_textures[slot] = tex;
    fb->cookie = (uintptr_t)slot + 1;
    return tex;
}

/* ---- The scanout buffers ---------------------------------------------------------------------- */

static struct gbm_device* gbm_for(int fd) {
    int i;
    for (i = 0; i < TP_GBM_MAX; i++)
        if (tp_g.gbms[i].gbm && tp_g.gbms[i].fd == fd) return tp_g.gbms[i].gbm;
    return NULL;
}

static uint32_t bpp_of(uint32_t format) {
    switch (format) {
        case DRM_FORMAT_RGB565:
        case DRM_FORMAT_XRGB1555:
        case DRM_FORMAT_ARGB1555: return 16;
        default: return 32;
    }
}

static void free_scanout(tp_scanout* s) {
    if (s->tex) glDeleteTextures(1, &s->tex);
    if (s->fbo) glDeleteFramebuffers(1, &s->fbo);
    if (s->renderbuffer) glDeleteRenderbuffers(1, &s->renderbuffer);
    if (s->image != EGL_NO_IMAGE_KHR && p_eglDestroyImageKHR) p_eglDestroyImageKHR(tp_g.gl_dpy, s->image);
    if (s->fb_id && tp_real.drmModeRmFB) tp_real.drmModeRmFB(tp_g.drm_fd, s->fb_id);
    if (s->bo) gbm_bo_destroy(s->bo);
    if (s->dumb_handle) {
        struct drm_mode_destroy_dumb dd;
        memset(&dd, 0, sizeof(dd));
        dd.handle = s->dumb_handle;
        drmIoctl(tp_g.drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    }
    memset(s, 0, sizeof(*s));
}

static void free_retired(void) {
    int i;
    for (i = 0; i < s_retired_count; i++) free_scanout(&s_retired[i]);
    s_retired_count = 0;
    for (i = 0; i < s_turn_retired_count; i++) free_scanout(&s_turn_retired[i]);
    s_turn_retired_count = 0;
}

/* Keeps an old ring's buffer until the next flip. With the slots full (a paused game re-shaded at one
 * size after another), the oldest that is not on screen goes at once. The context is current. */
static void retire(tp_scanout* slots, int* count, const tp_scanout* s) {
    if (*count == TP_RING) {
        int i = 0;
        while (i < TP_RING - 1 && slots[i].fb_id == tp_g.last_shown_fb) i++;
        free_scanout(&slots[i]);
        memmove(&slots[i], &slots[i + 1], sizeof(slots[0]) * (size_t)(TP_RING - 1 - i));
        (*count)--;
    }
    slots[(*count)++] = *s;
    s_retired_at = tp_now_ns();
}

static void free_ring(int keep_on_screen) {
    int i;
    for (i = 0; i < tp_g.ring_count; i++) {
        if (keep_on_screen && tp_g.shade.ring_on_screen) {
            /* One of them is on screen. Removing a framebuffer the plane shows would disable the
             * plane, so they go after the next flip has replaced it in the plane's state. */
            retire(s_retired, &s_retired_count, &tp_g.ring[i]);
        } else
            free_scanout(&tp_g.ring[i]);
        memset(&tp_g.ring[i], 0, sizeof(tp_g.ring[i]));
    }
    tp_g.ring_count = 0;
}

/* A scanout buffer of w x h in the game buffer's format and modifier (w x h is the game's size, or the
 * size 7.2's geometry draws at). list, when count is not 0: the modifiers the plane it goes on takes, for a
 * buffer that goes on another plane than the game's own would (the turned copy of a program whose turn the
 * hook owns, turn_kms.c). A buffer of the hook's own GBM device reaches the game's descriptor as a dma-buf. */
static int make_scanout(int fd, const tp_fb* game, uint32_t w, uint32_t h, tp_scanout* s, const uint64_t* list, int count) {
    /* On another screen's lease (Keep Running) the game's own device is left out: Mesa keeps a duplicate of the
     * first lease's descriptor, so the handles of what it makes may be that file's. */
    struct gbm_device* gbm = tp_g.moved.on ? NULL : gbm_for(fd);
    uint32_t handles[4] = {0, 0, 0, 0}, pitches[4] = {0, 0, 0, 0}, offsets[4] = {0, 0, 0, 0};
    uint64_t mods[4] = {0, 0, 0, 0};
    uint64_t modifier = DRM_FORMAT_MOD_LINEAR;
    int has_mod = 0;
    int fds[4] = {-1, -1, -1, -1};
    int game_tiled = tiled(game->has_modifier, game->modifier);
    int r, i, foreign = 0;
    memset(s, 0, sizeof(*s));
    if (gbm == NULL && (gbm = own_gbm(fd)) != NULL) foreign = 1;
    if (count > 0)
        for (i = 0, game_tiled = 1; i < count; i++)
            if (list[i] == DRM_FORMAT_MOD_LINEAR) game_tiled = 0; /* a linear one will do */
    if (gbm) {
        if (count > 0) {
            s->bo = gbm_bo_create_with_modifiers(gbm, w, h, game->format, list, (unsigned)count);
            if (s->bo == NULL && !game_tiled)
                s->bo = gbm_bo_create(gbm, w, h, game->format,
                                      GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
        } else if (game_tiled)
            s->bo = gbm_bo_create_with_modifiers(gbm, w, h, game->format, &game->modifier, 1);
        else
            s->bo = gbm_bo_create(gbm, w, h, game->format,
                                  GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING |
                                      (tp_g.moved.on || (game->has_modifier && game->modifier == DRM_FORMAT_MOD_LINEAR)
                                           ? GBM_BO_USE_LINEAR
                                           : 0));
        if (s->bo == NULL || gbm_bo_get_plane_count(s->bo) != 1) goto fail;
        handles[0] = gbm_bo_get_handle(s->bo).u32;
        pitches[0] = gbm_bo_get_stride(s->bo);
        offsets[0] = gbm_bo_get_offset(s->bo, 0);
        modifier = gbm_bo_get_modifier(s->bo);
        has_mod = (game->has_modifier || count > 0) && modifier != DRM_FORMAT_MOD_INVALID;
        /* Exported for writing too, which GBM's own export leaves out on a software driver: that one maps it. */
        if (drmPrimeHandleToFD(foreign ? s_own_card : fd, handles[0], DRM_CLOEXEC | DRM_RDWR, &fds[0]) != 0)
            fds[0] = gbm_bo_get_fd(s->bo);
        if (foreign && (fds[0] < 0 || drmPrimeFDToHandle(fd, fds[0], &handles[0]) != 0)) {
            foreign = 0; /* no handle of fd's was made */
            goto fail;
        }
    } else {
        /* No GBM device seen: a dumb buffer on the game's fd, as overlay.md 2A.3 does for the menu.
         * Dumb buffers are linear, so a tiled game buffer cannot be matched. */
        struct drm_mode_create_dumb cd;
        if (game_tiled) goto fail;
        memset(&cd, 0, sizeof(cd));
        cd.width = w;
        cd.height = h;
        cd.bpp = bpp_of(game->format);
        if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) != 0) goto fail;
        s->dumb_handle = cd.handle;
        handles[0] = cd.handle;
        pitches[0] = cd.pitch;
        if (drmPrimeHandleToFD(fd, cd.handle, DRM_CLOEXEC | DRM_RDWR, &fds[0]) != 0) fds[0] = -1;
    }
    if (fds[0] < 0) goto fail;
    mods[0] = modifier;
    if (tp_real.drmModeAddFB2WithModifiers && has_mod)
        r = tp_real.drmModeAddFB2WithModifiers(fd, w, h, game->format, handles, pitches, offsets, mods, &s->fb_id,
                                               DRM_MODE_FB_MODIFIERS);
    else if (tp_real.drmModeAddFB2 && !tiled(has_mod, modifier))
        r = tp_real.drmModeAddFB2(fd, w, h, game->format, handles, pitches, offsets, &s->fb_id, 0);
    else
        r = -ENOSYS;
    if (foreign) { /* the framebuffer keeps the buffer */
        struct drm_gem_close gc;
        memset(&gc, 0, sizeof(gc));
        gc.handle = handles[0];
        drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &gc);
    }
    if (r != 0) {
        s->fb_id = 0;
        goto fail;
    }
    s->image = create_image(fds, w, h, game->format, pitches, offsets, modifier, has_mod);
    close(fds[0]);
    fds[0] = -1;
    if (s->image == EGL_NO_IMAGE_KHR) goto fail;
    glGenRenderbuffers(1, &s->renderbuffer);
    glBindRenderbuffer(GL_RENDERBUFFER, s->renderbuffer);
    p_glEGLImageTargetRenderbufferStorageOES(GL_RENDERBUFFER, (GLeglImageOES)s->image);
    glGenFramebuffers(1, &s->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, s->renderbuffer);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) goto fail;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return 1;
fail:
    if (fds[0] >= 0) close(fds[0]);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    free_scanout(s);
    return 0;
}

static int ensure_ring(int fd, const tp_fb* game, uint32_t w, uint32_t h) {
    int i;
    if (tp_g.ring_count == TP_RING && tp_g.ring_w == w && tp_g.ring_h == h &&
        tp_g.ring_format == game->format && tp_g.ring_modifier == (game->has_modifier ? game->modifier : DRM_FORMAT_MOD_INVALID))
        return 1;
    free_ring(1);
    for (i = 0; i < TP_RING; i++) {
        if (!make_scanout(fd, game, w, h, &tp_g.ring[i], NULL, 0)) {
            free_ring(0);
            return 0;
        }
        tp_g.ring_count++;
    }
    tp_g.ring_w = w;
    tp_g.ring_h = h;
    tp_g.ring_format = game->format;
    tp_g.ring_modifier = game->has_modifier ? game->modifier : DRM_FORMAT_MOD_INVALID;
    tp_g.ring_next = 0;
    return 1;
}

/* ---- The game's plane (slang-global-shaders.md 7.2) -------------------------------------------- */

void tp_shade_note_rect_locked(uint32_t plane, int i, uint32_t prop_id, uint64_t value) {
    if (i < 0 || i >= 8) return;
    if (plane != tp_g.plane_rect_plane) { /* another primary: what was known is not its */
        tp_g.plane_rect_plane = plane;
        tp_g.plane_rect_mask = 0;
    }
    tp_g.plane_rect_props[i] = prop_id;
    tp_g.plane_rect[i] = value;
    tp_g.plane_rect_mask |= 1u << i;
}

int tp_shade_rect_add_locked(drmModeAtomicReqPtr req, uint32_t plane, int own) {
    int i;
    if (plane == 0 || plane != tp_g.plane_rect_plane || (tp_g.plane_rect_mask & 0xffu) != 0xffu) return 0;
    if (!own && !tp_g.rect_rewrite) return 0;
    for (i = 0; i < 8; i++) {
        const uint64_t v = own ? tp_g.plane_rect[i] : tp_g.rect_out[i];
        if (tp_g.plane_rect_props[i] == 0 || tp_real.drmModeAtomicAddProperty(req, plane, tp_g.plane_rect_props[i], v) < 0)
            return 0;
    }
    return 1;
}

/* The mode behind the game's plane: its CRTC's, read only when the plane, its rectangle or the mode
 * changes. Kept only when a mode was read: a plane with no CRTC yet (a game's first commit, which
 * sets its own mode) or a failed read is tried again at a later frame, at most every 50 ms, and
 * gives 0x0 until then (composition then shades the frame whole; surface needs no mode). */
static void plane_mode(int fd, uint32_t plane, int* w, int* h) {
    const uint64_t* r = &tp_g.plane_rect[4];
    if (plane != s_mode_plane || memcmp(r, s_mode_rect, sizeof(s_mode_rect)) != 0) {
        const int64_t now = tp_now_ns();
        drmModePlanePtr pl;
        s_mode_w = s_mode_h = 0;
        if (now < s_mode_retry_ns) {
            *w = *h = 0;
            return;
        }
        pl = drmModeGetPlane(fd, plane);
        if (pl) {
            drmModeCrtcPtr crtc = pl->crtc_id ? tp_real_get_crtc(fd, pl->crtc_id) : NULL;
            if (crtc) {
                if (crtc->mode_valid) {
                    s_mode_w = crtc->mode.hdisplay;
                    s_mode_h = crtc->mode.vdisplay;
                }
                drmModeFreeCrtc(crtc);
            }
            drmModeFreePlane(pl);
        }
        if (s_mode_w > 0 && s_mode_h > 0) {
            s_mode_plane = plane;
            memcpy(s_mode_rect, r, sizeof(s_mode_rect));
            s_mode_retry_ns = 0;
        } else {
            s_mode_plane = 0;
            s_mode_w = s_mode_h = 0;
            s_mode_retry_ns = now + 50000000LL;
        }
    }
    *w = s_mode_w;
    *h = s_mode_h;
}

void tp_shade_mode_changed_locked(void) {
    s_mode_plane = 0;
    s_mode_retry_ns = 0;
}

/* What a custom preset draws for the game's plane (7.2), with the effective target: 1 with *g set
 * when it differs from shading the whole buffer at its size (the plane takes a rectangle of it, or
 * scales it); 0 to shade as before. A re-shade keeps the last frame's geometry. Known only for
 * atomic games that set the plane's rectangle; a plane that also rotates keeps the whole-buffer path
 * (logged once; check SL-3). */
static int plan_geometry_locked(int fd, const tp_fb* fb, int advance, scp_geometry* g) {
    scp_rect src, dst;
    int mode_w = 0, mode_h = 0;
    gs_target_choice target;
    /* A turned game (ORIENT D4c, and parity item 20's live turn): the shader draws the whole frame,
     * and the turn places it (tp_turn_frame_locked sets the plane's rectangle for the turned
     * buffer). Checked first: a live turn sent while the game is paused must not re-shade with the
     * geometry the unturned frame had. */
    if (tp_turn_active()) return 0;
    /* A re-shade (the game paused) keeps the last frame's geometry, so a new target or type shows from
     * the game's next frame (as the pixel grid's locks do, 7.3.2). */
    if (!advance) {
        if (!s_geom_valid) return 0;
        *g = s_geom_committed;
        return 1;
    }
    if (!gs_type_is_custom(tp_g.settings.type) || tp_g.settings.test_overlay) return 0;
    if ((tp_g.plane_rect_mask & 0xffu) != 0xffu) return 0;
    src.x = (int)(tp_g.plane_rect[0] >> 16);
    src.y = (int)(tp_g.plane_rect[1] >> 16);
    src.w = (int)(tp_g.plane_rect[2] >> 16);
    src.h = (int)(tp_g.plane_rect[3] >> 16);
    dst.x = (int)(int64_t)tp_g.plane_rect[4];
    dst.y = (int)(int64_t)tp_g.plane_rect[5];
    dst.w = (int)tp_g.plane_rect[6];
    dst.h = (int)tp_g.plane_rect[7];
    /* Beyond any mode (the kernel will refuse it): not a rectangle to calculate with. */
    if (tp_g.plane_rect[6] > 0xffffu || tp_g.plane_rect[7] > 0xffffu || dst.x < -0xffff || dst.x > 0xffff ||
        dst.y < -0xffff || dst.y > 0xffff)
        return 0;
    plane_mode(fd, tp_g.plane_rect_plane, &mode_w, &mode_h);
    target = ts_target_effective(&tp_g.settings).target;
    /* Composition's canvas is the mode: until it is known, the frame is shaded whole, as before. */
    if (target == GS_TARGET_COMPOSITION && (mode_w <= 0 || mode_h <= 0)) return 0;
    if (!scp_geometry_plan(target, (int)fb->width, (int)fb->height, &src, &dst, mode_w, mode_h, g) || g->whole)
        return 0;
    if (dst.x < 0 || dst.y < 0 || dst.x + dst.w > g->mode_w || dst.y + dst.h > g->mode_h) return 0; /* off screen */
    if (tp_g.plane_rotation != 0) {
        if (!s_rotated_rect_logged) tp_log("a rotated plane with a rectangle: the whole buffer is shaded (SL-3)");
        s_rotated_rect_logged = 1;
        return 0;
    }
    return 1;
}

/* The plane's new SRC (16.16) and CRTC for the scanout buffer, for interpose.c. */
static void set_rect_out(const scp_geometry* g) {
    tp_g.rect_rewrite = g->rewrite;
    tp_g.rect_out[0] = (uint64_t)g->commit_src.x << 16;
    tp_g.rect_out[1] = (uint64_t)g->commit_src.y << 16;
    tp_g.rect_out[2] = (uint64_t)g->commit_src.w << 16;
    tp_g.rect_out[3] = (uint64_t)g->commit_src.h << 16;
    tp_g.rect_out[4] = (uint64_t)(int64_t)g->commit_dst.x;
    tp_g.rect_out[5] = (uint64_t)(int64_t)g->commit_dst.y;
    tp_g.rect_out[6] = (uint64_t)g->commit_dst.w;
    tp_g.rect_out[7] = (uint64_t)g->commit_dst.h;
}

/* ---- Path S1 ---------------------------------------------------------------------------------- */

/* The shader's rotation for the game's frame. A game the hook turns (ORIENT D4c) draws its picture
 * upright in a landscape buffer, so the shader sees it unturned, and the turn comes after it. */
static int frame_rotation(void) {
    return ts_shader_rotation(tp_g.panel_rotation - tp_g.turn_deg, tp_g.plane_rotation);
}

static void fill_frame(ts_frame* f, unsigned int tex, int sw, int sh, int advance) {
    memset(f, 0, sizeof(*f));
    f->source_tex = tex;
    f->source_w = sw;
    f->source_h = sh;
    f->rotation = frame_rotation();
    if (f->rotation < 0) f->rotation = 0;
    f->param_values = tp_g.param_values;
    f->frame_count = tp_g.shade.frame_count;
    f->advance = advance;
    f->crop = tp_g.settings.type == GS_TYPE_4X3_CROPPED ? TS_CROP_4X3
            : tp_g.settings.type == GS_TYPE_8X7_CROPPED ? TS_CROP_8X7 : -1;
    f->crop_size = TS_CROP_SIZE_ANDROID; /* until question Q2 is answered */
    f->budget_px = gs_type_is_custom(tp_g.settings.type) ? budget_px() : 0;
    f->test_overlay = tp_g.settings.test_overlay;
    /* Resolution Scale and Scanline Density are Whole Screen's, as in Nano's menu and on Android. The
     * target is the one follow_target_locked settled for this frame. */
    if (s_target_used == GS_TARGET_COMPOSITION) {
        f->res_scale = tp_g.settings.res_scale;
        f->scanline_density = tp_g.settings.scanline_density;
    }
    f->present_ns = advance ? tp_now_ns() : 0; /* OriginalFPS and FrameTimeDelta follow new frames only */
}

/* ---- The pixel grid on paths S1 and S2 (slang-global-shaders.md 7.3.2) ------------------------- */

/* Logs once that the grid's detection went off in this context (a pass that did not build at its
 * first use, or a target or readback the driver refused). had is ts_grid_detects before the call. */
static void grid_note_off(const ts_grid* grid, int had, int y_up) {
    if (had && !ts_grid_detects(grid))
        tp_log("pixel grid (%s): detection is off: %s; Pass C draws without locks", y_up ? "S2" : "S1",
               ts_grid_error(grid));
}

/* Hands what the GPU has read back since the last frame to the worker: the latest profiles, and the
 * lines of the border ring's reader one plan at a time (the worker has one slot for them; the rest stay
 * with the GPU). Never waits. */
static void grid_collect_locked(ts_grid* grid, const bg_buffer* buffer, int custom) {
    tp_grid_input in;
    ts_grid_lines_info info;
    uint64_t tag = 0;
    uint32_t frame = 0;
    int got = 0;
    if (!tp_grid_input_begin(&in)) return;
    while (ts_grid_collect(grid, in.x, in.y, &tag)) {
        /* An older generation's was a picture of something else. */
        got = (uint32_t)(tag >> 32) == buffer->generation;
        frame = (uint32_t)tag;
    }
    if (got) tp_grid_post_profiles(buffer, frame, tp_now_ns());
    while (in.rgba != NULL) {
        const ts_lines_result r = ts_grid_collect_lines(grid, in.rgba, TS_LINES_BYTES, &info);
        if (r == TS_LINES_NONE) break;
        if ((uint32_t)(info.tag >> 32) != buffer->generation) continue;
        if (r == TS_LINES_LOST) {
            tp_g.grid_lines_lost = 1;
            continue;
        }
        tp_grid_post_lines(buffer, (uint32_t)info.tag, &info);
        break;
    }
    tp_grid_input_end(custom, tp_g.settings.crop_debug);
}

/* Draws the frame through the pixel grid's passes when the settings ask for it (ts_grid_mode_of):
 * 4:3 and 8:7 Cropped's resampling (Sharpen Pixels on: sharp, from the locks; off: plain bilinear at
 * gammaCropScale's size with no detection, as Android, OA-78), or a custom preset on the game's
 * native pixels with its output in the picture's place. *gridp is the path's grid (S1: tp_g.grid in
 * the frame context; S2: the game context's), made at its first use; chain the path's chain. tex is
 * the frame (w x h texels; y_up: GL's rows, S2's copy), target_fbo where it is drawn (S1: a scanout
 * buffer; S2: framebuffer 0). The right context is current. Returns 1 with *rr set when it drew; 0 to
 * draw as without the grid (no grid program, no detection for a mode that needs it, or nothing to
 * plan). A re-shade (advance 0) runs no Pass A: it uses the locks the detector holds.
 *
 * Where the grid comes from is bg_plan_frame's (nano/shade/BorderGrid.h, Android's rules): an emulator's
 * border ring when it draws one, read from a few of the frame's rows and columns (ts_grid_lines), and
 * then Pass A and the tracker stop; else the detector, with a look for a ring every 32nd frame. */
static int grid_draw_locked(ts_grid** gridp, int* unavailable, const ts_gl_caps* caps, ts_chain* chain, int w, int h,
                            int y_up, GLuint tex, GLuint target_fbo, int advance, ts_run_result* rr) {
    const ts_grid_mode mode = ts_grid_mode_of(&tp_g.settings);
    int rotation = frame_rotation();
    const int custom = mode == TS_GRID_NATIVE;
    pg_axis_lock lx, ly;
    ts_grid_plan plan;
    ts_grid* grid;
    int border;
    if (mode != TS_GRID_NATIVE) native_status_locked(0, caps);
    if (mode == TS_GRID_OFF) return 0;
    if (rotation < 0) rotation = 0;
    if (*gridp == NULL) {
        char err[256];
        if (*unavailable) return 0;
        *gridp = ts_grid_create(caps, err, sizeof(err));
        if (*gridp == NULL) {
            *unavailable = 1;
            tp_log("pixel grid (%s): %s; drawn without it", y_up ? "S2" : "S1", err);
            return 0;
        }
        tp_g.grid_gen++;
        if (!ts_grid_detects(*gridp))
            tp_log("pixel grid (%s): %s, nothing is detected here", y_up ? "S2" : "S1",
                   caps->gles_major < 3 ? "GLES 2 (Pass C alone)" : "no float colour buffers");
    }
    grid = *gridp;
    /* Sharpen Pixels off, and Sharpen Pixels on where nothing can be detected: Pass C alone with no
     * locks, as Android draws them (off: plain bilinear; on with no readback: the texel baseline). It
     * needs no float colour buffers, and runs on GLES 2 too. The detector's state is left as it is. */
    if (mode == TS_GRID_PLAIN || (mode == TS_GRID_SHARPEN && !ts_grid_detects(grid))) {
        pg_axis_lock_init(&lx);
        pg_axis_lock_init(&ly);
        if (!ts_grid_plan_make_ex(mode, &tp_g.settings, rotation, w, h, y_up, &lx, &ly, &plan)) return 0;
        *rr = ts_grid_resample(grid, tex, 0, &plan, target_fbo) ? TS_RUN_OK : TS_RUN_GL_ERROR;
        return 1;
    }
    /* Without detection a custom preset runs on the game's frame as before (SL-9), and says so when the
     * GPU is why (no float colour buffers, or GLES 2): no_float_buffers. */
    if (!ts_grid_detects(grid)) {
        native_status_locked(caps->gles_major < 3 || !caps->float_targets, caps);
        return 0;
    }
    native_status_locked(0, caps);
    /* The detector's state is per picture: it starts over when the frame's size, the rotation, the
     * mode or the path changes, or the border's reader goes on or off (a new generation for the worker). */
    border = tp_g.settings.crop_border && ts_grid_reads_lines(grid, w, h);
    if (w != tp_g.grid_w || h != tp_g.grid_h || rotation != tp_g.grid_rotation || (int)mode != tp_g.grid_mode ||
        y_up != s_grid_y_up || border != tp_g.grid_border) {
        if (tp_g.settings.crop_border && !border)
            tp_log("pixel grid (%s): borders are not read at %d x %d%s%s", y_up ? "S2" : "S1", w, h,
                   ts_grid_lines_error(grid)[0] ? ": " : "", ts_grid_lines_error(grid));
        tp_g.grid_gen++;
        tp_g.grid_border = border;
        tp_g.grid_w = w;
        tp_g.grid_h = h;
        tp_g.grid_rotation = rotation;
        tp_g.grid_mode = (int)mode;
        s_grid_y_up = y_up;
    }
    if (tp_g.grid_gen != s_grid_paced) {
        s_grid_paced = tp_g.grid_gen;
        memset(&tp_g.grid_pace, 0, sizeof(tp_g.grid_pace));
        tp_g.grid_frame = 0;
        tp_g.grid_lines_lost = 0;
    }
    if (advance) tp_g.grid_frame++;
    {
        const uint64_t tag = (uint64_t)tp_g.grid_gen << 32 | tp_g.grid_frame;
        const bg_view* view;
        bg_frame_plan todo;
        bg_buffer buffer;
        memset(&buffer, 0, sizeof(buffer));
        buffer.generation = tp_g.grid_gen;
        buffer.image_w = buffer.region.right = w;
        buffer.image_h = buffer.region.bottom = h;
        buffer.turned = ts_grid_turned(rotation);
        grid_collect_locked(grid, &buffer, custom);
        view = tp_grid_view();
        bg_plan_frame(view, &buffer, custom, border, advance, ts_grid_lines_in_flight(grid), tp_g.grid_lines_lost,
                      &tp_g.grid_pace, &todo);
        tp_g.grid_lines_lost = 0;
        if (todo.lines && !ts_grid_lines(grid, tex, w, h, &todo.plan, custom, tag)) tgb_not_issued(&tp_g.grid_pace);
        /* The raw lines' rows only while the tracker wants them (a fine lock, or a fine try due): a
         * coarse game reads its four rows as before. */
        if (todo.detector) {
            ts_grid_profile(grid, tex, w, h, view->want_lines, tag);
            grid_note_off(grid, 1, y_up); /* it detected: checked above */
        }
        lx = todo.x;
        ly = todo.y;
    }
    if (!ts_grid_plan_make_ex(mode, &tp_g.settings, rotation, w, h, y_up, &lx, &ly, &plan)) return 0;
    if (mode == TS_GRID_SHARPEN) {
        GLuint recon = 0;
        if (plan.plan.reconstruct) {
            const int had = ts_grid_detects(grid);
            recon = ts_grid_reconstruct(grid, tex, &plan, 0);
            grid_note_off(grid, had, y_up);
            if (recon == 0) {
                /* Pass B did not draw (its program, a tap table or its target): the texel baseline,
                 * Pass C with no locks, as with nothing detected, never the fallback bundle
                 * (CU-GRID-3). */
                pg_axis_lock_init(&lx);
                pg_axis_lock_init(&ly);
                if (!ts_grid_plan_make_ex(mode, &tp_g.settings, rotation, w, h, y_up, &lx, &ly, &plan)) return 0;
            }
        }
        *rr = ts_grid_resample(grid, tex, recon, &plan, target_fbo) ? TS_RUN_OK : TS_RUN_GL_ERROR;
        return 1;
    }
    {
        ts_frame f;
        GLuint native, out_tex = 0, out_fbo = 0;
        const int had = ts_grid_detects(grid);
        if (chain == NULL) return 0;
        native = ts_grid_reconstruct(grid, tex, &plan, 1);
        grid_note_off(grid, had, y_up);
        if (native) out_fbo = ts_grid_output(grid, plan.view.out_w, plan.view.out_h, &out_tex);
        if (out_fbo == 0) return 0;
        /* The chain runs on the native image, upright (row 0 at the top on both paths: Pass B turns
         * it), into an output the picture's display size; Pass C then puts that output in the
         * picture's place, turned to the panel (and, on S2, to GL's rows). */
        fill_frame(&f, native, plan.view.upright_w, plan.view.upright_h, advance);
        f.rotation = 0;
        f.crop = -1;
        f.target_fbo = out_fbo;
        f.target_w = plan.view.out_w;
        f.target_h = plan.view.out_h;
        *rr = ts_chain_run(chain, &f);
        if (*rr == TS_RUN_OK && !ts_grid_place(grid, tex, out_tex, &plan, target_fbo)) *rr = TS_RUN_GL_ERROR;
        return 1;
    }
}

/* Path S1: the hook's frame context, the game's framebuffer as imported, a scanout buffer. */
static int grid_s1_locked(const tp_fb* fb, GLuint tex, const tp_scanout* out, int advance, ts_run_result* rr) {
    return grid_draw_locked(&tp_g.grid, &tp_g.grid_unavailable, &tp_g.caps, tp_g.chain, (int)fb->width,
                            (int)fb->height, 0, tex, out->fbo, advance, rr);
}

uint32_t tp_shade_s1_locked(int fd, uint32_t fb_id, int advance) {
    egl_saved sv;
    tp_fb* fb;
    GLuint tex;
    tp_scanout* out;
    ts_frame f;
    ts_run_result rr = TS_RUN_GL_ERROR;
    scp_geometry geo;
    int use_geo;
    uint32_t out_w, out_h;
    if (!ensure_context()) return 0;
    fb = tp_fbtable_find(&tp_g.fbs, fb_id);
    if (fb == NULL) fb = lookup_fb(fd, fb_id);
    if (fb == NULL) {
        snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "the game's framebuffer %u is unknown", fb_id);
        if (advance && ++s_unknown_fbs >= UNKNOWN_FBS_MAX) /* not one lost to a video reinit: none can be read */
            tp_shade_demote(&tp_g.shade, TP_PATH_S2, "the game's framebuffers are unknown");
        return 0;
    }
    s_unknown_fbs = 0;
    if (!make_current(&sv)) {
        tp_shade_demote(&tp_g.shade, TP_PATH_S2, "cannot make the hook's context current");
        return 0;
    }
    adopt_pending_locked();
    if ((s_retired_count || s_turn_retired_count) && tp_g.shade.last_flip_ns > s_retired_at) free_retired(); /* needs the context */
    if (tp_g.chain == NULL) { /* still compiling: unshaded until it is linked (divergence 5) */
        restore_current(&sv);
        return 0;
    }
    follow_target_locked(tp_g.chain);
    tex = fb_texture(fd, fb);
    if (tex == 0) {
        restore_current(&sv);
        tp_shade_demote(&tp_g.shade, TP_PATH_S2, "the game's framebuffer cannot be imported");
        return 0;
    }
    use_geo = plan_geometry_locked(fd, fb, advance, &geo);
    out_w = use_geo ? (uint32_t)geo.out_w : fb->width;
    out_h = use_geo ? (uint32_t)geo.out_h : fb->height;
    if (!ensure_ring(fd, fb, out_w, out_h)) {
        restore_current(&sv);
        tp_shade_demote(&tp_g.shade, TP_PATH_S2, "no scanout buffer the plane accepts");
        return 0;
    }
    out = &tp_g.ring[tp_g.ring_next];
    tp_g.ring_next = (tp_g.ring_next + 1) % tp_g.ring_count;
    /* The pixel grid analyses the whole buffer: a plane's rectangle (7.2) runs the chain on the SRC
     * texels themselves, which a game that lets the plane enlarge submits at its own size. The test
     * overlay replaces every shader, as Android's. */
    if (use_geo || tp_g.settings.test_overlay || !grid_s1_locked(fb, tex, out, advance, &rr)) {
        fill_frame(&f, tex, (int)fb->width, (int)fb->height, advance);
        f.target_fbo = out->fbo;
        f.target_w = (int)tp_g.ring_w;
        f.target_h = (int)tp_g.ring_h;
        if (use_geo) {
            f.src_x = geo.input.x;
            f.src_y = geo.input.y;
            f.src_w = geo.input.w;
            f.src_h = geo.input.h;
            if (geo.place) {
                f.canvas_w = geo.canvas_w;
                f.canvas_h = geo.canvas_h;
                f.canvas_x = geo.canvas_dst.x;
                f.canvas_y = geo.canvas_dst.y;
                f.canvas_dst_w = geo.canvas_dst.w;
                f.canvas_dst_h = geo.canvas_dst.h;
            }
        }
        rr = ts_chain_run(tp_g.chain, &f);
    }
    glFlush();
    restore_current(&sv);
    if (rr == TS_RUN_OK) {
        if (use_geo) set_rect_out(&geo);
        else tp_g.rect_rewrite = 0;
        s_geom_valid = use_geo;
        if (use_geo) s_geom_committed = geo;
    }
    switch (rr) {
        case TS_RUN_OK:
            tp_g.shade.settings_shown = tp_g.settings_used;
            budget_status_clear_locked(tp_g.chain);
            return out->fb_id;
        case TS_RUN_BUDGET:
            tp_g.shade.status = GS_STATUS_PASSES;
            tp_g.shade.status_passes = ts_chain_manifest(tp_g.chain)->sb.pass_count;
            snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "the chain's targets exceed this device's budget");
            report_locked();
            return 0;
        case TS_RUN_NOTHING:
            return 0; /* no projection: the game's frame as it is, as Android draws the layer */
        case TS_RUN_GL_ERROR:
        default:
            tp_shade_demote(&tp_g.shade, TP_PATH_S2, "GL error in the shader pass");
            return 0;
    }
}

/* ---- The turned copy (ORIENT D4c; core/turn.h) ------------------------------------------------- */

/* One full-screen triangle; each fragment samples the game's frame where the turn puts it. GLES 2
 * so it runs in either context version. */
static const char kTurnVs[] =
    "attribute vec2 aPos;\n"
    "void main() { gl_Position = vec4(aPos, 0.0, 1.0); }\n";
static const char kTurnFs[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "uniform sampler2D uTex;\n"
    "uniform mat3 uM;\n"
    "void main() { gl_FragColor = texture2D(uTex, (uM * vec3(gl_FragCoord.xy, 1.0)).xy); }\n";
static const GLfloat kTurnTri[6] = {-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};
static int s_turn_logged_fail;

static GLuint turn_shader(GLenum type, const char* text) {
    GLuint sh = glCreateShader(type);
    GLint ok = 0;
    if (sh == 0) return 0;
    glShaderSource(sh, 1, &text, NULL);
    glCompileShader(sh);
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

/* The copy's program, made at its first use in the frame context (current). */
static int turn_program_locked(void) {
    GLuint vs, fs, prog;
    GLint ok = 0;
    if (tp_g.turn_program) return 1;
    vs = turn_shader(GL_VERTEX_SHADER, kTurnVs);
    fs = turn_shader(GL_FRAGMENT_SHADER, kTurnFs);
    prog = vs && fs ? glCreateProgram() : 0;
    if (prog) {
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);
        glBindAttribLocation(prog, 0, "aPos");
        glLinkProgram(prog);
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    }
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    if (!ok) {
        if (prog) glDeleteProgram(prog);
        return 0;
    }
    tp_g.turn_program = prog;
    tp_g.turn_u_tex = glGetUniformLocation(prog, "uTex");
    tp_g.turn_u_m = glGetUniformLocation(prog, "uM");
    return 1;
}

/* The turn's buffers go the way the shader's do (free_ring): one on screen waits for the next flip. */
static void turn_free_ring(int keep_on_screen) {
    int i;
    for (i = 0; i < tp_g.turn_ring_count; i++) {
        if (keep_on_screen)
            retire(s_turn_retired, &s_turn_retired_count, &tp_g.turn_ring[i]);
        else
            free_scanout(&tp_g.turn_ring[i]);
        memset(&tp_g.turn_ring[i], 0, sizeof(tp_g.turn_ring[i]));
    }
    tp_g.turn_ring_count = 0;
}

/* Three scanout buffers of w x h (the real mode's shape) in the source's format and modifier. */
static int turn_ensure_ring(int fd, const tp_fb* like, uint32_t w, uint32_t h) {
    const uint64_t mod = like->has_modifier ? like->modifier : DRM_FORMAT_MOD_INVALID;
    uint64_t list[64];
    int i, count;
    if (tp_g.turn_ring_count == TP_RING && tp_g.turn_w == w && tp_g.turn_h == h && tp_g.turn_format == like->format &&
        tp_g.turn_modifier == mod)
        return 1;
    count = tp_turn_copy_mods_locked(like->format, mod, list, 64);
    turn_free_ring(tp_g.turn_ring_count > 0);
    for (i = 0; i < TP_RING; i++) {
        if (!make_scanout(fd, like, w, h, &tp_g.turn_ring[i], list, count)) {
            turn_free_ring(0);
            return 0;
        }
        tp_g.turn_ring_count++;
    }
    tp_g.turn_w = w;
    tp_g.turn_h = h;
    tp_g.turn_format = like->format;
    tp_g.turn_modifier = mod;
    tp_g.turn_ring_next = 0;
    return 1;
}

/* The shader's scanout buffer behind fb_id, when it is one: its texture (made at first use) and a
 * framebuffer record describing it for the turn's ring. */
static GLuint shade_ring_texture(uint32_t fb_id, tp_fb* like) {
    int i;
    for (i = 0; i < tp_g.ring_count; i++) {
        tp_scanout* s = &tp_g.ring[i];
        if (s->fb_id != fb_id) continue;
        if (s->tex == 0 && s->image != EGL_NO_IMAGE_KHR) {
            glGenTextures(1, &s->tex);
            glBindTexture(GL_TEXTURE_2D, s->tex);
            p_glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, (GLeglImageOES)s->image);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        memset(like, 0, sizeof(*like));
        like->fb_id = fb_id;
        like->width = tp_g.ring_w;
        like->height = tp_g.ring_h;
        like->format = tp_g.ring_format;
        like->has_modifier = tp_g.ring_modifier != DRM_FORMAT_MOD_INVALID;
        like->modifier = tp_g.ring_modifier;
        return s->tex;
    }
    return 0;
}

static uint32_t turn_failed_locked(const char* why) {
    tp_g.turn_failed = 1;
    if (!s_turn_logged_fail) {
        if (tp_turn_active())
            tp_log("turned copy: %s; the game's frames go out unturned", why);
        else /* Black Frame Insertion's copy (tp_bfi_copy_frame_locked) */
            tp_log("bfi: the hook's copy of the game's frame: %s; BFI shows the game's own buffers", why);
    }
    s_turn_logged_fail = 1;
    return 0;
}

/* The copy's angle now: the launch turn plus the live delta (parity item 20), both clockwise. */
static int turn_effective(void) { return (tp_g.turn_deg + tp_g.live_turn_delta) % 360; }

/* shade_for made the frame's copy (turned, or BFI's) and the kernel refused it: no more copies for
 * this game. */
void tp_turn_refused_locked(const char* what) {
    if (tp_g.turn_failed) return;
    turn_failed_locked(what);
}

/* The plane's rectangle for the turned buffer (atomic games, 7.2's mechanism): the game's own turned,
 * when the game has set all of it; otherwise nothing, and the plane keeps the mode-sized rectangle a
 * full-screen frame has. */
static void turn_rect_locked(int fd, const tp_fb* src) {
    int mode_w = 0, mode_h = 0;
    uint32_t game_w, game_h, own_w, own_h;
    tp_g.rect_rewrite = 0;
    if ((tp_g.plane_rect_mask & 0xffu) != 0xffu) return;
    if (tp_turn_mode_locked(&own_w, &own_h)) { /* known before the program's first mode set is in */
        mode_w = (int)own_w;
        mode_h = (int)own_h;
    } else if (tp_g.have_setcrtc) {
        mode_w = tp_g.setcrtc_mode.hdisplay;
        mode_h = tp_g.setcrtc_mode.vdisplay;
    } else {
        plane_mode(fd, tp_g.plane_rect_plane, &mode_w, &mode_h);
    }
    if (mode_w <= 0 || mode_h <= 0) return;
    game_w = tp_turn_swaps(tp_g.turn_deg) ? (uint32_t)mode_h : (uint32_t)mode_w;
    game_h = tp_turn_swaps(tp_g.turn_deg) ? (uint32_t)mode_w : (uint32_t)mode_h;
    tp_turn_rect(tp_g.turn_deg, src->width, src->height, game_w, game_h, tp_g.plane_rect, tp_g.rect_out);
    tp_g.rect_rewrite = 1;
}

/* The rectangle that shows the copy (rect_out, rect_rewrite) of src in a w x h buffer. */
static void turn_place_locked(int fd, const tp_fb* src, int degrees, int live, uint32_t w, uint32_t h) {
    if (live) {
        /* The fitted buffer is the whole mode: the plane takes all of it. */
        uint32_t own_w = w, own_h = h;
        tp_turn_mode_locked(&own_w, &own_h);
        tp_g.rect_rewrite = 0;
        if ((tp_g.plane_rect_mask & 0xffu) == 0xffu) {
            tp_g.rect_out[0] = 0;
            tp_g.rect_out[1] = 0;
            tp_g.rect_out[2] = (uint64_t)w << 16;
            tp_g.rect_out[3] = (uint64_t)h << 16;
            tp_g.rect_out[4] = 0;
            tp_g.rect_out[5] = 0;
            tp_g.rect_out[6] = own_w;
            tp_g.rect_out[7] = own_h;
            tp_g.rect_rewrite = 1;
        }
    } else if (degrees != 0) {
        turn_rect_locked(fd, src);
    } else {
        tp_g.rect_rewrite = 0; /* the copy is the game's size: the game's own rectangle shows it */
    }
}

/* The program's frame is ready once fence signals (its IN_FENCE_FD, which the copy's commit no longer
 * carries): the copy waits for it on the GPU, or here where EGL cannot take it. */
static void wait_fence(int fence) {
    PFNEGLCREATESYNCKHRPROC create = (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
    PFNEGLWAITSYNCKHRPROC wait = (PFNEGLWAITSYNCKHRPROC)eglGetProcAddress("eglWaitSyncKHR");
    PFNEGLDESTROYSYNCKHRPROC destroy = (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
    const char* exts = eglQueryString(tp_g.gl_dpy, EGL_EXTENSIONS);
    struct pollfd p;
    if (create != NULL && wait != NULL && destroy != NULL && has_word(exts, "EGL_ANDROID_native_fence_sync") &&
        has_word(exts, "EGL_KHR_wait_sync")) {
        EGLint a[3] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, -1, EGL_NONE};
        EGLSyncKHR sync;
        a[1] = fcntl(fence, F_DUPFD_CLOEXEC, 3); /* EGL owns the one it is given */
        sync = a[1] >= 0 ? create(tp_g.gl_dpy, EGL_SYNC_NATIVE_FENCE_ANDROID, a) : EGL_NO_SYNC_KHR;
        if (sync != EGL_NO_SYNC_KHR) {
            const EGLint ok = wait(tp_g.gl_dpy, sync, 0);
            destroy(tp_g.gl_dpy, sync);
            if (ok == EGL_TRUE) return;
        } else if (a[1] >= 0) {
            close(a[1]);
        }
    }
    p.fd = fence;
    p.events = POLLIN;
    p.revents = 0;
    poll(&p, 1, 1000);
}

/* Draws fb_id into the next of the turn's scanout buffers turned by degrees, the launch's turn (0: an
 * exact copy, for Black Frame Insertion), and by delta, the live turn on top (parity item 20). ask: a test
 * commit's question (tp_turn_ask_locked), answered with one of the ring's buffers and nothing drawn: its
 * image may never have been drawn itself, and the panel may be showing any of the three. For a game on
 * another screen (moved) the buffer is that screen's mode, linear, in the format every primary plane takes. */
static uint32_t turn_copy_locked(int fd, uint32_t fb_id, int degrees, int delta, int ask) {
    egl_saved sv;
    tp_fb like, other;
    tp_fb* fb;
    const tp_fb* ring;
    tp_scanout* out;
    GLuint tex;
    uint32_t w, h, pic_w, pic_h;
    float m[9];
    const int effective = (degrees + delta) % 360;
    const int live = delta != 0 || tp_g.moved.on;
    tp_turn_box box;
    /* THIMSY_TURN_COPY's program may light the output before its first swap, which is where its display is
     * learned (SDL3 does): the hook's own display then. A game on another screen may never have one. */
    if ((degrees != 0 || tp_g.moved.on) && tp_g.ctx == EGL_NO_CONTEXT && tp_g.dpy == EGL_NO_DISPLAY) tp_g.own_gl = 1;
    if (!ensure_context()) return turn_failed_locked("no GLES context with dma-buf import");
    if (!make_current(&sv)) return turn_failed_locked("cannot make the hook's context current");
    if (!ask && (tp_g.turn_must || tp_g.moved.on) && tp_g.turn_fence >= 0) wait_fence(tp_g.turn_fence);
    if ((s_retired_count || s_turn_retired_count) && tp_g.shade.last_flip_ns > s_retired_at) free_retired();
    tex = shade_ring_texture(fb_id, &like);
    fb = tex ? &like : NULL;
    if (fb == NULL) {
        fb = tp_fbtable_find(&tp_g.fbs, fb_id);
        if (fb == NULL) fb = lookup_fb(fd, fb_id);
        tex = fb ? fb_texture(fd, fb) : 0;
    }
    if (fb == NULL || tex == 0) {
        restore_current(&sv);
        return turn_failed_locked("the game's framebuffer cannot be imported");
    }
    /* Panel-sized: a hook port's frame is at the swapped mode, a config program's at the panel's.
     * With a live delta the frame is fitted into that buffer (black bars, parity item 20); without
     * one it fills it exactly, as before. */
    w = tp_turn_swaps(degrees) ? fb->height : fb->width;
    h = tp_turn_swaps(degrees) ? fb->width : fb->height;
    pic_w = fb->width;
    pic_h = fb->height;
    ring = fb;
    if (tp_g.moved.on) {
        w = tp_g.moved.mode.hdisplay;
        h = tp_g.moved.mode.vdisplay;
        if (tp_g.moved.pic_w != 0) {
            pic_w = tp_g.moved.pic_w;
            pic_h = tp_g.moved.pic_h;
        }
        memset(&other, 0, sizeof(other));
        other.format = DRM_FORMAT_XRGB8888;
        ring = &other;
    } else if (live && (tp_g.plane_rect_mask & 0xffu) == 0xffu && tp_g.plane_rect[6] != 0 && tp_g.plane_rect[7] != 0) {
        /* The game's plane scales its frame: the buffer is the real mode's, and the picture has the
         * shape the plane showed it in. */
        int mode_w = 0, mode_h = 0;
        plane_mode(fd, tp_g.plane_rect_plane, &mode_w, &mode_h);
        if (mode_w > 0 && mode_h > 0) {
            w = (uint32_t)mode_w;
            h = (uint32_t)mode_h;
            pic_w = (uint32_t)tp_g.plane_rect[6];
            pic_h = (uint32_t)tp_g.plane_rect[7];
        }
    }
    if (!turn_program_locked() || !turn_ensure_ring(fd, ring, w, h)) {
        restore_current(&sv);
        return turn_failed_locked(tp_g.turn_program ? "no scanout buffer the plane accepts" : "the copy's program did not build");
    }
    if (ask) {
        restore_current(&sv);
        turn_place_locked(fd, fb, degrees, live, w, h);
        return tp_g.turn_ring[0].fb_id;
    }
    out = &tp_g.turn_ring[tp_g.turn_ring_next];
    tp_g.turn_ring_next = (tp_g.turn_ring_next + 1) % tp_g.turn_ring_count;
    if (live) {
        box = tp_turn_fit(effective, pic_w, pic_h, w, h);
        tp_turn_uv_fit(effective, pic_w, pic_h, w, h, m);
    } else {
        box.x = box.y = 0;
        box.w = w;
        box.h = h;
        tp_turn_uv(effective, w, h, m);
    }
    /* Everything the draw uses is set here: the shader's runner may have left its own state. */
    glBindFramebuffer(GL_FRAMEBUFFER, out->fbo);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (live) {
        /* The live turn's bars: the buffer black, then the picture drawn only in its fitted box, so
         * the fragment shader stays the launch turn's, with no per-pixel test (no added cost to a
         * hook port's launch-time copy, which never clears). */
        glViewport(0, 0, (GLsizei)w, (GLsizei)h);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glViewport((GLint)box.x, (GLint)box.y, (GLsizei)box.w, (GLsizei)box.h);
    if (tp_g.caps.gles_major >= 3) {
        glBindVertexArray(0);
        glBindSampler(0, 0);
    }
    glUseProgram(tp_g.turn_program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    /* One texel per pixel, except a live turn's fit, which scales: linear there. */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, live ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, live ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform1i(tp_g.turn_u_tex, 0);
    glUniformMatrix3fv(tp_g.turn_u_m, 1, GL_FALSE, m);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kTurnTri);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableVertexAttribArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (glGetError() != GL_NO_ERROR) {
        glFlush();
        restore_current(&sv);
        return turn_failed_locked("GL error in the copy");
    }
    glFlush(); /* no CPU wait: the dma-buf's implicit fences order the scanout after the draw */
    restore_current(&sv);
    turn_place_locked(fd, fb, degrees, live, w, h);
    if (tp_g.turn_frames++ == 0) {
        if (degrees != 0 || live)
            tp_log("turned copy: %ux%u frames shown turned %d degrees on %ux%u", fb->width, fb->height, effective, w, h);
        else
            tp_log("bfi: the game's %ux%u frames are shown from the hook's copies", fb->width, fb->height);
    }
    return out->fb_id;
}

uint32_t tp_turn_frame_locked(int fd, uint32_t fb_id) {
    if (!tp_turn_active() || tp_g.turn_failed) return 0;
    return turn_copy_locked(fd, fb_id, tp_g.turn_deg, tp_g.live_turn_delta, 0);
}

uint32_t tp_turn_ask_locked(int fd, uint32_t fb_id) {
    if (!tp_turn_active() || tp_g.turn_failed) return 0;
    return turn_copy_locked(fd, fb_id, tp_g.turn_deg, tp_g.live_turn_delta, 1);
}

uint32_t tp_bfi_copy_frame_locked(int fd, uint32_t fb_id) {
    if (tp_turn_active() || tp_g.turn_failed) return 0; /* a turned game's frame is a copy already */
    return turn_copy_locked(fd, fb_id, 0, 0, 0);
}

/* fb_id's record: one of the hook's own scanout buffers, the game's framebuffer, or the card's answer. */
int tp_shade_fb_like_locked(int fd, uint32_t fb_id, tp_fb* like) {
    const tp_fb* fb;
    int i;
    memset(like, 0, sizeof(*like));
    if (fb_id == 0) return 0;
    for (i = 0; i < tp_g.ring_count; i++) {
        if (tp_g.ring[i].fb_id != fb_id) continue;
        like->width = tp_g.ring_w;
        like->height = tp_g.ring_h;
        like->format = tp_g.ring_format;
        like->modifier = tp_g.ring_modifier;
        like->has_modifier = tp_g.ring_modifier != DRM_FORMAT_MOD_INVALID;
        return 1;
    }
    for (i = 0; i < tp_g.turn_ring_count; i++) {
        if (tp_g.turn_ring[i].fb_id != fb_id) continue;
        like->width = tp_g.turn_w;
        like->height = tp_g.turn_h;
        like->format = tp_g.turn_format;
        like->modifier = tp_g.turn_modifier;
        like->has_modifier = tp_g.turn_modifier != DRM_FORMAT_MOD_INVALID;
        return 1;
    }
    fb = tp_fbtable_find(&tp_g.fbs, fb_id);
    if (fb == NULL) fb = lookup_fb(fd, fb_id);
    if (fb == NULL) return 0;
    *like = *fb;
    return 1;
}

static int is_tiled(const tp_fb* fb) {
    return fb->has_modifier && fb->modifier != DRM_FORMAT_MOD_LINEAR && fb->modifier != DRM_FORMAT_MOD_INVALID;
}

int tp_shade_fb_tiled_locked(int fd, uint32_t like_fb) {
    tp_fb like;
    return tp_shade_fb_like_locked(fd, like_fb, &like) && is_tiled(&like);
}

int tp_shade_solid_locked(int fd, uint32_t like_fb, uint32_t w, uint32_t h, float level, uint32_t* fb_id,
                          struct gbm_bo** bo) {
    egl_saved sv;
    tp_fb like;
    tp_scanout s;
    int ok;
    if (!tp_shade_fb_like_locked(fd, like_fb, &like) || !ensure_context() || !make_current(&sv)) return 0;
    ok = make_scanout(fd, &like, w, h, &s, NULL, 0);
    if (ok) {
        glBindFramebuffer(GL_FRAMEBUFFER, s.fbo);
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(level, level, level, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        ok = glGetError() == GL_NO_ERROR && s.bo != NULL;
        /* Drawn once: its GL objects go now, so the buffer needs no context later. */
        glDeleteFramebuffers(1, &s.fbo);
        glDeleteRenderbuffers(1, &s.renderbuffer);
        glFlush();
        if (p_eglDestroyImageKHR) p_eglDestroyImageKHR(tp_g.gl_dpy, s.image);
        s.fbo = s.renderbuffer = 0;
        s.image = EGL_NO_IMAGE_KHR;
        if (!ok) free_scanout(&s);
    }
    restore_current(&sv);
    if (!ok) return 0;
    *fb_id = s.fb_id;
    *bo = s.bo;
    return 1;
}

/* The turn's GL objects and buffers, with the shader's (tp_shade_free_locked); gl says whether the
 * frame context is current. */
static void turn_free_locked(int gl) {
    int i;
    if (gl && tp_g.turn_program) glDeleteProgram(tp_g.turn_program);
    tp_g.turn_program = 0;
    if (!gl)
        for (i = 0; i < tp_g.turn_ring_count; i++) tp_g.turn_ring[i].renderbuffer = tp_g.turn_ring[i].fbo = tp_g.turn_ring[i].tex = 0;
    turn_free_ring(0);
}

/* ---- Follow Screen's samples (W40-D12b, sample.c) ---------------------------------------------- */

static GLuint s_sample_tex, s_sample_fbo;
static int s_sample_n; /* the target's width; s_sample_h its height */
static int s_sample_h;

static void sample_free_locked(int gl) {
    if (gl && s_sample_fbo) glDeleteFramebuffers(1, &s_sample_fbo);
    if (gl && s_sample_tex) glDeleteTextures(1, &s_sample_tex);
    s_sample_fbo = s_sample_tex = 0;
    s_sample_n = 0;
    s_sample_h = 0;
}

/* The turned copy's buffer behind fb_id, when it is one: its texture, made at first use. */
static GLuint turn_ring_texture(uint32_t fb_id) {
    int i;
    for (i = 0; i < tp_g.turn_ring_count; i++) {
        tp_scanout* t = &tp_g.turn_ring[i];
        if (t->fb_id != fb_id) continue;
        if (t->tex == 0 && t->image != EGL_NO_IMAGE_KHR) {
            glGenTextures(1, &t->tex);
            glBindTexture(GL_TEXTURE_2D, t->tex);
            p_glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, (GLeglImageOES)t->image);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        return t->tex;
    }
    return 0;
}

/* A w x h RGBA8 target in the frame context (current): Follow Screen's n x n, a shot's full size. */
static int sample_target_wh(int w, int h) {
    if (s_sample_fbo && s_sample_n == w && s_sample_h == h) return 1;
    sample_free_locked(1);
    glGenTextures(1, &s_sample_tex);
    glBindTexture(GL_TEXTURE_2D, s_sample_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenFramebuffers(1, &s_sample_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s_sample_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_sample_tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        int i;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        sample_free_locked(1);
        /* The refusal's own error (no memory, say) would fail the shader's next frame. */
        for (i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {
        }
        return 0;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    s_sample_n = w;
    s_sample_h = h;
    return 1;
}

static int sample_target(int n) { return sample_target_wh(n, n); }

int tp_shade_sample_locked(int fd, uint32_t fb_id, int n, uint8_t* out) {
    egl_saved sv;
    tp_fb like;
    tp_fb* fb;
    GLuint tex;
    float m[9];
    int ok;
    if (fb_id == 0 || n <= 0 || out == NULL) return 0;
    if (!ensure_context() || !make_current(&sv)) return 0;
    /* A shaded or turned copy is the hook's own buffer; anything else is the game's framebuffer. */
    tex = shade_ring_texture(fb_id, &like);
    if (tex == 0) tex = turn_ring_texture(fb_id);
    if (tex == 0) {
        fb = tp_fbtable_find(&tp_g.fbs, fb_id);
        if (fb == NULL) fb = lookup_fb(fd, fb_id);
        tex = fb ? fb_texture(fd, fb) : 0;
    }
    if (tex == 0 || !turn_program_locked() || !sample_target(n)) {
        restore_current(&sv);
        return 0;
    }
    /* The turn's program unturned: one nearest texel for each of the n x n pixels, the points the
     * sampler's strided walk of the whole frame would read. */
    tp_turn_uv(0, (uint32_t)n, (uint32_t)n, m);
    glBindFramebuffer(GL_FRAMEBUFFER, s_sample_fbo);
    glViewport(0, 0, n, n);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (tp_g.caps.gles_major >= 3) {
        glBindVertexArray(0);
        glBindSampler(0, 0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }
    glUseProgram(tp_g.turn_program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform1i(tp_g.turn_u_tex, 0);
    glUniformMatrix3fv(tp_g.turn_u_m, 1, GL_FALSE, m);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kTurnTri);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableVertexAttribArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    /* 64 x 64 by default: the read waits only for this small draw, under the commit mutex. */
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, n, n, GL_RGBA, GL_UNSIGNED_BYTE, out);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ok = glGetError() == GL_NO_ERROR;
    restore_current(&sv);
    return ok;
}

/* ---- The Screenshot tile's capture (parity-09, shot.c) ------------------------------------------ */

/* What the panel shows, as the shot draws it (core/turn.h's tp_turn_shot_*): the source buffer (the
 * shaded or turned copy of the last commit, else the game's last framebuffer) and its size, the
 * panel's mode, the plane's rectangle on it, and the turn that makes the picture upright. The shot
 * is the panel's picture at the mode's size, black around the plane, as Android's `screencap` of
 * the display is. */
typedef struct {
    uint32_t fb_id;
    uint32_t src_w, src_h;
    uint32_t mode_w, mode_h;
    uint64_t rect[8];
    int deg;
    uint32_t w, h; /* the shot's size: the mode's, swapped by a quarter turn */
} shot_view;

/* Needs no context: the hook's own rings, the table, or the card for the size alone. 0 when
 * nothing has been shown yet or its size cannot be read. */
static int shot_view_locked(int fd, shot_view* v) {
    int i, turned = 0, mode_w = 0, mode_h = 0;
    memset(v, 0, sizeof(*v));
    v->fb_id = tp_g.last_shown_fb != 0 ? tp_g.last_shown_fb : tp_g.last_game_fb;
    if (v->fb_id == 0) return 0;
    for (i = 0; i < tp_g.turn_ring_count && !turned; i++) {
        if (tp_g.turn_ring[i].fb_id != v->fb_id) continue;
        turned = 1;
        v->deg = (360 - turn_effective()) % 360; /* the turned copy is panel-shaped: turned back */
        v->src_w = tp_g.turn_w;
        v->src_h = tp_g.turn_h;
    }
    for (i = 0; i < tp_g.ring_count && !turned && v->src_w == 0; i++) {
        if (tp_g.ring[i].fb_id != v->fb_id) continue;
        v->src_w = tp_g.ring_w;
        v->src_h = tp_g.ring_h;
    }
    if (v->src_w == 0) {
        const tp_fb* fb = tp_fbtable_find(&tp_g.fbs, v->fb_id);
        if (fb != NULL) {
            v->src_w = fb->width;
            v->src_h = fb->height;
        } else if (fd >= 0) {
            drmModeFB2Ptr info = drmModeGetFB2(fd, v->fb_id);
            if (info != NULL) {
                v->src_w = info->width;
                v->src_h = info->height;
                drmModeFreeFB2(info);
            }
        }
    }
    if (v->src_w == 0 || v->src_h == 0) return 0;
    /* The mode behind the plane, as the turned copy's rectangle reads it (turn_rect_locked). */
    if (tp_g.have_setcrtc) {
        mode_w = tp_g.setcrtc_mode.hdisplay;
        mode_h = tp_g.setcrtc_mode.vdisplay;
    } else if (tp_g.plane_rect_plane != 0 && fd >= 0) {
        plane_mode(fd, tp_g.plane_rect_plane, &mode_w, &mode_h);
    }
    if (mode_w > 0 && mode_h > 0) {
        v->mode_w = (uint32_t)mode_w;
        v->mode_h = (uint32_t)mode_h;
        if (v->fb_id != tp_g.last_game_fb && tp_g.rect_on_plane) {
            memcpy(v->rect, tp_g.rect_out, sizeof(v->rect)); /* the copy's own rectangle (7.2) */
        } else if (!turned && (tp_g.plane_rect_mask & 0xffu) == 0xffu) {
            memcpy(v->rect, tp_g.plane_rect, sizeof(v->rect)); /* the game's own */
        } else {
            /* No rectangle set (a mode set and page flips, or a full-screen plane): the buffer from
             * the panel's top-left corner, one pixel for one, as the CRTC scans it out. */
            const uint32_t cw = v->src_w < v->mode_w ? v->src_w : v->mode_w;
            const uint32_t ch = v->src_h < v->mode_h ? v->src_h : v->mode_h;
            v->rect[2] = (uint64_t)cw << 16;
            v->rect[3] = (uint64_t)ch << 16;
            v->rect[6] = cw;
            v->rect[7] = ch;
        }
    } else {
        /* The mode cannot be read (yet): the buffer as it is. */
        v->mode_w = v->src_w;
        v->mode_h = v->src_h;
        v->rect[2] = (uint64_t)v->src_w << 16;
        v->rect[3] = (uint64_t)v->src_h << 16;
        v->rect[6] = v->src_w;
        v->rect[7] = v->src_h;
    }
    /* The plane turns the buffer itself (Thimsy's SDL on VOP2's Cluster0): the buffer is upright, and
     * so is the shot. The panel's picture turned back: its box is where the plane's is, turned back. */
    if (!turned && mode_w > 0 && mode_h > 0 && tp_g.show_plane != 0 &&
        (tp_g.plane_rotation == 90 || tp_g.plane_rotation == 180 || tp_g.plane_rotation == 270)) {
        const int back = 360 - tp_g.plane_rotation;
        tp_turn_box b;
        b.x = (int64_t)v->rect[4];
        b.y = (int64_t)v->rect[5];
        b.w = (int64_t)v->rect[6];
        b.h = (int64_t)v->rect[7];
        b = tp_turn_box_map(back, v->mode_w, v->mode_h, b);
        v->rect[4] = (uint64_t)b.x;
        v->rect[5] = (uint64_t)b.y;
        v->rect[6] = (uint64_t)b.w;
        v->rect[7] = (uint64_t)b.h;
        if (tp_turn_swaps(back)) {
            const uint32_t t = v->mode_w;
            v->mode_w = v->mode_h;
            v->mode_h = t;
        }
    }
    v->w = tp_turn_swaps(v->deg) ? v->mode_h : v->mode_w;
    v->h = tp_turn_swaps(v->deg) ? v->mode_w : v->mode_h;
    return v->w != 0 && v->h != 0 && v->w <= 16384 && v->h <= 16384;
}

int tp_shade_shot_size_locked(int fd, uint32_t* w, uint32_t* h, const char** why) {
    shot_view v;
    if (!shot_view_locked(fd, &v)) {
        *why = "no-frame";
        return 0;
    }
    *w = v.w;
    *h = v.h;
    return 1;
}

int tp_shade_shot_locked(int fd, uint8_t* out, uint32_t w, uint32_t h, uint32_t stride, const char** why) {
    egl_saved sv;
    tp_fb like;
    tp_fb* fb;
    GLuint tex;
    float m[9];
    int ok;
    shot_view v;
    tp_turn_box box;
    *why = "no-context";
    if (!shot_view_locked(fd, &v)) {
        *why = "no-frame";
        return 0;
    }
    if (out == NULL || w == 0 || h == 0 || stride != w * 4u) return 0;
    if (v.w != w || v.h != h) {
        *why = "no-frame"; /* the picture changed size since it was measured */
        return 0;
    }
    if (!ensure_context() || !make_current(&sv)) return 0;
    tex = shade_ring_texture(v.fb_id, &like);
    if (tex == 0) tex = turn_ring_texture(v.fb_id);
    if (tex == 0) {
        fb = tp_fbtable_find(&tp_g.fbs, v.fb_id);
        if (fb == NULL) fb = lookup_fb(fd, v.fb_id);
        tex = fb ? fb_texture(fd, fb) : 0;
    }
    if (tex == 0 || !turn_program_locked() || !sample_target_wh((int)w, (int)h)) {
        restore_current(&sv);
        return 0;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, s_sample_fbo);
    glViewport(0, 0, (GLsizei)w, (GLsizei)h);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (tp_g.caps.gles_major >= 3) {
        glBindVertexArray(0);
        glBindSampler(0, 0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }
    /* The panel around the plane is black, as the CRTC's background is. */
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (tp_turn_shot_box(v.deg, v.mode_w, v.mode_h, v.rect, &box)) {
        tp_turn_shot_uv(v.deg, v.mode_w, v.mode_h, v.src_w, v.src_h, v.rect, m);
        glEnable(GL_SCISSOR_TEST); /* the plane's box only: the uv map holds inside it */
        glScissor((GLint)box.x, (GLint)box.y, (GLsizei)box.w, (GLsizei)box.h);
        glUseProgram(tp_g.turn_program);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex);
        /* Nearest, as the copies sample: a scaled plane's own filter is the display engine's. */
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glUniform1i(tp_g.turn_u_tex, 0);
        glUniformMatrix3fv(tp_g.turn_u_m, 1, GL_FALSE, m);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kTurnTri);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisableVertexAttribArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_SCISSOR_TEST);
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, out);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ok = glGetError() == GL_NO_ERROR;
    sample_free_locked(1); /* the full-size target goes right after the one readback */
    restore_current(&sv);
    return ok;
}

/* ---- Path S2 ---------------------------------------------------------------------------------- */

#define TP_SAVED_UNITS 16

typedef struct {
    int es3;
    GLint draw_fb, read_fb, program, active_tex, array_buffer, vao, unpack_align;
    GLint unpack_buffer, unpack_row_length, unpack_skip_rows, unpack_skip_pixels; /* ES 3 */
    GLint pack_buffer, pack_align, pack_row_length, pack_skip_rows, pack_skip_pixels; /* the grid's readback */
    GLboolean alpha_to_coverage, sample_coverage;
    GLint tex2d[TP_SAVED_UNITS], sampler[TP_SAVED_UNITS];
    int units;
    GLint viewport[4], scissor_box[4];
    GLboolean blend, depth, stencil, scissor, cull, dither, discard;
    GLboolean color_mask[4];
    GLfloat clear_color[4];
    struct {
        GLint enabled, size, type, normalized, stride, buffer;
        void* pointer;
    } attr[2];
} gl_saved;

static void gl_save(gl_saved* s, int es3) {
    int i;
    GLint max_units = 8;
    memset(s, 0, sizeof(*s));
    s->es3 = es3;
    if (es3) {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s->draw_fb);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s->read_fb);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s->vao);
        s->discard = glIsEnabled(GL_RASTERIZER_DISCARD);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &s->unpack_buffer);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &s->unpack_row_length);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &s->unpack_skip_rows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &s->unpack_skip_pixels);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &s->pack_buffer);
        glGetIntegerv(GL_PACK_ROW_LENGTH, &s->pack_row_length);
        glGetIntegerv(GL_PACK_SKIP_ROWS, &s->pack_skip_rows);
        glGetIntegerv(GL_PACK_SKIP_PIXELS, &s->pack_skip_pixels);
    } else {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &s->draw_fb);
    }
    glGetIntegerv(GL_CURRENT_PROGRAM, &s->program);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &s->active_tex);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s->array_buffer);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &s->unpack_align);
    glGetIntegerv(GL_PACK_ALIGNMENT, &s->pack_align);
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &max_units);
    s->units = max_units < TP_SAVED_UNITS ? max_units : TP_SAVED_UNITS;
    for (i = 0; i < s->units; i++) {
        glActiveTexture(GL_TEXTURE0 + (GLenum)i);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &s->tex2d[i]);
        if (es3) {
            glGetIntegerv(GL_SAMPLER_BINDING, &s->sampler[i]);
            if (s->sampler[i]) glBindSampler((GLuint)i, 0); /* the chain sets texture parameters */
        }
    }
    glGetIntegerv(GL_VIEWPORT, s->viewport);
    glGetIntegerv(GL_SCISSOR_BOX, s->scissor_box);
    s->blend = glIsEnabled(GL_BLEND);
    s->depth = glIsEnabled(GL_DEPTH_TEST);
    s->stencil = glIsEnabled(GL_STENCIL_TEST);
    s->scissor = glIsEnabled(GL_SCISSOR_TEST);
    s->cull = glIsEnabled(GL_CULL_FACE);
    s->dither = glIsEnabled(GL_DITHER);
    s->alpha_to_coverage = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
    s->sample_coverage = glIsEnabled(GL_SAMPLE_COVERAGE);
    glGetBooleanv(GL_COLOR_WRITEMASK, s->color_mask);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, s->clear_color);
    if (es3) glBindVertexArray(0); /* the attributes below are vertex array 0's */
    for (i = 0; i < 2; i++) {
        glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &s->attr[i].enabled);
        glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &s->attr[i].size);
        glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &s->attr[i].type);
        glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &s->attr[i].normalized);
        glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &s->attr[i].stride);
        glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &s->attr[i].buffer);
        glGetVertexAttribPointerv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &s->attr[i].pointer);
    }
}

static void set_cap(GLenum cap, GLboolean on) {
    if (on) glEnable(cap);
    else glDisable(cap);
}

/* After gl_save: the state the runner does not set itself but that changes what it does. A game's
 * pixel unpack buffer would turn the runner's glTexImage2D(NULL) target allocations (and a LUT's or a
 * tap table's upload) into reads at offsets into that buffer; a game's pack buffer would take the
 * grid's readback; rasterizer discard would drop every pass; the coverage switches would mask a
 * multisampled framebuffer 0. */
static void gl_neutral(const gl_saved* s) {
    if (s->es3) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glDisable(GL_RASTERIZER_DISCARD);
    }
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glDisable(GL_SAMPLE_COVERAGE);
}

static void gl_restore(const gl_saved* s) {
    int i;
    for (i = 0; i < 2; i++) {
        glBindBuffer(GL_ARRAY_BUFFER, (GLuint)s->attr[i].buffer);
        glVertexAttribPointer((GLuint)i, s->attr[i].size, (GLenum)s->attr[i].type, (GLboolean)s->attr[i].normalized,
                              s->attr[i].stride, s->attr[i].pointer);
        if (s->attr[i].enabled) glEnableVertexAttribArray((GLuint)i);
        else glDisableVertexAttribArray((GLuint)i);
    }
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)s->array_buffer);
    if (s->es3) {
        glBindVertexArray((GLuint)s->vao);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)s->draw_fb);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)s->read_fb);
        set_cap(GL_RASTERIZER_DISCARD, s->discard);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, (GLuint)s->unpack_buffer);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, s->unpack_row_length);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, s->unpack_skip_rows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, s->unpack_skip_pixels);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)s->pack_buffer);
        glPixelStorei(GL_PACK_ROW_LENGTH, s->pack_row_length);
        glPixelStorei(GL_PACK_SKIP_ROWS, s->pack_skip_rows);
        glPixelStorei(GL_PACK_SKIP_PIXELS, s->pack_skip_pixels);
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)s->draw_fb);
    }
    for (i = 0; i < s->units; i++) {
        glActiveTexture(GL_TEXTURE0 + (GLenum)i);
        glBindTexture(GL_TEXTURE_2D, (GLuint)s->tex2d[i]);
        if (s->es3 && s->sampler[i]) glBindSampler((GLuint)i, (GLuint)s->sampler[i]);
    }
    glActiveTexture((GLenum)s->active_tex);
    glUseProgram((GLuint)s->program);
    glPixelStorei(GL_UNPACK_ALIGNMENT, s->unpack_align);
    glPixelStorei(GL_PACK_ALIGNMENT, s->pack_align);
    glViewport(s->viewport[0], s->viewport[1], s->viewport[2], s->viewport[3]);
    glScissor(s->scissor_box[0], s->scissor_box[1], s->scissor_box[2], s->scissor_box[3]);
    set_cap(GL_BLEND, s->blend);
    set_cap(GL_DEPTH_TEST, s->depth);
    set_cap(GL_STENCIL_TEST, s->stencil);
    set_cap(GL_SCISSOR_TEST, s->scissor);
    set_cap(GL_CULL_FACE, s->cull);
    set_cap(GL_DITHER, s->dither);
    set_cap(GL_SAMPLE_ALPHA_TO_COVERAGE, s->alpha_to_coverage);
    set_cap(GL_SAMPLE_COVERAGE, s->sample_coverage);
    glColorMask(s->color_mask[0], s->color_mask[1], s->color_mask[2], s->color_mask[3]);
    glClearColor(s->clear_color[0], s->clear_color[1], s->clear_color[2], s->clear_color[3]);
}

/* The copy of framebuffer 0 in a format the copy accepts (framebuffer 0 bound). On ES 2,
 * glCopyTexSubImage2D into a texture with alpha from a framebuffer without it is
 * GL_INVALID_OPERATION, so an RGB window gets an RGB copy. On ES 3, a blit that resolves a
 * multisampled framebuffer 0 needs identical formats, so the copy takes the window's sized format
 * (the usual EGL configs: RGB565, RGB888, RGBA8888, RGB10_A2); a single-sampled blit converts. */
static void s2_copy_format(int es3, GLenum* internal, GLenum* format, GLenum* type) {
    GLint r = 8, g = 8, b = 8, a = 0;
    glGetIntegerv(GL_RED_BITS, &r);
    glGetIntegerv(GL_GREEN_BITS, &g);
    glGetIntegerv(GL_BLUE_BITS, &b);
    glGetIntegerv(GL_ALPHA_BITS, &a);
    *type = GL_UNSIGNED_BYTE;
    if (!es3) {
        *internal = *format = a > 0 ? GL_RGBA : GL_RGB;
    } else if (r == 5 && g == 6 && b == 5) {
        *internal = GL_RGB565;
        *format = GL_RGB;
        *type = GL_UNSIGNED_SHORT_5_6_5;
    } else if (r == 10 && g == 10 && b == 10) {
        *internal = GL_RGB10_A2;
        *format = GL_RGBA;
        *type = GL_UNSIGNED_INT_2_10_10_10_REV;
    } else if (a == 0) {
        *internal = GL_RGB8;
        *format = GL_RGB;
    } else {
        *internal = GL_RGBA8;
        *format = GL_RGBA;
    }
}

/* (Re)allocates the copy texture, and on ES 3 its framebuffer object. want is s2_copy_format's
 * choice and is what is remembered, so a fallback to RGBA8 does not reallocate every frame. */
static void s2_alloc_copy(int es3, int w, int h, GLenum want, GLenum format, GLenum type) {
    if (tp_g.s2_copy_tex == 0) glGenTextures(1, &tp_g.s2_copy_tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tp_g.s2_copy_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)want, w, h, 0, format, type, NULL);
    if (es3) {
        if (tp_g.s2_copy_fbo == 0) glGenFramebuffers(1, &tp_g.s2_copy_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, tp_g.s2_copy_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tp_g.s2_copy_tex, 0);
        if (want != GL_RGBA8 && glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    tp_g.s2_copy_format = want;
    tp_g.s2_w = w;
    tp_g.s2_h = h;
}

/* S2's chain, grid and copy were made in a game context that is gone, or going: their names mean
 * nothing now, and only the memory is freed. */
void tp_shade_s2_forget_locked(void) {
    ts_chain_forget(tp_g.s2_chain);
    tp_g.s2_chain = NULL;
    ts_grid_forget(s_s2_grid);
    s_s2_grid = NULL;
    s_s2_grid_unavailable = 0;
    tp_g.s2_dir[0] = '\0';
    tp_g.s2_ctx = EGL_NO_CONTEXT;
    tp_g.s2_copy_tex = tp_g.s2_copy_fbo = 0;
    tp_g.s2_w = tp_g.s2_h = 0;
    tp_g.s2_copy_format = 0;
    tp_g.grid_gen++; /* the detector starts over */
}

void tp_shade_s2_locked(EGLDisplay dpy, EGLSurface surface) {
    EGLContext game_ctx = eglGetCurrentContext();
    EGLint w = 0, h = 0;
    ts_gl_caps caps;
    gl_saved saved;
    ts_frame f;
    ts_run_result rr;
    int fresh;
    const char* want = tp_g.wanted_dir[0] ? tp_g.wanted_dir : tp_g.chain_dir;
    if (tp_g.s2_chain == NULL && s_failed_dir[0] != '\0' && strcmp(want, s_failed_dir) == 0) return;
    if (game_ctx == EGL_NO_CONTEXT || !eglQuerySurface(dpy, surface, EGL_WIDTH, &w) ||
        !eglQuerySurface(dpy, surface, EGL_HEIGHT, &h) || w <= 0 || h <= 0)
        return;
    while (glGetError() != GL_NO_ERROR) { /* the game's own errors are not the pass's */
    }
    ts_gl_caps_query(&caps);
    if (tp_g.s2_ctx != game_ctx) { /* a new game context: the old one's objects went with it */
        tp_shade_s2_forget_locked();
        tp_g.s2_ctx = game_ctx;
    }
    if (want[0] == '\0') {
        char d[sizeof(tp_g.wanted_dir)];
        wanted_dir(d, sizeof(d));
        snprintf(tp_g.wanted_dir, sizeof(tp_g.wanted_dir), "%s", d);
        want = tp_g.wanted_dir;
    }
    if ((tp_g.s2_chain == NULL || strcmp(tp_g.s2_dir, want) != 0) && strcmp(want, s_failed_dir) != 0) {
        /* Built in the game's context, once per type: this is the fallback path, so the one
         * blocking compile is accepted here (3.3). */
        char err[512];
        gs_status load_status = GS_STATUS_OK, create_status = GS_STATUS_OK;
        ts_bundle* b = ts_bundle_load_ex(want, &load_status, err, sizeof(err));
        ts_chain* made;
        gl_save(&saved, caps.gles_major >= 3);
        gl_neutral(&saved);
        made = b ? ts_chain_create_ex(b, &caps, NULL, &create_status, err, sizeof(err)) : NULL;
        if (made != NULL && tp_g.s2_chain != NULL) ts_chain_destroy(tp_g.s2_chain);
        gl_restore(&saved);
        if (made == NULL) {
            /* As on S1: this bundle is not tried again until the settings change, and the chain
             * before it, if any, goes on drawing. */
            const gs_status why = b ? create_status : load_status;
            tp_g.shade.status = why == GS_STATUS_UNSUPPORTED ? GS_STATUS_UNSUPPORTED
                                : b ? GS_STATUS_COMPILE_FAIL : GS_STATUS_PARSE_FAIL;
            snprintf(tp_g.shade.reason, sizeof(tp_g.shade.reason), "%.*s", (int)sizeof(tp_g.shade.reason) - 1, err);
            snprintf(s_failed_dir, sizeof(s_failed_dir), "%s", want);
            ts_bundle_free(b);
            report_locked();
            if (tp_g.s2_chain == NULL) return;
        } else {
            tp_g.s2_chain = made;
            status_ok_locked(made);
            ts_bundle_free(b);
            snprintf(tp_g.s2_dir, sizeof(tp_g.s2_dir), "%s", want);
            update_params_locked();
            apply_own_target_locked();
            s_target_used =
                gs_type_is_custom(tp_g.settings.type) ? ts_target_effective(&tp_g.settings).target : GS_TARGET_PRESET;
            report_locked();
        }
    }
    if (tp_g.s2_chain == NULL) return;
    gl_save(&saved, caps.gles_major >= 3);
    gl_neutral(&saved);
    follow_target_locked(tp_g.s2_chain);
    {
        GLenum internal, format, type;
        fresh = 0;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        s2_copy_format(caps.gles_major >= 3, &internal, &format, &type);
        if (tp_g.s2_copy_tex == 0 || tp_g.s2_w != w || tp_g.s2_h != h || tp_g.s2_copy_format != internal) {
            while (glGetError() != GL_NO_ERROR) { /* the check below is of the copy alone */
            }
            s2_alloc_copy(caps.gles_major >= 3, w, h, internal, format, type);
            fresh = 1;
        }
    }
    /* framebuffer 0 into the copy: a blit (it also resolves MSAA) on ES 3, a copy on ES 2. */
    if (caps.gles_major >= 3) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, tp_g.s2_copy_fbo);
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tp_g.s2_copy_tex);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    }
    /* Asked once per size and format, not per frame: a copy the driver refuses would be shaded empty
     * over the game's picture. */
    if (fresh && glGetError() != GL_NO_ERROR) {
        gl_restore(&saved);
        tp_shade_demote(&tp_g.shade, TP_PATH_NONE, "the game's picture cannot be copied");
        report_locked();
        return;
    }
    /* The pixel grid's passes on the copy, into framebuffer 0, in GL's rows (y_up); else the chain (the
     * test overlay: always the chain's runner, which multiplies). */
    if (tp_g.settings.test_overlay || !grid_draw_locked(&s_s2_grid, &s_s2_grid_unavailable, &caps, tp_g.s2_chain, w, h, 1, tp_g.s2_copy_tex, 0, 1,
                          &rr)) {
        fill_frame(&f, tp_g.s2_copy_tex, w, h, 1);
        f.source_y_up = 1;
        f.target_fbo = 0;
        f.target_w = w;
        f.target_h = h;
        f.target_y_up = 1;
        rr = ts_chain_run(tp_g.s2_chain, &f);
    }
    gl_restore(&saved);
    if (rr == TS_RUN_OK) {
        tp_g.shade.frame_count++;
        budget_status_clear_locked(tp_g.s2_chain);
    } else if (rr == TS_RUN_BUDGET) {
        tp_g.shade.status = GS_STATUS_PASSES;
        tp_g.shade.status_passes = ts_chain_manifest(tp_g.s2_chain)->sb.pass_count;
        report_locked();
    } else if (rr == TS_RUN_GL_ERROR) {
        tp_shade_demote(&tp_g.shade, TP_PATH_NONE, "GL error in the swap-time shader pass");
        report_locked();
    }
}

/* ---- Freeing ---------------------------------------------------------------------------------- */

void tp_shade_free_locked(void) {
    egl_saved sv;
    int i, gl;
    if (tp_g.ctx == EGL_NO_CONTEXT) {
        tp_g.shade.resources_live = 0;
        return;
    }
    tp_g.ctx_gen++; /* a compile running now forgets its chain (tp_shade_compile_on_thread) */
    gl = make_current(&sv);
    if (gl) {
        bury_chain(tp_g.chain);
        bury_chain(tp_g.pending_chain);
        free_dead_locked();
        ts_grid_destroy(tp_g.grid);
    } else {
        ts_grid_forget(tp_g.grid);
        /* The context cannot be made current: its GL objects go when it is destroyed below, so
         * only the memory and the objects that are not GL's (images, framebuffers, buffers) are
         * freed here, and a ring is never left behind for ensure_ring to reuse. */
        ts_chain_forget(tp_g.chain);
        ts_chain_forget(tp_g.pending_chain);
        for (i = 0; i < 4; i++) {
            ts_chain_forget(s_dead_chains[i]);
            s_dead_chains[i] = NULL;
        }
        for (i = 0; i < tp_g.ring_count; i++) tp_g.ring[i].renderbuffer = tp_g.ring[i].fbo = tp_g.ring[i].tex = 0;
        for (i = 0; i < s_retired_count; i++) s_retired[i].renderbuffer = s_retired[i].fbo = s_retired[i].tex = 0;
        for (i = 0; i < s_turn_retired_count; i++)
            s_turn_retired[i].renderbuffer = s_turn_retired[i].fbo = s_turn_retired[i].tex = 0;
    }
    for (i = 0; i < TP_FB_MAX; i++) {
        if (tp_g.fbs.fbs[i].in_use && tp_g.fbs.fbs[i].cookie) {
            drop_image(&tp_g.fbs.fbs[i]); /* the record stays: the game still uses it */
            tp_g.fbs.fbs[i].cookie = 0;
        }
    }
    if (gl) free_dead_locked();
    s_dead_texture_count = 0;
    free_retired();
    free_ring(0);
    turn_free_locked(gl);
    sample_free_locked(gl);
    if (gl) restore_current(&sv);
    tp_g.chain = tp_g.pending_chain = NULL;
    tp_g.grid = NULL;
    tp_g.grid_unavailable = 0;
    tp_g.grid_gen++; /* the old context's readbacks are gone: the detector starts over */
    tp_g.chain_dir[0] = tp_g.pending_dir[0] = tp_g.wanted_dir[0] = '\0';
    s_geom_valid = 0;
    tp_g.rect_rewrite = 0;
    tp_menu_quad_context_gone_locked(tp_g.ctx); /* path (c) under S1 draws in it */
    eglDestroyContext(tp_g.gl_dpy, tp_g.compile_ctx);
    eglDestroyContext(tp_g.gl_dpy, tp_g.ctx);
    tp_g.ctx = tp_g.compile_ctx = EGL_NO_CONTEXT;
    tp_g.gl_dpy = EGL_NO_DISPLAY;
    own_gbm_free(); /* after its buffers */
    tp_g.shade.resources_live = 0;
    tp_log("shader context and buffers freed");
}

void tp_shade_teardown_locked(const char* why) {
    int i;
    tp_shade_free_locked(); /* the device and the display are still valid here */
    for (i = 0; i < TP_FB_MAX; i++) {
        tp_fb* fb = &tp_g.fbs.fbs[i];
        if (!fb->in_use) continue;
        drop_image(fb); /* left only when the context was never made */
        if (fb->own_handles && tp_g.drm_fd >= 0) close_handles(tp_g.drm_fd, fb); /* before the fd can close */
    }
    s_dead_texture_count = 0;
    tp_fbtable_init(&tp_g.fbs);
    for (i = 0; i < TP_FB_MAX; i++) {
        tp_g.fb_images[i] = EGL_NO_IMAGE_KHR;
        tp_g.fb_textures[i] = 0;
    }
    memset(tp_g.req_props, 0, sizeof(tp_g.req_props));
    /* The plane's ids and rectangle belonged to the old device. */
    tp_g.show_plane = tp_g.show_fb_prop = tp_g.show_crtc_prop = 0;
    tp_g.plane_rotation = 0;
    tp_g.plane_rect_plane = 0;
    tp_g.plane_rect_mask = 0;
    tp_g.rect_on_plane = 0;
    s_mode_plane = 0;
    s_mode_retry_ns = 0;
    tp_shade_s2_forget_locked(); /* the game's context is going too */
    /* What failed on the old device or display is tried again on the new one. */
    s_failed_dir[0] = '\0';
    s_context_failed = EGL_NO_DISPLAY;
    s_unknown_fbs = 0;
    tp_g.turn_failed = 0;
    s_turn_logged_fail = 0;
    /* The fd may be closed, and its number given to something else, before the next flip. */
    tp_g.drm_fd = -1;
    tp_g.last_game_fb = 0;
    tp_g.have_setcrtc = 0;
    tp_shade_note_teardown(&tp_g.shade);
    tp_log("%s: the hook's objects on it freed", why ? why : "teardown");
}

void tp_shade_s2_free_locked(void) {
    ts_gl_caps caps;
    gl_saved saved;
    if (tp_g.s2_chain == NULL && s_s2_grid == NULL) return;
    if (eglGetCurrentContext() == EGL_NO_CONTEXT || eglGetCurrentContext() != tp_g.s2_ctx)
        return; /* only in the context that owns it; another context's swap waits */
    while (glGetError() != GL_NO_ERROR) {
    }
    ts_gl_caps_query(&caps);
    gl_save(&saved, caps.gles_major >= 3);
    if (tp_g.s2_chain) ts_chain_destroy(tp_g.s2_chain);
    ts_grid_destroy(s_s2_grid); /* its readbacks in flight go with it */
    s_s2_grid = NULL;
    s_s2_grid_unavailable = 0;
    if (tp_g.s2_copy_fbo) glDeleteFramebuffers(1, &tp_g.s2_copy_fbo);
    if (tp_g.s2_copy_tex) glDeleteTextures(1, &tp_g.s2_copy_tex);
    gl_restore(&saved);
    tp_g.s2_chain = NULL;
    tp_g.s2_dir[0] = '\0';
    tp_g.s2_copy_tex = tp_g.s2_copy_fbo = 0;
    tp_g.s2_w = tp_g.s2_h = 0;
    tp_g.s2_copy_format = 0;
    tp_g.grid_gen++; /* S2's readbacks are gone: the detector starts over */
    tp_log("S2: shader off for 10 s: chain, grid and copy freed");
}
