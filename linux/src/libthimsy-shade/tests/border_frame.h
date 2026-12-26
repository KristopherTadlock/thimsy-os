/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * An emulator's frame drawn as Thimsy's border shader draws it (ThimsyGridBorder.h's format 5), for the C
 * tests of the pixel grid from the ring: the shader's sharp bilinear picture, and the viewport's outermost
 * pixel on each side coded by tgb_encode_digit. Android's ThimsyBorderGrid_test.cpp draws the same way.
 * Used by core_test.c and grid_gl_test.c here and by libthimsy-plane's shell_test.c.
 */
#ifndef THIMSY_TESTS_BORDER_FRAME_H
#define THIMSY_TESTS_BORDER_FRAME_H

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ThimsyGridBorder.h"

/* A viewport of w x h screen pixels showing a frame of fw x fh, turned clockwise by quarter turns after
 * the shader, its upper left corner at x, y of the buffer. All of it is on the buffer. */
typedef struct {
    int fw, fh;
    int x, y, w, h;
    int rotation; /* quarter turns */
    int no_ring;
} bf_place;

static inline int bf_width(const bf_place* p) { return (p->rotation & 1) ? p->h : p->w; }
static inline int bf_height(const bf_place* p) { return (p->rotation & 1) ? p->w : p->h; }

static inline unsigned bf_next(unsigned* seed) {
    *seed = *seed * 1103515245u + 12345u;
    return (*seed >> 16) & 0x7fffu;
}

/* Pixel art, RGB: rectangles and single pixels of a 16-colour palette whose channels are 8 and up, so
 * no pixel of it, and no blend of two, is as dark as the ring. free() it. */
static inline unsigned char* bf_art(int w, int h, unsigned seed) {
    unsigned char* f = (unsigned char*)malloc((size_t)w * h * 3);
    unsigned char palette[16][3];
    int i, c, x, y;
    if (f == NULL) return NULL;
    for (i = 0; i < 16; i++)
        for (c = 0; c < 3; c++) palette[i][c] = (unsigned char)(8 + bf_next(&seed) % 248);
    for (i = 0; i < w * h; i++) memcpy(f + i * 3, palette[0], 3);
    for (i = 0; i < w * h / 20; i++) {
        const int x0 = (int)(bf_next(&seed) % (unsigned)w), y0 = (int)(bf_next(&seed) % (unsigned)h);
        const int x1 = x0 + 1 + (int)(bf_next(&seed) % 12), y1 = y0 + 1 + (int)(bf_next(&seed) % 12);
        c = (int)(bf_next(&seed) % 16);
        for (y = y0; y < y1 && y < h; y++)
            for (x = x0; x < x1 && x < w; x++) memcpy(f + ((size_t)y * w + x) * 3, palette[c], 3);
    }
    for (i = 0; i < w * h / 8; i++) {
        x = (int)(bf_next(&seed) % (unsigned)w);
        y = (int)(bf_next(&seed) % (unsigned)h);
        memcpy(f + ((size_t)y * w + x) * 3, palette[bf_next(&seed) % 16], 3);
    }
    return f;
}

/* A buffer position to the shader's own coordinates, in viewport pixels. */
static inline void bf_to_view(const bf_place* p, double x, double y, double* u, double* v) {
    const double a = x - p->x, b = y - p->y;
    switch (p->rotation & 3) {
        case 0: *u = a; *v = b; break;
        case 1: *u = b; *v = bf_width(p) - a; break;
        case 2: *u = bf_width(p) - a; *v = bf_height(p) - b; break;
        default: *u = bf_height(p) - b; *v = a; break;
    }
}

/* The frame's pixel under a buffer position, kept on the frame. */
static inline const unsigned char* bf_pixel(const bf_place* p, const unsigned char* frame, double x, double y) {
    double u, v;
    int i, j;
    bf_to_view(p, x, y, &u, &v);
    i = (int)floor(u * p->fw / p->w);
    j = (int)floor(v * p->fh / p->h);
    i = i < 0 ? 0 : i >= p->fw ? p->fw - 1 : i;
    j = j < 0 ? 0 : j >= p->fh ? p->fh - 1 : j;
    return frame + ((size_t)j * p->fw + i) * 3;
}

/* The shader's sharp bilinear at output pixel i of a frame of f pixels in v: taps a and b, t of b. */
static inline void bf_tap(int i, int f, int v, int* a, int* b, double* t) {
    double scale = floor((double)v / f), texel, r, d, q;
    int k;
    if (scale < 1.0) scale = 1.0;
    texel = (i + 0.5) / v * f;
    r = 0.5 - 0.5 / scale;
    d = texel - floor(texel) - 0.5;
    q = floor(texel) + (d - (d < -r ? -r : d > r ? r : d)) * scale;
    k = (int)floor(q);
    *t = q - k;
    *a = k < 0 ? 0 : k >= f ? f - 1 : k;
    *b = k + 1 < 0 ? 0 : k + 1 >= f ? f - 1 : k + 1;
}

/* Draws the frame with its ring into out (RGBA, ow x oh, black around it). y_up stores the buffer's rows
 * from the bottom, as an OpenGL window's framebuffer has them. */
static inline void bf_draw(unsigned char* out, int ow, int oh, const unsigned char* frame, const bf_place* p, int y_up) {
    int x, y, c;
    for (y = 0; y < oh; y++) {
        unsigned char* row = out + (size_t)(y_up ? oh - 1 - y : y) * ow * 4;
        for (x = 0; x < ow; x++) {
            unsigned char* o = row + x * 4;
            double su, sv, tx, ty;
            int u, v, ax, bx, ay, by;
            o[0] = o[1] = o[2] = 0;
            o[3] = 255;
            if (x < p->x || y < p->y || x >= p->x + bf_width(p) || y >= p->y + bf_height(p)) continue;
            bf_to_view(p, x + 0.5, y + 0.5, &su, &sv);
            u = (int)floor(su);
            v = (int)floor(sv);
            if (!p->no_ring && (u == 0 || v == 0 || u == p->w - 1 || v == p->h - 1)) {
                const int row_edge = v == 0 || v == p->h - 1;
                const int d = row_edge ? tgb_encode_digit(p->fw, p->fh, p->w, p->h, v == 0 ? 0 : 1, u, p->w, 0)
                                       : tgb_encode_digit(p->fw, p->fh, p->w, p->h, u == 0 ? 2 : 3, v - 1, p->h - 2, 0);
                o[0] = (unsigned char)(1 + d);
                o[2] = 1;
                continue;
            }
            bf_tap(u, p->fw, p->w, &ax, &bx, &tx);
            bf_tap(v, p->fh, p->h, &ay, &by, &ty);
            for (c = 0; c < 3; c++) {
                const double up = frame[((size_t)ay * p->fw + ax) * 3 + c] * (1 - tx) + frame[((size_t)ay * p->fw + bx) * 3 + c] * tx;
                const double lo = frame[((size_t)by * p->fw + ax) * 3 + c] * (1 - tx) + frame[((size_t)by * p->fw + bx) * 3 + c] * tx;
                o[c] = (unsigned char)(up * (1 - ty) + lo * ty + 0.5);
            }
        }
    }
}

/* The lines of plan from an RGBA picture, a slot a row of len = max(w, h) pixels: the line pass on the
 * CPU. out holds len * 4 * TGB_MAX_LINES bytes. Returns the lines copied. */
static inline int bf_lines(unsigned char* out, const unsigned char* picture, int w, int h, const tgb_plan* plan) {
    const int len = w > h ? w : h;
    int r, k, i, slot = 0;
    for (r = 0; r < plan->run_count; r++)
        for (k = 0; k < plan->run[r].count; k++, slot++) {
            const int q = plan->run[r].first + k * plan->run[r].step;
            for (i = 0; i < len; i++) {
                int x = plan->run[r].columns ? q : i, y = plan->run[r].columns ? i : q;
                x = x < 0 ? 0 : x >= w ? w - 1 : x;
                y = y < 0 ? 0 : y >= h ? h - 1 : y;
                memcpy(out + ((size_t)slot * len + i) * 4, picture + ((size_t)y * w + x) * 4, 4);
            }
        }
    return slot;
}

#endif /* THIMSY_TESTS_BORDER_FRAME_H */
