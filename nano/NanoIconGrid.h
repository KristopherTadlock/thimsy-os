// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// The icon picker's grid (NanoMenuPS3IconGrid.cpp) without a screen: how many cells fit between its
// title and its footer, which row is the first one shown, and where the highlight goes when the filter
// changes. Header only and plain C++, for the unit tests.
#pragma once

#include <algorithm>
#include <vector>

namespace android {
namespace icongrid {

// The most cells layoutFor gives; so many pictures are kept, or each frame would decode some again.
constexpr int kMaxCells = 30;

// Sizes grow with the panel's height, from 768 up.
inline float textScale(int h) { return std::max(1.0f, (float)h / 768.0f); }
// Kept free at that scale: the title and the filter line over the grid; the name and the hints under it.
constexpr float kHeader = 110.0f, kFooter = 96.0f;

struct Layout {
    int cols, rows;
    float cell;   // a cell's side
    float left;   // the first column's x
};

// 3 to 6 columns by the width and the rows that fit, 2 to 5. Where not even two rows of such cells fit
// (640x480, 720x480, 854x480, a very wide monitor), the cells are smaller and there are more columns.
inline Layout layoutFor(int w, int h) {
    const float width = (float)w * 0.88f;
    const float room = std::max(40.0f, (float)h - (kHeader + kFooter) * textScale(h));
    Layout g;
    g.cols = std::max(3, std::min(w / 190, 6));
    g.cell = width / (float)g.cols;
    if (g.cell * 2.0f > room) {
        g.cols = std::min((int)(width * 2.0f / room) + 1, kMaxCells / 2);
        g.cell = std::min(width / (float)g.cols, room * 0.5f);
    }
    g.rows = std::max(2, std::min((int)(room / g.cell), 5));
    g.left = ((float)w - g.cell * (float)g.cols) * 0.5f;
    return g;
}

// The first row shown: TOP, moved as little as it takes to show the highlighted cell's row.
inline int topRow(int cursor, const Layout& g, int top) {
    const int row = cursor / g.cols;
    return std::max(0, std::min(row, std::max(top, row - g.rows + 1)));
}

// Where ICON is in SHOWN (the icons that match the filter, ascending), 0 when it is not there.
inline int placeOf(const std::vector<int>& shown, int icon) {
    const auto it = std::lower_bound(shown.begin(), shown.end(), icon);
    return it != shown.end() && *it == icon ? (int)(it - shown.begin()) : 0;
}

}  // namespace icongrid
}  // namespace android
