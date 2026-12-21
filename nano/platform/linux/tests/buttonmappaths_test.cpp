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

// Linux's ButtonMapPaths (ButtonMapPaths.h; CU-BMAP): player 1's event node from padd's key, Thimsy
// Gamepad's usual layout, and the readers' places from RetroArch's files and that pad. The readers
// themselves read these places in nano/test/unit/NanoButtonMapReaders_test.cpp (the Linux fixtures).

#include "ButtonMapPaths.h"

#include <linux/input.h>

#include <algorithm>
#include <string>

#include "compat_test_util.h"

namespace bm = nanolinux::buttonmap;

TEST(ButtonMapPaths, PlayerOneNode) {
    EXPECT_EQ("/dev/input/event7", bm::eventNodeOf("event7 5448:0001 Thimsy Gamepad"));
    EXPECT_EQ("/dev/input/event12", bm::eventNodeOf("/dev/input/event12 5448:0001 Thimsy Gamepad"));
    EXPECT_EQ("", bm::eventNodeOf(""));
    EXPECT_EQ("", bm::eventNodeOf("/tmp/event3 1:2 x"));
    EXPECT_EQ("", bm::eventNodeOf("eventx 1:2 x"));
    EXPECT_EQ("", bm::eventNodeOf("/dev/input/event 1:2 x"));
    EXPECT_EQ("", bm::eventNodeOf("/dev/input/event99999 1:2 x"));
}

TEST(ButtonMapPaths, ThimsyGamepadsUsualLayout) {
    const bm::PadCodes p = bm::defaultPadCodes();
    EXPECT_TRUE(std::is_sorted(p.keys.begin(), p.keys.end()));
    EXPECT_TRUE(std::is_sorted(p.abs.begin(), p.abs.end()));
    for (int k : {BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE,
                  BTN_THUMBL, BTN_THUMBR})
        EXPECT_NE(p.keys.end(), std::find(p.keys.begin(), p.keys.end(), k)) << k;
    for (int a : {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_HAT0X, ABS_HAT0Y})
        EXPECT_NE(p.abs.end(), std::find(p.abs.begin(), p.abs.end(), a)) << a;
    EXPECT_EQ(0x5448, p.dev.vendor);
    EXPECT_EQ("Thimsy Gamepad", p.dev.name);
}

TEST(ButtonMapPaths, PlacesBesideTheLaunchConfig) {
    nanoplat::RetroArchFiles ra;
    ra.defaultConfig = "/storage/.config/retroarch/retroarch.cfg";
    ra.launchConfig = ra.defaultConfig;
    ra.defaultConfigDir = "/storage/.config/retroarch/config";
    ra.raw = [](const std::string& p) { return p.compare(0, 2, "~/") == 0 ? "/storage" + p.substr(1) : p; };
    const android::bmap::ReaderPaths p = bm::pathsFor(ra, bm::defaultPadCodes(), "/usr/lib/libretro");
    EXPECT_TRUE(p.plainPaths);
    EXPECT_EQ("/storage/.config/retroarch/retroarch.cfg", p.raLaunchConfig);
    EXPECT_EQ("/storage/.config/retroarch/config", p.raConfigDir);
    EXPECT_EQ("/run/thimsy/input/autoconfig", p.raAutoconfigDir);   // padd's, not beside the config
    EXPECT_EQ("/storage/.config/retroarch/saves", p.raSavesDir);
    EXPECT_EQ("/storage/.config/retroarch/playlists/builtin/content_history.lpl", p.raHistory);
    EXPECT_EQ("udev", p.raJoypadDriver);
    EXPECT_EQ("/usr/lib/libretro", p.raCoreDir);
    EXPECT_EQ("_libretro.so", p.raCoreSuffix);
    EXPECT_EQ(std::string(bm::kCoreCommitDir), p.raCoreCommitDir);
    ASSERT_TRUE((bool)p.raRaw);
    EXPECT_EQ("/storage/.config/retroarch/remaps", p.raRaw("~/.config/retroarch/remaps"));
    EXPECT_EQ("/storage/x", p.raRaw("/storage/x"));
    EXPECT_FALSE(p.padKeys.empty());
    EXPECT_EQ("Thimsy Gamepad", p.padDev.name);
    EXPECT_TRUE(p.sdlPads);
    EXPECT_EQ("/storage/.config/ppsspp", p.ppssppMemstick);
    EXPECT_EQ("/storage/.config/scummvm/scummvm.ini", p.scummvmIni);
    EXPECT_EQ("/storage/.config/drastic/config/drastic.cfg", p.drasticCfg);
    EXPECT_EQ("/storage/.config/seedlessds", p.seedlessData);   // parity-17: SeedlessDS's definition's config.home
    EXPECT_EQ("ports", p.portsSystem);
}

// A launcher with no default config folder still gets RetroArch's own: config/ beside the config.
TEST(ButtonMapPaths, ConfigFolderFallsBackBesideTheConfig) {
    nanoplat::RetroArchFiles ra;
    ra.launchConfig = "/storage/.config/retroarch/retroarch.cfg";
    const android::bmap::ReaderPaths p = bm::pathsFor(ra, bm::defaultPadCodes(), "/usr/lib/libretro");
    EXPECT_EQ("/storage/.config/retroarch/config", p.raConfigDir);
    EXPECT_EQ("/storage/.config/retroarch/retroarch.cfg", p.raLaunchConfig);
    EXPECT_FALSE((bool)p.raRaw);
}

// RetroArch reads the launcher's ra-autoconfig, links to padd's profile and the shipped set
// (CU-LAUNCH-NANO-9); the reader follows no link, so it reads the folder the matching link leads to:
// padd's for Thimsy Gamepad, the shipped set's for an external pad as player 1.
TEST(ButtonMapPaths, AutoconfigFolderOfThePlayerOnePad) {
    nanoplat::RetroArchFiles ra;
    ra.launchConfig = "/storage/.config/retroarch/retroarch.cfg";
    EXPECT_EQ("/run/thimsy/input/autoconfig",
              bm::pathsFor(ra, bm::defaultPadCodes(), "/usr/lib/libretro").raAutoconfigDir);
    bm::PadCodes xbox = bm::defaultPadCodes();
    xbox.dev.vendor = 0x045e;
    xbox.dev.product = 0x0b13;
    xbox.dev.name = "Xbox Wireless Controller";
    EXPECT_EQ("/usr/share/retroarch/autoconfig/udev",
              bm::pathsFor(ra, xbox, "/usr/lib/libretro").raAutoconfigDir);
}

// The config the map reads is the one the launches pass; without one, RetroArch's default config.
TEST(ButtonMapPaths, LaunchConfigBeforeTheDefault) {
    nanoplat::RetroArchFiles ra;
    ra.defaultConfig = "/storage/.config/retroarch/retroarch.cfg";
    ra.launchConfig = "/run/thimsy/retroarch-launch.cfg";
    EXPECT_EQ("/run/thimsy/retroarch-launch.cfg",
              bm::pathsFor(ra, bm::defaultPadCodes(), "/usr/lib/libretro").raLaunchConfig);
    ra.launchConfig.clear();
    EXPECT_EQ("/storage/.config/retroarch/retroarch.cfg",
              bm::pathsFor(ra, bm::defaultPadCodes(), "/usr/lib/libretro").raLaunchConfig);
}
