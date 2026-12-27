/* SPDX-License-Identifier: Apache-2.0 OR MIT
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * The shared GL runner of a global-shader chain (docs/linux/slang-global-shaders.md 5.6, 7.1): it
 * compiles a bundle's passes (ShadeBundle.h, formats 1 and 2) and runs them in the current GLES 2 or 3
 * context, driven by the shared planner (ShadeChainPlan.h). Both builds compile it: Linux's
 * libthimsy-shade (the hook in games and Nano's home), and Android's bundle runner at SA1. What each
 * build keeps is only the import of the picture and the hand-back of the result.
 *
 * It uses only GLES3/gl3.h and GLES2/gl2ext.h on the current context: no EGL, no files (the caller
 * reads the bundle), no clock (the caller passes the present time). C11 that also compiles as C++.
 * Licensed Apache-2.0 OR MIT, so the MIT programs may compile it (I5).
 *
 * Format 1 (the built-ins, libthimsy-shade's W26 bundles): the runner prepends #version, the stage
 * define, a default precision and the TS_* names, draws one clip-space triangle and binds uniforms by
 * their names (uTargetToLogical, uOriginalFromLogical, the crop kernel's inputs, each manifest param,
 * RetroArch's MVP, OutputSize, SourceSize and the rest; Original, Source, PassOutput#, PassFeedback#,
 * OriginalHistory#, aliases and LUTs as samplers).
 *
 * Format 2 (a preset compiled by thimsy-shaderc): the bare preamble (#version, the stage define and
 * #line 1, 4.5.1), geometry quad01 (a 4-vertex strip with Position (x, y, 0, 1) and TexCoord (x, y),
 * MVP the map of 0..1 to the target, 5.4) and the bind table (5.3): every uniform the driver reports
 * must have a bind line (else compile_fail, "unbound uniform <name>"); a bind line the driver does not
 * report is skipped. A .glslp pass's COLOR attribute is a constant white, as RetroArch passes it.
 *
 * Coordinates. Every pass but the last renders into a target in the picture's logical orientation,
 * row 0 (t = 0) at the top. The last pass draws straight into the final target when it is viewport:1
 * on both axes and neither fragcoord-last nor read as feedback; otherwise it renders logical and a
 * copy turns it into the final target. The final target's pixels (gl_FragCoord, GL's rows) map to
 * logical pixels by sgr_frame.final_to_logical, which carries the panel's rotation and, for a window's
 * framebuffer 0, its bottom-up rows.
 *
 * Threads and contexts. sgr_chain_create makes only programs and LUT textures, which contexts that
 * share objects share, so it may run in a second context (the hook's compile thread). sgr_chain_run
 * and sgr_chain_destroy run in the context that runs the chain; its targets are made at the first run.
 */
#ifndef THIMSY_SHADE_GL_RUNNER_H
#define THIMSY_SHADE_GL_RUNNER_H

#include <stddef.h>
#include <stdint.h>

/* One folder up (nano/shade), by path, so a build that has only nano/'s own include folders finds
 * them (Android's bundle runner at SA1). */
#include "../GlobalShaderModel.h"
#include "../ShadeBundle.h"
#include "../ShadeChainPlan.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The context's capabilities, read in the current context. */
void sgr_caps_query(scp_caps* caps);

/* The slot of a pass's source in sgr_input.sources: pass * 3 + slot, slot 0 for es100 (and format 1's
 * one file), 1 for es300, 2 for es310. */
#define SGR_SOURCE_SLOTS 3
static inline int sgr_source_slot(unsigned variant) {
    return variant == SB_VARIANT_ES310 ? 2 : (variant == SB_VARIANT_ES300 ? 1 : 0);
}

typedef struct {
    const sb_manifest* m;              /* parsed, with its params and binds; must outlive the chain */
    const char* const* sources;        /* pass_count * SGR_SOURCE_SLOTS texts, NULL where not loaded */
    const unsigned char* const* luts;  /* per LUT, width * height * 4 bytes of RGBA8, top row first */
} sgr_input;

typedef struct sgr_chain sgr_chain;

/* Plans the bundle for caps (scp_plan_load), compiles and links every pass at its variant and uploads
 * the LUTs. NULL on failure with *status (GS_STATUS_UNSUPPORTED: no variant for this context, or a LUT
 * larger than it takes; GS_STATUS_COMPILE_FAIL: the driver refused a stage, the link or the LUTs, an
 * unbound uniform, a missing source) and the reason in err. debug_dir, when not NULL, receives each
 * stage's final source (persist.gammaos.shader.debug). */
