/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The pixel grid on Linux (docs/linux/slang-global-shaders.md 7.3.2; OA-78, OA-79): which detection
 * the settings ask for, the plan of one frame's draw from the detector's locks, and the GPU passes
 * around the detector that nano/shade/PixelGrid.h shares with Android:
 *   Pass A  the per-column and per-row profiles of the game's frame, into an RGBA16F target four
 *           rows high (PG_PASS_A_ROWS with the raw lines, only while the tracker asks for them),
 *           read back through a pixel pack buffer and a fence without waiting;
 *   lines   a few rows and columns of the game's frame, texel for texel, into an RGBA8 target read back
 *           the same way, for the reader of an emulator's border ring (BorderGrid.h): while a ring gives
 *           the grid, they are read instead of Pass A;
 *   Pass B  the native image rebuilt from the locks (the game's own texels on an axis that is not
 *           locked), turned upright for a custom preset; from the tap tables (pg_pack_taps) when
 *           an axis is a bilinear grid under 1.5 texels per pixel;
 *   Pass C  the draw into the scanout buffer: 4:3 and 8:7 Cropped's resampling (sharp with Sharpen
 *           Pixels on, plain bilinear with it off), or a custom preset's output in the picture's place with the game's frame
 *           around it.
 * The tracker runs on the hook's worker thread (libthimsy-plane), never here.
 *
 * Spaces. As shade_core.h: the game's buffer in panel orientation, row 0 at the top (texel space,
 * which is also the scanout buffer's pixel space on path S1); logical space is the picture as the
 * user sees it. On path S2 texel space is GL's own rows of S2's copy and of framebuffer 0, row 0 at
 * the bottom (y_up): the plan's layer_to_texel carries that flip, so every pass is the same code. Here the "display" of PixelGrid.h's planning is logical space and the "layer" is the
 * whole logical picture, so layer_to_display is the identity and layer_to_texel is
 * ts_logical_to_panel.
 *
 * The pure part (ts_grid_mode_of, ts_grid_plan_make, ts_grid_unpack_f32, ts_grid_mat3) is C11 with
 * no GL and runs in the host tests. The GL part runs in the hook's frame context (path S1) or in the
 * game's own context at its eglSwapBuffers (path S2, CU-GRID-1). GLES 3 runs every pass; GLES 2 runs
 * Pass C's resampling alone (GLSL ES 1.00), so 4:3 and 8:7 Cropped draw as Android's Sharpen Pixels
 * off (or its texel baseline) there, with no detection (CU-GRID-2).
 */
#ifndef THIMSY_SHADE_GRID_H
#define THIMSY_SHADE_GRID_H

#include <stddef.h>
#include <stdint.h>

