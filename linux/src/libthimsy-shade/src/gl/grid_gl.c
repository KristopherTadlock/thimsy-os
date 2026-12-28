/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The pixel grid's GPU passes on Linux (shade_grid.h; slang-global-shaders.md 7.3.2): GLSL ES 3.00
 * ports of Android's SkSL in ThimsySurfaceScaler.cpp (patches/thimsy's frameworks-native part, nano-144
 * 3ba12d96), Pass A's readback without waiting (a pixel pack buffer and a fence, at most three in
 * flight, as Android), Pass B (two taps per axis, or the tap tables for a bilinear grid under 1.5
 * texels per pixel) and the two Pass C draws. Pass A follows PixelGrid.c's pg_compute_profiles, the
 * reference both builds' GPU passes are held to; it draws and reads the raw lines' rows only when the
 * tracker asks for them, so a coarse game reads its four rows as before (no added cost).
 *
 * GLES 2 (a GPU without GLES 3, or a GLES 2 game on path S2): Pass C's resampling alone, as GLSL ES
 * 1.00, with no reconstruction and no detection (CU-GRID-2).
 *
 * ts_grid_create builds Pass C's resampling alone. Pass A, Pass B (both forms) and the place pass are
 * built at their first use, so 4:3 and 8:7 Cropped with Sharpen Pixels off never build them; one
 * that does not build turns detection off and Pass C still draws (CU-GRID-3, CU-GRID-6). The line pass,
 * which copies the rows and columns the border ring's reader asks for (ThimsyGridBorder.h), is built at
 * its own first use; when it does not build, only that reader is off (CU-BORDER59-6).
 *
 * Every pass sets the state the hook's own passes change; what only a game changes (shade_grid.h) is
 * the caller's to put away. The hook's frame context has no other user, the runner sets its own state
 * before each of its passes, and on path S2 the hook saves and restores the game's state around them.
 */
#define _POSIX_C_SOURCE 200809L

#include "thimsy/shade_grid.h"

#include <GLES3/gl3.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TS_GRID_READBACKS 3
/* What the GPU had no memory for is asked for again after this many frames, not on every one. */
#define TS_GRID_REST 30
/* This many of Pass A's readbacks refused in a row (a second and a half at 60 frames a second): the
 * driver does not do them. */
#define TS_GRID_REFUSALS 4
#define TS_LINE_FAILURES 3 /* line readbacks failed in a row: the reader is off until the size changes */

typedef struct {
    GLuint pbo;
    GLsync fence;
    int w, h; /* the profiled region */
    int rows; /* 4, or PG_PASS_A_ROWS with the raw lines */
    int asked; /* what the raw lines are for (pg_profile.asked) */
    uint64_t tag;
    uint64_t seq; /* 0: free */
} readback;

/* The line pass's: one plan's lines, a slot a row. */
typedef struct {
    GLuint pbo;
    GLsync fence;
    int w, h;       /* the buffer */
    int len, lines; /* the readback's row, and its rows */
    int custom;
    tgb_plan plan;
    uint64_t tag;
    uint64_t seq; /* 0: free */
} line_readback;

/* One axis's tap table (Android's tapTable): kept while the axis is the same. */
typedef struct {
    GLuint tex;
    pg_recon_axis axis;
    int valid;
    int count; /* taps per pixel along the axis */
    int rest;  /* frames until a refused table is made again */
} tap_table;

struct ts_grid {
    int es2;    /* GLES 2: Pass C's resampling alone */
    int detect;
    int max_texture_size;
    GLuint prog_a, prog_b, prog_taps, prog_resample, prog_place;
    int built;      /* Pass A, Pass B and the place pass: 0 not yet, 1 built, -1 did not build */
    char err[256];  /* why detection went off (ts_grid_error) */
    char lines_err[256]; /* why the border's reader did (ts_grid_lines_error) */
    /* Pass A */
    GLint a_image, a_region;
    GLuint profile_tex, profile_fbo;
    int profile_w;
    GLenum read_type; /* GL_HALF_FLOAT or GL_FLOAT; 0 until the first readback */
    readback rb[TS_GRID_READBACKS];
    uint64_t next_seq;
    int refused, rest; /* readbacks refused in a row, and the frames until the next is tried */
    /* The line pass */
    GLuint prog_lines;
    int lines_built;  /* 0 not yet, 1 built, -1 did not build */
    int lines_failed; /* readbacks failed in a row, on buffers of failed_w x failed_h */
    int failed_w, failed_h;
    GLint l_image, l_run, l_max;
    GLuint line_tex, line_fbo;
    int line_w;
    line_readback lb[BG_MAX_LINES_IN_FLIGHT];
    /* Pass B */
    GLint b_image, b_axis_x, b_axis_y, b_range, b_upright_to_native;
    GLint t_image, t_taps_x, t_taps_y, t_count, t_image_max, t_upright_to_native;
    GLuint recon_tex, recon_fbo;
    int recon_w, recon_h;
    /* Pass B's tap tables, and the CPU memory that makes them (allocated at the first fine lock). */
    tap_table taps_x, taps_y;
    pg_tap_cache* tap_cache;
    pg_tap_run* tap_runs;     /* PG_MAX_LEN */
    uint16_t* tap_halves;     /* PG_MAX_LEN * PG_TAP_ROWS * 4 */
    /* Pass C, Sharpen Pixels */
    GLint r_src, r_recon, r_src_size, r_recon_size, r_panel_to_display, r_dst, r_display_to_texel, r_span, r_grid,
        r_sharp_k, r_recon_offset, r_recon_clamp, r_src_clamp;
    /* Pass C, a custom preset */
    GLint p_src, p_preset, p_src_size, p_out_size, p_panel_to_display, p_dst, p_display_to_texel,
        p_texel_to_output, p_area, p_out_clamp, p_src_clamp;
    /* The preset's output (NATIVE) */
    GLuint out_tex, out_fbo;
    int out_w, out_h;
};

/* ---- Shaders ---------------------------------------------------------------------------------- */

static const char* kVertex =
    "#version 300 es\n"
    "in vec2 aPosition;\n"
    "void main() { gl_Position = vec4(aPosition, 0.0, 1.0); }\n";

/* Pass A: fragment (j, row) of a max(w, h) x PG_PASS_A_ROWS target: column j's (rows 0, 1) or row
 * j's (rows 2, 3) second- and first-difference energy past the dead zones and the largest channel
 * spread (rows 0 and 2), and the largest red, green and blue (rows 1 and 3), over the sample lines.
 * Rows 4 on are the raw lines for the exact fit (pg_exact_line): TS_EXACT texel rows along x, then as
 * many texel columns along y, drawn only when the tracker wants them (the viewport is then the whole
 * target). TS_LINES, TS_EXACT, TS_DZ2 and TS_DZ1 come from pg_tuning_default and PixelGrid.h. */
