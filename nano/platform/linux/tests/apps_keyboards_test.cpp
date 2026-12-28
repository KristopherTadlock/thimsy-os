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
// apps to force-stop or grant (the launch in front aside), and its on-screen keyboard is Nano's own, so each call changes
// nothing and answers what Nano's callers take as "done": the stop finished (0), the keyboard was
// known (true), no current or enabled input method (empty).

#include <chrono>
#include <string>

#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "compat_test_util.h"
#include "platform/seams/Apps.h"
#include "platform/seams/Keyboards.h"

// The launch in front is stopped through its stage; any other name, or no launch, sends nothing.
TEST(LinuxApps, ForceStopClosesOnlyTheLaunchInFront) {
    compat_test::ScratchDir dir;
    std::string err;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    const std::string sock = dir / "stage.sock";
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    ASSERT_LT(sock.size(), sizeof addr.sun_path);
    memcpy(addr.sun_path, sock.c_str(), sock.size());
    const int l = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    ASSERT_EQ(bind(l, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr), 0);
    ASSERT_EQ(listen(l, 4), 0);
    setenv("THIMSY_STAGE_SOCK", sock.c_str(), 1);
    const auto verb = [l]() -> std::string {
        const int c = accept(l, nullptr, nullptr);
        if (c < 0) return "";
        char buf[64];
        const ssize_t n = recv(c, buf, sizeof buf, 0);
        close(c);
        return std::string(buf, n > 0 ? static_cast<size_t>(n) : 0);
    };
    property_set("sys.thimsy.game.package", "org.ppsspp.ppsspp");
    nanoseam::apps::forceStop("org.ppsspp.ppsspp");   // no pid: nothing runs
    EXPECT_EQ(verb(), "");
    property_set("sys.thimsy.game.pid", std::to_string(getpid()).c_str());
    nanoseam::apps::forceStop("com.retroarch.aarch64");
    nanoseam::apps::forceStop("");
    EXPECT_EQ(verb(), "");
    nanoseam::apps::forceStop("org.ppsspp.ppsspp");
    EXPECT_EQ(verb(), "close");
    unsetenv("THIMSY_STAGE_SOCK");
    close(l);
    property_set("sys.thimsy.game.pid", "");
    property_set("sys.thimsy.game.package", "");
}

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
