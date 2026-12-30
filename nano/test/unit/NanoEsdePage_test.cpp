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