static const char* kPassA =
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D uImage;\n"
    "uniform ivec4 uRegion;\n" /* x, y, width, height in texels */
    "out vec4 oColor;\n"
    "void main() {\n"
    "    int j = int(gl_FragCoord.x);\n"
    "    int row = int(gl_FragCoord.y);\n"
    "    if (row >= 4) {\n"
    "        int l = row - 4;\n"
    "        bool columns = l >= TS_EXACT;\n"
    "        if (columns) l -= TS_EXACT;\n"
    "        int len = columns ? uRegion.w : uRegion.z;\n"
    "        int across = columns ? uRegion.z : uRegion.w;\n"
    "        if (j >= len) { oColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
    "        int q = min(int(floor((float(l) + 0.5) * float(across) / float(TS_EXACT))), across - 1);\n"
    "        ivec2 at = columns ? ivec2(q, j) : ivec2(j, q);\n"
    "        oColor = vec4(texelFetch(uImage, uRegion.xy + at, 0).rgb, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    bool vertical = row >= 2;\n"
    "    bool low = row == 1 || row == 3;\n"
    "    int len = vertical ? uRegion.w : uRegion.z;\n"
    "    int across = vertical ? uRegion.z : uRegion.w;\n"
    "    if (j >= len) { oColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
    "    int jm = max(j - 1, 0);\n"
    "    int jp = min(j + 1, len - 1);\n"
    "    float e = 0.0;\n"
    "    float f = 0.0;\n"
    "    vec3 mx = vec3(0.0);\n"
    "    vec3 mn = vec3(1.0);\n"
    "    for (int r = 0; r < TS_LINES; r++) {\n"
    "        int q = min(int(floor((float(r) + 0.5) * float(across) / float(TS_LINES))), across - 1);\n"
    "        ivec2 at = vertical ? ivec2(q, j) : ivec2(j, q);\n"
    "        vec3 b = texelFetch(uImage, uRegion.xy + at, 0).rgb;\n"
    "        mx = max(mx, b);\n"
    "        mn = min(mn, b);\n"
    "        if (!low) {\n"
    "            ivec2 am = vertical ? ivec2(q, jm) : ivec2(jm, q);\n"
    "            ivec2 ap = vertical ? ivec2(q, jp) : ivec2(jp, q);\n"
    "            vec3 a = texelFetch(uImage, uRegion.xy + am, 0).rgb;\n"
    "            vec3 d = texelFetch(uImage, uRegion.xy + ap, 0).rgb;\n"
    "            vec3 dd = max(abs(a - 2.0 * b + d) - TS_DZ2, 0.0);\n"
    "            vec3 g = max(abs(d - b) - TS_DZ1, 0.0);\n"
    "            e += dd.r + dd.g + dd.b;\n"
    "            f += g.r + g.g + g.b;\n"
    "        }\n"
    "    }\n"
    "    vec3 spread = mx - mn;\n"
    "    float w = max(max(spread.r, spread.g), spread.b);\n"
    "    oColor = low ? vec4(mx, 1.0) : vec4(e / float(TS_LINES), f / float(TS_LINES), w, 1.0);\n"
    "}\n";

/* The line pass (Android's kLinesSkSL): a run's lines, texel for texel, into an RGBA8 target, line k of
 * the run in row slot + k. uRun: 1 for columns, the first line, the step, the run's first slot. A buffer
 * of more than 8 bits a channel is rounded to the byte its value stands for, so a ring drawn into it
 * reads as it was written. The texels of a line shorter than the target repeat its last one. */
static const char* kLines =
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D uImage;\n"
    "uniform ivec4 uRun;\n"
    "uniform ivec2 uImageMax;\n" /* the image's last texel on each axis */
    "out vec4 oColor;\n"
    "void main() {\n"
    "    ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "    int q = uRun.y + (p.y - uRun.w) * uRun.z;\n"
    "    ivec2 at = uRun.x != 0 ? ivec2(q, p.x) : ivec2(p.x, q);\n"
    "    vec3 v = texelFetch(uImage, clamp(at, ivec2(0), uImageMax), 0).rgb;\n"
    "    oColor = vec4(floor(v * 255.0 + 0.5) / 255.0, 1.0);\n"
    "}\n";

/* Pass B (pg_native_taps): pixel (k, l) of the native image from at most two texel taps per axis.
 * Mode 0 copies texel lo + k, 1 (plateau) reads the texel at the native centre, 2 (bilinear)
 * extrapolates along the knot's segment. uUprightToNative turns the output to the picture's upright
 * axes (the identity for Sharpen Pixels). */
static const char* kPassB =
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D uImage;\n"
    "uniform vec4 uAxisX;\n" /* mode, s, origin */
    "uniform vec4 uAxisY;\n"
    "uniform vec4 uRange;\n" /* lo.x, lo.y, hi.x, hi.y */
    "uniform mat3 uUprightToNative;\n"
    "out vec4 oColor;\n"
    "vec4 taps(float k, vec4 a, float lo, float hi) {\n"
    "    if (a.x < 0.5) { float j = lo + k; return vec4(j, 1.0, j, 0.0); }\n"
    "    float c = a.z + (k + 0.5) * a.y;\n"
    "    float nearest = clamp(floor(c), lo, hi - 1.0);\n"
    "    if (a.x < 1.5) return vec4(nearest, 1.0, nearest, 0.0);\n"
    "    float d = c - 0.5;\n"
    "    float r = floor(d + 0.5);\n"
    "    if (abs(d - r) <= 0.02) { float j = clamp(r, lo, hi - 1.0); return vec4(j, 1.0, j, 0.0); }\n"
    "    float left = floor(d);\n"
    "    float right = left + 1.0;\n"
    "    float dr = right - d;\n"
    "    float dl = d - left;\n"
    "    bool rightOk = right + 1.5 <= c + a.y + 1e-4 && right >= lo && right + 1.0 <= hi - 1.0;\n"
    "    bool leftOk = left - 0.5 >= c - a.y - 1e-4 && left - 1.0 >= lo && left <= hi - 1.0;\n"
    "    if (rightOk && (!leftOk || dr <= dl)) return vec4(right, 1.0 + dr, right + 1.0, -dr);\n"
    "    if (leftOk) return vec4(left, 1.0 + dl, left - 1.0, -dl);\n"
    "    return vec4(nearest, 1.0, nearest, 0.0);\n"
    "}\n"
    "vec3 texel(float x, float y) { return texelFetch(uImage, ivec2(int(x), int(y)), 0).rgb; }\n"
    "void main() {\n"
    "    vec2 p = (uUprightToNative * vec3(gl_FragCoord.xy, 1.0)).xy;\n"
    "    vec4 tx = taps(floor(p.x), uAxisX, uRange.x, uRange.z);\n"
    "    vec4 ty = taps(floor(p.y), uAxisY, uRange.y, uRange.w);\n"
    "    vec3 v = tx.y * (ty.y * texel(tx.x, ty.x) + ty.w * texel(tx.x, ty.z)) +\n"
    "             tx.w * (ty.y * texel(tx.z, ty.x) + ty.w * texel(tx.z, ty.z));\n"
    "    oColor = vec4(clamp(v, 0.0, 1.0), 1.0);\n"
    "}\n";

/* Pass B from the tap tables (Android's kReconTapsSkSL; pg_axis_taps, pg_pack_taps): pixel (k, l) of the
 * native image, the taps along x times the taps along y, from each axis's RGBA16F table (up to six
 * weights and the first texel, raw halves read with texelFetch). uCount taps along each axis, a
 * uniform, so no pixel's loop differs from its neighbours'. Divided by the stored weights' sums. The
 * image's texels are clamped to its edges, as Skia's clamp tile mode. */
