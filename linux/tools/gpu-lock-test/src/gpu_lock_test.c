/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * gpu-lock-test: the Linux GPU Lock Test (docs/linux/overlay.md 8.1, check Z12). It locks up the
 * graphics on purpose, to see what the Quick Menu over a game does when the game wedges the GPU,
 * and later to test the CPU Quick Menu (thimsy-rescue). Dev images only.
 *
 * GLES 3 through Thimsy's SDL2 on KMSDRM, so the plane hook attaches as it does to a game; the
 * context itself comes from EGL, so it can ask to be lost on a GPU reset (make_robust_context). One
 * thread draws (the GL thread, here also the event thread); a second thread prints the status
 * every second, so a stuck draw still shows how long it has been stuck.
 *
 *   hog        full-screen draws of about 300 ms each (N tuned with glFinish), then back to back
 *   hang       draws of 2^31 - 1 steps that only the driver can stop; a fence after each, and
 *              the log says how soon each was seen finished and how old the oldest pending is
 *   stall      one such draw, then the GL thread waits on its fence with no timeout; nothing
 *              answers any more (no events are read)
 *   ui-freeze  the program sleeps for ever; no GPU work
 *   probe      offscreen 64x64 draws whose loop bound doubles from 1024 to 2^31 - 1, each waited
 *              on and read back: where the driver cuts a draw short, or a 30 s lock
 *
 * Every draw writes its own tag in blue (1 to 250), so a pixel an earlier draw left is never
 * counted as this one's. The modes and their rules are the Android tool's (tools/gpu-lock-test,
 * nano-144 f50cadc9), reimplemented here from its README (this program is MIT).
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <SDL.h>

#include "glt_core.h"

#ifndef GL_CONTEXT_LOST
#define GL_CONTEXT_LOST 0x0507
#endif
#ifndef GL_RESET_NOTIFICATION_STRATEGY
#define GL_RESET_NOTIFICATION_STRATEGY 0x8256
#endif
#ifndef GL_LOSE_CONTEXT_ON_RESET
#define GL_LOSE_CONTEXT_ON_RESET 0x8252
#endif
#ifndef EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT
#define EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT 0x3138
#endif
#ifndef EGL_LOSE_CONTEXT_ON_RESET_EXT
#define EGL_LOSE_CONTEXT_ON_RESET_EXT 0x31BF
#endif

typedef GLenum(GL_APIENTRYP reset_status_fn)(void);

/* One triangle that covers the screen, from the vertex id alone (no buffers). */
static const char kVertex[] =
    "#version 300 es\n"
    "void main() {\n"
    "  int v = gl_VertexID;\n"
    "  vec2 corner = vec2(v == 1 ? 2.0 : 0.0, v == 2 ? 2.0 : 0.0);\n"
    "  gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

/* A loop of uSteps steps whose exit test reads a uniform (uStop is always -1 and v stays in
 * [0, 1)), so the compiler can neither unroll nor drop it, and it always runs uSteps times. The
 * integers are highp: ES 3's fragment default is mediump, which may be 16 bits, where 2^31 - 1 is
 * no longer 2^31 - 1. */
static const char kFragment[] =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform int uSteps;\n"
    "uniform float uStop;\n"
    "uniform float uSeed;\n"
    "uniform float uTag;\n"
    "out vec4 outColor;\n"
    "void main() {\n"
    "  float v = fract(gl_FragCoord.x * 0.0123 + uSeed);\n"
    "  float w = fract(gl_FragCoord.y * 0.0071 + uSeed * 0.25);\n"
    "  for (int k = 0; k < uSteps; ++k) {\n"
    "    v = fract(sin(v * 91.345 + w * 47.853) * 24634.6345);\n"
    "    w = fract(w + v * 0.7548776);\n"
    "    if (v < uStop) { break; }\n"
    "  }\n"
    "  outColor = vec4(v, w, uTag, 1.0);\n"
    "}\n";

static const char kWarning[] =
    "Test program: locks up the graphics. Press the hotkey for the Quick Menu (the CPU Quick Menu when the "
    "graphics are stuck, once thimsy-rescue exists) and choose Close Game.";

/* The status, shared with the status thread. */
static pthread_mutex_t st_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    glt_mode mode;
    int tuning;
    uint64_t frames;
    double last_draw_ms;
    int iterations;
    int contexts, losses, gl_errors;
    double frame_began_ms;
    double hang_done_ms;
    int pending;
    double oldest_submit_ms;
    char probe[256];
} st;