#include "BorderGrid.h"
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
 * gammaCropScale's size, as Android's off (OA-78). A composition preset never detects. The effective
 * target is ts_target_effective's (OA-74's order through the shared gs_target_resolve): Apply To,
 * then the bundle's own target (its target and target-from lines, once the hook has read them; the
 * target published in sys.thimsy.shader.bundle's `<target>:<key>` until then), then surface
 * (SHADE-CHAIN; this replaces W37-shade-1's "Preset's Choice reads as surface"). */
ts_grid_mode ts_grid_mode_of(const ts_settings* s);

/* 1 when the shader's rotation turns the buffer a quarter: its texel x runs along the game's rows'
 * height, so the bob detector watches texel x (pg_tracker_set_turned). */
int ts_grid_turned(int rotation);

/* ---- One frame's plan ------------------------------------------------------------------------- */

typedef struct {
    ts_grid_mode mode;
    pg_crop shape;               /* the type's crop (SHARPEN) or custom.crop (NATIVE) */
    int rotation;                /* the shader's rotation, 0 to 270 */
    int y_up;                    /* texel space is GL's rows, row 0 at the bottom (path S2) */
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

/* The same for a buffer whose rows run bottom-up (y_up 1: S2's copy and framebuffer 0): the locks
 * are on GL's rows, and the plan maps them to the picture with the flip. */
int ts_grid_plan_make_ex(ts_grid_mode mode, const ts_settings* s, int rotation, int buffer_w, int buffer_h, int y_up,
                         const pg_axis_lock* x, const pg_axis_lock* y, ts_grid_plan* out);

/* Pass A's readback when the driver reads it as 32-bit floats (glReadPixels with GL_FLOAT): the same
 * layout as pg_unpack_profiles' F16 rows, row_floats floats per row, raw_lines rows of raw lines per
 * axis after the four profile rows. Values that are not finite or are negative read as 0. */
int ts_grid_unpack_f32(const float* rgba, size_t row_floats, int width, int height, pg_profile* horizontal,
                       pg_profile* vertical, int raw_lines);

/* A map as glUniformMatrix3fv takes it (column-major, transpose GL_FALSE). */
void ts_grid_mat3(const pg_affine* a, float out[9]);

/* ---- The GPU passes (GLES 3, the hook's frame context) ----------------------------------------
 *
 * All of them run on the thread that has the context, and leave their own bindings and state behind. In
 * a game's context (path S2) the caller saves and restores the game's state, and before the passes puts
 * away what they do not set: sampler objects on units 0 to 2, pixel pack and unpack buffers, the unpack
 * row length and skips, rasterizer discard and the sample coverage switches (shade_pass.c's gl_save and
 * gl_neutral). source_tex is always a texture of the hook's own: its filter and wrap are changed. */

typedef struct ts_grid ts_grid;

/* Compiles Pass C's resampling for the current context (GLES 3: GLSL ES 3.00; GLES 2: 1.00). NULL
 * (with the reason in err) only when that program does not build. GLES 3 builds Pass A, Pass B and
 * the place pass at their first use (ts_grid_profile, ts_grid_reconstruct, ts_grid_output), so the
 * crops with Sharpen Pixels off never build them (CU-GRID-6); when one does not build, detection is
 * off for the context (ts_grid_detects 0, the reason in ts_grid_error), those calls return 0 and
 * Pass C still draws (CU-GRID-3). Pass A needs float colour buffers too (caps->float_targets;
 * SL-9): without them ts_grid_detects is 0 and nothing is detected on that GPU. GLES 2: Pass C's
 * resampling alone (ts_grid_resample, with no reconstruction), and ts_grid_detects is 0. */
ts_grid* ts_grid_create(const ts_gl_caps* caps, char* err, size_t err_len);
/* Frees every GL object (frame context current). */
void ts_grid_destroy(ts_grid* g);
/* Frees the memory only, for a grid whose context is gone. */
void ts_grid_forget(ts_grid* g);

int ts_grid_detects(const ts_grid* g);

/* Why detection went off after ts_grid_create (a pass that did not build, a float target or a
 * readback the driver refused), for the hook's log. Never NULL. */
const char* ts_grid_error(const ts_grid* g);

/* Pass A over source_tex (the game's buffer, source_w x source_h texels) and its readback, tagged
 * with tag. want_lines (pg_tracker_wants_lines, as the worker last published it) draws and reads the
 * PG_EXACT_LINES raw lines per axis too, and comes back with the profiles (pg_profile.asked); 0 reads
 * the four profile rows alone. At most three readbacks are in flight; with three, this frame is not
 * profiled. Returns 1 when a readback was queued. After one the driver refused (no memory for a moment,
 * say) the next 30 frames are not profiled; four refused in a row turn detection off. */
int ts_grid_profile(ts_grid* g, unsigned int source_tex, int source_w, int source_h, int want_lines, uint64_t tag);

/* The oldest readback whose fence has signalled, unpacked into horizontal and vertical (with its raw
 * lines when it read them: the profiles need line storage then, else the readback is dropped), with
 * its tag; 1 when there was one. Never waits: a fence that has not signalled ends the search. */
int ts_grid_collect(ts_grid* g, pg_profile* horizontal, pg_profile* vertical, uint64_t* tag);

/* The line pass: the rows and columns plan asks for (tgb_plan's runs) of source_tex, texel for texel,
 * into a small RGBA8 target, and its readback, tagged with tag. custom is kept with it for
 * bg_push_lines. At most BG_MAX_LINES_IN_FLIGHT readbacks are in flight; bg_plan_frame keeps to it.
 * Returns 1 when a readback was queued; 0 otherwise (tgb_not_issued then). Built at its first use. */
int ts_grid_lines(ts_grid* g, unsigned int source_tex, int source_w, int source_h, const tgb_plan* plan, int custom,
                  uint64_t tag);

/* Whether the border's reader can read a buffer of this size here: where detection runs, unless the
 * line pass did not build, the size is over TGB_MAX_SIDE, or three readbacks in a row failed at it. */
int ts_grid_reads_lines(const ts_grid* g, int w, int h);

/* Why it can't, for the hook's log; "" while nothing failed. Never NULL. */
const char* ts_grid_lines_error(const ts_grid* g);

/* The line readbacks not collected yet. */
int ts_grid_lines_in_flight(const ts_grid* g);

/* What ts_grid_collect_lines read: the plan it was issued with, whose slot k is at rgba + k * row_bytes. */
typedef struct {
    tgb_plan plan;
    int custom;
    uint64_t tag;
    size_t row_bytes;
} ts_grid_lines_info;

typedef enum {
    TS_LINES_NONE = 0, /* nothing in flight, or its fence has not signalled */
    TS_LINES_GOT,
    TS_LINES_LOST      /* the oldest readback failed: a plan that is read once is due again */
} ts_lines_result;

/* The most bytes a line readback has, for the caller's buffer. */
#define TS_LINES_BYTES ((size_t)TGB_MAX_SIDE * 4 * TGB_MAX_LINES)

/* The oldest line readback whose fence has signalled, copied into rgba (cap bytes). Never waits. */
ts_lines_result ts_grid_collect_lines(ts_grid* g, uint8_t* rgba, size_t cap, ts_grid_lines_info* info);

/* Pass B: the native image of plan into the grid's own texture, from source_tex. upright 1 turns it
 * to the picture's upright axes (plan->view's upright_w x upright_h, for a custom preset); 0 keeps the
 * texel axes (plan->plan's recon sizes, for Sharpen Pixels). When either axis is mode 3 (a bilinear
 * grid under 1.5 texels per pixel), both axes' taps come from the tap tables, made again only when an
 * axis changes (as Android's tapTable). Returns the texture, or 0. */
unsigned int ts_grid_reconstruct(ts_grid* g, unsigned int source_tex, const ts_grid_plan* plan, int upright);

/* The preset's output target for NATIVE: an RGBA8 texture and framebuffer of w x h, kept between
 * frames. Returns the framebuffer (and the texture in *tex), or 0. */
unsigned int ts_grid_output(ts_grid* g, int w, int h, unsigned int* tex);

/* Pass C for 4:3 and 8:7 Cropped (SHARPEN and PLAIN): the resampled picture into fbo (the scanout
 * buffer, plan's buffer size), black outside the picture. recon_tex is Pass B's texture when
 * plan->plan.reconstruct, else 0 (the buffer is resampled directly: no axis locked, or a border's grid is
 * the buffer's own pixels, plan->plan.direct). Returns 1 when drawn without a GL error. */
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
