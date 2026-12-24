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

#include <gtest/gtest.h>

#include "NanoControlCenterRules.h"

namespace nanocc = android::nanocc;

TEST(NanoControlCenterRules, EveryAppCanBeScrolledTo) {
    EXPECT_EQ(nanocc::firstAppRow(3, 0), 0);
    EXPECT_EQ(nanocc::firstAppRow(3, 20), 0);    // they all fit
    EXPECT_EQ(nanocc::firstAppRow(3, 21), 1);    // one row more
    EXPECT_EQ(nanocc::firstAppRow(3, 100), 3);
    EXPECT_EQ(nanocc::firstAppRow(99, 100), 16);
    EXPECT_EQ(nanocc::firstAppRow(-2, 100), 0);
}

TEST(NanoControlCenterRules, APanelThatCountsTo15IsNotLeftDark) {
    EXPECT_EQ(nanocc::darkestLevel(255), 4);
    EXPECT_EQ(nanocc::darkestLevel(4095), 4);
    EXPECT_EQ(nanocc::darkestLevel(15), 1);
    EXPECT_EQ(nanocc::wakeLevel(200, 255), 200);
    EXPECT_EQ(nanocc::wakeLevel(8, 255), 8);
    EXPECT_EQ(nanocc::wakeLevel(7, 255), 128);
    EXPECT_EQ(nanocc::wakeLevel(5, 15), 5);
    EXPECT_EQ(nanocc::wakeLevel(0, 15), 8);
}

TEST(NanoControlCenterRules, TheLoadStaysBetweenNoneAndAll) {
    EXPECT_EQ(nanocc::busyPct(200, 50), 75);
    EXPECT_EQ(nanocc::busyPct(200, 0), 100);
    EXPECT_EQ(nanocc::busyPct(200, 201), 0);
    EXPECT_EQ(nanocc::busyPct(0, 0), 0);
}

TEST(NanoControlCenterRules, ATapGoesThroughEveryTimeout) {
    EXPECT_EQ(nanocc::nextTimeout(300000), 600000);   // Settings offers 10 minutes too
    EXPECT_EQ(nanocc::nextTimeout(600000), 0);
    EXPECT_EQ(nanocc::nextTimeout(0), 15000);
    EXPECT_EQ(nanocc::nextTimeout(45000), 0);
}

// The app opened on the bottom screen, closed when the Control Center ends.
TEST(NanoControlCenterRules, AGameStartedInTheBottomAppIsNotStopped) {
    EXPECT_TRUE(nanocc::stopsBottomApp("org.ppsspp.ppsspp", "com.retroarch.aarch64", true));   // over another game
    EXPECT_FALSE(nanocc::stopsBottomApp("org.ppsspp.ppsspp", "org.ppsspp.ppsspp", true));      // it is the game now
    EXPECT_TRUE(nanocc::stopsBottomApp("org.ppsspp.ppsspp", "org.ppsspp.ppsspp", false));      // a game that was left
    EXPECT_TRUE(nanocc::stopsBottomApp("org.ppsspp.ppsspp", "", true));
}
