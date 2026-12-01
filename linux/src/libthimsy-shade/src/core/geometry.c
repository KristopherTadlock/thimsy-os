/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The geometry between the picture and the panel, and Android's crop projection (shade_core.h,
 * global-shaders.md 4).
 */
#include "thimsy/shade_core.h"

#include <math.h>

/* ---- Rotation --------------------------------------------------------------------------------- */

int ts_rotation_normalize(int degrees) {
    int d;
    if (degrees % 90 != 0) return -1;
    d = degrees % 360;
    if (d < 0) d += 360;
    return d;
}

int ts_shader_rotation(int panel_degrees, int plane_degrees) {
    const int p = ts_rotation_normalize(panel_degrees);
    const int q = ts_rotation_normalize(plane_degrees);
    if (p < 0 || q < 0) return -1;
    return ts_rotation_normalize(p - q);
}

void ts_logical_size(int rotation, int panel_w, int panel_h, int* logical_w, int* logical_h) {
    if (rotation == 90 || rotation == 270) {
        *logical_w = panel_h;
        *logical_h = panel_w;
    } else {
        *logical_w = panel_w;
        *logical_h = panel_h;
    }
}

/* ---- Affines ---------------------------------------------------------------------------------- */

static ts_affine make(float a, float b, float c, float d, float e, float f) {
    ts_affine r;
    r.m[0] = a;
    r.m[1] = b;
    r.m[2] = c;
    r.m[3] = d;
    r.m[4] = e;
    r.m[5] = f;
    return r;
}

ts_affine ts_affine_identity(void) { return make(1, 0, 0, 0, 1, 0); }

ts_affine ts_affine_scale(float sx, float sy) { return make(sx, 0, 0, 0, sy, 0); }

ts_affine ts_affine_mul(ts_affine a, ts_affine b) {
    return make(a.m[0] * b.m[0] + a.m[1] * b.m[3], a.m[0] * b.m[1] + a.m[1] * b.m[4],
                a.m[0] * b.m[2] + a.m[1] * b.m[5] + a.m[2], a.m[3] * b.m[0] + a.m[4] * b.m[3],
                a.m[3] * b.m[1] + a.m[4] * b.m[4], a.m[3] * b.m[2] + a.m[4] * b.m[5] + a.m[5]);
}

int ts_affine_invert(ts_affine a, ts_affine* out) {
    const float det = a.m[0] * a.m[4] - a.m[1] * a.m[3];
    float inv;
    if (det == 0.0f || det != det) return 0;
    inv = 1.0f / det;
    *out = make(a.m[4] * inv, -a.m[1] * inv, (a.m[1] * a.m[5] - a.m[4] * a.m[2]) * inv, -a.m[3] * inv,
                a.m[0] * inv, (a.m[3] * a.m[2] - a.m[0] * a.m[5]) * inv);
    return 1;
}

ts_vec2 ts_affine_apply(ts_affine a, float x, float y) {
    ts_vec2 v;
    v.x = a.m[0] * x + a.m[1] * y + a.m[2];
    v.y = a.m[3] * x + a.m[4] * y + a.m[5];
    return v;
}

void ts_affine_to_mat3(ts_affine a, float out[9]) {
    /* Column-major: column 0 is (m0, m3, 0), column 1 (m1, m4, 0), column 2 (m2, m5, 1). */
    out[0] = a.m[0];
    out[1] = a.m[3];
    out[2] = 0.0f;
    out[3] = a.m[1];
    out[4] = a.m[4];
    out[5] = 0.0f;
    out[6] = a.m[2];
    out[7] = a.m[5];
    out[8] = 1.0f;
}

/* ---- Logical space ---------------------------------------------------------------------------- */

ts_affine ts_logical_to_panel(int rotation, int logical_w, int logical_h) {
    const float w = (float)logical_w;
    const float h = (float)logical_h;
    switch (rotation) {
        case 90: /* turned clockwise: the picture's top edge is the panel's right edge */
            return make(0, -1, h, 1, 0, 0);
        case 180:
            return make(-1, 0, w, 0, -1, h);
        case 270: /* the picture's top edge is the panel's left edge */
            return make(0, 1, 0, -1, 0, w);
        default:
            return ts_affine_identity();
    }
}

ts_affine ts_logical_to_source_uv(int rotation, int panel_w, int panel_h) {
    int lw, lh;
    ts_logical_size(rotation, panel_w, panel_h, &lw, &lh);
    if (panel_w <= 0 || panel_h <= 0) return ts_affine_identity();
    return ts_affine_mul(ts_affine_scale(1.0f / (float)panel_w, 1.0f / (float)panel_h),
                         ts_logical_to_panel(rotation, lw, lh));
}

ts_affine ts_target_to_logical_intermediate(int target_w, int target_h, int logical_w, int logical_h) {
    if (target_w <= 0 || target_h <= 0) return ts_affine_identity();
    return ts_affine_scale((float)logical_w / (float)target_w, (float)logical_h / (float)target_h);
}

