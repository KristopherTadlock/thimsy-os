/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The pixel grid on Linux (docs/linux/slang-global-shaders.md 7.3.2; OA-78, OA-79): which detection
 * the settings ask for, the plan of one frame's draw from the detector's locks, and the GPU passes
 * around the detector that nano/shade/PixelGrid.h shares with Android:
 *   Pass A  the per-column and per-row profiles of the game's frame, into an RGBA16F target four
 *           rows high, read back through a pixel pack buffer and a fence without waiting;
 *   Pass B  the native image rebuilt from the locks (the game's own texels on an axis that is not
 *           locked), turned upright for a custom preset;
 *   Pass C  the draw into the scanout buffer: 4:3 and 8:7 Cropped's resampling (sharp with Sharpen
 *           Pixels on, plain bilinear with it off), or a custom preset's output in the picture's place with the game's frame
 *           around it.
 * The tracker runs on the hook's worker thread (libthimsy-plane), never here.
 *
 * Spaces. As shade_core.h: the game's buffer in panel orientation, row 0 at the top (texel space,
 * which is also the scanout buffer's pixel space on path S1); logical space is the picture as the
 * user sees it. Here the "display" of PixelGrid.h's planning is logical space and the "layer" is the
 * whole logical picture, so layer_to_display is the identity and layer_to_texel is
 * ts_logical_to_panel.
 *
 * The pure part (ts_grid_mode_of, ts_grid_plan_make, ts_grid_unpack_f32, ts_grid_mat3) is C11 with
 * no GL and runs in the host tests. The GL part needs GLES 3 and runs in the hook's frame context.
 */
#ifndef THIMSY_SHADE_GRID_H
#define THIMSY_SHADE_GRID_H

#include <stddef.h>
#include <stdint.h>

#include "PixelGrid.h"
#include "thimsy/shade_core.h"
#include "thimsy/shade_gl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Which detection the settings ask for ----------------------------------------------------- */

typedef enum {
    TS_GRID_OFF = 0,
    TS_GRID_SHARPEN, /* 4:3 or 8:7 Cropped with Sharpen Pixels on */
    TS_GRID_NATIVE,  /* a custom preset whose effective target is surface (Just Games) */
    TS_GRID_PLAIN    /* 4:3 or 8:7 Cropped with Sharpen Pixels off: Pass C only, no detection */
} ts_grid_mode;

/* Detection only when needed (7.3.2): a custom preset whose effective target is surface, or 4:3 and
 * 8:7 Cropped with Sharpen Pixels on and not skipped for the app. With Sharpen Pixels off the crops
 * are TS_GRID_PLAIN: no detection, and Pass C scales the picture with plain bilinear at
 * gammaCropScale's size, as Android's off (OA-78). A composition preset never detects. Apply To's
 * Preset's Choice reads as surface: OA-74's default when a preset declares nothing, and Linux's
 * bundles do not carry a preset's own target yet (SL1, `<target>:<key>` in sys.thimsy.shader.bundle). */
ts_grid_mode ts_grid_mode_of(const ts_settings* s);

/* 1 when the shader's rotation turns the buffer a quarter: its texel x runs along the game's rows'
 * height, so the bob detector watches texel x (pg_tracker_set_turned). */
int ts_grid_turned(int rotation);

/* ---- One frame's plan ------------------------------------------------------------------------- */

typedef struct {
    ts_grid_mode mode;
    pg_crop shape;               /* the type's crop (SHARPEN) or custom.crop (NATIVE) */
    int rotation;                /* the shader's rotation, 0 to 270 */
    int buffer_w, buffer_h;      /* the game's buffer and the scanout buffer, in panel orientation */
    int logical_w, logical_h;
    pg_affine layer_to_texel;    /* logical picture to buffer texels */
    pg_affine panel_to_display;  /* scanout pixels to logical (display) pixels */
    pg_resample_plan plan;
    pg_native_view view;         /* NATIVE only */
} ts_grid_plan;