static const char* kPassBTaps =
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform highp sampler2D uImage;\n"
    "uniform highp sampler2D uTapsX;\n"
    "uniform highp sampler2D uTapsY;\n"
    "uniform vec2 uCount;\n"
    "uniform ivec2 uImageMax;\n" /* the image's last texel on each axis */
    "uniform mat3 uUprightToNative;\n"
    "out vec4 oColor;\n"
    "float weight(vec4 a, vec4 b, int i) {\n"
    "    return i == 0 ? a.x : i == 1 ? a.y : i == 2 ? a.z : i == 3 ? a.w : i == 4 ? b.x : b.y;\n"
    "}\n"
    "void main() {\n"
    "    vec2 p = (uUprightToNative * vec3(gl_FragCoord.xy, 1.0)).xy;\n"
    "    ivec2 k = ivec2(floor(p));\n"
    "    vec4 x0 = texelFetch(uTapsX, ivec2(k.x, 0), 0);\n"
    "    vec4 x1 = texelFetch(uTapsX, ivec2(k.x, 1), 0);\n"
    "    vec4 y0 = texelFetch(uTapsY, ivec2(k.y, 0), 0);\n"
    "    vec4 y1 = texelFetch(uTapsY, ivec2(k.y, 1), 0);\n"
    "    ivec2 first = ivec2(floor(vec2(64.0 * x1.z + x1.w, 64.0 * y1.z + y1.w) + 0.5));\n"
    "    vec3 v = vec3(0.0);\n"
    "    for (int j = 0; j < 6; j++) {\n"
    "        if (float(j) < uCount.y) {\n"
    "            vec3 row = vec3(0.0);\n"
    "            for (int i = 0; i < 6; i++) {\n"
    "                if (float(i) < uCount.x) {\n"
    "                    ivec2 at = clamp(first + ivec2(i, j), ivec2(0), uImageMax);\n"
    "                    row += weight(x0, x1, i) * texelFetch(uImage, at, 0).rgb;\n"
    "                }\n"
    "            }\n"
    "            v += weight(y0, y1, j) * row;\n"
    "        }\n"
    "    }\n"
    "    float sx = x0.x + x0.y + x0.z + x0.w + x1.x + x1.y;\n"
    "    float sy = y0.x + y0.y + y0.z + y0.w + y1.x + y1.y;\n"
    "    oColor = vec4(clamp(v / (sx * sy), 0.0, 1.0), 1.0);\n"
    "}\n";

/* Pass C for Sharpen Pixels (pg_plan_resample's uniforms): black outside the picture; inside the span,
 * position t is resampled on its axis's grid with sharp bilinear from the reconstruction; outside the
 * span, the buffer with bilinear. Positions are in pixels; the samplers are linear. */
static const char* kResample =
    "precision highp float;\n"
    "uniform highp sampler2D uSrc;\n"
    "uniform highp sampler2D uRecon;\n"
    "uniform vec2 uSrcSize;\n"
    "uniform vec2 uReconSize;\n"
    "uniform mat3 uPanelToDisplay;\n"
    "uniform vec4 uDst;\n"
    "uniform mat3 uDisplayToTexel;\n"
    "uniform vec4 uSpan;\n"        /* x0, y0, x1, y1 in texels */
    "uniform vec4 uGrid;\n"        /* period.x, period.y, origin.x, origin.y */
    "uniform vec2 uSharpK;\n"
    "uniform vec2 uReconOffset;\n"
    "uniform vec4 uReconClamp;\n"  /* lo.x, lo.y, hi.x, hi.y */
    "uniform vec4 uSrcClamp;\n"
    "out vec4 oColor;\n"
    "void main() {\n"
    "    vec2 dp = (uPanelToDisplay * vec3(gl_FragCoord.xy, 1.0)).xy;\n"
    "    if (dp.x < uDst.x || dp.y < uDst.y || dp.x > uDst.z || dp.y > uDst.w) {\n"
    "        oColor = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    vec2 t = (uDisplayToTexel * vec3(dp, 1.0)).xy;\n"
    "    if (t.x < uSpan.x || t.y < uSpan.y || t.x > uSpan.z || t.y > uSpan.w) {\n"
    "        oColor = vec4(texture(uSrc, clamp(t, uSrcClamp.xy, uSrcClamp.zw) / uSrcSize).rgb, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    vec2 u = (t - uGrid.zw) / uGrid.xy;\n"
    "    vec2 c = u - 0.5;\n"
    "    vec2 i = floor(c);\n"
    "    vec2 f = clamp((c - i - 0.5) * uSharpK + 0.5, 0.0, 1.0);\n"
    "    vec2 at = clamp(i + 0.5 + f + uReconOffset, uReconClamp.xy, uReconClamp.zw);\n"
    "    oColor = vec4(texture(uRecon, at / uReconSize).rgb, 1.0);\n"
    "}\n";

/* The same Pass C as GLSL ES 1.00 (GLES 2): texture2D and gl_FragColor, and highp only where the GPU
 * has it in fragment shaders. Only drawn without a reconstruction (uRecon is the buffer). */
static const char* kResample100 =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "uniform sampler2D uSrc;\n"
    "uniform sampler2D uRecon;\n"
    "uniform vec2 uSrcSize;\n"
    "uniform vec2 uReconSize;\n"
    "uniform mat3 uPanelToDisplay;\n"
    "uniform vec4 uDst;\n"
    "uniform mat3 uDisplayToTexel;\n"
    "uniform vec4 uSpan;\n"
    "uniform vec4 uGrid;\n"
    "uniform vec2 uSharpK;\n"
    "uniform vec2 uReconOffset;\n"
    "uniform vec4 uReconClamp;\n"
    "uniform vec4 uSrcClamp;\n"
    "void main() {\n"
    "    vec2 dp = (uPanelToDisplay * vec3(gl_FragCoord.xy, 1.0)).xy;\n"
    "    if (dp.x < uDst.x || dp.y < uDst.y || dp.x > uDst.z || dp.y > uDst.w) {\n"
    "        gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    vec2 t = (uDisplayToTexel * vec3(dp, 1.0)).xy;\n"
    "    if (t.x < uSpan.x || t.y < uSpan.y || t.x > uSpan.z || t.y > uSpan.w) {\n"
    "        gl_FragColor = vec4(texture2D(uSrc, clamp(t, uSrcClamp.xy, uSrcClamp.zw) / uSrcSize).rgb, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    vec2 u = (t - uGrid.zw) / uGrid.xy;\n"
    "    vec2 c = u - 0.5;\n"
    "    vec2 i = floor(c);\n"
    "    vec2 f = clamp((c - i - 0.5) * uSharpK + 0.5, 0.0, 1.0);\n"
    "    vec2 at = clamp(i + 0.5 + f + uReconOffset, uReconClamp.xy, uReconClamp.zw);\n"
    "    gl_FragColor = vec4(texture2D(uRecon, at / uReconSize).rgb, 1.0);\n"
    "}\n";

/* Pass C for a custom preset: black outside the picture; inside the native image's area the preset's
 * output, which covers it at one output pixel per display pixel (opaque: presets often leave alpha
 * unwritten); outside it, the buffer with bilinear. */
