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

// CU-ESDE-PAGE: L1 and R1 in a game list of the ES-DE home.
#include <gtest/gtest.h>

#include "NanoEsdePage.h"

using namespace nanoesdepage;

TEST(EsdePage, AListGoesByTheRowsItShows) {
    const Shown list{10, 1};
    EXPECT_EQ(step(35, 0, +1, list), 10);
    EXPECT_EQ(step(35, 13, +1, list), 23);
    EXPECT_EQ(step(35, 23, -1, list), 13);
}

TEST(EsdePage, NearAnEndItLandsOnTheEndAndStaysThere) {
    const Shown list{10, 1};
    EXPECT_EQ(step(35, 30, +1, list), 34);
    EXPECT_EQ(step(35, 34, +1, list), 34);
    EXPECT_EQ(step(35, 4, -1, list), 0);
    EXPECT_EQ(step(35, 0, -1, list), 0);
}

TEST(EsdePage, AListShorterThanAPage) {
    const Shown list{10, 1};
    EXPECT_EQ(step(4, 1, +1, list), 3);
    EXPECT_EQ(step(4, 1, -1, list), 0);
    EXPECT_EQ(step(1, 0, +1, list), 0);
    EXPECT_EQ(step(0, 0, +1, list), 0);
}

TEST(EsdePage, AGridKeepsItsColumn) {
    const Shown grid{3, 4};   // 12 on the screen
    EXPECT_EQ(step(50, 2, +1, grid), 14);
    EXPECT_EQ(step(50, 14, +1, grid), 26);
    EXPECT_EQ(step(50, 26, -1, grid), 14);
}

// 18 games, 4 across: the last row has two.
TEST(EsdePage, AGridWhoseLastRowIsNotFull) {
    const Shown grid{3, 4};
    EXPECT_EQ(step(18, 5, +1, grid), 17);    // the column is there
    EXPECT_EQ(step(18, 7, +1, grid), 17);    // it is not: the last game
    EXPECT_EQ(step(18, 4, +1, grid), 16);
    EXPECT_EQ(step(18, 13, +1, grid), 17);   // from the row above
}

TEST(EsdePage, OneVisibleRowOrGame) {
    EXPECT_EQ(step(9, 3, +1, Shown{1, 1}), 4);
    EXPECT_EQ(step(9, 4, +1, Shown{1, 3}), 7);
    EXPECT_EQ(step(9, 4, -1, Shown{1, 3}), 1);
    EXPECT_EQ(step(9, 3, -1, Shown{0, 0}), 2);   // never less than one
}

TEST(EsdePage, OnlyWholeEntriesCount) {
    EXPECT_EQ(whole(3.0f), 3);
    EXPECT_EQ(whole(2.9999f), 3);   // a sum of floats
    EXPECT_EQ(whole(2.5f), 2);
    EXPECT_EQ(whole(0.5f), 1);
    EXPECT_EQ(whole(0.0f), 1);
}

// Beside a monitor, Up in a grid's first row and Down in its last one change platform.
TEST(EsdePage, AGridsFirstAndLastRow) {
    EXPECT_TRUE(atEdgeRow(18, 3, -1, 4));
    EXPECT_FALSE(atEdgeRow(18, 4, -1, 4));
    EXPECT_FALSE(atEdgeRow(18, 15, +1, 4));
    EXPECT_TRUE(atEdgeRow(18, 16, +1, 4));
    EXPECT_TRUE(atEdgeRow(16, 12, +1, 4));       // a full last row
    EXPECT_TRUE(atEdgeRow(2, 1, -1, 4) && atEdgeRow(2, 1, +1, 4));
    EXPECT_TRUE(atEdgeRow(0, 0, -1, 4) && atEdgeRow(0, 0, +1, 4));   // Applications: no games
}

TEST(EsdeSmoothScroll, AListFollowsTheFingerByPartsOfARow) {
    const auto p = nanoesdepage::scrolled(20, 5, 0.0f, 0.25f);
    EXPECT_EQ(p.sel, 5);
    EXPECT_FLOAT_EQ(p.frac, 0.25f);
    const auto q = nanoesdepage::scrolled(20, p.sel, p.frac, 0.5f);
    EXPECT_EQ(q.sel, 6);
    EXPECT_FLOAT_EQ(q.frac, -0.25f);
}

TEST(EsdeSmoothScroll, AListStopsAtBothEnds) {
    EXPECT_EQ(nanoesdepage::scrolled(20, 0, 0.0f, -3.0f).sel, 0);
    EXPECT_FLOAT_EQ(nanoesdepage::scrolled(20, 0, 0.0f, -3.0f).frac, 0.0f);
    EXPECT_EQ(nanoesdepage::scrolled(20, 19, 0.0f, 3.0f).sel, 19);
    EXPECT_EQ(nanoesdepage::scrolled(0, 0, 0.0f, 1.0f).sel, 0);
    EXPECT_FLOAT_EQ(nanoesdepage::firstRow(20, 8, 2, 0.25f), 0.0f);
    EXPECT_FLOAT_EQ(nanoesdepage::firstRow(20, 8, 9, 0.25f), 5.25f);
    EXPECT_FLOAT_EQ(nanoesdepage::firstRow(20, 8, 19, 0.0f), 12.0f);
    EXPECT_FLOAT_EQ(nanoesdepage::firstRow(3, 8, 2, 0.0f), 0.0f);
}

TEST(EsdeSmoothScroll, TheSelectionStaysOnAWhollyShownRow) {
    // 3 columns, 2 rows shown: entry 1 (row 0) once row 0 is half gone moves down its column.
    EXPECT_EQ(nanoesdepage::shownSelection(30, 1, 3, 0.5f, 2.0f), 4);
    EXPECT_EQ(nanoesdepage::shownSelection(30, 10, 3, 0.5f, 2.0f), 4);
    EXPECT_EQ(nanoesdepage::shownSelection(30, 4, 3, 1.0f, 2.0f), 4);
    EXPECT_EQ(nanoesdepage::shownSelection(11, 2, 3, 2.0f, 2.0f), 8);
    EXPECT_EQ(nanoesdepage::shownSelection(11, 11, 3, 2.0f, 2.0f), 10);   // a short last row
    EXPECT_EQ(nanoesdepage::shownSelection(30, 0, 3, 0.6f, 1.0f), 3);
}
