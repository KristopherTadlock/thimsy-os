// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Android's detector types (ThimsyPixelGrid.h) and the shared C ones (nano/shade/PixelGrid.h), turned
// into each other and compared exactly: for pixel_grid_parity.cpp and the border grid's parity shim
// (border/ThimsyBorderGrid.h).

#pragma once

#include <cstddef>
#include <cstdio>
#include <string>

#include "PixelGrid.h"
#include "ThimsyPixelGrid.h"

namespace android::renderengine::skia::pixelgrid {
namespace parity {

inline void toC(const AxisProfile& a, pg_profile* p) {
    p->n = a.size();
    for (int j = 0; j < a.size(); j++) {
        p->e[j] = a.e[j];
        p->f[j] = a.f[j];
        p->max_r[j] = a.maxR[j];
        p->max_g[j] = a.maxG[j];
        p->max_b[j] = a.maxB[j];
        p->range[j] = a.range[j];
    }
    p->line_count = p->lines != nullptr ? a.lineCount() : 0;
    for (size_t i = 0; p->lines != nullptr && i < a.lines.size() && i < static_cast<size_t>(PG_LINES_LEN); i++)
        p->lines[i] = a.lines[i];
    p->asked = a.asked;
}

inline pg_grid_type toC(GridType t) {
    return t == GridType::Plateau ? PG_PLATEAU : t == GridType::Sharp ? PG_SHARP : PG_BILINEAR;
}

inline pg_grid toC(const Grid& g) {
    pg_grid c;
    c.s = g.s;
    c.origin = g.origin;
    c.n = g.n;
    c.type = toC(g.type);
    c.ramp = g.ramp;
    c.smooth = g.smooth ? 1 : 0;
    return c;
}

inline pg_axis_lock toC(const AxisLock& l) {
    pg_axis_lock c;
    pg_axis_lock_init(&c);
    c.locked = l.locked;
    c.bob = l.bob;
    c.grid = toC(l.grid);
    c.tap_lo = l.tapLo;
    c.tap_hi = l.tapHi;
    return c;
}

inline pg_affine toC(const Affine& a) {
    pg_affine c;
    c.sx = a.sx;
    c.kx = a.kx;
    c.tx = a.tx;
    c.ky = a.ky;
    c.sy = a.sy;
    c.ty = a.ty;
    return c;
}

inline pg_rect toC(const Rect& r) {
    pg_rect c;
    c.left = r.left;
    c.top = r.top;
    c.right = r.right;
    c.bottom = r.bottom;
    return c;
}

inline bool same(const Grid& a, const pg_grid& b) {
    return a.s == b.s && a.origin == b.origin && a.n == b.n && toC(a.type) == b.type && a.ramp == b.ramp &&
           a.smooth == (b.smooth != 0);
}

inline bool same(const AxisLock& a, const pg_axis_lock& b) {
    if (a.locked != (b.locked != 0) || a.bob != (b.bob != 0)) return false;
    return !a.locked || (same(a.grid, b.grid) && a.tapLo == b.tap_lo && a.tapHi == b.tap_hi);
}

inline bool same(const AxisFrame& a, const pg_axis_frame& b) {
    return static_cast<int>(a.evidence) == static_cast<int>(b.evidence) && a.duplicate == (b.duplicate != 0) &&
           a.span.start == b.span.start && a.span.end == b.span.end && a.mirrored == (b.mirrored != 0) &&
           same(a.grid, b.grid) && a.rho == b.rho && a.fitRms == b.fit_rms && a.offGrid == b.off_grid &&
           static_cast<int>(a.confidence) == static_cast<int>(b.confidence) && a.edgeFar == (b.edge_far != 0) &&
           a.fineCandidates == (b.fine_candidates != 0) && a.pairsDark == (b.pairs_dark != 0) &&
           a.pastFlat == (b.past_flat != 0);
}

inline bool same(const AxisProfile& a, const pg_profile& b) {
    if (a.size() != b.n) return false;
    for (int j = 0; j < b.n; j++) {
        if (a.e[j] != b.e[j] || a.f[j] != b.f[j] || a.maxR[j] != b.max_r[j] || a.maxG[j] != b.max_g[j] ||
            a.maxB[j] != b.max_b[j] || a.range[j] != b.range[j])
            return false;
    }
    if (a.lineCount() != b.line_count) return false;
    for (size_t i = 0; i < a.lines.size(); i++)
        if (b.lines == nullptr || a.lines[i] != b.lines[i]) return false;
    return true;
}

inline const char* typeName(pg_grid_type t) {
    return t == PG_PLATEAU ? "plateau" : t == PG_SHARP ? "sharp" : "bilinear";
}

inline std::string describe(const pg_axis_lock& l) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "locked=%d bob=%d s=%.17g o=%.17g n=%d %s ramp=%.17g%s", l.locked, l.bob,
                  l.grid.s, l.grid.origin, l.grid.n, typeName(l.grid.type), l.grid.ramp,
                  l.grid.smooth ? " smooth" : "");
    std::string s = buf;
    if (l.tap_hi > l.tap_lo) s += " taps " + std::to_string(l.tap_lo) + ".." + std::to_string(l.tap_hi);
    return s;
}

inline std::string describe(const AxisLock& l) {
    return describe(toC(l));
}

} // namespace parity
} // namespace android::renderengine::skia::pixelgrid