static const char* kPlace =
    "precision highp float;\n"
    "uniform highp sampler2D uSrc;\n"
    "uniform highp sampler2D uPreset;\n"
    "uniform vec2 uSrcSize;\n"
    "uniform vec2 uOutSize;\n"
    "uniform mat3 uPanelToDisplay;\n"
    "uniform vec4 uDst;\n"
    "uniform mat3 uDisplayToTexel;\n"
    "uniform mat3 uTexelToOutput;\n"
    "uniform vec4 uArea;\n"        /* x0, y0, x1, y1 in texels */
    "uniform vec4 uOutClamp;\n"    /* lo.x, lo.y, hi.x, hi.y in output pixels */
    "uniform vec4 uSrcClamp;\n"
    "out vec4 oColor;\n"
    "void main() {\n"
    "    vec2 dp = (uPanelToDisplay * vec3(gl_FragCoord.xy, 1.0)).xy;\n"
    "    if (dp.x < uDst.x || dp.y < uDst.y || dp.x > uDst.z || dp.y > uDst.w) {\n"
    "        oColor = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    vec2 t = (uDisplayToTexel * vec3(dp, 1.0)).xy;\n"
    "    if (t.x < uArea.x || t.y < uArea.y || t.x > uArea.z || t.y > uArea.w) {\n"
    "        oColor = vec4(texture(uSrc, clamp(t, uSrcClamp.xy, uSrcClamp.zw) / uSrcSize).rgb, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    vec2 o = (uTexelToOutput * vec3(t, 1.0)).xy;\n"
    "    oColor = vec4(texture(uPreset, clamp(o, uOutClamp.xy, uOutClamp.zw) / uOutSize).rgb, 1.0);\n"
    "}\n";

static const char* kVertex100 =
    "#version 100\n"
    "attribute vec2 aPosition;\n"
    "void main() { gl_Position = vec4(aPosition, 0.0, 1.0); }\n";

static const GLfloat kTriangle[6] = {-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};