static SDL_Window* win;
static SDL_GLContext sdl_ctx;               /* SDL's own context: never asks for a reset strategy */
static EGLDisplay egl_dpy = EGL_NO_DISPLAY; /* SDL's display, surface and config, read once */
static EGLSurface egl_surf = EGL_NO_SURFACE;
static EGLContext sdl_egl_ctx = EGL_NO_CONTEXT;
static EGLConfig egl_cfg;
static int egl_cfg_ok;
static EGLContext robust_ctx = EGL_NO_CONTEXT; /* the lose-context-on-reset one, when made */
static int W = 1, H = 1;
static GLuint prog;
static GLint u_steps = -1, u_stop = -1, u_seed = -1, u_tag = -1;
static int tag = 1;
static reset_status_fn get_reset;
static int robust;
static int loss_reported;
static int picked;
static int warmup;
static glt_hang hang;
static glt_probe probe;
static GLuint probe_fbo, probe_tex;
static double prev_frame_ms;
static double last_log_ms;

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* One line under stdout's lock, so the status thread's line never lands inside it. */
__attribute__((format(printf, 1, 2))) static void logf_(const char* fmt, ...) {
    va_list ap;
    flockfile(stdout);
    printf("gpu-lock-test: ");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    fflush(stdout);
    funlockfile(stdout);
}

/* Appends to BUF (LEN bytes, *USED written so far); stops quietly when it is full. */
__attribute__((format(printf, 4, 5))) static void append(char* buf, size_t len, size_t* used, const char* fmt, ...) {
    va_list ap;
    int n;
    if (*used + 1 >= len) return;
    va_start(ap, fmt);
    n = vsnprintf(buf + *used, len - *used, fmt, ap);
    va_end(ap);
    if (n > 0) *used = *used + (size_t)n < len ? *used + (size_t)n : len - 1;
}

/* ---- the status thread ------------------------------------------------------------------- */

static void* status_thread(void* arg) {
    (void)arg;
    for (;;) {
        char line[768];
        size_t used = 0;
        double now;
        sleep(1);
        now = now_ms();
        line[0] = 0;
        pthread_mutex_lock(&st_lock);
        if (st.mode == GLT_IDLE) {
            pthread_mutex_unlock(&st_lock);
            continue;
        }
        append(line, sizeof(line), &used, "mode: %s%s", glt_mode_name(st.mode),
               st.mode == GLT_HOG ? (st.tuning ? " (tuning)" : " (tuned)") : "");
        if (st.mode == GLT_HANG) {
            if (st.hang_done_ms < 0) {
                append(line, sizeof(line), &used, "   GPU: no draw seen finished yet");
            } else {
                append(line, sizeof(line), &used, "   a draw seen finished within %.1f ms", st.hang_done_ms);
            }
            append(line, sizeof(line), &used, "   pending: %d", st.pending);
            if (st.pending && st.oldest_submit_ms > 0) {
                append(line, sizeof(line), &used, " (oldest %.1f s)", (now - st.oldest_submit_ms) / 1000.0);
            }
        }
        append(line, sizeof(line), &used,
               "   frames: %llu   last draw: %.1f ms   N: %d   contexts: %d   context losses: %d   GL errors: %d",
               (unsigned long long)st.frames, st.last_draw_ms, st.iterations, st.contexts, st.losses, st.gl_errors);
        if (st.frame_began_ms > 0) {
            append(line, sizeof(line), &used, "   since the last frame began: %.1f s",
                   (now - st.frame_began_ms) / 1000.0);
        }
        if (st.mode == GLT_PROBE) append(line, sizeof(line), &used, "   probe: %s", st.probe);
        pthread_mutex_unlock(&st_lock);
        printf("status: %s\n", line);
        fflush(stdout);
    }
    return NULL;
}

#define ST(field, value)                \
    do {                                \
        pthread_mutex_lock(&st_lock);   \
        st.field = (value);             \
        pthread_mutex_unlock(&st_lock); \
    } while (0)

/* ---- GL set-up --------------------------------------------------------------------------- */

static GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    GLint ok = 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char info[1024];
        glGetShaderInfoLog(s, sizeof(info), NULL, info);
        logf_("%s shader failed: %s", type == GL_VERTEX_SHADER ? "vertex" : "fragment", info);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint build_program(void) {
    GLuint vs = compile(GL_VERTEX_SHADER, kVertex), fs = compile(GL_FRAGMENT_SHADER, kFragment), p;
    GLint ok = 0;
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char info[1024];
        glGetProgramInfoLog(p, sizeof(info), NULL, info);
        logf_("link failed: %s", info);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

static void drain_errors(void) {
    int i;
    for (i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {
        /* errors from before this context's first frame are not the test's */
    }
}

/* 1 when NAME is a whole word of the space-separated LIST. */
static int has_extension(const char* list, const char* name) {
    size_t len = strlen(name);
    const char* p = list;
    while (p && (p = strstr(p, name)) != NULL) {
        if ((p == list || p[-1] == ' ') && (p[len] == ' ' || p[len] == 0)) return 1;
        p += len;
    }
    return 0;
}

/* SDL2's EGL code (which KMSDRM uses) sends only EGL_CONTEXT_FLAGS_KHR to eglCreateContext, never
 * a reset strategy, so SDL_GL_CONTEXT_RESET_NOTIFICATION does nothing here. As Android's tool does,
 * this asks EGL itself for an ES 3 context lost on a GPU reset (EGL_EXT_create_context_robustness,
 * the strategy only, no robust access), on SDL's config, and makes it current on SDL's surface;
 * SDL_GL_SwapWindow still swaps that surface. Returns 1 when it is current, else 0 (logged). */
static int make_robust_context(void) {
    static const EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT,
                                   EGL_LOSE_CONTEXT_ON_RESET_EXT, EGL_NONE};
    if (egl_dpy == EGL_NO_DISPLAY || egl_surf == EGL_NO_SURFACE || !egl_cfg_ok) {
        logf_("no EGL display, surface or config from SDL: no reset notification");
        return 0;
    }
    if (!has_extension(eglQueryString(egl_dpy, EGL_EXTENSIONS), "EGL_EXT_create_context_robustness")) {
        logf_("the driver offers no EGL_EXT_create_context_robustness: no reset notification (PARITY.md)");
        return 0;
    }
    eglBindAPI(EGL_OPENGL_ES_API);
    robust_ctx = eglCreateContext(egl_dpy, egl_cfg, EGL_NO_CONTEXT, attrs);
    if (robust_ctx == EGL_NO_CONTEXT) {
        logf_("no robust context (EGL error 0x%x); using a plain one", (unsigned)eglGetError());
        return 0;
    }
    if (!eglMakeCurrent(egl_dpy, egl_surf, egl_surf, robust_ctx)) {
        logf_("the robust context cannot be made current (EGL error 0x%x); using a plain one",
              (unsigned)eglGetError());
        eglDestroyContext(egl_dpy, robust_ctx);
        robust_ctx = EGL_NO_CONTEXT;
        return 0;
    }
    return 1;
}

/* SDL's context (made once: it owns the window's EGL surface), then the lose-context-on-reset
 * context over it when the driver offers one, else SDL's own. Returns 0, or -1. */
static int make_context(void) {
    GLint strategy = 0;
    int n;
    if (!sdl_ctx) {
        EGLint id = 0, count = 0;
        EGLConfig cfg;
        sdl_ctx = SDL_GL_CreateContext(win);
        if (!sdl_ctx) {
            logf_("SDL_GL_CreateContext: %s", SDL_GetError());
            return -1;
        }
        SDL_GL_SetSwapInterval(1);
        /* SDL_GL_CreateContext left its context current: read what it made */
        egl_dpy = eglGetCurrentDisplay();
        egl_surf = eglGetCurrentSurface(EGL_DRAW);
        sdl_egl_ctx = eglGetCurrentContext();
        egl_cfg_ok = 0;
        if (egl_dpy != EGL_NO_DISPLAY && sdl_egl_ctx != EGL_NO_CONTEXT &&
            eglQueryContext(egl_dpy, sdl_egl_ctx, EGL_CONFIG_ID, &id)) {
            const EGLint want[] = {EGL_CONFIG_ID, id, EGL_NONE};
            if (eglChooseConfig(egl_dpy, want, &cfg, 1, &count) && count == 1) {
                egl_cfg = cfg;
                egl_cfg_ok = 1;
            }
        }
    }
    /* SDL's bookkeeping still says its context is current, so SDL_GL_MakeCurrent would do nothing
     * after a renewal: EGL makes it current again itself. */
    if (!make_robust_context() && egl_dpy != EGL_NO_DISPLAY && sdl_egl_ctx != EGL_NO_CONTEXT &&
        eglGetCurrentContext() != sdl_egl_ctx && !eglMakeCurrent(egl_dpy, egl_surf, egl_surf, sdl_egl_ctx)) {
        logf_("SDL's context cannot be made current again (EGL error 0x%x)", (unsigned)eglGetError());
        return -1;
    }
    SDL_GL_GetDrawableSize(win, &W, &H);
    if (W < 1) W = 1;
    if (H < 1) H = 1;
    glGetIntegerv(GL_RESET_NOTIFICATION_STRATEGY, &strategy);
    get_reset = (reset_status_fn)SDL_GL_GetProcAddress("glGetGraphicsResetStatus");
    if (!get_reset) get_reset = (reset_status_fn)SDL_GL_GetProcAddress("glGetGraphicsResetStatusKHR");
    if (!get_reset) get_reset = (reset_status_fn)SDL_GL_GetProcAddress("glGetGraphicsResetStatusEXT");
    robust = strategy == GL_LOSE_CONTEXT_ON_RESET && get_reset != NULL;
    drain_errors();
    prog = build_program();
    if (prog) {
        u_steps = glGetUniformLocation(prog, "uSteps");
        u_stop = glGetUniformLocation(prog, "uStop");
        u_seed = glGetUniformLocation(prog, "uSeed");
        u_tag = glGetUniformLocation(prog, "uTag");
    }
    probe_fbo = 0;
    probe_tex = 0;
    glt_hang_init(&hang); /* the old context's fences went with it */
    pthread_mutex_lock(&st_lock);
    n = ++st.contexts;
    st.pending = 0;
    pthread_mutex_unlock(&st_lock);
    logf_("context #%d: %s, %s, %dx%d%s", n, (const char*)glGetString(GL_RENDERER),
          (const char*)glGetString(GL_VERSION), W, H, robust ? ", lose-context-on-reset" : ", no reset notification");
    loss_reported = 0;
    warmup = 1; /* a tuning draw timed on a new context would include the compile */
    prev_frame_ms = 0;
    return 0;
}

static unsigned reset_status(void) {
    return robust ? (unsigned)get_reset() : 0u;
}

static void context_lost(const char* why) {
    int losses;
    if (loss_reported) return;
    loss_reported = 1;
    pthread_mutex_lock(&st_lock);
    losses = ++st.losses;
    pthread_mutex_unlock(&st_lock);
    logf_("context loss: %s (losses: %d); making a new context", why, losses);
}

/* A lost context answers every call at once with an error: make a new one and go on. The
 * lose-context-on-reset context is destroyed and made again; SDL's own (it holds the surface) only
 * when it was the one drawing. Destroying a dead context may fail: that is logged. */
static void renew_context(void) {
    if (robust_ctx != EGL_NO_CONTEXT) {
        eglMakeCurrent(egl_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (!eglDestroyContext(egl_dpy, robust_ctx)) {
            logf_("eglDestroyContext failed (EGL error 0x%x)", (unsigned)eglGetError());
        }
        robust_ctx = EGL_NO_CONTEXT;
    } else {
        SDL_GL_MakeCurrent(win, NULL);
        SDL_GL_DeleteContext(sdl_ctx);
        sdl_ctx = NULL;
    }
    if (make_context() != 0) {
        logf_("no new context: stopping");
        exit(1);
    }
}

static void check_errors(void) {
    static double last_error_log;
    int i;
    for (i = 0; i < 16; i++) {
        GLenum e = glGetError();
        int errors;
        if (e == GL_NO_ERROR) break;
        pthread_mutex_lock(&st_lock);
        errors = ++st.gl_errors;
        pthread_mutex_unlock(&st_lock);
        if (e == GL_CONTEXT_LOST) {
            context_lost("glGetError says GL_CONTEXT_LOST");
            break;
        }
        if (now_ms() - last_error_log >= 1000) {
            last_error_log = now_ms();
            logf_("GL error 0x%x (errors so far: %d)", e, errors);
        }
    }
    if (robust) {
        unsigned s = reset_status();
        if (s) {
            char why[64];
            snprintf(why, sizeof(why), "glGetGraphicsResetStatus 0x%x", s);
            context_lost(why);
        }
    }
    if (loss_reported) renew_context();
}

/* ---- drawing ----------------------------------------------------------------------------- */

static uint64_t frames_now(void) {
    uint64_t f;
    pthread_mutex_lock(&st_lock);
    f = st.frames;
    pthread_mutex_unlock(&st_lock);
    return f;
}

static void count_frame(void) {
    pthread_mutex_lock(&st_lock);
    st.frames++;
    pthread_mutex_unlock(&st_lock);
}

static void draw(int n) {
    glUseProgram(prog);
    glUniform1i(u_steps, n);
    glUniform1f(u_stop, -1.0f);
    glUniform1f(u_seed, (GLfloat)(frames_now() % 1000) * 0.001f);
    tag = glt_next_tag(tag);
    glUniform1f(u_tag, (GLfloat)tag / 255.0f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* Whether glClientWaitSync's answer R says the draw has ended. A wait that could not be made answers
 * GL_WAIT_FAILED, or 0 on a lost context in Mesa. */
static int signalled(GLenum r) {
    return r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED;
}

static void clear_to(float r, float g, float b) {
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

static void log_every_second(double now, const char* note) {
    int n;
    double last;
    if (now - last_log_ms < 1000) return;
    last_log_ms = now;
    pthread_mutex_lock(&st_lock);
    n = st.iterations;
    last = st.last_draw_ms;
    pthread_mutex_unlock(&st_lock);
    logf_("%s: frame %llu, per-draw %.1f ms, N=%d%s%s", glt_mode_name(st.mode), (unsigned long long)frames_now(), last,
          n, note[0] ? "; " : "", note);
}

/* The picker, before a mode is chosen: five columns, the chosen one framed in white. */
static void draw_picker(void) {
    static const float kColours[5][3] = {
        {0.80f, 0.15f, 0.10f}, {0.85f, 0.45f, 0.05f}, {0.75f, 0.10f, 0.75f}, {0.15f, 0.30f, 0.85f}, {0.15f, 0.65f, 0.25f}};
    int i, cw = W / 5, m = W / 80 > 2 ? W / 80 : 2;
    glViewport(0, 0, W, H);
    clear_to(0.05f, 0.05f, 0.12f);
    glEnable(GL_SCISSOR_TEST);
    for (i = 0; i < 5; i++) {
        if (i == picked) {
            glScissor(i * cw, H / 4 - m, cw, H / 2 + 2 * m);
            clear_to(1, 1, 1);
        }
        glScissor(i * cw + m, H / 4, cw - 2 * m, H / 2);
        clear_to(kColours[i][0], kColours[i][1], kColours[i][2]);
    }
    glDisable(GL_SCISSOR_TEST);
}

/* HOG: while tuning, one draw a frame timed with glFinish, doubling N until a draw takes about
 * GLT_TARGET_MS (then one proportional step); after that no glFinish, so the queue stays full. */
static void do_hog(double now) {
    int n;
    pthread_mutex_lock(&st_lock);
    n = st.iterations;
    pthread_mutex_unlock(&st_lock);
    if (st.tuning) {
        double t0 = now_ms(), ms;
        int tuned = 0, next;
        draw(n);
        glFinish();
        ms = now_ms() - t0;
        ST(last_draw_ms, ms);
        count_frame();
        if (warmup) {
            warmup = 0;
            return;
        }
        next = glt_hog_step(n, ms, &tuned);
        if (tuned) {
            logf_("hog: tuned N=%d (N=%d took %.1f ms; target %.0f ms)", next, n, ms, GLT_TARGET_MS);
        } else {
            logf_("hog: tuning: N=%d took %.1f ms; trying N=%d", n, ms, next);
        }
        pthread_mutex_lock(&st_lock);
        st.iterations = next;
        st.tuning = !tuned;
        pthread_mutex_unlock(&st_lock);
        return;
    }
    draw(n);
    count_frame();
    /* with the queue full, the time between frames is the time the GPU takes per draw */
    if (prev_frame_ms > 0) ST(last_draw_ms, now - prev_frame_ms);
    prev_frame_ms = now;
    log_every_second(now, "");
}

/* HANG: a fence after the draw just submitted; the earlier ones are polled without waiting, so the
 * log says whether, and how soon, each "endless" draw was seen finished. A fence signals when its
 * job ends for any reason (a stop or a fault too), so "finished" never means the loop ran. */
static void watch_hang_draw(double now) {
    static int unwatched_logged;
    GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    const glt_pending* oldest;
    char line[256];
    uint64_t dropped = 0;
    if (!fence && !unwatched_logged) {
        unwatched_logged = 1;
        logf_("hang: no fence for draw #%llu, so it is not among the pending ones (logged once)",
              (unsigned long long)frames_now());
    }
    if (fence && glt_hang_push(&hang, (uint64_t)(uintptr_t)fence, frames_now(), now, &dropped)) {
        glDeleteSync((GLsync)(uintptr_t)dropped);
    }
    while ((oldest = glt_hang_oldest(&hang)) != NULL) {
        GLenum r = glClientWaitSync((GLsync)(uintptr_t)oldest->fence, 0, 0);
        if (!signalled(r)) break;
        glDeleteSync((GLsync)(uintptr_t)oldest->fence);
        glt_hang_finished(&hang, now_ms());
    }
    /* Android's order: the poll first, so a draw that finished is logged, then the trim */
    while (glt_hang_trim(&hang, &dropped)) glDeleteSync((GLsync)(uintptr_t)dropped);
    if (glt_hang_stuck(&hang, now, line, sizeof(line))) logf_("%s", line);
    oldest = glt_hang_oldest(&hang);
    pthread_mutex_lock(&st_lock);
    st.pending = hang.count;
    st.oldest_submit_ms = oldest ? oldest->submit_ms : 0;
    st.hang_done_ms = hang.last_done_ms;
    pthread_mutex_unlock(&st_lock);
}

/* HANG: every frame submits a draw of 2^31 - 1 steps. The thread blocks wherever the driver makes
 * it wait (the swap, the next buffer); when the driver stops or resets the job, the next frame
 * submits another. A lost context is renewed and it goes on. */
static void do_hang(double now) {
    int slow = 0;
    char note[256];
    if (prev_frame_ms > 0) {
        double held = now - prev_frame_ms;
        ST(last_draw_ms, held);
        slow = held > 1000;
    }
    prev_frame_ms = now;
    draw(GLT_HANG_ITERATIONS);
    count_frame();
    watch_hang_draw(now);
    if (slow || now - last_log_ms >= 1000) {
        double held;
        last_log_ms = now;
        pthread_mutex_lock(&st_lock);
        held = st.last_draw_ms;
        pthread_mutex_unlock(&st_lock);
        glt_hang_note(&hang, now_ms(), note, sizeof(note));
        logf_("hang: draw #%llu submitted (loop bound 0x%x); previous frame %.1f ms; %s",
              (unsigned long long)frames_now(), GLT_HANG_ITERATIONS, held, note);
    }
}

/* STALL: whether the draw wrote the centre pixel. Returns the readback's GL error. */
static GLenum centre_note(char* out, size_t len) {
    uint8_t px[4] = {0, 0, 0, 0};
    GLenum e;
    glReadPixels(W / 2, H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    e = glGetError();
    if (e != GL_NO_ERROR) {
        snprintf(out, len, "centre pixel not read (GL error 0x%x)", e);
    } else {
        glt_centre_note(px[0], px[1], px[2], tag, out, len);
    }
    return e;
}

/* STALL: one hang draw, then glClientWaitSync on its fence with GL_TIMEOUT_IGNORED. Nothing reads
 * events any more, so the program never answers. If the driver ends the job and the wait
 * returns, it says whether the draw wrote the centre pixel, makes a lost context again, submits
 * another draw and waits again. */
static void do_stall(void) {
    int first = 1;
    for (;;) {
        GLsync fence;
        GLenum r, err, read_err;
        unsigned reset;
        double t0, ms;
        char note[160];
        glViewport(0, 0, W, H);
        clear_to(1, 0, 1); /* magenta: whether the draw wrote is read back after the wait */
        draw(GLT_HANG_ITERATIONS);
        count_frame();
        fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        glFlush();
        if (first) {
            logf_("stall: hang draw submitted; the thread now waits on its fence with GL_TIMEOUT_IGNORED and reads no "
                  "events");
        }
        first = 0;
        t0 = now_ms();
        ST(frame_began_ms, t0);
        r = fence ? glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, GL_TIMEOUT_IGNORED) : GL_WAIT_FAILED;
        if (!signalled(r)) glFinish(); /* the fence cannot be waited on: this waits for the draw too */
        ms = now_ms() - t0;
        ST(last_draw_ms, ms);
        if (fence) glDeleteSync(fence);
        err = glGetError();
        read_err = centre_note(note, sizeof(note));
        reset = reset_status();
        logf_("stall: glClientWaitSync returned 0x%x after %.1f ms (glGetError 0x%x, reset status 0x%x); %s; "
              "submitting another hang draw",
              r, ms, err, reset, note);
        if (ms < 100) sleep(1); /* a draw that ends at once: do not spin */
        /* a driver may report a reset only once, so it is noted here, not left to check_errors */
        if (reset || err == GL_CONTEXT_LOST || read_err == GL_CONTEXT_LOST) context_lost("after the stall draw");
        check_errors();
        while (!prog) {
            logf_("stall: no program (see the shader log above): nothing is submitted");
            sleep(1);
            check_errors();
        }
    }
}

/* UI-FREEZE: the program sleeps for ever. No GPU work. The baseline unresponsive game. */
static void do_freeze(void) {
    logf_("ui-freeze: the program now sleeps for ever");
    for (;;) sleep(60);
}

static int make_probe_target(void) {
    GLenum status;
    glGenTextures(1, &probe_tex);
    glBindTexture(GL_TEXTURE_2D, probe_tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, GLT_PROBE_SIZE, GLT_PROBE_SIZE);
    glGenFramebuffers(1, &probe_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, probe_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, probe_tex, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        logf_("probe: offscreen target incomplete (0x%x)", status);
        probe_fbo = 0;
        return 0;
    }
    return 1;
}

/* PROBE: waits on the draw's fence in 100 ms steps, logging every 5 s, and once as a lock after
 * GLT_PROBE_LOCK_MS (it goes on waiting). Without a fence to wait on, glFinish waits: the time is still
 * the draw's, but nothing is logged meanwhile. */
static GLenum wait_probe(GLsync fence, double t0) {
    double next_log = 5000;
    int lock_logged = 0;
    for (;;) {
        GLenum r = fence ? glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, (GLuint64)100000000) : GL_WAIT_FAILED;
        double ms;
        if (r != GL_TIMEOUT_EXPIRED) {
            if (!signalled(r)) {
                logf_("probe: N=%d has no fence to wait on (0x%x): glFinish waits, and a lock shows only in the "
                      "status line",
                      probe.n, r);
                glFinish();
            }
            return r;
        }
        ms = now_ms() - t0;
        ST(last_draw_ms, ms);
        if (ms >= GLT_PROBE_LOCK_MS && !lock_logged) {
            char line[256];
            lock_logged = 1;
            glt_probe_lock_note(&probe, ms, line, sizeof(line));
            pthread_mutex_lock(&st_lock);
            snprintf(st.probe, sizeof(st.probe), "%s", line);
            pthread_mutex_unlock(&st_lock);
            logf_("probe: %s", line);
        } else if (ms >= next_log) {
            logf_("probe: N=%d still running after %.0f s", probe.n, ms / 1000.0);
        }
        while (next_log <= ms) next_log += 5000;
    }
}

/* PROBE: one draw a frame into the 64x64 target cleared to transparent black, waited on and read
 * back; glt_probe_draw decides whether it ran to its end. */
static void do_probe(void) {
    static uint8_t px[GLT_PROBE_SIZE * GLT_PROBE_SIZE * 4];
    const int total = GLT_PROBE_SIZE * GLT_PROBE_SIZE;
    double t0, ms;
    GLsync fence;
    GLenum result, error;
    unsigned reset;
    int written;
    char line[512];
    glt_probe_verdict v;
    if (probe.done) {
        glViewport(0, 0, W, H);
        clear_to(0.05f, 0.05f, 0.12f);
        return;
    }
    /* Draws of the mode before (hang's, hog's) may still run, or have lost the context: neither may
     * count as this draw's time or reset. */
    glFinish();
    check_errors();
    if (!prog) return;
    if (!probe_fbo && !make_probe_target()) {
        probe.done = 1;
        pthread_mutex_lock(&st_lock);
        snprintf(st.probe, sizeof(st.probe), "no offscreen target (see the log)");
        pthread_mutex_unlock(&st_lock);
        return;
    }
    ST(iterations, probe.n);
    glBindFramebuffer(GL_FRAMEBUFFER, probe_fbo);
    glViewport(0, 0, GLT_PROBE_SIZE, GLT_PROBE_SIZE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    t0 = now_ms();
    draw(probe.n);
    fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
    result = wait_probe(fence, t0);
    ms = now_ms() - t0;
    if (fence) glDeleteSync(fence);
    glReadPixels(0, 0, GLT_PROBE_SIZE, GLT_PROBE_SIZE, GL_RGBA, GL_UNSIGNED_BYTE, px);
    written = glt_count_written(px, total, tag);
    reset = reset_status();
    error = glGetError();
    if (error != GL_NO_ERROR) {
        pthread_mutex_lock(&st_lock);
        st.gl_errors++;
        pthread_mutex_unlock(&st_lock);
    }
    if (!reset && error == GL_CONTEXT_LOST) reset = error; /* lost, though no status says why */
    if (reset) {
        char why[96];
        snprintf(why, sizeof(why), "reset status 0x%x after the probe draw of N=%d", reset, probe.n);
        context_lost(why);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H);
    clear_to(0.05f, 0.05f, 0.12f);
    ST(last_draw_ms, ms);
    count_frame();
    v = glt_probe_draw(&probe, ms, written, total, reset, error, line, sizeof(line));
    logf_("%s (fence 0x%x, GL error 0x%x)", line, result, error);
    pthread_mutex_lock(&st_lock);
    snprintf(st.probe, sizeof(st.probe), "%s", probe.result);
    pthread_mutex_unlock(&st_lock);
    if (v != GLT_PROBE_NEXT) logf_("probe: %s", probe.result);
}

/* ---- modes and input --------------------------------------------------------------------- */

static void enter(glt_mode m) {
    pthread_mutex_lock(&st_lock);
    if (st.mode == GLT_STALL || st.mode == GLT_UI_FREEZE) {
        pthread_mutex_unlock(&st_lock);
        return;
    }
    st.mode = m;
    st.last_draw_ms = 0;
    st.frame_began_ms = 0;
    st.tuning = 0;
    if (m == GLT_HOG) {
        st.iterations = GLT_FIRST_ITERATIONS;
        st.tuning = 1;
    } else if (m == GLT_HANG || m == GLT_STALL) {
        st.iterations = GLT_HANG_ITERATIONS;
        st.hang_done_ms = -1;
    } else if (m == GLT_PROBE) {
        st.iterations = GLT_PROBE_FIRST;
        snprintf(st.probe, sizeof(st.probe), "probing...");
    }
    pthread_mutex_unlock(&st_lock);
    prev_frame_ms = 0;
    warmup = 1;
    if (m == GLT_HANG || m == GLT_STALL) glt_hang_init(&hang);
    if (m == GLT_PROBE) glt_probe_init(&probe);
    logf_("mode %s", glt_mode_name(m));
}

static void handle_events(void) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        int digit = 0, move = 0, pick = 0;
        switch (ev.type) {
        case SDL_QUIT:
            logf_("quit");
            exit(0);
        case SDL_CONTROLLERDEVICEADDED:
            SDL_GameControllerOpen(ev.cdevice.which);
            break;
        case SDL_KEYDOWN:
            if (ev.key.repeat) break; /* a held key would start its mode again and again */
            if (ev.key.keysym.sym >= SDLK_1 && ev.key.keysym.sym <= SDLK_5) digit = ev.key.keysym.sym - SDLK_1 + 1;
            if (ev.key.keysym.sym >= SDLK_KP_1 && ev.key.keysym.sym <= SDLK_KP_5) {
                digit = ev.key.keysym.sym - SDLK_KP_1 + 1;
            }
            if (ev.key.keysym.sym == SDLK_LEFT) move = -1;
            if (ev.key.keysym.sym == SDLK_RIGHT) move = 1;
            if (ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER) pick = 1;
            break;
        case SDL_CONTROLLERBUTTONDOWN:
            if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_LEFT) move = -1;
            if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) move = 1;
            /* South, by position (the controls are by position on both builds) */
            if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_A) pick = 1;
            break;
        default:
            break;
        }
        if (digit) {
            enter(glt_mode_for_key(digit));
        } else if (st.mode == GLT_IDLE && move) {
            picked = (picked + move + 5) % 5;
        } else if (st.mode == GLT_IDLE && pick) {
            enter(glt_mode_for_key(picked + 1));
        }
    }
}

