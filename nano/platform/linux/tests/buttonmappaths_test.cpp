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
#include "Launcher.h"

#include <linux/input.h>

#include <algorithm>
#include <memory>
#include <set>
#include <string>

#include <cutils/properties.h>

#include "NanoPadStandard.h"
#include "NanoPlatform.h"
#include "compat_test_util.h"
#include "platform/seams/ButtonMapPaths.h"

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
    EXPECT_EQ("/storage/.config/yabasanshiro2/keymap_v2.json", p.yabasanshiro2Keymap);
    EXPECT_EQ("/storage/.config/seedlessds", p.seedlessData);   // parity-17: SeedlessDS's definition's config.home
    EXPECT_TRUE(p.seedlessBoundTriggerIsNoShoulder);            // CU-SEEDLESS-LINUX-4
    EXPECT_EQ("/storage/.local/share/joey64/files", p.joey64Files);   // joey64.json's JOEY64_HOME + /files
    EXPECT_EQ("/storage/.local/share/hakux/files", p.hakuxFiles);     // hakux.json's HAKUX_HOME + /files
    EXPECT_EQ("ports", p.portsSystem);
}

// padd presses the hotkeys' L2/R2 for a pad whose triggers are axes only (CU-PARITY-10), so the map's
// rows and the Button Map Button name them there.
TEST(ButtonMapPaths, HotkeysTakeAxisOnlyTriggers) {
    EXPECT_TRUE(nanoseam::axisTriggerHotkeys());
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

// Flycast's and Mupen64Plus' places (CU-PARITY-11): from the definitions when they name them,
// the layout's constants otherwise. The other standalones' places come from the definitions too.
TEST(ButtonMapPaths, StandalonePlacesFromTheDefinitions) {
    nanoplat::RetroArchFiles ra;
    ra.launchConfig = "/storage/.config/retroarch/retroarch.cfg";
    std::vector<android::nanoemudefs::Definition> defs;
    auto def = [&defs](const char* id) {
        defs.push_back(android::nanoemudefs::Definition());
        defs.back().id = id;
        return &defs.back();
    };
    def("flycast")->configHome = "/home/games/flycast";
    def("mupen64plus")->configMain = "/home/games/m64/mupen64plus.cfg";
    defs.back().launch.push_back(android::nanoemudefs::LinuxLaunch());
    defs.back().launch[0].argv = {"mupen64plus", "--datadir", "/opt/m64/data"};
    def("ppsspp")->configHome = "/home/games/ppsspp";
    def("scummvm")->configMain = "/home/games/scummvm.ini";
    def("yabasanshiro2")->configHome = "/home/games/yaba";
    def("seedlessds")->configHome = "/home/games/seedless/";   // a slash at its end is not doubled
    def("joey64")->configHome = "/home/games/joey64/";
    def("hakux")->configHome = "/home/games/hakux";
    const android::bmap::ReaderPaths p = bm::pathsFor(ra, bm::defaultPadCodes(), "/usr/lib/libretro", defs);
    EXPECT_EQ("/home/games/flycast", p.flycastHome);
    EXPECT_EQ("/etc/flycast/mappings", p.flycastSystemMappings);
    EXPECT_EQ("/home/games/m64/mupen64plus.cfg", p.m64Cfg);
    EXPECT_EQ("/opt/m64/data", p.m64DataDir);
    EXPECT_EQ("/home/games/ppsspp", p.ppssppMemstick);
    EXPECT_EQ("/home/games/scummvm.ini", p.scummvmIni);
    EXPECT_EQ("/home/games/yaba/keymap_v2.json", p.yabasanshiro2Keymap);
    EXPECT_EQ("/home/games/seedless", p.seedlessData);
    EXPECT_EQ("/home/games/joey64/files", p.joey64Files);
    EXPECT_EQ("/home/games/hakux/files", p.hakuxFiles);
    const android::bmap::ReaderPaths q = bm::pathsFor(ra, bm::defaultPadCodes(), "/usr/lib/libretro");
    EXPECT_EQ("/storage/.config/flycast", q.flycastHome);
    EXPECT_EQ("/etc/flycast/mappings", q.flycastSystemMappings);
    EXPECT_EQ("/storage/.config/mupen64plus/mupen64plus.cfg", q.m64Cfg);
    EXPECT_EQ("/usr/share/mupen64plus", q.m64DataDir);
    EXPECT_EQ("/storage/.config/yabasanshiro2/keymap_v2.json", q.yabasanshiro2Keymap);
    EXPECT_EQ("/storage/.config/seedlessds", q.seedlessData);
    EXPECT_EQ("/storage/.local/share/joey64/files", q.joey64Files);
}

// thimsy-padd runs Browser Mode with nothing to turn on but Controller Bindings, on buttons by position.
TEST(ButtonMapPaths, TheBrowserControlsArePadds) {
    nanoplat::RetroArchFiles ra;
    ra.launchConfig = "/storage/.config/retroarch/retroarch.cfg";
    EXPECT_TRUE(bm::pathsFor(ra, bm::defaultPadCodes(), "/usr/lib/libretro").browserPadAlways);
    EXPECT_FALSE(android::bmap::ReaderPaths().browserPadAlways);   // Android: gammapad's
}

// The pad in hand is always player 1's device: its node by name, never another player's though they share
// the identity.
TEST(ButtonMapPaths, PlayerOnesNodeAmongThePlayers) {
    const std::vector<std::string> players = {"event9 5448:0001 Thimsy Gamepad", "event10 5448:0001 Thimsy Player 2",
                                              "event20 5448:0001 Thimsy Player 12"};
    EXPECT_EQ("/dev/input/event9", bm::nodeForBmapDev("5448:0001::Thimsy Gamepad", players));
    EXPECT_EQ("/dev/input/event10", bm::nodeForBmapDev("5448:0001::Thimsy Player 2", players));
    // padd says which of player 1's pads pressed the chord: the node is the same.
    EXPECT_EQ("/dev/input/event9", bm::nodeForBmapDev("5448:0001:ext:Thimsy Gamepad", players));
    EXPECT_EQ("/dev/input/event9", bm::nodeForBmapDev("5448:0001:builtin:Thimsy Gamepad", players));
}

// bmap_dev names a padd device by its ids and name (CU-PARITY-11); one with no node, an unknown pad and no
// bmap_dev fall back to player 1's.
TEST(ButtonMapPaths, NodeOfThePadInHand) {
    const std::vector<std::string> players = {"- 5448:0001 Thimsy Gamepad",
                                              "event9 045e:028e Microsoft X-Box 360 pad"};
    EXPECT_EQ("/dev/input/event9", bm::nodeForBmapDev("045e:028e::Microsoft X-Box 360 pad", players));
    EXPECT_EQ("", bm::nodeForBmapDev("5448:0001::Thimsy Gamepad", players));   // merged: no node
    EXPECT_EQ("", bm::nodeForBmapDev("1234:5678::Some Pad", players));
    EXPECT_EQ("", bm::nodeForBmapDev("", players));
    // padd cuts a long name short in bmap_dev; the player value's name starts with it.
    EXPECT_EQ("/dev/input/event9", bm::nodeForBmapDev("045e:028e::Microsoft X-Box 360", players));
    EXPECT_EQ("", bm::nodeForBmapDev("045e:028e::Microsoft X-Box 370 pad", players));
}

// The key is read by Nano's one parser (bmap::parseDeviceId): what it refuses names no pad here either.
TEST(ButtonMapPaths, AMalformedDeviceNamesNoPad) {
    const std::vector<std::string> players = {"event7 0000:0011 Pad", "event8 zz:0012 Pad"};
    EXPECT_EQ("/dev/input/event7", bm::nodeForBmapDev("0000:0011::Pad", players));
    EXPECT_EQ("", bm::nodeForBmapDev("zz:11:x:Pad", players));       // no hex digits: not vendor 0
    EXPECT_EQ("", bm::nodeForBmapDev("0:11zz:x:Pad", players));
    EXPECT_EQ("", bm::nodeForBmapDev("12345:11::Pad", players));     // past 16 bits
    EXPECT_EQ("", bm::nodeForBmapDev("0:12::Pad", players));         // the player's own ids are malformed
    EXPECT_EQ("", bm::nodeForBmapDev("0000:0011::", players));       // no name
    EXPECT_EQ("", bm::nodeForBmapDev("0000:0011:x", players));       // no name field
}

// The names printed on the handheld's buttons are device.json's, by button: the RG ARC's right stick click
// is its C button. A code that is no pad button, and a button device.json does not name, have none.
TEST(ButtonMapPaths, PrintedNamesOfTheHandheldsButtons) {
    compat_test::ScratchDir store;
    std::string err;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(store, false), &err)) << err;
    ASSERT_EQ(0, property_set("ro.thimsy.device.button_label.BTN_SOUTH", "B"));
    ASSERT_EQ(0, property_set("ro.thimsy.device.button_label.BTN_THUMBR", "C"));
    EXPECT_EQ("B", nanoseam::builtInButtonLabel(BTN_SOUTH));
    EXPECT_EQ("C", nanoseam::builtInButtonLabel(BTN_THUMBR));
    EXPECT_EQ("", nanoseam::builtInButtonLabel(BTN_EAST));
    EXPECT_EQ("", nanoseam::builtInButtonLabel(KEY_VOLUMEUP));
    // Every button of a standard pad has a key of its own.
    std::set<std::string> keys;
    for (const android::bmap::StandardButton& b : android::bmap::kStandardButtons) keys.insert(bm::buttonLabelKey(b.evdev));
    EXPECT_EQ(13u, keys.size());
    EXPECT_EQ(0u, keys.count(""));
}

