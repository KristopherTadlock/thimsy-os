// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// The text on the ES-DE menu's selected row, whose bar has the accent (NanoMenu::minimaAccent: any colour the
// player picks). Header only and plain C++, for the unit tests.
#pragma once

#include <algorithm>
#include <cmath>

namespace android {
namespace esdeink {

inline float luma(const float* rgb) { return 0.299f * rgb[0] + 0.587f * rgb[1] + 0.114f * rgb[2]; }

struct Ink {
    float text = 1.0f;   // names and values: black on a light accent, white on a dark one, as Minima's
    float note = 1.0f;   // the small second line
    float off  = 1.0f;   // a row that is not available: a grey halfway to the bar
    bool  edge = false;  // the bar is nearly the panel's colour: the row needs a mark beside it
};

inline Ink onBar(const float* bar, const float* panel) {
    const float l = luma(bar);
    Ink ink;
    ink.text = l > 0.62f ? 0.0f : 1.0f;
    ink.note = l + (ink.text - l) * 0.8f;
    ink.off  = l + (ink.text - l) * 0.5f;
    const float apart = std::max({std::fabs(bar[0] - panel[0]), std::fabs(bar[1] - panel[1]),
                                  std::fabs(bar[2] - panel[2])});
    // Both by hue and by lightness: Black on the shipped Background Colour differs most in blue, by 0.13.
    ink.edge = apart < 0.2f && std::fabs(l - luma(panel)) < 0.12f;
    return ink;
}

}  // namespace esdeink
}  // namespace android
