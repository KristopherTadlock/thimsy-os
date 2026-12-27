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

// Linux's LaunchWatch (CU-W40-C3; ../LaunchWatch.cpp): the launch guard's three facts come from the
// keys thimsy-stage and the session keep for the running launch, and the shared rule
// (NanoLaunchGuard.h's drewFrom) judges a Linux game by them as Android's judges an app by
// launch_app, win_drawn_pkg and launch_start_ms. The key names are pinned here and in the stage's
// stage_core_test.

#include <string>
#include <unistd.h>

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "NanoLaunchGuard.h"
#include "compat_test_util.h"
#include "platform/seams/LaunchWatch.h"

using compat_test::ScratchDir;
namespace guard = nanolaunchguard;
namespace watch = nanoseam::launchwatch;

namespace {

class LinuxLaunchWatch : public ::testing::Test {
 protected:
    ScratchDir dir;
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    }
    // The stage at its start (its time; nothing drawn), the session's definition, then the first frame.
    static void launch(const char* definition, const char* startMs) {
        ASSERT_EQ(property_set("sys.thimsy.game.definition", definition), 0);
        ASSERT_EQ(property_set("sys.thimsy.game.start_ms", startMs), 0);
        ASSERT_EQ(property_set("sys.thimsy.game.drawn", ""), 0);
    }
    static void firstFrame(const char* definition) {
        ASSERT_EQ(property_set("sys.thimsy.game.drawn", definition), 0);
    }
};

}  // namespace

TEST_F(LinuxLaunchWatch, NoLaunchIsUnknown) {
    const watch::Signals s = watch::current();
    EXPECT_EQ(s.app, "");
    EXPECT_EQ(s.drawn, "");
    EXPECT_EQ(s.startMs, 0);
    EXPECT_EQ(guard::drewFrom("retroarch", s.app, s.drawn, s.startMs, 60000), guard::Drew::Unknown);
}

TEST_F(LinuxLaunchWatch, ReadsTheStagesKeysNotAndroids) {
    launch("retroarch", "1000");
    // Android's keys say nothing about a running Linux game (the launcher clears launch_app at the
    // hand-off); written anyway, they are not read.
    ASSERT_EQ(property_set("sys.gammaos.nano.launch_app", "org.ppsspp.ppsspp"), 0);
    ASSERT_EQ(property_set("sys.gammaos.nano.win_drawn_pkg", "org.ppsspp.ppsspp"), 0);
    ASSERT_EQ(property_set("sys.gammaos.nano.launch_start_ms", "5"), 0);
    watch::Signals s = watch::current();
    EXPECT_EQ(s.app, "retroarch");
    EXPECT_EQ(s.drawn, "");
    EXPECT_EQ(s.startMs, 1000);
    EXPECT_EQ(watch::drawn(), "");
    firstFrame("retroarch");
    s = watch::current();
    EXPECT_EQ(s.drawn, "retroarch");
    EXPECT_EQ(watch::drawn(), "retroarch");
}

// nano-144's rule, on Linux's facts: a game that drew is Yes; one that has drawn nothing 20 s after
// its start is No (stuck: stopped with no save by the next launch); younger, Unknown.
TEST_F(LinuxLaunchWatch, TheSharedRuleJudgesALinuxGame) {
    launch("retroarch", "1000");
    watch::Signals s = watch::current();
    EXPECT_EQ(guard::drewFrom("retroarch", s.app, s.drawn, s.startMs, 5000), guard::Drew::Unknown);
    EXPECT_EQ(guard::drewFrom("retroarch", s.app, s.drawn, s.startMs, 1000 + guard::kNeverDrewMs),
              guard::Drew::No);
    firstFrame("retroarch");
    s = watch::current();
    EXPECT_EQ(guard::drewFrom("retroarch", s.app, s.drawn, s.startMs, 60000), guard::Drew::Yes);
    // Another game than the one launched is not judged.
    EXPECT_EQ(guard::drewFrom("ppsspp", s.app, s.drawn, s.startMs, 60000), guard::Drew::Unknown);
    // A start the overlay watched: drawn names the target once its first frame came.
    EXPECT_FALSE(guard::startFailed(true, watch::drawn() == "retroarch", false, guard::kStartWatchMs + 1));
}

TEST_F(LinuxLaunchWatch, ABadTimeIsUnknown) {
    for (const char* bad : {"", "0", "-5", "12x", "x", "99999999999999999999"}) {
        launch("retroarch", bad);
        EXPECT_EQ(watch::current().startMs, 0) << bad;
        const watch::Signals s = watch::current();
        EXPECT_EQ(guard::drewFrom("retroarch", s.app, s.drawn, s.startMs, 600000), guard::Drew::Unknown) << bad;
    }
}

// SYNC54 slice 5: the Close row's facts on Linux are the session's game pid.
TEST_F(LinuxLaunchWatch, LiveFactsFollowTheSessionsGamePid) {
    // No game: the focus is gone (a focus exists only over a launch).
    watch::LiveFacts f = watch::liveFacts("com.game");
    EXPECT_TRUE(f.published);
    EXPECT_EQ(f.front, "");
    EXPECT_TRUE(f.frontGone);
    // This test process as the running game.
    ASSERT_EQ(property_set("sys.thimsy.game.pid", std::to_string(getpid()).c_str()), 0);
    f = watch::liveFacts("com.game");
    EXPECT_EQ(f.front, "com.game");
    EXPECT_FALSE(f.frontGone);
    // A dead pid, and a garbled one, are gone.
    ASSERT_EQ(property_set("sys.thimsy.game.pid", "999999"), 0);
    EXPECT_TRUE(watch::liveFacts("com.game").frontGone);
    ASSERT_EQ(property_set("sys.thimsy.game.pid", "12x"), 0);
    EXPECT_TRUE(watch::liveFacts("com.game").frontGone);
}

// The overlay's focus over a game (Close Game, the pause): nothing publishes fg_pkg on Linux, so the raise
// asks for the launch the session runs.
TEST_F(LinuxLaunchWatch, TheRunningPackageIsTheSessionsWhileItsGameLives) {
    EXPECT_EQ(watch::runningPackage(), "");
    ASSERT_EQ(property_set("sys.thimsy.game.definition", "retroarch"), 0);
    ASSERT_EQ(property_set("sys.thimsy.game.package", "com.retroarch.aarch64"), 0);
    EXPECT_EQ(watch::runningPackage(), "");   // written before the pid: not running yet
    ASSERT_EQ(property_set("sys.thimsy.game.pid", std::to_string(getpid()).c_str()), 0);
    EXPECT_EQ(watch::runningPackage(), "com.retroarch.aarch64");
    ASSERT_EQ(property_set("sys.thimsy.game.package", "emu:prboom"), 0);   // an emulator with no package
    EXPECT_EQ(watch::runningPackage(), "emu:prboom");
    ASSERT_EQ(property_set("sys.thimsy.game.package", ""), 0);   // padd's fallback too
    EXPECT_EQ(watch::runningPackage(), "retroarch");
    for (const char* gone : {"999999", "12x", "1", ""}) {
        ASSERT_EQ(property_set("sys.thimsy.game.pid", gone), 0);
        EXPECT_EQ(watch::runningPackage(), "") << gone;
    }
}