static GLuint compile_stage(GLenum stage, const char* head, const char* src, char* err, size_t err_len) {
    const GLchar* parts[2];
    GLuint sh = glCreateShader(stage);
    GLint ok = 0;
    if (sh == 0) {
        snprintf(err, err_len, "glCreateShader failed");
        return 0;
    }
    parts[0] = head;
    parts[1] = src;
    glShaderSource(sh, 2, parts, NULL);
    glCompileShader(sh);
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        glGetShaderInfoLog(sh, sizeof(log), NULL, log);
        snprintf(err, err_len, "pixel grid %s: %s", stage == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint link_program_with(const char* vertex, const char* head, const char* fragment, char* err, size_t err_len) {
    GLuint vs, fs, prog;
    GLint ok = 0;
    vs = compile_stage(GL_VERTEX_SHADER, "", vertex, err, err_len);
    if (vs == 0) return 0;
    fs = compile_stage(GL_FRAGMENT_SHADER, head, fragment, err, err_len);
    if (fs == 0) {
        glDeleteShader(vs);
        return 0;
    }
    prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "aPosition");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512] = "";
        glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        snprintf(err, err_len, "pixel grid link: %s", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static GLuint link_program(const char* head, const char* fragment, char* err, size_t err_len) {
    return link_program_with(kVertex, head, fragment, err, err_len);
}

/* ---- Lifetime --------------------------------------------------------------------------------- */

static void resample_uniforms(ts_grid* g) {
    g->r_src = glGetUniformLocation(g->prog_resample, "uSrc");
    g->r_recon = glGetUniformLocation(g->prog_resample, "uRecon");
    g->r_src_size = glGetUniformLocation(g->prog_resample, "uSrcSize");
    g->r_recon_size = glGetUniformLocation(g->prog_resample, "uReconSize");
    g->r_panel_to_display = glGetUniformLocation(g->prog_resample, "uPanelToDisplay");
    g->r_dst = glGetUniformLocation(g->prog_resample, "uDst");
    g->r_display_to_texel = glGetUniformLocation(g->prog_resample, "uDisplayToTexel");
    g->r_span = glGetUniformLocation(g->prog_resample, "uSpan");
    g->r_grid = glGetUniformLocation(g->prog_resample, "uGrid");
    g->r_sharp_k = glGetUniformLocation(g->prog_resample, "uSharpK");
    g->r_recon_offset = glGetUniformLocation(g->prog_resample, "uReconOffset");
    g->r_recon_clamp = glGetUniformLocation(g->prog_resample, "uReconClamp");
    g->r_src_clamp = glGetUniformLocation(g->prog_resample, "uSrcClamp");
}

ts_grid* ts_grid_create(const ts_gl_caps* caps, char* err, size_t err_len) {
    ts_grid* g;
    g = (ts_grid*)calloc(1, sizeof(*g));
    if (g == NULL) {
        snprintf(err, err_len, "out of memory");
        return NULL;
    }
    g->max_texture_size = caps->max_texture_size;
    if (caps->gles_major < 3) {
        /* GLES 2: Pass C's resampling alone, with no detection (CU-GRID-2). */
        g->es2 = 1;
        g->detect = 0;
        g->prog_resample = link_program_with(kVertex100, "#version 100\n", kResample100, err, err_len);
        if (g->prog_resample == 0) {
            ts_grid_destroy(g);
            return NULL;
        }
        resample_uniforms(g);
        return g;
    }
    /* GLES 3: Pass C's resampling now, the only pass Sharpen Pixels off draws; the rest at first use
     * (ensure_built). Only this program failing leaves the crops without the grid. */
    g->detect = caps->float_targets;
    g->prog_resample = link_program("#version 300 es\n", kResample, err, err_len);
    if (g->prog_resample == 0) {
        ts_grid_destroy(g);
        return NULL;
    }
    resample_uniforms(g);
    return g;
}

/* A tuning value from 0 to under 1 as the billionths of its GLSL text. Never through %f: the hook runs
 * inside games, and one in a locale with a decimal comma would get a shader that does not compile. */
static long billionths(float v) { return (long)((double)v * 1e9 + 0.5); }

/* Pass A, Pass B (two taps and the tap tables) and the place pass, built once at the first
 * ts_grid_profile, ts_grid_reconstruct or ts_grid_output. When one does not build, none is kept,
 * detection is off for this context (the reason in ts_grid_error) and those calls refuse; Pass C's
 * resampling still draws. 1 when they are built. */
static int ensure_built(ts_grid* g) {
    char head_a[256];
    pg_tuning t;
    if (g->es2) return 0;
    if (g->built != 0) return g->built > 0;
    pg_tuning_default(&t);
    snprintf(head_a, sizeof(head_a),
             "#version 300 es\n#define TS_LINES %d\n#define TS_EXACT %d\n#define TS_DZ2 0.%09ld\n#define TS_DZ1 0.%09ld\n",
             t.sample_lines, PG_EXACT_LINES, billionths(t.dead_zone2), billionths(t.dead_zone1));
    g->prog_a = link_program(head_a, kPassA, g->err, sizeof(g->err));
    g->prog_b = g->prog_a ? link_program("#version 300 es\n", kPassB, g->err, sizeof(g->err)) : 0;
    g->prog_taps = g->prog_b ? link_program("#version 300 es\n", kPassBTaps, g->err, sizeof(g->err)) : 0;
    g->prog_place = g->prog_taps ? link_program("#version 300 es\n", kPlace, g->err, sizeof(g->err)) : 0;
    if (g->prog_place == 0) {
        if (g->prog_a) glDeleteProgram(g->prog_a);
        if (g->prog_b) glDeleteProgram(g->prog_b);
        if (g->prog_taps) glDeleteProgram(g->prog_taps);
        g->prog_a = g->prog_b = g->prog_taps = 0;
        g->built = -1;
        g->detect = 0;
        return 0;
    }
    g->a_image = glGetUniformLocation(g->prog_a, "uImage");
    g->a_region = glGetUniformLocation(g->prog_a, "uRegion");
    g->b_image = glGetUniformLocation(g->prog_b, "uImage");
    g->b_axis_x = glGetUniformLocation(g->prog_b, "uAxisX");
    g->b_axis_y = glGetUniformLocation(g->prog_b, "uAxisY");
    g->b_range = glGetUniformLocation(g->prog_b, "uRange");
    g->b_upright_to_native = glGetUniformLocation(g->prog_b, "uUprightToNative");
    g->t_image = glGetUniformLocation(g->prog_taps, "uImage");
    g->t_taps_x = glGetUniformLocation(g->prog_taps, "uTapsX");
    g->t_taps_y = glGetUniformLocation(g->prog_taps, "uTapsY");
    g->t_count = glGetUniformLocation(g->prog_taps, "uCount");
    g->t_image_max = glGetUniformLocation(g->prog_taps, "uImageMax");
    g->t_upright_to_native = glGetUniformLocation(g->prog_taps, "uUprightToNative");
    g->p_src = glGetUniformLocation(g->prog_place, "uSrc");
    g->p_preset = glGetUniformLocation(g->prog_place, "uPreset");
    g->p_src_size = glGetUniformLocation(g->prog_place, "uSrcSize");
    g->p_out_size = glGetUniformLocation(g->prog_place, "uOutSize");
    g->p_panel_to_display = glGetUniformLocation(g->prog_place, "uPanelToDisplay");
    g->p_dst = glGetUniformLocation(g->prog_place, "uDst");
    g->p_display_to_texel = glGetUniformLocation(g->prog_place, "uDisplayToTexel");
    g->p_texel_to_output = glGetUniformLocation(g->prog_place, "uTexelToOutput");
    g->p_area = glGetUniformLocation(g->prog_place, "uArea");
    g->p_out_clamp = glGetUniformLocation(g->prog_place, "uOutClamp");
    g->p_src_clamp = glGetUniformLocation(g->prog_place, "uSrcClamp");
    g->built = 1;
    return 1;
}

static void free_readback(readback* r) {
    if (r->fence) glDeleteSync(r->fence);
    if (r->pbo) glDeleteBuffers(1, &r->pbo);
    memset(r, 0, sizeof(*r));
}

static void free_line_readback(line_readback* r) {
    if (r->fence) glDeleteSync(r->fence);
    if (r->pbo) glDeleteBuffers(1, &r->pbo);
    memset(r, 0, sizeof(*r));
}

void ts_grid_destroy(ts_grid* g) {
    int i;
    if (g == NULL) return;
    for (i = 0; i < TS_GRID_READBACKS; i++) free_readback(&g->rb[i]);
    for (i = 0; i < BG_MAX_LINES_IN_FLIGHT; i++) free_line_readback(&g->lb[i]);
    if (g->line_fbo) glDeleteFramebuffers(1, &g->line_fbo);
    if (g->line_tex) glDeleteTextures(1, &g->line_tex);
    if (g->prog_lines) glDeleteProgram(g->prog_lines);
    if (g->profile_fbo) glDeleteFramebuffers(1, &g->profile_fbo);
    if (g->profile_tex) glDeleteTextures(1, &g->profile_tex);
    if (g->recon_fbo) glDeleteFramebuffers(1, &g->recon_fbo);
    if (g->recon_tex) glDeleteTextures(1, &g->recon_tex);
    if (g->out_fbo) glDeleteFramebuffers(1, &g->out_fbo);
    if (g->out_tex) glDeleteTextures(1, &g->out_tex);
    if (g->prog_a) glDeleteProgram(g->prog_a);
    if (g->prog_b) glDeleteProgram(g->prog_b);
    if (g->prog_taps) glDeleteProgram(g->prog_taps);
    if (g->prog_resample) glDeleteProgram(g->prog_resample);
    if (g->prog_place) glDeleteProgram(g->prog_place);
    if (g->taps_x.tex) glDeleteTextures(1, &g->taps_x.tex);
    if (g->taps_y.tex) glDeleteTextures(1, &g->taps_y.tex);
    ts_grid_forget(g);
}

void ts_grid_forget(ts_grid* g) {
    if (g == NULL) return;
    free(g->tap_cache);
    free(g->tap_runs);
    free(g->tap_halves);
    free(g);
}

int ts_grid_detects(const ts_grid* g) { return g != NULL && g->detect; }

const char* ts_grid_error(const ts_grid* g) { return g == NULL || g->err[0] == '\0' ? "no reason recorded" : g->err; }

/* ---- Helpers ---------------------------------------------------------------------------------- */

static void draw_state(const ts_grid* g, GLuint fbo, int w, int h, GLuint prog) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, w, h);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (!g->es2) glBindVertexArray(0); /* GLES 3 only */
    glUseProgram(prog);
}

static void draw_triangle(void) {
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kTriangle);
    glEnableVertexAttribArray(0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisableVertexAttribArray(0);
}

/* A texture on a unit, sampled with filter and clamped at the edge. A texture from an EGLImage starts
 * with a mipmapped minifying filter and no mipmaps, which leaves it incomplete: every pass sets it. */
static void bind_texture(int unit, GLuint tex, GLint filter) {
    glActiveTexture(GL_TEXTURE0 + (GLenum)unit);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static void drain_errors(void) {
    int i;
    for (i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {
    }
}

/* (Re)makes a texture and framebuffer of w x h in internal format fmt. 0 when it is refused: the frame
 * is then drawn without it, so the refusal's error is not left for the shader pass to find, and the
 * size is kept negated, so a size the GPU has no memory for is not asked for again every frame. The
 * error is asked for as well as completeness: a driver without memory for the new size may leave the
 * texture at the old one, which is complete. */
static int make_target(GLuint* tex, GLuint* fbo, int* cur_w, int* cur_h, int w, int h, GLenum internal, GLenum format,
                  GLenum type) {
    if (*tex && *cur_w == w && *cur_h == h) return 1;
    if (*cur_w == -w && *cur_h == -h) return 0;
    if (*tex == 0) glGenTextures(1, tex);
    if (*fbo == 0) glGenFramebuffers(1, fbo);
    drain_errors(); /* the check below is of this target alone */
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, *tex);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internal, w, h, 0, format, type, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE || glGetError() != GL_NO_ERROR) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        drain_errors();
        *cur_w = -w;
        *cur_h = -h;
        return 0;
    }
    *cur_w = w;
    *cur_h = h;
    return 1;
}

static void set_mat3(GLint loc, const pg_affine* a) {
    float m[9];
    ts_grid_mat3(a, m);
    glUniformMatrix3fv(loc, 1, GL_FALSE, m);
}

