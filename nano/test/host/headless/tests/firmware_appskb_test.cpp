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

// The firmware's Apps and Keyboards (CU-W40-C1; platform/firmware/Apps.cpp, Keyboards.cpp) against
// the host's record-only shell gate: each runs exactly the command the menus ran before the move
// (NanoMenuOverlay.cpp's force-stops, selectImeNow and imeFallbackTick, NanoSdMove.cpp's appops
// grants and timed stops, the setup wizard's `ime reset`). runArgv (NanoSdMove.cpp) is defined here
// and records its arguments, and so are NanoMenuAppRefresh.cpp's appRefreshFollow and
// waitWhileInstalling (owner54-7), which the two refresh calls go to. Nothing runs.

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "NanoAppRefresh.h"
#include "headless_test_util.h"
#include "platform/host/HostControl.h"
#include "platform/host/ShellGateHost.h"
#include "platform/seams/Apps.h"
#include "platform/seams/Keyboards.h"

namespace {
std::vector<std::string> gArgv;
int gArgvTimeout = 0;
std::vector<std::string> gRefresh;   // the app refresh's calls, in order
}  // namespace

namespace android {
int runArgv(const std::vector<std::string>& args, std::string* out, int timeoutMs) {
    gArgv = args;
    gArgvTimeout = timeoutMs;
    if (out) out->clear();
    return 0;
}
namespace nanoapprefresh {
void appRefreshFollow() { gRefresh.push_back("follow"); }
void waitWhileInstalling(const std::string& pkg, int maxMs) {
    gRefresh.push_back("wait " + pkg + " " + std::to_string(maxMs));
}
}  // namespace nanoapprefresh
}  // namespace android

using namespace nanohost;
using headless_test::TmpDir;

namespace {

class FirmwareAppsKbTest : public ::testing::Test {
 protected:
    void SetUp() override {
        resetForTest();
        events = dir / "events.jsonl";
        ASSERT_TRUE(openEvents(events));
        shell::setRules({}, 0);
        gArgv.clear();
        gArgvTimeout = 0;
    }
    void TearDown() override {
        shell::setRules({}, 127);
        resetForTest();
    }
    std::string log() { return headless_test::readFile(events); }
    bool ran(const std::string& cmd, const char* fn = "system") {
        return log().find(std::string("\"fn\":\"") + fn + "\",\"cmd\":" + jsonQuote(cmd)) != std::string::npos;
    }