// The RG ARC's own A, B, X and Y reach every program but RetroArch by their print; no other handheld's do.
TEST(ButtonMapPaths, OnlyTheRgArcsButtonsAreGivenByPrint) {
    std::unique_ptr<nanoplat::Platform> platform(new nanoplat::Platform());   // the function asks its launcher
    platform->launcher = nanolinux::launcher::create(nullptr, nanolinux::launcher::Options());
    nanoplat::install(std::move(platform));
    for (const char* layout : {"nintendo", "xbox", "saturn"}) {
        compat_test::ScratchDir store;
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(store, false), &err)) << err;
        ASSERT_EQ(0, property_set("ro.thimsy.device.face_layout", layout)) << layout;
        android::bmap::ReaderPaths p;
        nanoseam::buttonMapPaths(&p);
        EXPECT_EQ(std::string(layout) == "saturn", p.facesByPrint) << layout;
    }
}

// No trigger axes in the usual layout: the shipped devices have none (merge room).
TEST(ButtonMapPaths, UsualLayoutHasNoTriggerAxes) {
    const bm::PadCodes p = bm::defaultPadCodes();
    EXPECT_EQ(p.abs.end(), std::find(p.abs.begin(), p.abs.end(), ABS_Z));
    EXPECT_EQ(p.abs.end(), std::find(p.abs.begin(), p.abs.end(), ABS_RZ));
    EXPECT_NE(p.keys.end(), std::find(p.keys.begin(), p.keys.end(), BTN_TL2));
    EXPECT_NE(p.keys.end(), std::find(p.keys.begin(), p.keys.end(), BTN_TR2));
}
