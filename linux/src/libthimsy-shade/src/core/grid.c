/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * The pixel grid's policy and planning on Linux (shade_grid.h, slang-global-shaders.md 7.3.2). No GL:
 * this runs in the host tests. The detector and its planning are the shared nano/shade/PixelGrid.c.
 */
#include "thimsy/shade_grid.h"

#include <math.h>
#include <string.h>

ts_grid_mode ts_grid_mode_of(const ts_settings* s) {
    if (!s->enabled) return TS_GRID_OFF;
    if (gs_type_is_crop(s->type)) {
        if (s->crop_skipped) return TS_GRID_OFF;
        return s->crop_reconstruct ? TS_GRID_SHARPEN : TS_GRID_PLAIN;
    }
    /* The effective target (OA-74's order, SHADE-CHAIN): Apply To, then the bundle's own target. */
    if (gs_type_is_custom(s->type)) return ts_target_effective(s).target == GS_TARGET_COMPOSITION ? TS_GRID_OFF : TS_GRID_NATIVE;
    return TS_GRID_OFF;
}

int ts_grid_turned(int rotation) { return rotation == 90 || rotation == 270; }

static pg_affine to_pg(ts_affine a) {
    pg_affine r;
    r.sx = a.m[0];
    r.kx = a.m[1];
    r.tx = a.m[2];
    r.ky = a.m[3];
    r.sy = a.m[4];
    r.ty = a.m[5];
    return r;
}

static pg_crop shape_of(const ts_grid_plan* p, const ts_settings* s) {
    if (p->mode == TS_GRID_SHARPEN || p->mode == TS_GRID_PLAIN)
        return s->type == GS_TYPE_8X7_CROPPED ? PG_CROP_8X7 : PG_CROP_4X3;
    if (s->custom_crop == GS_SHAPE_4X3) return PG_CROP_4X3;
    if (s->custom_crop == GS_SHAPE_8X7) return PG_CROP_8X7;
    return PG_CROP_NONE;
}

int ts_grid_plan_make(ts_grid_mode mode, const ts_settings* s, int rotation, int buffer_w, int buffer_h,
                      const pg_axis_lock* x, const pg_axis_lock* y, ts_grid_plan* out) {
    return ts_grid_plan_make_ex(mode, s, rotation, buffer_w, buffer_h, 0, x, y, out);
}

int ts_grid_plan_make_ex(ts_grid_mode mode, const ts_settings* s, int rotation, int buffer_w, int buffer_h, int y_up,
                         const pg_axis_lock* x, const pg_axis_lock* y, ts_grid_plan* out) {
    pg_affine identity;
    pg_rect picture;
    float sx = 1.f, sy = 1.f;
    int r = ts_rotation_normalize(rotation);
    const int sharpen = mode != TS_GRID_PLAIN;
    memset(out, 0, sizeof(*out));
    if (mode == TS_GRID_OFF || buffer_w <= 0 || buffer_h <= 0) return 0;
    if (r < 0) r = 0;
    out->mode = mode;
    out->rotation = r;
    out->buffer_w = buffer_w;
    out->buffer_h = buffer_h;
    ts_logical_size(r, buffer_w, buffer_h, &out->logical_w, &out->logical_h);
    out->shape = shape_of(out, s);
    out->y_up = y_up != 0;
    out->layer_to_texel = to_pg(ts_logical_to_panel(r, out->logical_w, out->logical_h));
    if (out->y_up) {
        /* S2: GL's rows, row 0 at the bottom: panel row y is GL row buffer_h - y. */
        pg_affine flip;
        flip.sx = 1.0;
        flip.kx = 0.0;
        flip.tx = 0.0;
        flip.ky = 0.0;
        flip.sy = -1.0;
        flip.ty = (double)buffer_h;
        out->layer_to_texel = pg_affine_then(&out->layer_to_texel, &flip);
    }
    if (!pg_affine_invert(&out->layer_to_texel, &out->panel_to_display)) return 0;
    if (!pg_crop_scale(out->shape, (float)out->logical_w, (float)out->logical_h, &sx, &sy)) return 0;
    identity = pg_affine_identity();
    picture.left = 0;
    picture.top = 0;
    picture.right = out->logical_w;
    picture.bottom = out->logical_h;
    /* The display is the logical picture itself: the scanout buffer covers it one to one. Analyse and
     * sharpen are both on for Sharpen Pixels' plan and for the plan a custom preset's native view
     * comes from (planNative wants both). Sharpen Pixels off is Android's off: no locks, no texel
     * baseline, plain bilinear on both axes at gammaCropScale's size (OA-78). */
    if (!pg_plan_resample(&out->layer_to_texel, &identity, &picture, &picture, sx, sy, buffer_w, buffer_h, x, y,
                          sharpen, sharpen, &out->plan))
        return 0;
    if (mode == TS_GRID_NATIVE && !pg_plan_native(&out->plan, &out->layer_to_texel, &out->view)) return 0;
    return 1;
}

static float clean_f32(float v) { return isfinite(v) && v > 0.f ? v : 0.f; }

int ts_grid_unpack_f32(const float* rgba, size_t row_floats, int width, int height, pg_profile* horizontal,
                       pg_profile* vertical, int raw_lines) {
    int axis;
    if (rgba == NULL || width <= 0 || height <= 0 || width > PG_MAX_LEN || height > PG_MAX_LEN || raw_lines < 0 ||
        raw_lines > PG_EXACT_LINES || row_floats < 4 * (size_t)(width > height ? width : height))
        return 0;
    if (raw_lines > 0 && (horizontal->lines == NULL || vertical->lines == NULL)) return 0;
    for (axis = 0; axis < 2; axis++) {
        pg_profile* p = axis == 0 ? horizontal : vertical;
        const int len = axis == 0 ? width : height;
        const float* main_row = rgba + (size_t)(2 * axis) * row_floats;
        const float* low_row = rgba + (size_t)(2 * axis + 1) * row_floats;
        int j;
        if (!pg_profile_resize(p, len)) return 0;
        for (j = 0; j < len; j++) {
            p->e[j] = clean_f32(main_row[4 * j + 0]);
            p->f[j] = clean_f32(main_row[4 * j + 1]);
            p->range[j] = clean_f32(main_row[4 * j + 2]);
            p->max_r[j] = clean_f32(low_row[4 * j + 0]);
            p->max_g[j] = clean_f32(low_row[4 * j + 1]);
            p->max_b[j] = clean_f32(low_row[4 * j + 2]);
        }
        if (raw_lines > 0) {
            int l, c;
            for (l = 0; l < raw_lines; l++) {
                const float* line = rgba + (size_t)(4 + axis * raw_lines + l) * row_floats;
                for (c = 0; c < 3; c++)
                    for (j = 0; j < len; j++)
                        p->lines[((size_t)l * 3 + (size_t)c) * (size_t)len + (size_t)j] = clean_f32(line[4 * j + c]);
            }
            p->line_count = raw_lines;
        }
    }
    return 1;
}

void ts_grid_mat3(const pg_affine* a, float out[9]) {
    out[0] = (float)a->sx;
    out[1] = (float)a->ky;
    out[2] = 0.0f;
    out[3] = (float)a->kx;
    out[4] = (float)a->sy;
    out[5] = 0.0f;
    out[6] = (float)a->tx;
    out[7] = (float)a->ty;
    out[8] = 1.0f;
}
