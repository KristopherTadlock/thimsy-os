// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
#include <gtest/gtest.h>

#include "NanoIconGrid.h"

namespace icongrid = android::icongrid;

namespace {

struct Screen { int w, h, cols, rows; };

}  // namespace

TEST(NanoIconGrid, TheScreensThatHadRoomKeepTheirGrid) {
    for (const Screen& s : {Screen{720, 720, 3, 2}, Screen{960, 544, 5, 2}, Screen{1024, 768, 5, 3},
                            Screen{1280, 720, 6, 2}, Screen{1280, 960, 6, 3}, Screen{1920, 1080, 6, 2}}) {
        const icongrid::Layout g = icongrid::layoutFor(s.w, s.h);
        EXPECT_EQ(g.cols, s.cols) << s.w << "x" << s.h;
        EXPECT_EQ(g.rows, s.rows) << s.w << "x" << s.h;
        EXPECT_NEAR(g.left, (float)s.w * 0.06f, 0.01f) << s.w << "x" << s.h;
    }
}

// At 640x480 the second row lay under the icon's name and the hints, and ended below the screen.
TEST(NanoIconGrid, TwoRowsFitOverTheNameOnALowScreen) {
    const icongrid::Layout arc = icongrid::layoutFor(640, 480);
    EXPECT_EQ(arc.cols, 5);
    EXPECT_EQ(arc.rows, 2);
    for (const Screen& s : {Screen{640, 480, 0, 0}, Screen{720, 480, 0, 0}, Screen{854, 480, 0, 0},
                            Screen{480, 320, 0, 0}, Screen{720, 720, 0, 0}, Screen{1920, 1080, 0, 0},
                            Screen{3840, 1080, 0, 0}, Screen{480, 640, 0, 0}, Screen{1080, 1920, 0, 0}}) {
        const icongrid::Layout g = icongrid::layoutFor(s.w, s.h);
        const float ts = icongrid::textScale(s.h);
        EXPECT_LE(icongrid::kHeader * ts + g.cell * (float)g.rows, (float)s.h - icongrid::kFooter * ts + 0.1f)
            << s.w << "x" << s.h;
        EXPECT_GE(g.left, 0.0f) << s.w << "x" << s.h;
    }
}

// The pictures kept are at least the cells shown: with fewer, every frame decoded all of them again.
TEST(NanoIconGrid, EveryCellShownHasItsPictureKept) {
    for (int w = 320; w <= 7680; w += 40)
        for (int h = 240; h <= 4320; h += 40) {
            const icongrid::Layout g = icongrid::layoutFor(w, h);
            ASSERT_LE(g.cols * g.rows, icongrid::kMaxCells) << w << "x" << h;
        }
}

TEST(NanoIconGrid, TheHighlightedIconIsOnTheScreen) {
    const icongrid::Layout g = icongrid::layoutFor(1024, 768);   // 5 x 3
    // Opened on the system's own icon, far down the list of 849.
    EXPECT_EQ(icongrid::topRow(500, g, 0), 98);
    EXPECT_EQ(icongrid::topRow(848, g, 0), 167);
    // Already shown: nothing moves. Above the rows shown: they go up to it.
    EXPECT_EQ(icongrid::topRow(500, g, 99), 99);
    EXPECT_EQ(icongrid::topRow(500, g, 100), 100);
    EXPECT_EQ(icongrid::topRow(500, g, 120), 100);
    EXPECT_EQ(icongrid::topRow(0, g, 0), 0);
    // A monitor plugged in with the picker open: other columns, the same icon.
    const icongrid::Layout tv = icongrid::layoutFor(1920, 1080);   // 6 x 2
    EXPECT_EQ(icongrid::topRow(500, tv, 98), 83);
}

TEST(NanoIconGrid, AFilterKeepsTheHighlightOnItsIconOrGoesToTheFirst) {
    const std::vector<int> shown = {4, 90, 500, 700};
    EXPECT_EQ(icongrid::placeOf(shown, 500), 2);
    EXPECT_EQ(icongrid::placeOf(shown, 501), 0);
    EXPECT_EQ(icongrid::placeOf(shown, 800), 0);
    EXPECT_EQ(icongrid::placeOf(shown, -1), 0);
    EXPECT_EQ(icongrid::placeOf({}, 5), 0);
}
