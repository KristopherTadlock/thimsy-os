/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 */
#include "core/turn.h"

#include <stdio.h>
#include <string.h>

int tp_turn_degrees(const char* turn_copy_env, int panel_rotation) {
    if (turn_copy_env == NULL || (strcmp(turn_copy_env, "1") != 0 && strcmp(turn_copy_env, "auto") != 0)) return 0;
    switch (panel_rotation) {
        case 90:
        case 180:
        case 270: return panel_rotation;
        default: return 0;
    }
}

int tp_turn_swaps(int degrees) { return degrees == 90 || degrees == 270; }

/* shade_core.h's ts_logical_to_panel, on boxes: the picture's top edge is the panel's right edge at
 * 90, its left edge at 270. */
tp_turn_box tp_turn_box_map(int degrees, int64_t picture_w, int64_t picture_h, tp_turn_box in) {
    tp_turn_box o;
    switch (degrees) {
        case 90:
            o.x = picture_h - (in.y + in.h);
            o.y = in.x;
            o.w = in.h;
            o.h = in.w;
            break;
        case 180:
            o.x = picture_w - (in.x + in.w);
            o.y = picture_h - (in.y + in.h);
            o.w = in.w;
            o.h = in.h;
            break;
        case 270:
            o.x = in.y;
            o.y = picture_w - (in.x + in.w);
            o.w = in.h;
            o.h = in.w;
            break;
        default: o = in; break;
    }
    return o;
}

void tp_turn_rect(int degrees, uint32_t fb_w, uint32_t fb_h, uint32_t game_mode_w, uint32_t game_mode_h,
                  const uint64_t in[8], uint64_t out[8]) {
    tp_turn_box src, dst;
    src.x = (int64_t)in[0];
    src.y = (int64_t)in[1];
    src.w = (int64_t)in[2];
    src.h = (int64_t)in[3];
    dst.x = (int64_t)in[4];
    dst.y = (int64_t)in[5];
    dst.w = (int64_t)in[6];
    dst.h = (int64_t)in[7];
    /* SRC in 16.16 against the framebuffer in 16.16; CRTC in pixels against the game's mode. */
    src = tp_turn_box_map(degrees, (int64_t)fb_w << 16, (int64_t)fb_h << 16, src);
    dst = tp_turn_box_map(degrees, (int64_t)game_mode_w, (int64_t)game_mode_h, dst);
    out[0] = (uint64_t)src.x;
    out[1] = (uint64_t)src.y;
    out[2] = (uint64_t)src.w;
    out[3] = (uint64_t)src.h;
    out[4] = (uint64_t)dst.x;
    out[5] = (uint64_t)dst.y;
    out[6] = (uint64_t)dst.w;
    out[7] = (uint64_t)dst.h;
}

/* The inverse of the box map, for one point, divided by the picture's size: u = a*X + b*Y + c,
 * v = d*X + e*Y + f for a turned-buffer pixel (X, Y). */
void tp_turn_uv(int degrees, uint32_t out_w, uint32_t out_h, float m[9]) {
    const float W = out_w ? (float)out_w : 1.0f;
    const float H = out_h ? (float)out_h : 1.0f;
    float a = 1.0f / W, b = 0.0f, c = 0.0f, d = 0.0f, e = 1.0f / H, f = 0.0f;
    switch (degrees) {
        case 90: /* X = pic_h - y, Y = x: x = Y, y = W - X; the picture is H wide and W tall */
            a = 0.0f;
            b = 1.0f / H;
            c = 0.0f;
            d = -1.0f / W;
            e = 0.0f;
            f = 1.0f;
            break;
        case 180:
            a = -1.0f / W;
            c = 1.0f;
            e = -1.0f / H;
            f = 1.0f;
            break;
        case 270: /* X = y, Y = pic_w - x: x = H - Y, y = X */
            a = 0.0f;
            b = -1.0f / H;
            c = 1.0f;
            d = 1.0f / W;
            e = 0.0f;
            f = 0.0f;
            break;
        default: break;
    }
    m[0] = a;
    m[1] = d;
    m[2] = 0.0f;
    m[3] = b;
    m[4] = e;
    m[5] = 0.0f;
    m[6] = c;
    m[7] = f;
    m[8] = 1.0f;
}

int tp_turn_shot_box(int degrees, uint32_t mode_w, uint32_t mode_h, const uint64_t rect[8], tp_turn_box* out) {
    tp_turn_box b;
    int64_t x0 = (int64_t)rect[4], y0 = (int64_t)rect[5];
    int64_t x1 = x0 + (int64_t)rect[6], y1 = y0 + (int64_t)rect[7];
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)mode_w) x1 = (int64_t)mode_w;
    if (y1 > (int64_t)mode_h) y1 = (int64_t)mode_h;
    if (x1 <= x0 || y1 <= y0) return 0;
    b.x = x0;
    b.y = y0;
    b.w = x1 - x0;
    b.h = y1 - y0;
    *out = tp_turn_box_map(degrees, (int64_t)mode_w, (int64_t)mode_h, b);
    return 1;
}

/* tp_turn_uv's map from the shot to the mode (as a fraction of it), then the plane's scale from
 * the mode's pixels to the source's: a panel pixel px inside CRTC shows the source at
 * SRC_X + (px - CRTC_X) * SRC_W / CRTC_W. */
