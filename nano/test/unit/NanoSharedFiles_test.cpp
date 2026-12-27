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

// NanoSharedFiles.h: files Nano writes, reads and moves in folders that games may write too.

#include "../../NanoSharedFiles.h"

#include <gtest/gtest.h>

#include <errno.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

namespace {

class SharedFiles : public ::testing::Test {
 protected:
    void SetUp() override {
        const char* t = getenv("TMPDIR");
        const std::string tmpl = std::string(t != nullptr && *t != 0 ? t : "/tmp") + "/nano-shared-XXXXXX";
        std::vector<char> made(tmpl.begin(), tmpl.end());
        made.push_back('\0');
        ASSERT_NE(mkdtemp(made.data()), nullptr);
        char real[PATH_MAX];   // as the kernel names it, whatever TMPDIR's links are
        ASSERT_NE(realpath(made.data(), real), nullptr);
        base_ = real;
        art_ = base_ + "/art";
        settings_ = base_ + "/settings";
        ASSERT_EQ(mkdir(art_.c_str(), 0770), 0);
        ASSERT_EQ(mkdir(settings_.c_str(), 0770), 0);
        roots_ = nanoshared::privateRoots();
        nanoshared::privateRoots().push_back(settings_);
    }
    void TearDown() override {
        nanoshared::privateRoots() = roots_;
        const std::string rm = "rm -rf '" + base_ + "'";
        if (system(rm.c_str()) != 0) perror("rm");
    }
    void put(const std::string& path, const std::string& text) {
        FILE* f = fopen(path.c_str(), "wb");
        ASSERT_NE(f, nullptr);
        EXPECT_EQ(fwrite(text.data(), 1, text.size(), f), text.size());
        fclose(f);
    }
    std::string slurp(const std::string& path) {
        std::string s;
        if (FILE* f = fopen(path.c_str(), "rb")) {
            int c;
            while ((c = fgetc(f)) != EOF) s.push_back(static_cast<char>(c));
            fclose(f);
        }
        return s;
    }
    void link(const std::string& to, const std::string& at) { ASSERT_EQ(symlink(to.c_str(), at.c_str()), 0); }
    bool there(const std::string& path) {
        struct stat st;
        return lstat(path.c_str(), &st) == 0;
    }
    bool isFile(const std::string& path) {
        struct stat st;
        return lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
    }
    std::string base_, art_, settings_;
    std::vector<std::string> roots_;
};

}  // namespace

TEST(SharedPaths, WhatAPathMayLeadTo) {
    using nanoshared::mayLeadTo;
    // Shared folders lead to one another as they like (Move to SD card's links).
    EXPECT_TRUE(mayLeadTo("/storage/emulated/0/Roms", "/storage/1234-ABCD/Roms"));
    EXPECT_TRUE(mayLeadTo("/sdcard/Roms", "/storage/emulated/0/Roms"));
    EXPECT_TRUE(mayLeadTo("/storage/emulated/0/a", "/data/media/0/a"));   // Android's
    // Never into the settings or the run folder.
    EXPECT_FALSE(mayLeadTo("/storage/emulated/0/art", "/run/thimsy/props"));
    EXPECT_FALSE(mayLeadTo("/storage/emulated/0/art", "/storage/.config/thimsy"));
    EXPECT_FALSE(mayLeadTo("/storage/1234-ABCD/art", "/storage/.config/thimsy/data/system"));
    EXPECT_FALSE(mayLeadTo("/data/media/0/art", "/storage/.config/thimsy/ssh"));
    // Nano's own files are there and it names them so (/data is a link on Linux).
    EXPECT_TRUE(mayLeadTo("/data/system/nano_scrape", "/storage/.config/thimsy/data/system/nano_scrape"));
    EXPECT_TRUE(mayLeadTo("/storage/.config/thimsy/syncthing", "/storage/.config/thimsy/syncthing"));
    EXPECT_TRUE(mayLeadTo("/run/thimsy/update", "/run/thimsy/update"));
    // Said, but not meant; and names that only start the same.
    EXPECT_FALSE(mayLeadTo("/data/../storage/emulated/0/x", "/run/thimsy/props"));
    EXPECT_FALSE(mayLeadTo("/database/x", "/run/thimsy/props"));
    EXPECT_TRUE(mayLeadTo("/storage/emulated/0/x", "/runtime/x"));
    EXPECT_TRUE(mayLeadTo("/storage/emulated/0/x", "/storage/.config/thimsy-other"));
}

