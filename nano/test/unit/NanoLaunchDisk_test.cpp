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

// nanolaunch::volumePrefixLength and diskSpelling (item dolfix): a game's content URI spells its
// folders as the volume lists them. Apart from NanoLaunch_test, which needs the launch templates
// and NanoJson, so the repo's host tests can run these without an AOSP tree.

#include "NanoLaunch.h"
#include "nano_test_fs.h"

#include <sys/stat.h>

#include <cstring>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

using namespace nanolaunch;

TEST(NanoLaunchUri, VolumePrefixLength) {
    EXPECT_EQ(volumePrefixLength("/data/media/0/ROMs/gc/G.rvz"), strlen("/data/media/0/"));
    EXPECT_EQ(volumePrefixLength("/sdcard/ROMs/gc/G.rvz"), strlen("/sdcard/"));
    EXPECT_EQ(volumePrefixLength("/storage/emulated/0/ROMs/gc/G.rvz"), strlen("/storage/emulated/0/"));
    EXPECT_EQ(volumePrefixLength("/storage/1A2B-3C4D/Roms/G.rvz"), strlen("/storage/1A2B-3C4D/"));
    const std::string cube = "00000000-0000-0000-0000-000000000001";
    EXPECT_EQ(volumePrefixLength("/mnt/media_rw/" + cube + "/Roms/GameCube/G.rvz"),
              strlen("/mnt/media_rw/") + cube.size() + 1);
    for (const char* none : {"/storage/emulated/ROMs/G.rvz", "/storage/self/primary/ROMs/G.rvz", "/storage/",
                             "/storage//ROMs/G.rvz", "/storage/1A2B-3C4D", "/mnt/smb/x/G.rvz", "G.rvz", ""}) {
        EXPECT_EQ(volumePrefixLength(none), 0u) << none;
        EXPECT_EQ(diskSpelling(none), none) << none;
    }
}

// The owner's card in test 44: the GameCube scan folder spelled "ROMs/gamecube", the card's own
// folders "Roms/GameCube". The game's URI must spell them as the card does.
TEST(NanoLaunchUri, DiskSpellingFollowsTheFolders) {
    nanotest::TempDir tmp{"diskspelling"};
    const std::string root = tmp.path() + "/";
    ASSERT_EQ(0, mkdir((tmp / "Roms").c_str(), 0755));
    ASSERT_EQ(0, mkdir((tmp / "Roms/GameCube").c_str(), 0755));
    ASSERT_EQ(0, mkdir((tmp / "Roms/GameCube/Twin Snakes").c_str(), 0755));
    { std::ofstream o(tmp / "Roms/GameCube/F-Zero GX (USA).rvz"); }
    EXPECT_EQ(diskSpelling(root + "ROMs/gamecube/F-Zero GX (USA).rvz", root.size()),
              root + "Roms/GameCube/F-Zero GX (USA).rvz");
    EXPECT_EQ(diskSpelling(root + "roms/GAMECUBE/twin snakes/Disc 1.rvz", root.size()),
              root + "Roms/GameCube/Twin Snakes/Disc 1.rvz");
    // Spelled right already: unchanged. The file name stays as given.
    EXPECT_EQ(diskSpelling(root + "Roms/GameCube/f-zero gx (usa).rvz", root.size()),
              root + "Roms/GameCube/f-zero gx (usa).rvz");
    // From the first folder that is not there, the rest as given.
    EXPECT_EQ(diskSpelling(root + "ROMS/Wii/sub/G.rvz", root.size()), root + "Roms/Wii/sub/G.rvz");
    EXPECT_EQ(diskSpelling(root + "Other/gamecube/G.rvz", root.size()), root + "Other/gamecube/G.rvz");
    // "." and ".." are kept, and so is everything after them.
    EXPECT_EQ(diskSpelling(root + "roms/../roms/G.rvz", root.size()), root + "Roms/../roms/G.rvz");
    // Nothing before `keep` is touched, and a `keep` that does not end a folder changes nothing.
    EXPECT_EQ(diskSpelling(root + "ROMs/gamecube/G.rvz", root.size() - 1), root + "ROMs/gamecube/G.rvz");
    EXPECT_EQ(diskSpelling(root + "ROMs/G.rvz", 0), root + "ROMs/G.rvz");
    EXPECT_EQ(diskSpelling("ROMs/G.rvz", 100), "ROMs/G.rvz");
}

// On a volume that tells case apart (a host's, an ext4 drive), the exact name wins over a
// look-alike listed before it.
TEST(NanoLaunchUri, DiskSpellingPrefersTheExactName) {
    nanotest::TempDir tmp{"diskexact"};
    const std::string root = tmp.path() + "/";
    for (const char* d : {"ROMs", "roms", "Roms", "ROMs/gc", "roms/GC"})
        ASSERT_EQ(0, mkdir((tmp / d).c_str(), 0755)) << d;
    EXPECT_EQ(diskSpelling(root + "ROMs/gc/G.rvz", root.size()), root + "ROMs/gc/G.rvz");
    EXPECT_EQ(diskSpelling(root + "roms/GC/G.rvz", root.size()), root + "roms/GC/G.rvz");
    EXPECT_EQ(diskSpelling(root + "Roms/G.rvz", root.size()), root + "Roms/G.rvz");
}