sgr_chain* sgr_chain_create(const sgr_input* in, const scp_caps* caps, const char* debug_dir, gs_status* status,
                            char* err, size_t err_len);

/* Frees the programs, the LUTs and the targets (in the context that ran the chain). */
void sgr_chain_destroy(sgr_chain* c);

/* Frees the memory only, for a chain whose context is gone. */
void sgr_chain_forget(sgr_chain* c);

/* The fallbacks the plan made (the status reason's notes), "" when none. */
const char* sgr_chain_note(const sgr_chain* c);

/* The load plan (variants, formats, filters). */
const scp_load* sgr_chain_load(const sgr_chain* c);

/* Starts the chain's state over: history, feedback and the timing. A target change does this (9.7):
 * Original and the viewport mean something else now. The programs stay linked. */
void sgr_chain_reset(sgr_chain* c);

typedef struct {
    /* The picture: a GL_TEXTURE_2D of source_w x source_h texels. */
    unsigned int source_tex;
    int source_w, source_h;
    /* Original, in logical pixels (the picture as the user sees it). original_from_logical maps an
     * Original pixel to the source's texture coordinates (rotation, a source rectangle, bottom-up
     * rows). original_direct says it is exactly (x / original_w, y / original_h): the source texture
     * then serves as Original with no copy. */
    int original_w, original_h;
    scp_affine original_from_logical;
    int original_direct;
    /* Composition on a scaled plane (ShadeChainPlan.h scp_geometry.place): Original is a canvas of
     * canvas_w x canvas_h logical pixels, black but for canvas_dst (x0, y0, x1, y1), where the source
     * is drawn with linear filtering; original_from_logical then maps canvas pixels to the source. */
    int place;
    int canvas_w, canvas_h;
    float canvas_dst[4];
    /* Resolution Scale and Scanline Density for a preset on the whole screen, as stored ("" is Auto);
     * res_scale NULL: neither applies (Just Games, the built-ins), and Original is the whole picture.
     * low_res: the preset draws a low-resolution screen's lines (scp_low_res_preset). */
    const char* res_scale;
    const char* scanline_density;
    int low_res;
    /* The final target: a framebuffer (0 for a window's framebuffer 0) of target_w x target_h pixels,
     * and the logical viewport (the chain's output size). final_to_logical maps the target's
     * gl_FragCoord pixels to logical pixels. */
    unsigned int target_fbo;
    int target_w, target_h;
    int viewport_w, viewport_h;
    scp_affine final_to_logical;
    /* Format 1's panel-space inputs (the GammaOS built-ins compute in the framebuffer's orientation):
     * uLogicalToPanel and its inverse, uPanelSize, uScanAngleDeg; and the crop kernel's uniforms when
     * have_crop (uDst, uDisplayToTexel, uScale, uTexClamp). */
    scp_affine logical_to_panel, logical_from_panel;
    int panel_w, panel_h;
    float scan_angle_deg;
    int have_crop;
    float crop_dst[4];
    scp_affine crop_display_to_texel;
    float crop_scale[2];
    float crop_tex_clamp[4];
    /* The manifest params' live values, in its order (NULL: the defaults). */
    const float* param_values;
    uint32_t frame_count;
    /* 0 for a re-run on the same picture (a re-shade, a replay): history, feedback, the frame time and
     * FrameCount's use stay as they were (7.5). */
    int advance;
    int64_t present_ns;     /* the game's present time, for OriginalFPS and FrameTimeDelta; 0: unknown */
    long long budget_bytes; /* refuse chains whose targets take more (7.6); 0: no limit */
    /* persist.gammaos.shader.test_overlay: the picture multiplied by 50% grey instead of the chain,
     * as Android's renderengine debug overlay (a multiply of 128/255). */
    int test_overlay;
} sgr_frame;

typedef enum { SGR_RUN_OK = 0, SGR_RUN_BUDGET, SGR_RUN_GL_ERROR } sgr_run_result;

/* Runs every pass. Sets the blend, depth, stencil, scissor, cull and dither state it needs and leaves
 * it so; the caller saves and restores what its context needs (libthimsy-plane's gl_state on path
 * S2). A GL error that is pending when it is called counts as the frame's: a caller in someone else's
 * context reads those first. After SGR_RUN_GL_ERROR part of the frame may have run, history and
 * feedback included: the caller lets the chain go or resets it, and does not run the frame again. */
sgr_run_result sgr_chain_run(sgr_chain* c, const sgr_frame* f);

/* The bytes the last sizing took (the budget's measure), for a passes:N status. */
long long sgr_chain_bytes(const sgr_chain* c);

#ifdef __cplusplus
}
#endif

#endif /* THIMSY_SHADE_GL_RUNNER_H */