ts_affine ts_target_to_logical_final(int rotation, int panel_w, int panel_h, int y_up) {
    int lw, lh;
    ts_affine panel_to_logical;
    ts_logical_size(rotation, panel_w, panel_h, &lw, &lh);
    if (!ts_affine_invert(ts_logical_to_panel(rotation, lw, lh), &panel_to_logical))
        panel_to_logical = ts_affine_identity();
    if (y_up) /* framebuffer 0 of a window surface: row 0 of the scanout is its top, gl y = panel_h */
        return ts_affine_mul(panel_to_logical, make(1, 0, 0, 0, -1, (float)panel_h));
    return panel_to_logical;
}

/* ---- The crop projection ---------------------------------------------------------------------- */

int ts_crop_projection(ts_crop crop, ts_crop_size size, float picture_w, float picture_h, float display_w,
                       float display_h, ts_projection* out) {
    const int k8x7 = crop == TS_CROP_8X7;
    const float aspect = 4.0f / 3.0f;
    float ratio;
    ts_projection p;
    if (!(picture_w > 0.0f) || !(picture_h > 0.0f) || !(display_w > 0.0f) || !(display_h > 0.0f)) return 0;
    ratio = picture_w / picture_h;
    p.game_x = 0.0f;
    p.game_y = 0.0f;
    p.game_w = picture_w;
    p.game_h = picture_h;
    if (size == TS_CROP_SIZE_OUTPUT) {
        if (k8x7) {
            p.height = display_w < display_h ? display_w : display_h;
            p.width = p.height * 10.0f / 9.0f;
        } else {
            float w = display_w, h = display_h;
            if (display_w > display_h * aspect) w = display_h * aspect;
            else h = display_w / aspect;
            p.width = w * 10.0f / 9.0f;
            p.height = h * 10.0f / 9.0f;
        }
    } else {
        const int hd = display_h >= 1080.0f;
        if (k8x7) {
            p.width = hd ? 1200.0f : 800.0f;
            p.height = hd ? 1080.0f : 720.0f;
        } else {
            p.width = hd ? 1600.0f : 800.0f;
            p.height = hd ? 1200.0f : 600.0f;
        }
    }
    if (fabsf(ratio / aspect - 1.0f) <= 0.05f || (k8x7 && fabsf(ratio / (8.0f / 7.0f) - 1.0f) <= 0.05f)) {
        *out = p;
        return 1;
    }
    if (picture_w > picture_h * aspect) {
        p.game_w = picture_h * aspect;
        p.game_x = (picture_w - p.game_w) / 2.0f;
    } else {
        p.game_h = picture_w / aspect;
        p.game_y = (picture_h - p.game_h) / 2.0f;
    }
    *out = p;
    return 1;
}

static float minf(float a, float b) { return a < b ? a : b; }
static float maxf(float a, float b) { return a > b ? a : b; }

int ts_crop_uniforms_make(ts_crop crop, ts_crop_size size, float picture_w, float picture_h, float display_w,
                          float display_h, ts_crop_uniforms* out) {
    ts_projection p;
    float proj_x, proj_y, sx, sy, tw, th, tpx, tpy;
    if (!ts_crop_projection(crop, size, picture_w, picture_h, display_w, display_h, &p)) return 0;

    /* The game area fills the projection, one display pixel per projected pixel, centred on the
     * display and cropped to it (ThimsySurfaceScaler::make). */
    proj_x = (display_w - p.width) / 2.0f;
    proj_y = (display_h - p.height) / 2.0f;
    out->dst[0] = maxf(proj_x, 0.0f);
    out->dst[1] = maxf(proj_y, 0.0f);
    out->dst[2] = minf(proj_x + p.width, display_w);
    out->dst[3] = minf(proj_y + p.height, display_h);
    if (!(out->dst[0] < out->dst[2]) || !(out->dst[1] < out->dst[3])) return 0;

    /* display -> projection -> game area; the picture's texels are its own pixels here. */
    sx = p.game_w / p.width;
    sy = p.game_h / p.height;
    out->display_to_texel = make(sx, 0.0f, p.game_x - proj_x * sx, 0.0f, sy, p.game_y - proj_y * sy);

    tw = p.game_w;
    th = p.game_h;
    out->tex_clamp[0] = p.game_x + minf(0.5f, tw / 2.0f);
    out->tex_clamp[1] = p.game_y + minf(0.5f, th / 2.0f);
    out->tex_clamp[2] = p.game_x + tw - minf(0.5f, tw / 2.0f);
    out->tex_clamp[3] = p.game_y + th - minf(0.5f, th / 2.0f);

    tpx = hypotf(out->display_to_texel.m[0], out->display_to_texel.m[1]);
    tpy = hypotf(out->display_to_texel.m[3], out->display_to_texel.m[4]);
    out->scale[0] = tpx > 0.0f ? maxf(1.0f, 1.0f / tpx) : 1.0f;
    out->scale[1] = tpy > 0.0f ? maxf(1.0f, 1.0f / tpy) : 1.0f;
    return 1;
}