void tp_turn_shot_uv(int degrees, uint32_t mode_w, uint32_t mode_h, uint32_t src_w, uint32_t src_h,
                     const uint64_t rect[8], float m[9]) {
    const uint32_t out_w = tp_turn_swaps(degrees) ? mode_h : mode_w;
    const uint32_t out_h = tp_turn_swaps(degrees) ? mode_w : mode_h;
    const double sx = (double)(int64_t)rect[0] / 65536.0, sy = (double)(int64_t)rect[1] / 65536.0;
    const double sw = (double)rect[2] / 65536.0, sh = (double)rect[3] / 65536.0;
    const double dx = (double)(int64_t)rect[4], dy = (double)(int64_t)rect[5];
    const double dw = (double)rect[6], dh = (double)rect[7];
    double ku, ou, kv, ov;
    float r[9];
    tp_turn_uv(degrees, out_w, out_h, r);
    if (src_w == 0 || src_h == 0 || dw <= 0.0 || dh <= 0.0) {
        memcpy(m, r, sizeof(r));
        return;
    }
    /* u_src = ku * u_mode + ou, v_src = kv * v_mode + ov, each as a fraction of the source. */
    ku = (double)mode_w * sw / (dw * (double)src_w);
    ou = (sx - dx * sw / dw) / (double)src_w;
    kv = (double)mode_h * sh / (dh * (double)src_h);
    ov = (sy - dy * sh / dh) / (double)src_h;
    m[0] = (float)(ku * r[0]);
    m[3] = (float)(ku * r[3]);
    m[6] = (float)(ku * r[6] + ou);
    m[1] = (float)(kv * r[1]);
    m[4] = (float)(kv * r[4]);
    m[7] = (float)(kv * r[7] + ov);
    m[2] = 0.0f;
    m[5] = 0.0f;
    m[8] = 1.0f;
}

int tp_turn_mode_name(const char* in, char* out, unsigned cap) {
    unsigned w = 0, h = 0;
    int used = 0;
    char tail[4] = "";
    if (cap == 0) return 0;
    if (in != NULL && (sscanf(in, "%5ux%5u%n", &w, &h, &used) == 2) && in[used] == '\0') {
        snprintf(out, cap, "%ux%u", h, w);
        return 1;
    }
    if (in != NULL && sscanf(in, "%5ux%5u%n", &w, &h, &used) == 2 && strcmp(in + used, "i") == 0) {
        tail[0] = 'i';
        snprintf(out, cap, "%ux%u%s", h, w, tail);
        return 1;
    }
    snprintf(out, cap, "%s", in ? in : "");
    return 0;
}

int tp_turn_clockwise(int session_degrees) {
    switch (session_degrees) {
        case 90: return 270;
        case 180: return 180;
        case 270: return 90;
        default: return 0;
    }
}

tp_turn_box tp_turn_fit(int degrees, uint32_t src_w, uint32_t src_h, uint32_t out_w, uint32_t out_h) {
    tp_turn_box box = {0, 0, (int64_t)out_w, (int64_t)out_h};
    const uint32_t tw = tp_turn_swaps(degrees) ? src_h : src_w;
    const uint32_t th = tp_turn_swaps(degrees) ? src_w : src_h;
    double scale;
    if (tw == 0 || th == 0 || out_w == 0 || out_h == 0) return box;
    scale = (double)out_w / (double)tw;
    if ((double)out_h / (double)th < scale) scale = (double)out_h / (double)th;
    box.w = (int64_t)((double)tw * scale + 0.5);
    box.h = (int64_t)((double)th * scale + 0.5);
    if (box.w < 1) box.w = 1;
    if (box.h < 1) box.h = 1;
    if (box.w > (int64_t)out_w) box.w = (int64_t)out_w;
    if (box.h > (int64_t)out_h) box.h = (int64_t)out_h;
    box.x = ((int64_t)out_w - box.w) / 2;
    box.y = ((int64_t)out_h - box.h) / 2;
    return box;
}

void tp_turn_uv_fit(int degrees, uint32_t src_w, uint32_t src_h, uint32_t out_w, uint32_t out_h,
                    float m[9]) {
    const uint32_t tw = tp_turn_swaps(degrees) ? src_h : src_w;
    const uint32_t th = tp_turn_swaps(degrees) ? src_w : src_h;
    const tp_turn_box box = tp_turn_fit(degrees, src_w, src_h, out_w, out_h);
    float base[9];
    const float sx = box.w ? (float)tw / (float)box.w : 1.0f;
    const float sy = box.h ? (float)th / (float)box.h : 1.0f;
    tp_turn_uv(degrees, tw, th, base);
    /* uv = base * ((X-box.x)*sx, (Y-box.y)*sy): scale base's columns, shift its offset. */
    m[0] = base[0] * sx;
    m[1] = base[1] * sx;
    m[2] = 0.0f;
    m[3] = base[3] * sy;
    m[4] = base[4] * sy;
    m[5] = 0.0f;
    m[6] = base[6] - base[0] * (float)box.x * sx - base[3] * (float)box.y * sy;
    m[7] = base[7] - base[1] * (float)box.x * sx - base[4] * (float)box.y * sy;
    m[8] = 1.0f;
}
