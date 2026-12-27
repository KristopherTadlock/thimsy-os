/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * libthimsy-shade's GL shell (docs/linux/global-shaders.md 5.1): it runs a bundle's passes in a
 * GLES 2 or 3 context. The runner itself is the shared one, nano/shade/gl/ShadeGlRunner.c
 * (slang-global-shaders.md 5.6, SHADE-CHAIN), which src/gl/runner.c compiles in and adapts: this
 * header keeps Linux's frame description (the game's buffer in panel orientation, the rotation, the
 * crops) and turns it into the shared runner's logical one. Bundle formats 1 (the built-ins) and 2
 * (a preset compiled by thimsy-shaderc: the bind table, the bare preamble and the 0..1 quad). Used by libthimsy-plane inside a game (path S1 in the hook's own context,
 * path S2 in the game's) and by Nano's Linux display back end for the home.
 *
 * Threads and contexts. ts_bundle_load reads files and touches no GL; call it anywhere.
 * ts_chain_create compiles and links in the current context, which may be a second context sharing
 * objects with the one that runs the chain (the hook's compile thread): it makes only programs and
 * LUT textures, which contexts share. ts_chain_run and ts_chain_destroy run in the context that
 * runs the chain, which owns the chain's framebuffer objects; they are made at the first run.
 *
 * The shader sources (format 1; format 2's are thimsy-shaderc's, ShadeGlRunner.h). Each pass is one file holding both stages, behind #if defined(VERTEX) and
 * #if defined(FRAGMENT), as RetroArch's .glsl files do. The runner prepends a #version line (100,
 * 300 es or 310 es), the stage's define, a default float precision (highp where the fragment stage
 * has it) and these portable names, so one file compiles as GLSL ES 1.00 and 3.00:
 *   TS_ATTR        attribute / in                 (vertex)
 *   TS_VARY        varying / out (vertex), in (fragment)
 *   TS_TEX(s, uv)  texture2D / texture            (fragment)
 *   TS_FRAG_COLOR  gl_FragColor / an out vec4     (fragment)
 * Attribute location 0 is aPosition (or Position): the clip-space corner of a triangle that covers
 * the target. Location 1 is TexCoord, the logical position normalized to [0, 1], (0, 0) the
 * picture's top-left corner.
 *
 * Uniforms the runner sets when a program declares them (by name and type, as RetroArch's GL
 * drivers do; a program declares only what it uses):
 *   uTargetToLogical     mat3   target pixels to logical pixels (shade_core.h)
 *   uOriginalFromLogical mat3   logical pixels to the game texture's coordinates (built-ins only; for
 *                               4:3 and 8:7 Cropped, the picture's own pixels, uDisplayToTexel's)
 *   uLogicalSize         vec2   W_l, H_l
 *   uLogicalToPanel      mat3   logical pixels to the final target's panel pixels (row 0 at the top)
 *   uLogicalFromPanel    mat3   its inverse
 *   uOriginalFromPanel   mat3   panel pixels to the game texture's coordinates (built-ins only)
 *   uPanelSize           vec2   the final target's size, in panel orientation
 *   uScanAngleDeg        float  90 when the shader's rotation is 90 or 270, else 0: CRT Simple's
 *                               defaultScanAngleDeg (SkiaRenderEngine.cpp)
 *   uTargetSize          vec2   this pass's target size
 *   uFrameCount          float  the frame count (the pass's mod applied)
 *   uDst, uDisplayToTexel, uScale, uTexClamp: the crop kernel's inputs (ts_crop_uniforms)
 *   each manifest param, by its uniform name, as a float
 *   RetroArch's: MVP (mat4, identity), OutputSize, SourceSize, OriginalSize, FinalViewportSize,
 *     <alias>Size, PassOutputSize<n>, PassFeedbackSize<n>, OriginalHistorySize<n> (vec4: w, h,
 *     1/w, 1/h), FrameCount (int or uint), FrameDirection (1), Rotation (0)
 *   samplers: Original, Source, PassOutput<n>, PassFeedback<n>, OriginalHistory<n>, <alias>,
 *     <alias>Feedback, and each LUT's name
 */
#ifndef THIMSY_SHADE_GL_H
#define THIMSY_SHADE_GL_H

#include <stddef.h>
#include <stdint.h>

#include "thimsy/shade_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ts_bundle ts_bundle;
typedef struct ts_chain ts_chain;

/* Reads dir/manifest, every pass's source (format 2: each GLSL ES variant its pass line lists) and
 * every LUT. NULL on failure, with the reason in err (a status of parse_fail; ts_bundle_load_ex says
 * unsupported for a format this build does not know, "bundle format <n>"). */
ts_bundle* ts_bundle_load(const char* dir, char* err, size_t err_len);
ts_bundle* ts_bundle_load_ex(const char* dir, gs_status* status, char* err, size_t err_len);
void ts_bundle_free(ts_bundle* b);
const ts_manifest* ts_bundle_manifest(const ts_bundle* b);
/* The bundle's folder, as given to ts_bundle_load. */
const char* ts_bundle_loaded_dir(const ts_bundle* b);

/* What the context offers, read with ts_gl_caps_query in the context that will run the chain. */
typedef struct {
    int gles_major;      /* 2 or 3 */
    int gles_minor;
    int float_targets;   /* RGBA16F is renderable (ES 3 with EXT_color_buffer_half_float or _float) */
    int float32_targets; /* RGBA32F is renderable (EXT_color_buffer_float) */
    int float_linear;    /* 32-bit float textures filter linearly (OES_texture_float_linear) */
    int srgb_targets;    /* GL_SRGB8_ALPHA8 is renderable (ES 3) */
    int border_clamp;    /* GL_CLAMP_TO_BORDER (ES 3.2, or EXT/OES_texture_border_clamp) */
    int highp_fragment;  /* the fragment stage has highp floats */
    int max_texture_size;
} ts_gl_caps;

void ts_gl_caps_query(ts_gl_caps* caps);

/* The shared planner's form of caps (ShadeChainPlan.h). */
void ts_gl_caps_to_plan(const ts_gl_caps* caps, scp_caps* out);

/* Compiles and links every pass at the variant the context runs (slang-global-shaders.md 4.7). NULL
 * on failure, with the driver's log or the reason in err: compile_fail, or (ts_chain_create_ex's
 * *status) unsupported when no variant fits this context ("needs GLES 3.0"). debug_dir, when not
 * NULL, receives each stage's final source (persist.gammaos.shader.debug). The chain keeps its own
 * copy of the manifest: the bundle may be freed after. */
ts_chain* ts_chain_create(const ts_bundle* b, const ts_gl_caps* caps, const char* debug_dir, char* err,
                          size_t err_len);
ts_chain* ts_chain_create_ex(const ts_bundle* b, const ts_gl_caps* caps, const char* debug_dir, gs_status* status,
                             char* err, size_t err_len);

/* Frees the programs, the LUTs and the targets. Run it in the context that ran the chain. */
void ts_chain_destroy(ts_chain* c);

/* Frees the chain's memory only, for a chain whose context is gone (path S2 after the game destroyed
 * its context): its GL objects went with that context, and deleting their names in another context
 * would be an error. */
void ts_chain_forget(ts_chain* c);

/* The manifest the chain was built from (its params' order is param_values' order). */
const ts_manifest* ts_chain_manifest(const ts_chain* c);

/* Why a pass fell back (a format the context does not render, no border clamp); "" when none did. */
const char* ts_chain_note(const ts_chain* c);

/* Starts the chain's history, feedback and timing over, its programs kept (a target change, 9.7). In
 * the context that runs the chain. */
void ts_chain_reset(ts_chain* c);

typedef struct {
    /* The game's frame as a GL_TEXTURE_2D, in panel orientation, row 0 at t = 0. */
    unsigned int source_tex;
    int source_w, source_h;
    int source_y_up; /* 1 for a copy of a window's framebuffer 0 (path S2): row 0 is the bottom */
    int rotation; /* the shader's rotation (ts_shader_rotation), 0 to 270 */
    /* The final target, in panel orientation: a framebuffer object (0 for path S2's window). */
    unsigned int target_fbo;
    int target_w, target_h;
    int target_y_up; /* 1 for a window surface's framebuffer 0 */
    /* The manifest params' live values (ts_param_values_from_store, ts_param_file_apply). */
    const float* param_values;
    uint32_t frame_count;
    /* 0 for a re-shade of the same frame or a mirror replay: history, feedback and the frame
     * count stay as they were. */
    int advance;
    /* For 4:3 and 8:7 Cropped: the crop and how it is sized; crop < 0 for every other type. */
    int crop;
    ts_crop_size crop_size;
    /* Refuse chains whose targets exceed this many pixels of RGBA8 in all (0: no limit), with
     * passes:N; float targets count at their real size (ShadeChainPlan.h scp_chain_bytes). */
    long budget_px;
    /* The part of the source the chain reads (slang-global-shaders.md 7.2: a plane's SRC rectangle),
     * in the source's texels, panel orientation; src_w 0 means the whole source. */
    int src_x, src_y, src_w, src_h;
    /* Composition on a scaled plane (7.2): Original is a canvas_w x canvas_h image (panel
     * orientation: the mode), black but for the rectangle at canvas_x, canvas_y of canvas_dst_w x
     * canvas_dst_h (the plane's CRTC rectangle), where the source part is scaled with the plane's
     * linear filter. canvas_w 0 means no canvas. */
    int canvas_w, canvas_h, canvas_x, canvas_y, canvas_dst_w, canvas_dst_h;
    /* Resolution Scale and Scanline Density (ts_settings.res_scale, .scanline_density) for a custom
     * preset on Whole Screen; res_scale NULL for everything else, which gets the whole picture
     * (ShadeChainPlan.h scp_original_plan). */
    const char* res_scale;
    const char* scanline_density;
    /* persist.gammaos.shader.test_overlay: the picture times 50% grey instead of the chain. */
    int test_overlay;
    /* The game's present time (monotonic ns) for OriginalFPS and FrameTimeDelta; 0 unknown. */
    int64_t present_ns;
} ts_frame;

typedef enum { TS_RUN_OK = 0, TS_RUN_NOTHING, TS_RUN_BUDGET, TS_RUN_GL_ERROR } ts_run_result;

/* Runs every pass. Leaves the GL state it touched as it found it only for the state the hook needs
 * restored on path S2 (the caller saves and restores the rest; see libthimsy-plane's gl_state).
 * TS_RUN_NOTHING: there is nothing to draw. The target is black when a crop misses the display, and
 * untouched when the SRC rectangle leaves the source. */
ts_run_result ts_chain_run(ts_chain* c, const ts_frame* f);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_SHADE_GL_H */