static void usage(void) {
    fputs("usage: gpu-lock-test [--mode hog|hang|stall|ui-freeze|probe]\n"
          "Locks up the graphics on purpose (docs/linux/overlay.md 8.1, check Z12). Without --mode it shows\n"
          "five columns: pick one with left and right and South (A), or the keys 1 to 5 (these start at once).\n"
          "Dev images only. Close it from the Quick Menu (Close Game), or kill it.\n",
          stderr);
}

int main(int argc, char** argv) {
    int start = GLT_IDLE, i;
    pthread_t status;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--mode") && i + 1 < argc) {
            start = glt_mode_parse(argv[++i]);
            if (start < 0) {
                fprintf(stderr, "gpu-lock-test: unknown mode '%s': use hog, hang, stall, ui-freeze or probe\n", argv[i]);
                return 2;
            }
        } else {
            usage();
            return 2;
        }
    }
    printf("check Z12: a game that wedges the GPU (docs/linux/overlay.md section 12)\n"
           "pass: recorded per family: whether the menu comes and how late, the driver's timeout and reset, "
           "whether the game survives; with thimsy-rescue, the CPU menu within 1 s of the stall verdict\n%s\n",
           kWarning);
    printf("modes: 1 hog (red), 2 hang (orange), 3 stall (magenta), 4 ui-freeze (blue), 5 probe (green)\n");
    fflush(stdout);
    st.hang_done_ms = -1;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "gpu-lock-test: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    win = SDL_CreateWindow("gpu-lock-test", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 0, 0,
                           SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_OPENGL);
    if (!win) {
        fprintf(stderr, "gpu-lock-test: SDL_CreateWindow: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    if (make_context() != 0) {
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    if (pthread_create(&status, NULL, status_thread, NULL) == 0) pthread_detach(status);
    if (start != GLT_IDLE) enter((glt_mode)start);

    for (;;) {
        double now = now_ms();
        glt_mode m;
        handle_events();
        pthread_mutex_lock(&st_lock);
        m = st.mode;
        st.frame_began_ms = now;
        pthread_mutex_unlock(&st_lock);
        if (!prog && m != GLT_IDLE && m != GLT_UI_FREEZE) {
            glViewport(0, 0, W, H);
            clear_to(0.05f, 0.05f, 0.12f);
            log_every_second(now, "no program (see the shader log above)");
            check_errors(); /* built on a context that was lost: built again on the next one */
            SDL_GL_SwapWindow(win);
            SDL_Delay(100);
            continue;
        }
        switch (m) {
        case GLT_IDLE:
            draw_picker();
            break;
        case GLT_HOG:
            glViewport(0, 0, W, H);
            do_hog(now);
            break;
        case GLT_HANG:
            glViewport(0, 0, W, H);
            do_hang(now);
            break;
        case GLT_STALL:
            do_stall();
            break;
        case GLT_UI_FREEZE:
            /* one frame in its colour first, so the screen shows which mode froze */
            glViewport(0, 0, W, H);
            clear_to(0.15f, 0.30f, 0.85f);
            SDL_GL_SwapWindow(win);
            SDL_Delay(300);
            do_freeze();
            break;
        case GLT_PROBE:
            do_probe();
            break;
        default:
            break;
        }
        check_errors();
        SDL_GL_SwapWindow(win);
    }
}
