/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The arithmetic of Nano's text glyph atlas (OWNER_DECISIONS_45 text-1..text-5): where a glyph is
// packed, which texels its UV rectangle covers, how big a glyph is rasterised, and how it is placed.
// No GL and no Android, so the host tests run it. The menu code (NanoMenuRender.cpp) only calls it.
//
// Why it exists. Glyphs are sampled with GL_LINEAR. A quad that sits on whole pixels at the glyph's
// own size reads exactly one texel per pixel and never looks outside the bitmap. Any other quad (a
// magnified glyph, a shadow copy offset by a fraction of a pixel) reads one texel beyond each edge
// of the bitmap. If that texel holds a neighbouring glyph or a glyph left from before an atlas
// recycle, it shows as a faint outline around the glyph cell. Every glyph therefore owns a ring of
// transparent texels around its bitmap, and its UVs cover only the bitmap inside the ring.
#pragma once

#include <stdint.h>

#include <cmath>

namespace android {
namespace nanoglyph {

// Transparent texels the glyph owns on every side of its bitmap. One is enough for GL_LINEAR with
// no mipmaps: a sample never lands more than half a texel past the bitmap's edge.
constexpr int kRing = 1;

// The largest size a regular (non-colour) glyph is rasterised at. Text above the old 64 px master
// was upscaled from the 64 px strike, which is soft and sampled off the texel grid; up to this size
// it is now rasterised at its own size and placed on whole pixels like smaller text. The colour
// emoji strike stays at the master size (it is a fixed bitmap strike).
constexpr int kMonoRasterMax = 128;

// The smallest raster size (a floor against unreadable and degenerate glyphs).
constexpr int kRasterMin = 6;

// The raster size for a text size (device px em): the nearest whole size, within [kRasterMin, cap].
inline int rasterPx(float displayEm, int cap) {
    int px = (int)std::lround(displayEm);
    if (px < kRasterMin) px = kRasterMin;
    if (px > cap) px = cap;
    return px;
}

// How much a regular glyph is magnified when drawn: 1 (drawn 1:1, snapped to whole pixels) up to
// the cap, and only text bigger than the cap is scaled up from the cap's raster.
inline float monoResidual(float displayEm, int cap) {
    return displayEm > (float)cap ? displayEm / (float)cap : 1.0f;
}

// How much a colour (emoji) glyph is magnified: the strike is normalised to the master size.
inline float colorResidual(float displayEm, int master) {
    return displayEm / (float)master;
}

// Width scale measureText applies to the colour glyphs of a string: as before, only text larger
// than the master scales them (kept so layout of existing emoji text does not move).
inline float colorMeasureResidual(float displayEm, int master) {
    return displayEm > (float)master ? displayEm / (float)master : 1.0f;
}

// Where the next glyph goes. The cursor is the top-left of the next free block; ROW_H is the tallest
// block in the current row. A block is the bitmap plus the ring on every side.
struct Slot {
    bool fits = false;     // false: the atlas is full, the caller recycles it
    int blockX = 0, blockY = 0;   // top-left of the block (the ring's corner)
    int bitmapX = 0, bitmapY = 0; // top-left of the bitmap inside it (where the glyph's texels go)
    int blockW = 0, blockH = 0;   // bitmap size plus two rings
    int nextX = 0, nextY = 0, rowH = 0;   // the cursor and row height once this glyph is packed
};

inline Slot pack(int curX, int curY, int rowH, int bw, int bh, int atlasW, int atlasH) {
    Slot s;
    s.blockW = bw + 2 * kRing;
    s.blockH = bh + 2 * kRing;
    if (curX + s.blockW > atlasW) {   // no room on this row: start the next one
        curX = 0;
        curY += rowH;
        rowH = 0;
    }
    if (curY + s.blockH > atlasH || s.blockW > atlasW) return s;
    s.fits = true;
    s.blockX = curX;
    s.blockY = curY;
    s.bitmapX = curX + kRing;
    s.bitmapY = curY + kRing;
    // Blocks touch: each block's own ring is the gap, so a glyph's ring is never another glyph's pixels.
    s.nextX = curX + s.blockW;
    s.nextY = curY;
    s.rowH = rowH > s.blockH ? rowH : s.blockH;
    return s;
}

// The atlas starts at a quarter of its full height and is doubled when it is full (CU-MENU-MEMORY-4): one
// screen's letters need far less than the whole. The full height is always a power of two.
inline int startH(int maxH) { return maxH / 4; }
inline int grownH(int atlasH, int maxH) { return atlasH * 2 < maxH ? atlasH * 2 : maxH; }

// Whether it may be made taller now. The GPU may have had no memory for it the last time (a full device, behind a
// game): asked again kGrowAgainMs after that, not at every letter, and not given up for the life of the process.
constexpr int64_t kGrowAgainMs = 2000;
inline bool mayGrow(int atlasH, int maxH, int64_t nowMs, int64_t notBeforeMs) {
    return atlasH < maxH && nowMs >= notBeforeMs;
}

// Less than an eighth of it is left below the current row.
inline bool nearlyFull(int curY, int rowH, int atlasH) { return curY + rowH > atlasH - atlasH / 8; }

// A v coordinate in an atlas made taller, its letters left where they are. Exact: the ratio is a power of two.
inline float grownV(float v, int fromH, int toH) { return v * ((float)fromH / (float)toH); }

// The UV rectangle of the bitmap (not the ring): its texel edges over the atlas size.
struct Uv { float u0, v0, u1, v1; };

inline Uv uv(const Slot& s, int bw, int bh, int atlasW, int atlasH) {
    Uv r;
    r.u0 = (float)s.bitmapX / (float)atlasW;
    r.v0 = (float)s.bitmapY / (float)atlasH;
    r.u1 = (float)(s.bitmapX + bw) / (float)atlasW;
    r.v1 = (float)(s.bitmapY + bh) / (float)atlasH;
    return r;
}

// A whole-pixel position (the nearest pixel edge).
inline float snapPx(float v) { return std::floor(v + 0.5f); }

// A shadow / outline offset in whole pixels (at least one): a copy offset by a fraction of a pixel
// is sampled between texels, blurring the shadow and reading past the bitmap's edge.
inline float wholeOffset(float off) {
    float f = snapPx(off);
    return f < 1.0f ? 1.0f : f;
}

}  // namespace nanoglyph
}  // namespace android
