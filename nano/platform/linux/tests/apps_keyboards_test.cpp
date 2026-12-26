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

// The Linux Apps and Keyboards (CU-W40-C1; ../Apps.cpp, ../Keyboards.cpp). Linux has no Android
// apps to force-stop or grant, and its on-screen keyboard is Nano's own, so each call changes
// nothing and answers what Nano's callers take as "done": the stop finished (0), the keyboard was
// known (true), no current or enabled input method (empty).

#include <chrono>
#include <string>

#include <gtest/gtest.h>

#include "platform/seams/Apps.h"
#include "platform/seams/Keyboards.h"

TEST(LinuxApps, ForceStopsAndGrantsChangeNothing) {
    nanoseam::apps::forceStop("com.retroarch.aarch64");
    EXPECT_EQ(nanoseam::apps::forceStopWithin("com.retroarch.aarch64", 15000), 0);
    nanoseam::apps::allowAllFilesAccess("com.retroarch.aarch64");
    // No Android app to start on a panel: the Control Center's launches change nothing here.
    nanoseam::apps::launchReplacing("com.old.app", "com.new.app");
    nanoseam::apps::launchOnDisplay("com.old.app", "com.new.app", 2);
    EXPECT_FALSE(nanoseam::apps::appPresent("com.new.app"));
}

// owner54-7 (CU-SYNC56-5): Linux has no package installer; the A/B image updates every program. The home's
// refresh does nothing and a launch never waits for one: both return at once.
TEST(LinuxApps, ImageAppsAreNotRefreshedAndLaunchesNeverWait) {
    const auto t0 = std::chrono::steady_clock::now();
    nanoseam::apps::refreshImageApps();
    nanoseam::apps::refreshImageApps();   // a second home start too
    nanoseam::apps::waitWhileAppRefreshes("org.devmiyax.yabasanshioro2");
    nanoseam::apps::waitWhileAppRefreshes("");
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::milliseconds(500));
}

// The Android Games helper is Android's: no folder of app icons to look in.
TEST(LinuxApps, NoAndroidGamesIcons) {
    EXPECT_STREQ(nanoseam::apps::androidGamesIconDir(), "");
}

// No Android app to ask about: a pick is never refused for one.
TEST(LinuxApps, NothingIsRefusedAsDisabled) {
    EXPECT_FALSE(nanoseam::apps::nothingToOpen("com.example.game"));
}

TEST(LinuxKeyboards, NoAndroidInputMethods) {
    EXPECT_TRUE(nanoseam::keyboards::select("com.example/.Ime"));
    EXPECT_EQ(nanoseam::keyboards::currentLine(), "");
    EXPECT_EQ(nanoseam::keyboards::enabledList(), "");
    EXPECT_EQ(nanoseam::keyboards::defaultId(), "");
    nanoseam::keyboards::reset();
}