TEST_F(SharedFiles, AFileIsReplacedWhole) {
    put(art_ + "/a.png", "old");
    ASSERT_TRUE(nanoshared::replaceFile(art_ + "/a.png", "new", 0600, true));
    EXPECT_EQ(slurp(art_ + "/a.png"), "new");
    EXPECT_FALSE(there(art_ + "/a.png.tmp"));
    EXPECT_FALSE(nanoshared::replaceFile(base_ + "/none/a.png", "new", 0600, true));
    EXPECT_FALSE(nanoshared::replaceFile(art_ + "/", "new", 0600, true));
}

TEST_F(SharedFiles, ALinkUnderTheTemporaryNameIsNotFollowed) {
    put(settings_ + "/props", "theirs");
    link(settings_ + "/props", art_ + "/a.png.tmp");
    put(art_ + "/picked", "a game's bytes");
    ASSERT_TRUE(nanoshared::copyFile(art_ + "/picked", art_ + "/a.png"));
    EXPECT_EQ(slurp(settings_ + "/props"), "theirs");
    EXPECT_EQ(slurp(art_ + "/a.png"), "a game's bytes");
    EXPECT_TRUE(isFile(art_ + "/a.png"));
    // A name that is known beforehand, for a file whose growth is looked at.
    link(settings_ + "/props", art_ + "/b.png.part");
    nanoshared::NewFile f(art_ + "/b.png", 0600, ".part");
    ASSERT_TRUE(f.ok() && f.write("b") && f.commit(false));
    EXPECT_EQ(slurp(settings_ + "/props"), "theirs");
    EXPECT_EQ(slurp(art_ + "/b.png"), "b");
}

TEST_F(SharedFiles, TwoSavesOfOneFileDoNotShareATemporaryFile) {
    put(art_ + "/gamelist.xml", "old");
    nanoshared::NewFile one(art_ + "/gamelist.xml"), two(art_ + "/gamelist.xml");
    ASSERT_TRUE(one.ok());
    ASSERT_TRUE(two.ok());
    EXPECT_TRUE(one.write("the first"));
    EXPECT_TRUE(two.write("the second, longer"));
    EXPECT_EQ(slurp(art_ + "/gamelist.xml"), "old");
    ASSERT_TRUE(one.commit(true));
    EXPECT_EQ(slurp(art_ + "/gamelist.xml"), "the first");
    ASSERT_TRUE(two.commit(true, true));
    EXPECT_EQ(slurp(art_ + "/gamelist.xml"), "the second, longer");
}