    TmpDir dir;
    std::string events;
};

TEST_F(FirmwareAppsKbTest, ForceStopIsAmForceStop) {
    nanoseam::apps::forceStop("com.retroarch.aarch64");
    EXPECT_TRUE(ran("am force-stop 'com.retroarch.aarch64' >/dev/null 2>&1")) << log();
}

TEST_F(FirmwareAppsKbTest, ForceStopWithinRunsAmWithoutAShell) {
    EXPECT_EQ(nanoseam::apps::forceStopWithin("org.ppsspp.ppsspp", 15000), 0);
    const std::vector<std::string> want = {"/system/bin/am", "force-stop", "org.ppsspp.ppsspp"};
    EXPECT_EQ(gArgv, want);
    EXPECT_EQ(gArgvTimeout, 15000);
    EXPECT_EQ(log().find("\"ev\":\"shell\""), std::string::npos);
}

TEST_F(FirmwareAppsKbTest, TheImageAppsAreNanosOwnRefresh) {
    gRefresh.clear();
    nanoseam::apps::refreshImageApps();
    nanoseam::apps::waitWhileAppRefreshes("org.devmiyax.yabasanshioro2");
    EXPECT_EQ(gRefresh, (std::vector<std::string>{"follow", "wait org.devmiyax.yabasanshioro2 60000"}));
    EXPECT_EQ(log().find("\"ev\":\"shell\""), std::string::npos);
}

// The helper's getExternalFilesDir("icons") (tools/android-games, Games.java), as root reads it.
TEST_F(FirmwareAppsKbTest, TheAppIconsAreInTheHelpersOwnFiles) {
    EXPECT_STREQ(nanoseam::apps::androidGamesIconDir(),
                 "/data/media/0/Android/data/org.thimsy.androidgames/files/icons");
}

// Only Android's own "none" refuses a launch: an app that resolves, no answer and an error do not.
TEST_F(FirmwareAppsKbTest, OnlyADefiniteNoMeansNothingToOpen) {
    const std::string ask = "timeout -s KILL 2 cmd package resolve-activity --brief -a android.intent.action.MAIN "
                            "-c android.intent.category.LAUNCHER 'com.a.game' 2>/dev/null";
    shell::setRules({{ask, true, 0, "No activity found\n"}}, 0);
    EXPECT_TRUE(nanoseam::apps::nothingToOpen("com.a.game"));
    EXPECT_TRUE(ran(ask, "popen")) << log();
    shell::setRules({{ask, true, 0, "priority=0 preferredOrder=0 match=0x108000\ncom.a.game/.Main\n"}}, 0);
    EXPECT_FALSE(nanoseam::apps::nothingToOpen("com.a.game"));
    shell::setRules({{ask, true, 137, ""}}, 0);   // killed after 2 s
    EXPECT_FALSE(nanoseam::apps::nothingToOpen("com.a.game"));
    shell::setRules({{ask, true, 20, "cmd: Can't find service: package\n"}}, 0);
    EXPECT_FALSE(nanoseam::apps::nothingToOpen("com.a.game"));
}

TEST_F(FirmwareAppsKbTest, AllFilesAccessIsAppops) {
    nanoseam::apps::allowAllFilesAccess("com.flycast.emulator");
    EXPECT_TRUE(ran("appops set --uid 'com.flycast.emulator' MANAGE_EXTERNAL_STORAGE allow >/dev/null 2>&1")) << log();
}

TEST_F(FirmwareAppsKbTest, SelectEnablesThenSetsAndReadsTheAnswer) {
    EXPECT_TRUE(nanoseam::keyboards::select("com.a/.Ime"));
    EXPECT_TRUE(ran("ime enable 'com.a/.Ime' 2>&1; ime set 'com.a/.Ime' 2>&1", "popen")) << log();
    shell::setRules({{"ime enable 'com.b/.Ime'", false, 0, "Unknown input method com.b/.Ime\n"}}, 0);
    EXPECT_FALSE(nanoseam::keyboards::select("com.b/.Ime"));
}

TEST_F(FirmwareAppsKbTest, CurrentAndEnabledReadDumpsysAndImeList) {
    shell::setRules({{"dumpsys input_method", false, 0, "  mCurMethodId=com.a/.Ime\n"},
                     {"ime list -s", false, 0, "com.a/.Ime\ncom.b/.Ime\n"}}, 0);
    EXPECT_EQ(nanoseam::keyboards::currentLine(), "  mCurMethodId=com.a/.Ime\n");
    EXPECT_EQ(nanoseam::keyboards::enabledList(), "com.a/.Ime\ncom.b/.Ime\n");
    EXPECT_TRUE(ran("dumpsys input_method 2>/dev/null | grep -m1 mCurMethodId", "popen"));
    EXPECT_TRUE(ran("ime list -s 2>/dev/null", "popen"));
}

TEST_F(FirmwareAppsKbTest, LaunchReplacingStopsTheOldAppThenMonkeysTheNewOne) {
    // The Control Center's dual-stack launch (ccLaunchBottomApp), one compound command.
    nanoseam::apps::launchReplacing("com.old.app", "com.new.app");
    EXPECT_TRUE(ran("am force-stop 'com.old.app' 2>/dev/null; monkey -p 'com.new.app' "
                    "-c android.intent.category.LAUNCHER 1 2>/dev/null")) << log();
    // Nothing to stop, and the same app again: no force-stop.
    nanoseam::apps::launchReplacing("", "com.new.app");
    nanoseam::apps::launchReplacing("com.new.app", "com.new.app");
    EXPECT_TRUE(ran("monkey -p 'com.new.app' -c android.intent.category.LAUNCHER 1 2>/dev/null"))
        << log();
}

TEST_F(FirmwareAppsKbTest, LaunchOnDisplayStopsThenStartsOnThatDisplay) {
    // The Control Center's one-panel launches (ccLaunchBottomApp), one compound command each.
    nanoseam::apps::launchOnDisplay("com.old.app", "com.new.app", 2);
    EXPECT_TRUE(ran("am force-stop 'com.old.app' 2>/dev/null; "
                    "ACT=$(cmd package resolve-activity --brief -a android.intent.action.MAIN "
                    "-c android.intent.category.LAUNCHER 'com.new.app' 2>/dev/null | tail -1); "
                    "case \"$ACT\" in */*) am start --display 2 -n \"$ACT\" 2>/dev/null;; esac"))
        << log();
    nanoseam::apps::launchOnDisplay("", "com.new.app", 0);
    EXPECT_TRUE(ran("ACT=$(cmd package resolve-activity --brief -a android.intent.action.MAIN "
                    "-c android.intent.category.LAUNCHER 'com.new.app' 2>/dev/null | tail -1); "
                    "case \"$ACT\" in */*) am start --display 0 -n \"$ACT\" 2>/dev/null;; esac"))
        << log();
}

TEST_F(FirmwareAppsKbTest, AppPresentIsTheBottomAppPollsDumpsys) {
    EXPECT_TRUE(nanoseam::apps::appPresent("com.new.app"));
    EXPECT_TRUE(ran("D=$(dumpsys activity activities 2>/dev/null); "
                    "echo \"$D\" | grep -F ':com.new.app ' | grep -q 'visible=true' && exit 0; "
                    "echo \"$D\" | grep -E 'ResumedActivity|topResumedActivity|Resumed:' | "
                    "grep -qF ' com.new.app/' && exit 0; exit 1")) << log();
    // A rule matches the command's start (ShellGateHost.h): the poll's starts with the dumpsys capture.
    shell::setRules({{"D=$(dumpsys activity activities", false, 1, ""}}, 0);
    EXPECT_FALSE(nanoseam::apps::appPresent("com.new.app"));
}

TEST_F(FirmwareAppsKbTest, DefaultIdReadsTheSecureSetting) {
    shell::setRules({{"settings get secure default_input_method", false, 0, "com.a/.Ime\n"}}, 0);
    EXPECT_EQ(nanoseam::keyboards::defaultId(), "com.a/.Ime");
    EXPECT_TRUE(ran("settings get secure default_input_method 2>/dev/null", "popen")) << log();
    // Unset reads "null", which the overlay took as no IME extra.
    shell::setRules({{"settings get secure default_input_method", false, 0, "null\n"}}, 0);
    EXPECT_EQ(nanoseam::keyboards::defaultId(), "");
}

TEST_F(FirmwareAppsKbTest, ResetIsImeReset) {
    nanoseam::keyboards::reset();
    EXPECT_TRUE(ran("ime reset 2>/dev/null")) << log();
}

// PR 160 N8: input_method not up yet (first boot) is not a chosen keyboard: the caller tries again.
TEST_F(FirmwareAppsKbTest, SelectWithoutTheServiceFails) {
    shell::setRules({{"ime enable 'com.a/.Ime'", false, 0, "cmd: Can't find service: input_method\n"}}, 0);
    EXPECT_FALSE(nanoseam::keyboards::select("com.a/.Ime"));
}

}  // namespace