/* ---- Pass A and its readback ------------------------------------------------------------------ */

/* Pass A was refused, for the reason the caller wrote to g->err: often no memory for a moment, so it is
 * tried again after a rest, and only refusals in a row turn detection off for this context. The error
 * is not left for the shader pass to find. */
static int profile_refused(ts_grid* g) {
    drain_errors();
    g->rest = TS_GRID_REST;
    if (++g->refused >= TS_GRID_REFUSALS) g->detect = 0;
    return 0;
}

int ts_grid_profile(ts_grid* g, unsigned int source_tex, int source_w, int source_h, int want_lines, uint64_t tag) {
    const int len = source_w > source_h ? source_w : source_h;
    /* The raw lines' rows only when the tracker wants them: most frames draw and read 4 rows. */
    const int rows = want_lines ? PG_PASS_A_ROWS : 4;
    readback* r = NULL;
    int i, unused_h = 0;
    size_t bytes;
    if (g == NULL || !g->detect || source_w <= 0 || source_h <= 0 || len > PG_MAX_LEN || len > g->max_texture_size)
        return 0;
    if (g->rest > 0) {
        g->rest--;
        return 0;
    }
    if (!ensure_built(g)) return 0;
    for (i = 0; i < TS_GRID_READBACKS; i++)
        if (g->rb[i].seq == 0) r = &g->rb[i];
    if (r == NULL) return 0; /* three in flight: this frame is not profiled */
    drain_errors();
    if (g->profile_w != len) {
        int cur_w = g->profile_w;
        /* PG_PASS_A_ROWS high once, so asking for the lines never reallocates. */
        if (!make_target(&g->profile_tex, &g->profile_fbo, &cur_w, &unused_h, len, PG_PASS_A_ROWS, GL_RGBA16F, GL_RGBA,
                         GL_HALF_FLOAT)) {
            g->profile_w = 0;
            snprintf(g->err, sizeof(g->err), "the driver refused Pass A's RGBA16F target of %d x %d", len,
                     PG_PASS_A_ROWS);
            return profile_refused(g);
        }
        g->profile_w = len;
    }
    draw_state(g, g->profile_fbo, len, rows, g->prog_a);
    bind_texture(0, source_tex, GL_NEAREST);
    glUniform1i(g->a_image, 0);
    glUniform4i(g->a_region, 0, 0, source_w, source_h);
    draw_triangle();
    if (g->read_type == 0) {
        /* The readback's type: half floats where the driver offers them for this target, else 32-bit
         * floats, which every float colour buffer accepts with RGBA. */
        GLint fmt = 0, type = 0;
        glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &fmt);
        glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &type);
        g->read_type = fmt == GL_RGBA && type == GL_HALF_FLOAT ? GL_HALF_FLOAT : GL_FLOAT;
    }
    bytes = (size_t)len * 4 * (size_t)rows * (g->read_type == GL_HALF_FLOAT ? 2 : 4);
    if (r->pbo == 0) glGenBuffers(1, &r->pbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, r->pbo);
    glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)bytes, NULL, GL_STREAM_READ);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(0, 0, len, rows, GL_RGBA, g->read_type, NULL);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (glGetError() != GL_NO_ERROR) {
        snprintf(g->err, sizeof(g->err), "the driver refused Pass A's readback");
        return profile_refused(g);
    }
    r->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (r->fence == 0) {
        snprintf(g->err, sizeof(g->err), "the driver refused the fence of Pass A's readback");
        return profile_refused(g);
    }
    g->refused = 0;
    r->w = source_w;
    r->h = source_h;
    r->rows = rows;
    r->asked = want_lines;
    r->tag = tag;
    r->seq = ++g->next_seq;
    return 1;
}

int ts_grid_collect(ts_grid* g, pg_profile* horizontal, pg_profile* vertical, uint64_t* tag) {
    readback* r = NULL;
    GLenum st;
    const void* data;
    size_t row_bytes, bytes;
    int i, ok, raw_lines;
    if (g == NULL) return 0;
    for (i = 0; i < TS_GRID_READBACKS; i++)
        if (g->rb[i].seq != 0 && (r == NULL || g->rb[i].seq < r->seq)) r = &g->rb[i];
    if (r == NULL) return 0;
    st = glClientWaitSync(r->fence, 0, 0);
    if (st == GL_TIMEOUT_EXPIRED) return 0;
    glDeleteSync(r->fence);
    r->fence = 0;
    r->seq = 0;
    if (st == GL_WAIT_FAILED) {
        drain_errors();
        return 0;
    }
    raw_lines = (r->rows - 4) / 2;
    row_bytes = (size_t)(r->w > r->h ? r->w : r->h) * 4 * (g->read_type == GL_HALF_FLOAT ? 2 : 4);
    bytes = row_bytes * (size_t)r->rows;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, r->pbo);
    data = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)bytes, GL_MAP_READ_BIT);
    if (data == NULL) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        drain_errors();
        return 0;
    }
    if (g->read_type == GL_HALF_FLOAT)
        ok = pg_unpack_profiles((const uint16_t*)data, row_bytes, r->w, r->h, horizontal, vertical, raw_lines);
    else
        ok = ts_grid_unpack_f32((const float*)data, row_bytes / sizeof(float), r->w, r->h, horizontal, vertical,
                                raw_lines);
    glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    if (ok) horizontal->asked = vertical->asked = r->asked;
    *tag = r->tag;
    return ok;
}

/* ---- The line pass and its readback (the border ring's reader) -------------------------------- */

static int ensure_lines_built(ts_grid* g) {
    char err[256] = "";
    if (g->lines_built != 0) return g->lines_built > 0;
    g->prog_lines = link_program("#version 300 es\n", kLines, err, sizeof(err));
    if (g->prog_lines == 0) {
        g->lines_built = -1;
        snprintf(g->lines_err, sizeof(g->lines_err), "%s", err);
        return 0;
    }
    g->l_image = glGetUniformLocation(g->prog_lines, "uImage");
    g->l_run = glGetUniformLocation(g->prog_lines, "uRun");
    g->l_max = glGetUniformLocation(g->prog_lines, "uImageMax");
    g->lines_built = 1;
    return 1;
}

static void lines_failed(ts_grid* g, int w, int h) {
    if (g->failed_w != w || g->failed_h != h) g->lines_failed = 0;
    g->failed_w = w;
    g->failed_h = h;
    if (++g->lines_failed == TS_LINE_FAILURES)
        snprintf(g->lines_err, sizeof(g->lines_err), "%d line readbacks in a row failed at %d x %d", TS_LINE_FAILURES, w, h);
}

int ts_grid_reads_lines(const ts_grid* g, int w, int h) {
    const int len = w > h ? w : h;
    if (g == NULL || !g->detect || g->lines_built < 0 || w <= 0 || h <= 0 || len > TGB_MAX_SIDE ||
        len > g->max_texture_size)
        return 0;
    return g->lines_failed < TS_LINE_FAILURES || g->failed_w != w || g->failed_h != h;
}

const char* ts_grid_lines_error(const ts_grid* g) { return g == NULL ? "" : g->lines_err; }

int ts_grid_lines_in_flight(const ts_grid* g) {
    int i, n = 0;
    for (i = 0; g != NULL && i < BG_MAX_LINES_IN_FLIGHT; i++) n += g->lb[i].seq != 0;
    return n;
}