TEST_F(SharedFiles, TheModeIsTheOneAskedForWhateverTheUmask) {
    const mode_t before = umask(077);
    const bool good = nanoshared::replaceFile(art_ + "/shared", "x", 0664, false);
    umask(before);
    ASSERT_TRUE(good);
    struct stat st;
    ASSERT_EQ(stat((art_ + "/shared").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, (mode_t)0664);
}

TEST_F(SharedFiles, ALinkToNothingMakesNothingThere) {
    link(settings_ + "/order", art_ + "/a.png.tmp");
    link(settings_ + "/order", art_ + "/a.png");
    ASSERT_TRUE(nanoshared::replaceFile(art_ + "/a.png", "x", 0600, false));
    EXPECT_FALSE(there(settings_ + "/order"));
    EXPECT_TRUE(isFile(art_ + "/a.png"));
    link(settings_ + "/order", art_ + "/b.part");
    const int fd = nanoshared::createNew(art_ + "/b.part", 0600);
    ASSERT_GE(fd, 0);
    close(fd);
    EXPECT_FALSE(there(settings_ + "/order"));
    EXPECT_TRUE(isFile(art_ + "/b.part"));
}

TEST_F(SharedFiles, AFolderThatLeadsIntoTheSettingsIsRefused) {
    link(settings_, art_ + "/covers");
    put(art_ + "/picked", "x");
    EXPECT_FALSE(nanoshared::replaceFile(art_ + "/covers/order", "x", 0600, false));
    EXPECT_EQ(errno, ELOOP);
    EXPECT_FALSE(nanoshared::copyFile(art_ + "/picked", art_ + "/covers/order"));
    EXPECT_FALSE(nanoshared::moveFile(art_ + "/picked", art_ + "/covers/order"));
    EXPECT_LT(nanoshared::createNew(art_ + "/covers/order", 0600), 0);
    EXPECT_FALSE(nanoshared::mayWriteIn(art_ + "/covers"));
    EXPECT_FALSE(there(settings_ + "/order"));
    EXPECT_TRUE(isFile(art_ + "/picked"));
    // Nano's own name for the folder still works.
    EXPECT_TRUE(nanoshared::replaceFile(settings_ + "/nanos", "x", 0600, false));
}

TEST_F(SharedFiles, AFolderMovedToACardIsFollowed) {
    ASSERT_EQ(mkdir((base_ + "/card").c_str(), 0770), 0);
    link(base_ + "/card", art_ + "/covers");
    ASSERT_TRUE(nanoshared::replaceFile(art_ + "/covers/a.png", "x", 0600, false));
    EXPECT_EQ(slurp(base_ + "/card/a.png"), "x");
}

TEST_F(SharedFiles, ASettingsFileIsNotReadThroughALink) {
    put(settings_ + "/props", "a password");
    link(settings_ + "/props", art_ + "/cover.png");
    EXPECT_LT(nanoshared::openRead(art_ + "/cover.png"), 0);
    EXPECT_EQ(errno, ELOOP);
    EXPECT_FALSE(nanoshared::copyFile(art_ + "/cover.png", art_ + "/a.png"));
    EXPECT_FALSE(there(art_ + "/a.png"));
    EXPECT_FALSE(there(art_ + "/a.png.tmp"));
    // Nor moved out by a folder that is one.
    link(settings_, art_ + "/old");
    EXPECT_FALSE(nanoshared::moveFile(art_ + "/old/props", art_ + "/props"));
    EXPECT_EQ(slurp(settings_ + "/props"), "a password");
}

TEST_F(SharedFiles, OnlyARegularFileIsRead) {
    ASSERT_EQ(mkfifo((art_ + "/fifo").c_str(), 0600), 0);
    EXPECT_LT(nanoshared::openRead(art_ + "/fifo"), 0);   // and nobody waits for a writer
    EXPECT_EQ(errno, EINVAL);
    EXPECT_LT(nanoshared::openRead(art_), 0);
    put(art_ + "/real", "x");
    link(art_ + "/real", art_ + "/linked");
    const int fd = nanoshared::openRead(art_ + "/linked");   // the user's own link among the pictures
    EXPECT_GE(fd, 0);
    if (fd >= 0) close(fd);
}

TEST_F(SharedFiles, AMoveKeepsTheSourceWhenItFails) {
    put(art_ + "/a.png", "x");
    EXPECT_FALSE(nanoshared::moveFile(art_ + "/a.png", base_ + "/none/a.png"));
    EXPECT_EQ(slurp(art_ + "/a.png"), "x");
    ASSERT_TRUE(nanoshared::moveFile(art_ + "/a.png", base_ + "/a.png"));
    EXPECT_FALSE(there(art_ + "/a.png"));
    EXPECT_EQ(slurp(base_ + "/a.png"), "x");
}

TEST_F(SharedFiles, WhatIsNotFinishedLeavesNothing) {
    put(art_ + "/a.png", "old");
    {
        nanoshared::NewFile f(art_ + "/a.png", 0600, ".part");
        ASSERT_TRUE(f.ok());
        EXPECT_TRUE(f.write("half"));
    }
    EXPECT_EQ(slurp(art_ + "/a.png"), "old");
    EXPECT_FALSE(there(art_ + "/a.png.part"));
}
