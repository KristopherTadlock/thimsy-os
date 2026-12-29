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

// The search for the systems' folders (NanoRomFolders.h, BOOT-1S): each folder is read once, and the answers
// are the ones readdir and stat give, on a made drive.

#include <gtest/gtest.h>

#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <vector>

#include "NanoRomFolders.h"

using android::RomFolders;

namespace {
bool statDir(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// The search as it was: the folder read again for each name.
std::string findByReading(const std::string& parent, const std::string& target) {
    DIR* d = opendir(parent.c_str());
    if (!d) return "";
    std::string out;
    while (struct dirent* e = readdir(d))
        if (strcasecmp(e->d_name, target.c_str()) == 0) { out = parent + "/" + e->d_name; break; }
    closedir(d);
    return out;
}

class RomFoldersTest : public ::testing::Test {
protected:
    void SetUp() override {
        char t[] = "/tmp/nano_romfolders_XXXXXX";
        ASSERT_NE(mkdtemp(t), nullptr);
        top = t;
        for (const char* d : {"/card", "/card/Roms", "/card/Roms/SNES", "/card/Roms/psx", "/card/Roms/Pok\xc3\xa9mon",
                              "/card/gba", "/usb", "/usb/ROMs", "/usb/ROMs/GameBoy", "/empty"})
            ASSERT_EQ(mkdir((top + d).c_str(), 0755), 0) << d;
        FILE* f = fopen((top + "/card/Roms/nes").c_str(), "w");   // a file with a system's name
        ASSERT_NE(f, nullptr);
        fclose(f);
        ASSERT_EQ(symlink("psx", (top + "/card/Roms/ps1").c_str()), 0);
        ASSERT_EQ(symlink("nowhere", (top + "/card/Roms/gone").c_str()), 0);
    }
    void TearDown() override {
        chmod((top + "/usb").c_str(), 0755);
        if (!top.empty()) EXPECT_EQ(system(("rm -rf '" + top + "'").c_str()), 0);
    }
    std::string top;
};
}  // namespace

TEST_F(RomFoldersTest, TheSameAnswersAsReadingAndAskingEachTime) {
    RomFolders look;
    for (const char* parent : {"", "/card", "/card/Roms", "/usb", "/usb/ROMs", "/empty", "/missing", "/card/Roms/nes"})
        for (const char* name : {"ROMs", "roms", "Roms", "snes", "SNES", "psx", "PSX", "ps1", "gone", "nes", "NES", "gba",
                                 "gameboy", "Pok\xc3\xa9mon", "POK\xc3\x89MON", ".", "..", "x.", "PSX~1"}) {
            const std::string p = top + parent;
            EXPECT_EQ(look.find(p, name), findByReading(p, name)) << p << " " << name;
            EXPECT_EQ(look.isDir(p + "/" + name), statDir(p + "/" + name)) << p << " " << name;
        }
}

TEST_F(RomFoldersTest, OddPathsAreAskedFor) {
    RomFolders look;
    for (const std::string& p : {std::string(), std::string("/"), std::string("/tmp"), std::string("tmp"), top + "/card/",
                                 top + "/card//Roms", top + "/card/./Roms", top + "/usb/../card"})
        EXPECT_EQ(look.isDir(p), statDir(p)) << p;
}

TEST_F(RomFoldersTest, AFolderIsReadOnce) {
    RomFolders look;
    for (int system = 0; system < 40; system++) {
        look.find(top + "/card", "ROMs");
        look.find(top + "/card/Roms", "system" + std::to_string(system));
        look.isDir(top + "/card/Roms/system" + std::to_string(system));
        look.isDir(top + "/missing/system" + std::to_string(system));
    }
    EXPECT_EQ(look.foldersRead(), 3);
}

// A card swapped, a folder made or deleted: the next look, a new RomFolders, sees the drives as they are.
TEST_F(RomFoldersTest, TheNextLookSeesTheChange) {
    RomFolders before;
    EXPECT_TRUE(before.isDir(top + "/card/Roms/SNES"));
    EXPECT_FALSE(before.isDir(top + "/card/Roms/n64"));
    ASSERT_EQ(rmdir((top + "/card/Roms/SNES").c_str()), 0);
    ASSERT_EQ(mkdir((top + "/card/Roms/N64").c_str(), 0755), 0);
    RomFolders after;
    EXPECT_FALSE(after.isDir(top + "/card/Roms/SNES"));
    EXPECT_EQ(after.find(top + "/card/Roms", "snes"), "");
    EXPECT_EQ(after.find(top + "/card/Roms", "n64"), top + "/card/Roms/N64");
}

TEST_F(RomFoldersTest, AFolderThatCannotBeListedIsStillAsked) {
    if (geteuid() == 0) GTEST_SKIP() << "root lists every folder";
    ASSERT_EQ(chmod((top + "/usb").c_str(), 0111), 0);
    RomFolders look;
    EXPECT_TRUE(look.isDir(top + "/usb/ROMs"));
    EXPECT_FALSE(look.isDir(top + "/usb/none"));
    EXPECT_EQ(look.find(top + "/usb", "roms"), "");
}

TEST_F(RomFoldersTest, TheSharesAreReadOnce) {
    RomFolders look;
    int reads = 0;
    const auto read = [&] { reads++; return std::vector<std::string>{"nas"}; };
    EXPECT_EQ(look.shares(read), (std::vector<std::string>{"nas"}));
    EXPECT_EQ(look.shares(read), (std::vector<std::string>{"nas"}));
    EXPECT_EQ(reads, 1);
}
