/*
 * Copyright (C) 2026 GammaOS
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

// nanolaunch::plainAppComponent, plainAppIntentTabbed and plainAppActCommand (item flycastapp52-1):
// opening an app itself (Applications, Android Games, the second screen's list) is started by the
// component the app's games are started with, where the app has an entry, and by Android's launcher
// activity for the package otherwise.

#include "NanoLaunch.h"

#include <string>

#include <gtest/gtest.h>

using namespace nanolaunch;

TEST(NanoPlainApp, FlycastIsOpenedByTheComponentItsGamesUse) {
    EXPECT_EQ(plainAppComponent("com.flycast.emulator"), "com.flycast.emulator/com.flycast.emulator.MainActivity");
    EXPECT_TRUE(isValidComponent(plainAppComponent("com.flycast.emulator")));
    EXPECT_EQ(plainAppIntentTabbed("com.flycast.emulator"),
              "-n\tcom.flycast.emulator/com.flycast.emulator.MainActivity\t-a\tandroid.intent.action.MAIN"
              "\t-c\tandroid.intent.category.LAUNCHER");
}

TEST(NanoPlainApp, OtherAppsKeepTheLauncherLookup) {
    for (const char* pkg : {"org.ppsspp.ppsspp", "com.retroarch.aarch64", "com.brave.browser", "", "com.flycast"}) {
        EXPECT_EQ(plainAppComponent(pkg), "") << pkg;
        EXPECT_EQ(plainAppIntentTabbed(pkg), "") << pkg;
        const std::string c = plainAppActCommand(pkg);
        EXPECT_NE(c.find("cmd package resolve-activity --brief"), std::string::npos) << pkg;
        EXPECT_NE(c.find("android.intent.category.LAUNCHER"), std::string::npos) << pkg;
        EXPECT_EQ(c.find("ACT='"), std::string::npos) << pkg;
    }
    EXPECT_NE(plainAppActCommand("org.ppsspp.ppsspp").find("'org.ppsspp.ppsspp'"), std::string::npos);
}

TEST(NanoPlainApp, TheShellCommandNamesTheComponentWithoutALookup) {
    const std::string c = plainAppActCommand("com.flycast.emulator");
    EXPECT_EQ(c, "ACT='com.flycast.emulator/com.flycast.emulator.MainActivity'; ");
    EXPECT_EQ(c.find("resolve-activity"), std::string::npos);
}

// The overlay's start of an app itself: the Applications list, and a game of a Custom Package with neither
// an Intent Template nor Launch Args, which opens the app's own screen as it does from the home.
TEST(NanoPlainApp, TheStartCommandStartsWhatTheLookupNames) {
    const std::string start = "case \"$ACT\" in */*) am start -n \"$ACT\" 2>/dev/null;; esac";
    EXPECT_EQ(plainAppStartCommand("com.flycast.emulator"),
              "ACT='com.flycast.emulator/com.flycast.emulator.MainActivity'; " + start);
    EXPECT_EQ(plainAppStartCommand("org.ppsspp.ppsspp"), plainAppActCommand("org.ppsspp.ppsspp") + start);
}

// review52: a YabaSanshiro 2 choice saved before build 52 (a system's intentTemplate, a game's own
// emulator, a Recently Played row) still names FileNameUri, which the free app refuses: brought up to
// FileNameEx where it is read. The Pro app's FileNameUri {file.uri} and other emulators stay.
TEST(NanoYaba2Intent, AnOldFreeAppChoiceTakesFileNameEx) {
    const std::string tail = " --activity-clear-task --activity-clear-top --activity-no-history";
    std::string system = "-n org.devmiyax.yabasanshioro2/org.uoyabause.android.Yabause -a android.intent.action.VIEW"
                         " -e org.uoyabause.android.FileNameUri {file.path}" + tail;
    EXPECT_TRUE(migrateYaba2Intent(&system));
    EXPECT_EQ(system, "-n org.devmiyax.yabasanshioro2/org.uoyabause.android.Yabause -a android.intent.action.VIEW"
                      " -e org.uoyabause.android.FileNameEx {file.path}" + tail);
    EXPECT_FALSE(migrateYaba2Intent(&system));   // once only: a current template is left as it is
    // A game's own emulator, the extra before the action.
    std::string game = "-n org.devmiyax.yabasanshioro2/org.uoyabause.android.Yabause"
                       " -e org.uoyabause.android.FileNameUri {file.path} -a android.intent.action.VIEW";
    EXPECT_TRUE(migrateYaba2Intent(&game));
    EXPECT_NE(game.find("-e org.uoyabause.android.FileNameEx {file.path}"), std::string::npos);
    EXPECT_EQ(game.find("FileNameUri"), std::string::npos);
}

TEST(NanoYaba2Intent, TheProAppAndOtherEmulatorsStay) {
    const std::string pro = "-n org.devmiyax.yabasanshioro2.pro/org.uoyabause.android.Yabause -a android.intent.action.MAIN"
                            " -e org.uoyabause.android.FileNameUri {file.uri} --activity-clear-task";
    std::string t = pro;
    EXPECT_FALSE(migrateYaba2Intent(&t));
    EXPECT_EQ(t, pro);
    // The Pro package with a path extra is not the free app either.
    const std::string proPath = "-n org.devmiyax.yabasanshioro2.pro/org.uoyabause.android.Yabause"
                                " -e org.uoyabause.android.FileNameUri {file.path}";
    t = proPath;
    EXPECT_FALSE(migrateYaba2Intent(&t));
    EXPECT_EQ(t, proPath);
    const std::string other = "-n org.uoyabause.android/org.uoyabause.android.Yabause -a android.intent.action.VIEW"
                              " -e org.uoyabause.android.FileNameUri {file.path}";
    t = other;
    EXPECT_FALSE(migrateYaba2Intent(&t));
    EXPECT_EQ(t, other);
    t.clear();
    EXPECT_FALSE(migrateYaba2Intent(&t));
    EXPECT_FALSE(migrateYaba2Intent(nullptr));
}
