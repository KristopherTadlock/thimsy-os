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

// The host's Apps and Keyboards (CU-W40-C1; platform/host/Apps.cpp, Keyboards.cpp): what they record
// in sysRecord() (FakeSys.h) and that they run no command.

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "headless_test_util.h"
#include "platform/host/FakeSys.h"
#include "platform/host/HostControl.h"
#include "platform/seams/Apps.h"
#include "platform/seams/Keyboards.h"

using namespace nanohost;
using headless_test::TmpDir;

TEST(FakeAppsKeyboards, RecordsEveryCall) {
    TmpDir dir;
    resetForTest();
    clearSysRecord();
    const std::string events = dir / "events.jsonl";
    ASSERT_TRUE(openEvents(events));

    nanoseam::apps::forceStop("com.retroarch.aarch64");
    EXPECT_EQ(nanoseam::apps::forceStopWithin("org.ppsspp.ppsspp", 15000), 0);
    nanoseam::apps::allowAllFilesAccess("com.flycast.emulator");
    nanoseam::apps::launchReplacing("com.old.app", "com.new.app");
    nanoseam::apps::launchOnDisplay("", "com.new.app", 2);
    EXPECT_TRUE(nanoseam::apps::appPresent("com.new.app"));
    EXPECT_TRUE(nanoseam::keyboards::select("com.example/.Ime"));
    EXPECT_EQ(nanoseam::keyboards::currentLine(), "");
    EXPECT_EQ(nanoseam::keyboards::enabledList(), "");
    EXPECT_EQ(nanoseam::keyboards::defaultId(), "");
    nanoseam::keyboards::reset();

    const std::vector<std::string> want = {
        "forceStop com.retroarch.aarch64", "forceStopWithin org.ppsspp.ppsspp",
        "allowAllFilesAccess com.flycast.emulator", "launchReplacing com.old.app com.new.app",
        "launchOnDisplay  com.new.app 2", "appPresent com.new.app",
        "keyboard select com.example/.Ime", "keyboard reset",
    };
    EXPECT_EQ(sysRecord(), want);
    const std::string text = headless_test::readFile(events);
    EXPECT_NE(text.find("\"call\":\"forceStop com.retroarch.aarch64\""), std::string::npos);
    EXPECT_EQ(text.find("\"ev\":\"shell\""), std::string::npos);
    clearSysRecord();
    resetForTest();
}

// owner54-7 (CU-SYNC56-5): the home's refresh of the image's apps and a launch's wait are recorded, so a
// scenario sees that the shared menus asked for them (the firmware runs NanoMenuAppRefresh.cpp).
TEST(FakeAppsKeyboards, RecordsTheImageAppRefresh) {
    resetForTest();
    clearSysRecord();
    nanoseam::apps::refreshImageApps();
    nanoseam::apps::waitWhileAppRefreshes("org.devmiyax.yabasanshioro2");
    EXPECT_EQ(sysRecord(), (std::vector<std::string>{"refreshImageApps",
                                                     "waitWhileAppRefreshes org.devmiyax.yabasanshioro2"}));
    clearSysRecord();
    nanoseam::apps::syncAndroidGames();
    EXPECT_EQ(sysRecord(), (std::vector<std::string>{"syncAndroidGames"}));
    clearSysRecord();
    resetForTest();
}
