/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The global shader's decisions inside the hook (docs/linux/global-shaders.md 3, 11), on an
 * injected clock: which path a launch uses (S1 at the flip, S2 at the swap, or none), when a flip
 * is shaded, when the hook's thread re-shades the last frame (the game paused or stalled), when
 * the shader's resources are freed, and the `shader <status> <reason>` line for overlay.sock.
 * Pure: the shell does every call into libdrm, EGL and GL.
 */
#ifndef THIMSY_PLANE_SHADESTATE_H
#define THIMSY_PLANE_SHADESTATE_H

#include <stddef.h>
#include <stdint.h>

#include "thimsy/shade_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* S1: substitution at the game's flip (3.1). S2: the pass at the game's swap (3.3). NONE: no
 * shader for the rest of this launch. A launch only ever moves down this list. */
typedef enum { TP_PATH_S1 = 0, TP_PATH_S2, TP_PATH_NONE } tp_shade_path;

typedef enum {
    TP_DO_PASS = 0, /* hand the call through untouched */
    TP_DO_SHADE     /* run the chain and substitute (at the flip) or draw (at the swap) */
} tp_action;

/* Why the shader is not drawing, as published in sys.thimsy.shader.reason. */
#define TP_REASON_MAX 160

typedef struct {
    tp_shade_path path;
    char reason[TP_REASON_MAX];
    gs_status status;  /* for the custom types' row (sys.gammaos.shader.status) */
    int status_passes; /* N of passes:N */

    int64_t frame_period_ns;    /* from the mode's refresh; 16.67 ms until known */
    int64_t reshade_interval_ns; /* the menu's cap: 30 Hz, 20 Hz on Mali-G31 */
    int64_t last_flip_ns;       /* the game's last flip or commit, shaded or not; 0: none yet */
    int64_t last_shaded_ns;     /* the last time a frame (or a re-shade) was shaded */
    int64_t last_reshade_ns;
    int64_t disabled_since_ns;  /* when the shader last went from on to off; 0 while on */
    uint32_t settings_shown;    /* the settings generation the screen shows */
    uint32_t frame_count;       /* advances once per shaded game frame */
    int resources_live;         /* the context, the chain or the scanout buffers exist */
    int ring_on_screen;         /* the last thing put on the primary was a hook buffer */
    int owned_by_sdl;           /* thimsy_plane_shade_owned(1): SDL shades in its own blit (3.4) */
} tp_shade_state;

void tp_shade_init(tp_shade_state* s, int mali_g31);

/* Whether settings say draw at all: enabled, a known type, a crop not skipped for this package,
 * and for a custom type a bundle to run. When they say no, *why says why (never NULL). */
int tp_shade_wanted(const ts_settings* st, const char** why);

/* At a flip or a commit (not a TEST_ONLY one). have_display: the hook knows the game's EGLDisplay;
 * fb_known: the framebuffer is recorded or could be looked up. */
tp_action tp_shade_flip_action(const tp_shade_state* s, const ts_settings* st, int have_display, int fb_known);

/* At the game's eglSwapBuffers. */
tp_action tp_shade_swap_action(const tp_shade_state* s, const ts_settings* st);

/* Moves the launch down to `to` (never up) and records why. */
void tp_shade_demote(tp_shade_state* s, tp_shade_path to, const char* reason);

/* The game flipped or committed at now; shaded says whether a hook buffer went out. */
void tp_shade_note_flip(tp_shade_state* s, int64_t now, int shaded);

/* Settings changed: on says whether the shader now draws. */
void tp_shade_note_settings(tp_shade_state* s, int64_t now, int on);

/* The shader the settings name is compiled and waits for the next frame. A paused game brings none, and
 * the re-shade that asked for the compile already noted these settings as shown: the screen is behind
 * them again, so tp_shade_should_reshade shows the new shader. */
void tp_shade_note_compiled(tp_shade_state* s, uint32_t settings_generation);

/* The hook's thread, each tick: re-shade the last frame when the settings shown are older than
 * settings_generation, the game has not flipped for 2 frame periods (paused under the Quick Menu,
 * or stalled), a game frame exists, the menu's cap allows it, and either the shader is on (on) or a
 * hook buffer is on screen that the game's own frame must replace. */
int tp_shade_should_reshade(const tp_shade_state* s, int64_t now, uint32_t settings_generation, int on);

/* The hook's thread, each tick: free the context, the chain and the buffers 10 s after the shader
 * went off, once no hook buffer is on the screen. */
int tp_shade_should_free(const tp_shade_state* s, int64_t now);

/* Path S2's chain lives in the game's context, so it is freed at a swap: 10 s after the shader went
 * off, as tp_shade_should_free, whatever is on screen (S2 never puts a hook buffer there). */
int tp_shade_should_free_s2(const tp_shade_state* s, int64_t now, int on);

/* The game tore its display down (gbm_device_destroy or eglTerminate): the hook freed everything it
 * held on that device, and the next set of framebuffers starts from nothing. The path is kept: the
 * teardown is the game's, not a failure of the shader pass. */
void tp_shade_note_teardown(tp_shade_state* s);

#define TP_FREE_AFTER_NS (10LL * 1000 * 1000 * 1000)

/* "shader <status> <reason>\n" for overlay.sock (overlay.md 2A.3). The reason's spaces are kept;
 * newlines become spaces. Returns the length written (snprintf). */
int tp_shade_report_line(const tp_shade_state* s, char* out, size_t cap);

/* The panel's rotation from THIMSY_PANEL_ROTATION, as the clockwise turn from picture to panel that
 * shade_core.h uses; 0 when unset or not a multiple of 90. The variable holds the session's
 * --rotation value, the counter-clockwise degrees it provisions into RetroArch's video_rotation
 * (global-shaders.md 4.2), so this is the one place the direction is converted: (360 - v) mod 360.
 * The ARC-D (device tree rotation = <90>) gets 270 and shades at 90 (tests/fixtures/panel_rotation.txt). */
int tp_panel_rotation(const char* env_value);

/* A plane's DRM `rotation` property value (DRM_MODE_ROTATE_*, counter-clockwise) as the clockwise
 * turn from picture to panel that shade_core.h uses; 0 when no rotation bit is set. */
int tp_plane_rotation_cw(uint64_t drm_rotation);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_PLANE_SHADESTATE_H */
