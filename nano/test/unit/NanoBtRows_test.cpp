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

// The Quick Menu Bluetooth list's rows (test 57: a disconnected controller's row, and with it Connect, was gone).
#include <gtest/gtest.h>

#include "NanoBtRows.h"

namespace {
struct Dev { std::string address, name; bool connected = false; };
const std::string kTag = "(Connected)";

std::vector<Dev> rowsOf(const std::vector<Dev>& bonded) {
    std::vector<Dev> out;
    for (size_t i : nanobt::chooserOrder(bonded)) out.push_back(bonded[i]);
    return out;
}
}  // namespace

TEST(NanoBtRows, ADisconnectedPadKeepsItsRow) {
    std::vector<Dev> bonded = {{"02:00:00:00:00:01", "Xbox Wireless Controller", true},
                               {"02:00:00:00:00:02", "Headset", false}};
    std::vector<Dev> rows = rowsOf(bonded);
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(nanobt::chooserLabel(rows, 0, kTag), "Xbox Wireless Controller   (Connected)");
    bonded[0].connected = false;
    rows = rowsOf(bonded);
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(nanobt::chooserLabel(rows, 0, kTag), "Xbox Wireless Controller");
}

TEST(NanoBtRows, ConnectedFirstInTheOrderGiven) {
    const std::vector<Dev> bonded = {{"a", "A", false}, {"b", "B", true}, {"c", "C", false}, {"d", "D", true}};
    const std::vector<size_t> want = {1, 3, 0, 2};
    EXPECT_TRUE(nanobt::chooserOrder(bonded) == want);
}

TEST(NanoBtRows, TwoPadsOfOneModelShowTheirAddressEnd) {
    const std::vector<Dev> rows = {{"02:00:00:00:0A:0C", "8BitDo Ultimate 2C Wireless", false},
                                   {"02:00:00:00:0A:0E", "8BitDo Ultimate 2C Wireless", true},
                                   {"02:00:00:00:00:07", "Headset", false}};
    EXPECT_EQ(nanobt::chooserLabel(rows, 0, kTag), "8BitDo Ultimate 2C Wireless 0A:0C");
    EXPECT_EQ(nanobt::chooserLabel(rows, 1, kTag), "8BitDo Ultimate 2C Wireless 0A:0E   (Connected)");
    EXPECT_EQ(nanobt::chooserLabel(rows, 2, kTag), "Headset");
}

TEST(NanoBtRows, AnUnnamedDeviceShowsItsAddressAndNoDeviceNoRow) {
    const std::vector<Dev> rows = {{"02:00:00:00:00:01", "", false}, {"02:00:00:00:00:02", "", false}};
    EXPECT_EQ(nanobt::chooserLabel(rows, 0, kTag), "02:00:00:00:00:01");
    EXPECT_TRUE(nanobt::chooserOrder(std::vector<Dev>()).empty());
}