int ts_grid_lines(ts_grid* g, unsigned int source_tex, int source_w, int source_h, const tgb_plan* plan, int custom,
                  uint64_t tag) {
    const int len = source_w > source_h ? source_w : source_h;
    line_readback* r = NULL;
    int i, slot = 0, lines = 0, unused_h = 0;
    if (!ts_grid_reads_lines(g, source_w, source_h)) return 0;
    if (plan->run_count <= 0 || plan->run_count > TGB_MAX_RUNS) return 0;
    for (i = 0; i < plan->run_count; i++) {
        if (plan->run[i].count < 0 || plan->run[i].count > TGB_MAX_LINES) return 0;
        lines += plan->run[i].count;
    }
    if (lines <= 0 || lines > TGB_MAX_LINES) return 0;
    for (i = 0; i < BG_MAX_LINES_IN_FLIGHT; i++)
        if (g->lb[i].seq == 0) r = &g->lb[i];
    if (r == NULL || !ensure_lines_built(g)) return 0;
    drain_errors();
    if (g->line_w != len) {
        int cur_w = g->line_w;
        g->line_w = 0;
        if (!make_target(&g->line_tex, &g->line_fbo, &cur_w, &unused_h, len, TGB_MAX_LINES, GL_RGBA8, GL_RGBA,
                         GL_UNSIGNED_BYTE)) {
            drain_errors();
            lines_failed(g, source_w, source_h);
            return 0;
        }
        g->line_w = len;
    }
    draw_state(g, g->line_fbo, len, TGB_MAX_LINES, g->prog_lines);
    /* Nothing of the last plan's lines is wanted: a tiled GPU then loads none of them. */
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    bind_texture(0, source_tex, GL_NEAREST);
    glUniform1i(g->l_image, 0);
    glUniform2i(g->l_max, source_w - 1, source_h - 1);
    for (i = 0; i < plan->run_count; i++) {
        const tgb_run* run = &plan->run[i];
        if (run->count == 0) continue;
        glViewport(0, slot, len, run->count);
        glUniform4i(g->l_run, run->columns ? 1 : 0, run->first, run->step, slot);
        draw_triangle();
        slot += run->count;
    }
    if (r->pbo == 0) glGenBuffers(1, &r->pbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, r->pbo);
    glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)len * 4 * lines, NULL, GL_STREAM_READ);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(0, 0, len, lines, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (glGetError() != GL_NO_ERROR) {
        drain_errors();
        lines_failed(g, source_w, source_h);
        return 0;
    }
    r->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (r->fence == 0) {
        drain_errors();
        lines_failed(g, source_w, source_h);
        return 0;
    }
    r->len = len;
    r->lines = lines;
    r->w = source_w;
    r->h = source_h;
    r->custom = custom != 0;
    r->plan = *plan;
    r->tag = tag;
    r->seq = ++g->next_seq;
    return 1;
}

ts_lines_result ts_grid_collect_lines(ts_grid* g, uint8_t* rgba, size_t cap, ts_grid_lines_info* info) {
    line_readback* r = NULL;
    GLenum st;
    const void* data = NULL;
    size_t bytes;
    int i;
    if (g == NULL) return TS_LINES_NONE;
    for (i = 0; i < BG_MAX_LINES_IN_FLIGHT; i++)
        if (g->lb[i].seq != 0 && (r == NULL || g->lb[i].seq < r->seq)) r = &g->lb[i];
    if (r == NULL) return TS_LINES_NONE;
    st = glClientWaitSync(r->fence, 0, 0);
    if (st == GL_TIMEOUT_EXPIRED) return TS_LINES_NONE;
    glDeleteSync(r->fence);
    r->fence = 0;
    r->seq = 0;
    info->plan = r->plan;
    info->custom = r->custom;
    info->tag = r->tag;
    info->row_bytes = (size_t)r->len * 4;
    bytes = info->row_bytes * (size_t)r->lines;
    if (st != GL_WAIT_FAILED && bytes <= cap) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, r->pbo);
        data = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)bytes, GL_MAP_READ_BIT);
        if (data != NULL) {
            memcpy(rgba, data, bytes);
            /* GL_FALSE: the buffer was lost while mapped, and what was copied is anything. */
            if (!glUnmapBuffer(GL_PIXEL_PACK_BUFFER)) data = NULL;
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }
    if (data == NULL) {
        drain_errors();
        lines_failed(g, r->w, r->h);
        return TS_LINES_LOST;
    }
    g->lines_failed = 0;
    return TS_LINES_GOT;
}

/* ---- Pass B ----------------------------------------------------------------------------------- */

static int same_axis(const pg_recon_axis* a, const pg_recon_axis* b) {
    return a->mode == b->mode && a->s == b->s && a->origin == b->origin && a->lo == b->lo && a->hi == b->hi &&
           a->size == b->size && a->type == b->type && a->ramp == b->ramp && a->smooth == b->smooth;
}

/* An axis's tap table (pg_axis_taps, pg_pack_taps) as an RGBA16F texture r->size x PG_TAP_ROWS, made
 * again only when the axis changes (Android's tapTable): the CPU work runs at a lock change, never on
 * the frames between. 0 when it cannot be made; one the GPU refused is tried again after a rest. */
static GLuint tap_table_of(ts_grid* g, const pg_recon_axis* r, tap_table* t) {
    int n;
    if (t->valid && t->tex && same_axis(r, &t->axis)) return t->tex;
    if (t->rest > 0) {
        t->rest--;
        return 0;
    }
    if (r->size <= 0 || r->size > PG_MAX_LEN || r->size > g->max_texture_size) return 0;
    if (g->tap_cache == NULL) g->tap_cache = (pg_tap_cache*)malloc(sizeof(pg_tap_cache));
    if (g->tap_runs == NULL) g->tap_runs = (pg_tap_run*)malloc(sizeof(pg_tap_run) * PG_MAX_LEN);
    if (g->tap_halves == NULL) g->tap_halves = (uint16_t*)malloc(sizeof(uint16_t) * PG_MAX_LEN * PG_TAP_ROWS * 4);
    if (g->tap_cache == NULL || g->tap_runs == NULL || g->tap_halves == NULL) return 0;
    n = pg_axis_taps(r, g->tap_runs, PG_MAX_LEN, g->tap_cache);
    if (n <= 0) return 0;
    t->count = pg_tap_count(g->tap_runs, n);
    pg_pack_taps(g->tap_runs, n, g->tap_halves);
    if (t->tex == 0) glGenTextures(1, &t->tex);
    drain_errors(); /* the check below is of this table alone */
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, t->tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    /* Raw halves, read with texelFetch: nothing converts or filters them. */
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, n, PG_TAP_ROWS, 0, GL_RGBA, GL_HALF_FLOAT, g->tap_halves);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindTexture(GL_TEXTURE_2D, 0);
    t->valid = glGetError() == GL_NO_ERROR;
    if (!t->valid) {
        /* No texels, or the last axis's: never drawn from. */
        drain_errors();
        t->rest = TS_GRID_REST;
        return 0;
    }
    t->axis = *r;
    return t->tex;
}

