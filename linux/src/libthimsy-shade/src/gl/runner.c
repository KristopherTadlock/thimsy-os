/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The GL runner (shade_gl.h) on Linux. The runner itself is the shared one,
 * nano/shade/gl/ShadeGlRunner.c (slang-global-shaders.md 5.6; SHADE-CHAIN moved it there from this
 * file, dual-licensed Apache-2.0 OR MIT so this MIT library may compile it, I5). It is compiled into
 * this unit, so the hook's and the library's build files keep compiling src/gl/runner.c alone, and
 * Android lists ShadeGlRunner.c in its own sources at SA1.
 *
 * What stays here is Linux's side: the game's frame as libthimsy-plane hands it over (a texture in
 * panel orientation, the shader's rotation, a plane's SRC rectangle, a window's bottom-up rows) turned
 * into the shared runner's logical frame with libthimsy-shade's geometry, and 4:3 and 8:7 Cropped's
 * kernel inputs (ts_crop_uniforms) for the format-1 crop bundles.
 */
#define _POSIX_C_SOURCE 200809L

#include "thimsy/shade_gl.h"

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/bundle_internal.h"

/* The shared runner, from nano/shade on the include path (the Makefiles' -I for nano/shade). */
#include "gl/ShadeGlRunner.c"

_Static_assert(sizeof(ts_affine) == sizeof(scp_affine), "ts_affine and scp_affine share one layout");
_Static_assert(TS_SOURCE_SLOTS == SGR_SOURCE_SLOTS, "the bundle's source slots are the runner's");

static scp_affine to_scp(ts_affine a) {
    scp_affine r;
    memcpy(r.m, a.m, sizeof(r.m));
    return r;
}

static ts_affine make_affine(float a, float b, float c, float d, float e, float f) {
    ts_affine r;
    r.m[0] = a;
    r.m[1] = b;
    r.m[2] = c;
    r.m[3] = d;
    r.m[4] = e;
    r.m[5] = f;
    return r;
}

/* ---- Caps ------------------------------------------------------------------------------------- */

void ts_gl_caps_query(ts_gl_caps* caps) {
    scp_caps pc;
    GLint range[2] = {0, 0};
    GLint precision = 0;
    memset(caps, 0, sizeof(*caps));
    sgr_caps_query(&pc);
    caps->gles_major = pc.gles_major;
    caps->gles_minor = pc.gles_minor;
    caps->float_targets = pc.half_float_targets;
    caps->float32_targets = pc.float_targets;
    caps->float_linear = pc.float_linear;
    caps->srgb_targets = pc.srgb_targets;
    caps->border_clamp = pc.border_clamp;
    caps->max_texture_size = pc.max_texture_size;
    glGetShaderPrecisionFormat(GL_FRAGMENT_SHADER, GL_HIGH_FLOAT, range, &precision);
    caps->highp_fragment = precision > 0;
}

void ts_gl_caps_to_plan(const ts_gl_caps* caps, scp_caps* out) {
    memset(out, 0, sizeof(*out));
    out->gles_major = caps->gles_major;
    out->gles_minor = caps->gles_minor;
    out->half_float_targets = caps->float_targets;
    out->float_targets = caps->float32_targets;
    out->float_linear = caps->float_linear;
    out->srgb_targets = caps->srgb_targets;
    out->border_clamp = caps->border_clamp;
    out->max_texture_size = caps->max_texture_size > 0 ? caps->max_texture_size : 2048;
}

/* ---- Chains ----------------------------------------------------------------------------------- */

struct ts_chain {
    ts_manifest m;     /* the chain's own copy: the shared runner points at m.sb */
    int low_res;       /* the preset draws a low-resolution screen's lines (scp_low_res_preset) */
    sgr_chain* chain;
};

ts_chain* ts_chain_create_ex(const ts_bundle* b, const ts_gl_caps* caps, const char* debug_dir, gs_status* status,
                             char* err, size_t err_len) {
    ts_chain* c;
    scp_caps pc;
    sgr_input in;
    gs_status local;
    if (status == NULL) status = &local;
    *status = GS_STATUS_COMPILE_FAIL;
    if (err && err_len) err[0] = '\0';
    if (b == NULL || caps == NULL) return NULL;
    c = (ts_chain*)calloc(1, sizeof(*c));
    if (c == NULL) {
        if (err && err_len) snprintf(err, err_len, "out of memory");
        return NULL;
    }
    ts_manifest_copy(&c->m, &b->manifest);
    c->low_res = scp_low_res_preset(c->m.sb.source);
    ts_gl_caps_to_plan(caps, &pc);
    in.m = &c->m.sb;
    in.sources = (const char* const*)b->sources;
    in.luts = (const unsigned char* const*)b->luts;
    c->chain = sgr_chain_create(&in, &pc, debug_dir, status, err, err_len);
    if (c->chain == NULL) {
        free(c);
        return NULL;
    }
    return c;
}

ts_chain* ts_chain_create(const ts_bundle* b, const ts_gl_caps* caps, const char* debug_dir, char* err,
                          size_t err_len) {
    return ts_chain_create_ex(b, caps, debug_dir, NULL, err, err_len);
}

void ts_chain_destroy(ts_chain* c) {
    if (c == NULL) return;
    sgr_chain_destroy(c->chain);
    free(c);
}

void ts_chain_forget(ts_chain* c) {
    if (c == NULL) return;
    sgr_chain_forget(c->chain);
    free(c);
}

const ts_manifest* ts_chain_manifest(const ts_chain* c) { return &c->m; }

const char* ts_chain_note(const ts_chain* c) { return c ? sgr_chain_note(c->chain) : ""; }

void ts_chain_reset(ts_chain* c) {
    if (c) sgr_chain_reset(c->chain);
}

/* ---- Running ---------------------------------------------------------------------------------- */

static void clear_target(const ts_frame* f) {
    glBindFramebuffer(GL_FRAMEBUFFER, f->target_fbo);
    glViewport(0, 0, f->target_w, f->target_h);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

/* The flip of a bottom-up source (S2's copy of framebuffer 0): v = 1 - v. */
static ts_affine y_flip_uv(void) { return make_affine(1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f); }

ts_run_result ts_chain_run(ts_chain* c, const ts_frame* f) {
    sgr_frame g;
    int rotation = ts_rotation_normalize(f->rotation);
    int sx = 0, sy = 0, sw = f->source_w, sh = f->source_h;
    int lw, lh;
    ts_affine logical_to_panel, logical_from_panel, original_from_logical;
    sgr_run_result rr;

    if (rotation < 0) rotation = 0;
    if (f->src_w > 0 && f->src_h > 0) {
        sx = f->src_x;
        sy = f->src_y;
        sw = f->src_w;
        sh = f->src_h;
    }
    if (f->source_w <= 0 || f->source_h <= 0 || sw <= 0 || sh <= 0 || sx < 0 || sy < 0 || sx + sw > f->source_w ||
        sy + sh > f->source_h)
        return TS_RUN_NOTHING;
    ts_logical_size(rotation, f->target_w, f->target_h, &lw, &lh);
    if (lw <= 0 || lh <= 0) return TS_RUN_NOTHING;

    memset(&g, 0, sizeof(g));
    g.source_tex = f->source_tex;
    g.source_w = f->source_w;
    g.source_h = f->source_h;
    g.target_fbo = f->target_fbo;
    g.target_w = f->target_w;
    g.target_h = f->target_h;
    g.viewport_w = lw;
    g.viewport_h = lh;
    g.final_to_logical = to_scp(ts_target_to_logical_final(rotation, f->target_w, f->target_h, f->target_y_up));
    /* Panel space, where the GammaOS built-ins compute as Android's renderengine filters do: they run
     * on the composed frame in the framebuffer's own orientation (global-shaders.md 4.1). CRT Simple
     * turns its scanlines by SkiaRenderEngine's defaultScanAngleDeg, 90 when the display is turned a
     * quarter, else 0. */
    logical_to_panel = ts_logical_to_panel(rotation, lw, lh);
    if (!ts_affine_invert(logical_to_panel, &logical_from_panel)) logical_from_panel = ts_affine_identity();
    g.logical_to_panel = to_scp(logical_to_panel);
    g.logical_from_panel = to_scp(logical_from_panel);
    g.panel_w = f->target_w;
    g.panel_h = f->target_h;
    g.scan_angle_deg = (rotation % 180) == 90 ? 90.0f : 0.0f;

    if (f->canvas_w > 0 && f->canvas_h > 0 && f->canvas_dst_w > 0 && f->canvas_dst_h > 0) {
        /* Composition on a scaled plane (slang-global-shaders.md 7.2): the picture as the display
         * shows it, a canvas of the mode with the SRC part scaled into the CRTC rectangle. */
        int cw, ch, k;
        ts_affine canvas_to_panel, panel_to_texel, panel_from_canvas_logical;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        const float corners[4][2] = {{(float)f->canvas_x, (float)f->canvas_y},
                                     {(float)(f->canvas_x + f->canvas_dst_w), (float)f->canvas_y},
                                     {(float)f->canvas_x, (float)(f->canvas_y + f->canvas_dst_h)},
                                     {(float)(f->canvas_x + f->canvas_dst_w), (float)(f->canvas_y + f->canvas_dst_h)}};
        ts_logical_size(rotation, f->canvas_w, f->canvas_h, &cw, &ch);
        canvas_to_panel = ts_logical_to_panel(rotation, cw, ch);
        if (!ts_affine_invert(canvas_to_panel, &panel_from_canvas_logical)) return TS_RUN_NOTHING;
        for (k = 0; k < 4; k++) {
            const ts_vec2 v = ts_affine_apply(panel_from_canvas_logical, corners[k][0], corners[k][1]);
            if (v.x < x0) x0 = v.x;
            if (v.y < y0) y0 = v.y;
            if (v.x > x1) x1 = v.x;
            if (v.y > y1) y1 = v.y;
        }
        panel_to_texel = make_affine((float)sw / (float)f->canvas_dst_w, 0.0f,
                                     (float)sx - (float)f->canvas_x * (float)sw / (float)f->canvas_dst_w, 0.0f,
                                     (float)sh / (float)f->canvas_dst_h,
                                     (float)sy - (float)f->canvas_y * (float)sh / (float)f->canvas_dst_h);
        original_from_logical =
            ts_affine_mul(ts_affine_scale(1.0f / (float)f->source_w, 1.0f / (float)f->source_h),
                          ts_affine_mul(panel_to_texel, canvas_to_panel));
        if (f->source_y_up) original_from_logical = ts_affine_mul(y_flip_uv(), original_from_logical);
        g.place = 1;
        g.canvas_w = cw;
        g.canvas_h = ch;
        g.canvas_dst[0] = x0;
        g.canvas_dst[1] = y0;
        g.canvas_dst[2] = x1;
        g.canvas_dst[3] = y1;
        g.original_w = cw;
        g.original_h = ch;
        g.original_from_logical = to_scp(original_from_logical);
    } else {
        /* Original: the SRC part (the whole source unless a plane takes a rectangle of it), turned
         * upright. The part's own coordinates, then the whole texture's. */
        int ow, oh;
        ts_logical_size(rotation, sw, sh, &ow, &oh);
        original_from_logical =
            ts_affine_mul(make_affine((float)sw / (float)f->source_w, 0.0f, (float)sx / (float)f->source_w, 0.0f,
                                      (float)sh / (float)f->source_h, (float)sy / (float)f->source_h),
                          ts_logical_to_source_uv(rotation, sw, sh));
        if (f->source_y_up) original_from_logical = ts_affine_mul(y_flip_uv(), original_from_logical);
        g.original_w = ow;
        g.original_h = oh;
        g.original_from_logical = to_scp(original_from_logical);
        /* A y-up source is not in logical orientation even at rotation 0: a chain sampling it by
         * TexCoord would read it upside down, so it gets the copy. */
        g.original_direct = rotation == 0 && !f->source_y_up && sx == 0 && sy == 0 && sw == f->source_w &&
                            sh == f->source_h;
    }

    if (f->crop >= 0 && !f->test_overlay) {
        ts_crop_uniforms cu;
        if (!ts_crop_uniforms_make((ts_crop)f->crop, f->crop_size, (float)g.original_w, (float)g.original_h,
                                   (float)lw, (float)lh, &cu)) {
            clear_target(f);
            return TS_RUN_NOTHING;
        }
        g.have_crop = 1;
        memcpy(g.crop_dst, cu.dst, sizeof(g.crop_dst));
        g.crop_display_to_texel = to_scp(cu.display_to_texel);
        memcpy(g.crop_scale, cu.scale, sizeof(g.crop_scale));
        memcpy(g.crop_tex_clamp, cu.tex_clamp, sizeof(g.crop_tex_clamp));
    }
    g.param_values = f->param_values;
    g.frame_count = f->frame_count;
    g.advance = f->advance;
    g.present_ns = f->present_ns;
    g.budget_bytes = f->budget_px > 0 ? (long long)f->budget_px * 4 : 0;
    g.test_overlay = f->test_overlay;
    g.res_scale = f->res_scale;
    g.scanline_density = f->scanline_density;
    g.low_res = c->low_res;

    rr = sgr_chain_run(c->chain, &g);
    switch (rr) {
        case SGR_RUN_OK: return TS_RUN_OK;
        case SGR_RUN_BUDGET: return TS_RUN_BUDGET;
        case SGR_RUN_GL_ERROR:
        default: return TS_RUN_GL_ERROR;
    }
}
