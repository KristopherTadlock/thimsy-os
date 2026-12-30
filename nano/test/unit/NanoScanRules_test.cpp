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

// Which folders of a drive the media and game scans pass by (NanoScanRules.h; linux/docs/programs.md 7.4).

#include "NanoScanRules.h"

#include <gtest/gtest.h>

using android::nanoscan::isLinuxFolder;
using android::nanoscan::passedBy;

TEST(NanoScanRulesTest, TheSystemsFoldersOfEveryDriveArePassedBy) {
    for (const char* drive : {"/storage/1A2B-3C4D", "/storage/emulated/0", "/storage/self/primary", "/sdcard",
                              "/data/media/0", "/mnt/media_rw/1A2B-3C4D", "/mnt/user/0/1A2B-3C4D"})
        for (const char* name : {"opt", "usr", "etc", "var"})
            EXPECT_TRUE(passedBy(std::string(drive) + "/Linux/" + name)) << drive << " " << name;
}

TEST(NanoScanRulesTest, CaseIsIgnored) {
    EXPECT_TRUE(passedBy("/storage/1A2B-3C4D/linux/OPT"));
    EXPECT_TRUE(passedBy("/storage/1A2B-3C4D/LINUX/Usr"));
}

TEST(NanoScanRulesTest, ThePlayersFoldersAreScanned) {
    for (const char* dir : {"/storage/1A2B-3C4D/Linux/home", "/storage/1A2B-3C4D/Linux/home/player/Music",
                            "/storage/1A2B-3C4D/Linux", "/storage/1A2B-3C4D/Linux/games",
                            "/storage/1A2B-3C4D/opt", "/storage/1A2B-3C4D/ROMs/var",
                            "/storage/1A2B-3C4D/ROMs/Linux/opt",    // not at the top of the drive
                            "/storage/1A2B-3C4D/Linux 2/opt", "/storage/1A2B-3C4D/Linux/optional", "opt", ""})
        EXPECT_FALSE(passedBy(dir)) << dir;
}

// A network share, or a drive, may itself be called Linux: what is in it is the player's.
TEST(NanoScanRulesTest, ADriveCalledLinuxIsScanned) {
    EXPECT_FALSE(passedBy("/storage/Linux/opt"));
    EXPECT_FALSE(passedBy("/mnt/shares/Linux/var"));
    EXPECT_TRUE(passedBy("/mnt/shares/Linux/Linux/var"));
}

TEST(NanoScanRulesTest, TheLinuxFolderItself) {
    EXPECT_TRUE(isLinuxFolder("/storage/1A2B-3C4D/Linux"));
    EXPECT_TRUE(isLinuxFolder("/storage/emulated/0/linux"));
    EXPECT_FALSE(isLinuxFolder("/storage/Linux"));
    EXPECT_FALSE(isLinuxFolder("/storage/1A2B-3C4D/ROMs/Linux"));
    EXPECT_FALSE(isLinuxFolder("/storage/1A2B-3C4D/Linux/home"));
}
