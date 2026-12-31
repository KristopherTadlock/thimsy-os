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

// CU-ESDE-PAGE (owner, 2026-12-29): L1 and R1 page through a game list of the ES-DE home. The sums, without
// Android calls: host-tested (test/unit/NanoEsdePage_test.cpp).
#pragma once

#include <algorithm>
#include <cmath>

namespace nanoesdepage {

// What the game list shows at once, noted where it is drawn: its rows, and the games in each (1 but in a grid).
struct Shown {
    int rows = 1, columns = 1;
};

// The entries that fit whole when ENTRIES of them fit: themes give fractions (2.5 rows). At least 1.
inline int whole(float entries) { return entries >= 2.0f ? (int)(entries + 0.01f) : 1; }

// The game a page from SEL (DIR -1 up, +1 down) in a list of COUNT. A grid keeps its column. It stops at the
// first and the last game, so a press with less than a page left lands there.
inline int step(int count, int sel, int dir, const Shown& shown) {
    if (count <= 0) return 0;
    const int page = std::max(1, shown.rows) * std::max(1, shown.columns);
    return std::min(count - 1, std::max(0, sel + (dir < 0 ? -page : page)));
}

// Whether a grid of COUNT games has no row above (DIR -1) or below (+1) the one SEL is in.
inline bool atEdgeRow(int count, int sel, int dir, int columns) {
    if (count <= 0) return true;
    const int cols = std::max(1, columns);
    return dir < 0 ? sel < cols : sel / cols >= (count - 1) / cols;
}

// Smooth touch scrolling (owner, 2026-12-31). A text list's position is its selected row plus the part of a
// row the finger has moved past it: SEL + FRAC, moved by ROWS and held between the first and the last.
struct Position {
    int sel = 0;
    float frac = 0.0f;   // -0.5 .. 0.5
};
inline Position scrolled(int count, int sel, float frac, float rows) {
    Position p;
    if (count <= 0) return p;
    const float at = std::min((float)(count - 1), std::max(0.0f, (float)sel + frac + rows));
    p.sel = (int)std::floor(at + 0.5f);
    p.frac = at - (float)p.sel;
    return p;
}

// The first row, with its fraction, of a list that keeps the position in its middle and stops at both ends.
inline float firstRow(int count, int rows, int sel, float frac) {
    return std::min((float)std::max(0, count - rows), std::max(0.0f, (float)sel + frac - (float)(rows / 2)));
}

// A grid scrolled to SCROLL (rows, with a fraction) showing VISIBLE whole rows: SEL, or the entry in its
// column on the nearest wholly shown row.
inline int shownSelection(int count, int sel, int columns, float scroll, float visible) {
    if (count <= 0) return 0;
    const int cols = std::max(1, columns);
    int first = (int)std::ceil(scroll - 0.01f);
    int last = (int)std::floor(scroll + visible + 0.01f) - 1;
    if (last < first) first = last = (int)std::floor(scroll + 0.5f);   // one row, half way to the next
    const int row = std::min(last, std::max(first, sel / cols));
    return std::min(count - 1, std::max(0, row * cols + sel % cols));
}

}  // namespace nanoesdepage