unsigned int ts_grid_reconstruct(ts_grid* g, unsigned int source_tex, const ts_grid_plan* plan, int upright) {
    const pg_recon_axis* rx = &plan->plan.recon_x;
    const pg_recon_axis* ry = &plan->plan.recon_y;
    const int w = upright ? plan->view.upright_w : rx->size;
    const int h = upright ? plan->view.upright_h : ry->size;
    const int tables = rx->mode == 3 || ry->mode == 3;
    pg_affine to_native = pg_affine_identity();
    GLuint tx = 0, ty = 0;
    if (g == NULL || g->es2 || w <= 0 || h <= 0 || w > g->max_texture_size || h > g->max_texture_size) return 0;
    if (!ensure_built(g)) return 0;
    if (tables) {
        /* An axis under 1.5 texels per pixel: both axes' taps from tables, in one pass. */
        tx = tap_table_of(g, rx, &g->taps_x);
        ty = tx ? tap_table_of(g, ry, &g->taps_y) : 0;
        if (ty == 0) return 0;
    }
    if (!make_target(&g->recon_tex, &g->recon_fbo, &g->recon_w, &g->recon_h, w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE))
        return 0;
    if (upright) to_native = plan->view.upright_to_native;
    if (tables) {
        draw_state(g, g->recon_fbo, w, h, g->prog_taps);
        bind_texture(0, source_tex, GL_NEAREST);
        glUniform1i(g->t_image, 0);
        bind_texture(1, tx, GL_NEAREST);
        glUniform1i(g->t_taps_x, 1);
        bind_texture(2, ty, GL_NEAREST);
        glUniform1i(g->t_taps_y, 2);
        glUniform2f(g->t_count, (float)g->taps_x.count, (float)g->taps_y.count);
        glUniform2i(g->t_image_max, plan->buffer_w - 1, plan->buffer_h - 1);
        set_mat3(g->t_upright_to_native, &to_native);
    } else {
        draw_state(g, g->recon_fbo, w, h, g->prog_b);
        bind_texture(0, source_tex, GL_NEAREST);
        glUniform1i(g->b_image, 0);
        glUniform4f(g->b_axis_x, (float)rx->mode, (float)rx->s, (float)rx->origin, 0.0f);
        glUniform4f(g->b_axis_y, (float)ry->mode, (float)ry->s, (float)ry->origin, 0.0f);
        glUniform4f(g->b_range, (float)rx->lo, (float)ry->lo, (float)rx->hi, (float)ry->hi);
        set_mat3(g->b_upright_to_native, &to_native);
    }
    draw_triangle();
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return g->recon_tex;
}

unsigned int ts_grid_output(ts_grid* g, int w, int h, unsigned int* tex) {
    if (g == NULL || g->es2 || w <= 0 || h <= 0 || w > g->max_texture_size || h > g->max_texture_size) return 0;
    if (!ensure_built(g)) return 0; /* no place pass: the preset runs on the game's frame as before */
    if (!make_target(&g->out_tex, &g->out_fbo, &g->out_w, &g->out_h, w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE)) return 0;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    *tex = g->out_tex;
    return g->out_fbo;
}

/* ---- Pass C ----------------------------------------------------------------------------------- */

int ts_grid_resample(ts_grid* g, unsigned int source_tex, unsigned int recon_tex, const ts_grid_plan* plan,
                     unsigned int fbo) {
    const pg_resample_plan* p = &plan->plan;
    const int bw = plan->buffer_w, bh = plan->buffer_h;
    if (g == NULL) return 0;
    drain_errors();
    draw_state(g, fbo, bw, bh, g->prog_resample);
    bind_texture(0, source_tex, GL_LINEAR);
    glUniform1i(g->r_src, 0);
    glUniform2f(g->r_src_size, (float)bw, (float)bh);
    if (p->reconstruct && recon_tex) {
        bind_texture(1, recon_tex, GL_LINEAR);
        glUniform2f(g->r_recon_size, (float)p->recon_x.size, (float)p->recon_y.size);
    } else {
        /* No axis locked: the "reconstruction" is the buffer itself, at texel positions. */
        bind_texture(1, source_tex, GL_LINEAR);
        glUniform2f(g->r_recon_size, (float)bw, (float)bh);
    }
    glUniform1i(g->r_recon, 1);
    set_mat3(g->r_panel_to_display, &plan->panel_to_display);
    glUniform4f(g->r_dst, (float)p->dst.left, (float)p->dst.top, (float)p->dst.right, (float)p->dst.bottom);
    set_mat3(g->r_display_to_texel, &p->display_to_texel);
    glUniform4f(g->r_span, (float)p->x.span0, (float)p->y.span0, (float)p->x.span1, (float)p->y.span1);
    glUniform4f(g->r_grid, (float)p->x.period, (float)p->y.period, (float)p->x.origin, (float)p->y.origin);
    glUniform2f(g->r_sharp_k, (float)p->x.sharp_k, (float)p->y.sharp_k);
    glUniform2f(g->r_recon_offset, (float)p->x.recon_offset, (float)p->y.recon_offset);
    glUniform4f(g->r_recon_clamp, (float)p->x.recon_lo, (float)p->y.recon_lo, (float)p->x.recon_hi,
                (float)p->y.recon_hi);
    glUniform4f(g->r_src_clamp, (float)p->src_clamp.left, (float)p->src_clamp.top, (float)p->src_clamp.right,
                (float)p->src_clamp.bottom);
    draw_triangle();
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(0);
    return glGetError() == GL_NO_ERROR;
}

int ts_grid_place(ts_grid* g, unsigned int source_tex, unsigned int out_tex, const ts_grid_plan* plan,
                  unsigned int fbo) {
    const pg_resample_plan* p = &plan->plan;
    const pg_native_view* v = &plan->view;
    const int bw = plan->buffer_w, bh = plan->buffer_h;
    if (g == NULL || g->es2 || out_tex == 0 || g->prog_place == 0) return 0;
    drain_errors();
    draw_state(g, fbo, bw, bh, g->prog_place);
    bind_texture(0, source_tex, GL_LINEAR);
    glUniform1i(g->p_src, 0);
    bind_texture(1, out_tex, GL_LINEAR);
    glUniform1i(g->p_preset, 1);
    glUniform2f(g->p_src_size, (float)bw, (float)bh);
    glUniform2f(g->p_out_size, (float)v->out_w, (float)v->out_h);
    set_mat3(g->p_panel_to_display, &plan->panel_to_display);
    glUniform4f(g->p_dst, (float)p->dst.left, (float)p->dst.top, (float)p->dst.right, (float)p->dst.bottom);
    set_mat3(g->p_display_to_texel, &p->display_to_texel);
    set_mat3(g->p_texel_to_output, &v->texel_to_output);
    glUniform4f(g->p_area, (float)v->texel.left, (float)v->texel.top, (float)v->texel.right, (float)v->texel.bottom);
    glUniform4f(g->p_out_clamp, 0.5f, 0.5f, (float)v->out_w - 0.5f, (float)v->out_h - 0.5f);
    glUniform4f(g->p_src_clamp, (float)p->src_clamp.left, (float)p->src_clamp.top, (float)p->src_clamp.right,
                (float)p->src_clamp.bottom);
    draw_triangle();
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(0);
    return glGetError() == GL_NO_ERROR;
}
