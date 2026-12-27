// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// How wide the Canyon music visualizer's ground is and how it moves (NanoMenuMusicCanyon.cpp).
//
// The ground's heights and its texture are read from one tiled picture, at the same place, so they always
// move together. A landscape has its own speed, scroll and scale, and one landscape is nearly always fading
// into the next. So the movement is added up frame by frame, each with that frame's factors. Placing the
// ground by the whole distance flown times the current factors would move all of that distance at every change.
// No GL and no Android code: host tested.
#pragma once

#include <math.h>

namespace canyonground {

// The narrowest ground, as a share of the full width. Also the least texture scale, which is divided by.
constexpr float kLeast = 0.1f;

// World units one tile of the picture covers at scale 1 (the shader's 8.0).
constexpr float kTile = 8.0f;

// The heights add a second, coarser reading of the picture at this scale.
constexpr float kOctave = 0.37f;

// The movement starts again after this many tiles: a whole number at both readings (100 and 37), so
// neither the heights nor the texture show it.
constexpr double kWrap = 100.0;

// The ground's width, `t` of the way from one landscape's in the table to the next one's. A negative width is
// as wide as its positive twin: height and texture follow from the place across the ground alone, so both
// draw the same ground. The signs go before the blend, or a fade between the two would close the ground.
inline float width(float from, float to, float t) {
    const float a = fabsf(from), b = fabsf(to), w = a + (b - a) * t;
    return w > kLeast ? w : kLeast;
}

inline float scale(float s) { return s > kLeast ? s : kLeast; }

// Tiles per world unit along the flight.
inline float tilesPerUnit(float texScale) { return 1.0f / (texScale * kTile); }

// Where the picture lies under the camera, in tiles from 0 to kWrap.
struct Travel {
    double tiles = 0.0;

    // The camera flew `distance`; the ground scrolls `slide` times as far on top of it.
    void fly(double distance, float slide, float texScale) {
        tiles += distance * (1.0 + (double)slide) * (double)tilesPerUnit(texScale);
        tiles -= kWrap * floor(tiles / kWrap);
    }
};

}  // namespace canyonground