/* The plan for a buffer of buffer_w x buffer_h shown at the shader's rotation, with the detector's
 * locks on its texel axes (origins relative to the buffer: the whole buffer is analysed; PLAIN
 * ignores them). 0 when
 * there is nothing to plan (mode off, an empty buffer, a picture that misses the display, or a
 * native view with no area): the caller then draws as it would without the grid. */
int ts_grid_plan_make(ts_grid_mode mode, const ts_settings* s, int rotation, int buffer_w, int buffer_h,
                      const pg_axis_lock* x, const pg_axis_lock* y, ts_grid_plan* out);

/* Pass A's readback when the driver reads it as 32-bit floats (glReadPixels with GL_FLOAT): the same
 * layout as pg_unpack_profiles' F16 rows, row_floats floats per row. Values that are not finite or are
 * negative read as 0. */
int ts_grid_unpack_f32(const float* rgba, size_t row_floats, int width, int height, pg_profile* horizontal,
                       pg_profile* vertical);

/* A map as glUniformMatrix3fv takes it (column-major, transpose GL_FALSE). */
void ts_grid_mat3(const pg_affine* a, float out[9]);

/* ---- The GPU passes (GLES 3, the hook's frame context) ---------------------------------------- */

typedef struct ts_grid ts_grid;

/* Compiles the passes. NULL (with the reason in err) without GLES 3. Pass A needs float colour
 * buffers too (caps->float_targets; SL-9): without them ts_grid_detects is 0 and nothing is detected
 * on that GPU. */
ts_grid* ts_grid_create(const ts_gl_caps* caps, char* err, size_t err_len);
/* Frees every GL object (frame context current). */
void ts_grid_destroy(ts_grid* g);
/* Frees the memory only, for a grid whose context is gone. */
void ts_grid_forget(ts_grid* g);

int ts_grid_detects(const ts_grid* g);

/* Pass A over source_tex (the game's buffer, source_w x source_h texels) and its readback, tagged
 * with tag. At most three readbacks are in flight; with three, this frame is not profiled. Returns 1
 * when a readback was queued. A driver that refuses the readback turns detection off. */
int ts_grid_profile(ts_grid* g, unsigned int source_tex, int source_w, int source_h, uint32_t tag);

/* The oldest readback whose fence has signalled, unpacked into horizontal and vertical, with its tag;
 * 1 when there was one. Never waits: a fence that has not signalled ends the search. */
int ts_grid_collect(ts_grid* g, pg_profile* horizontal, pg_profile* vertical, uint32_t* tag);

/* Pass B: the native image of plan into the grid's own texture, from source_tex. upright 1 turns it
 * to the picture's upright axes (plan->view's upright_w x upright_h, for a custom preset); 0 keeps the
 * texel axes (plan->plan's recon sizes, for Sharpen Pixels). Returns the texture, or 0. */
unsigned int ts_grid_reconstruct(ts_grid* g, unsigned int source_tex, const ts_grid_plan* plan, int upright);

/* The preset's output target for NATIVE: an RGBA8 texture and framebuffer of w x h, kept between
 * frames. Returns the framebuffer (and the texture in *tex), or 0. */
unsigned int ts_grid_output(ts_grid* g, int w, int h, unsigned int* tex);

/* Pass C for 4:3 and 8:7 Cropped (SHARPEN and PLAIN): the resampled picture into fbo (the scanout
 * buffer, plan's buffer size), black outside the picture. recon_tex is Pass B's texture when plan->plan.reconstruct, else 0 (the
 * buffer is resampled directly). Returns 1 when drawn without a GL error. */
int ts_grid_resample(ts_grid* g, unsigned int source_tex, unsigned int recon_tex, const ts_grid_plan* plan,
                     unsigned int fbo);

/* Pass C for a custom preset: its output (out_tex, plan->view's out_w x out_h) in the picture's
 * place, the game's frame outside the native image's area, black outside the picture. Returns 1
 * when drawn without a GL error. */
int ts_grid_place(ts_grid* g, unsigned int source_tex, unsigned int out_tex, const ts_grid_plan* plan,
                  unsigned int fbo);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_SHADE_GRID_H */
