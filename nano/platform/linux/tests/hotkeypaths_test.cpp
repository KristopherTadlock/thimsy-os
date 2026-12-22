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

// Linux's HotkeyPaths (HotkeyPaths.h, CU-W40-D2-2): the folders padd's hotkey router reads, the user's
// last so it wins in Nano's loader, and the user's left out in safe mode.

#include "HotkeyPaths.h"

#include <cutils/properties.h>

#include <string>
#include <utility>
#include <vector>

#include "compat_test_util.h"
#include "platform/seams/HotkeyPaths.h"

namespace hp = nanolinux::hotkeypaths;

TEST(HotkeyPaths, TheImagesThenTheUsers) {
    EXPECT_EQ(hp::dirsFor(false),
              (std::vector<std::string>{"/usr/share/thimsy/hotkeys", "/storage/.config/thimsy/hotkeys"}));
}

TEST(HotkeyPaths, SafeModeReadsOnlyTheImages) {
    EXPECT_EQ(hp::dirsFor(true), (std::vector<std::string>{"/usr/share/thimsy/hotkeys"}));
}

// The key is read from a property store of the test's own (the default one may not be writable).
class HotkeyPathsStore : public compat_test::StoreTest {};

TEST_F(HotkeyPathsStore, TheSeamFollowsTheSafeModeKey) {
    property_set("sys.thimsy.safe_mode", "");
    EXPECT_EQ(nanoseam::hotkeyProfileDirs().size(), 2u);
    property_set("sys.thimsy.safe_mode", "1");
    EXPECT_EQ(nanoseam::hotkeyProfileDirs(), (std::vector<std::string>{"/usr/share/thimsy/hotkeys"}));
    property_set("sys.thimsy.safe_mode", "");
}

// padd reads the same two folders (linux/src/thimsy-padd/src/core/HotkeyRouter.h): one place each,
// so a test here holds them together.
TEST(HotkeyPaths, TheSameFoldersAsPadd) {
    EXPECT_STREQ(hp::kShippedDir, "/usr/share/thimsy/hotkeys");
    EXPECT_STREQ(hp::kUserDir, "/storage/.config/thimsy/hotkeys");
}

// SYNC54 slice 3: the launch-time run is kept to the definitions' config homes on Linux, so
// the overlays' rules (all under these two, test_hotkey_profiles.py: Joey64's in the second)
// run before a first game; the Android-file steps stay off.
TEST(HotkeyPaths, LaunchRootsAreTheConfigHomes) {
    EXPECT_EQ(nanoseam::hotkeyLaunchRoots(),
              (std::vector<std::string>{"/storage/.config/", "/storage/.local/share/"}));
    EXPECT_FALSE(nanoseam::hotkeyAndroidEmulatorFiles());
}

// owner54-6 (CU-SYNC56-4): no shader copy on Linux. Its RetroArch rules name the files the retroarch
// package installs (shaders_glsl/thimsy), so provisioning makes no GammaShader folder and copies nothing.
TEST(HotkeyPaths, NoShaderCopy) {
    const std::pair<std::string, std::string> copy = nanoseam::hotkeyShaderCopy();
    EXPECT_EQ(copy.first, "");
    EXPECT_EQ(copy.second, "");
}
