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

// NanoOskFiles.h: the keyboard bridge's text files, in a folder the asking program may write.

#include "../../NanoOskFiles.h"

#include <gtest/gtest.h>

#include <errno.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace {

class OskFiles : public ::testing::Test {
 protected:
    void SetUp() override {
        const char* t = getenv("TMPDIR");
        std::string tmpl = std::string(t != nullptr && *t != 0 ? t : "/tmp") + "/nano-osk-XXXXXX";
        ASSERT_NE(mkdtemp(&tmpl[0]), nullptr);
        base_ = tmpl;
        dir_ = base_ + "/osk";
        ASSERT_EQ(mkdir(dir_.c_str(), 0770), 0);
    }
    void TearDown() override {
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
    unsigned modeOf(const std::string& path) {
        struct stat st;
        return lstat(path.c_str(), &st) == 0 ? static_cast<unsigned>(st.st_mode & 07777) : 0u;
    }
    std::string base_, dir_;
};

}  // namespace

TEST_F(OskFiles, WhatIsWrittenIsReadBack) {
    const std::string text("two\nlines \xc3\xa9 and a \0 byte", 25);
    ASSERT_TRUE(nanoosk::writeText(dir_, "osk_out", text));
    std::string got = "old";
    ASSERT_TRUE(nanoosk::readText(dir_, "osk_out", &got));
    EXPECT_EQ(got, text);
    ASSERT_TRUE(nanoosk::writeText(dir_, "osk_out", ""));   // an emptied field is an answer too
    ASSERT_TRUE(nanoosk::readText(dir_, "osk_out", &got));
    EXPECT_EQ(got, "");
    EXPECT_NE(access((dir_ + "/osk_out.tmp").c_str(), F_OK), 0);
}

TEST_F(OskFiles, AMissingFileOrFolderIsNoText) {
    std::string got = "old";
    EXPECT_FALSE(nanoosk::readText(dir_, "osk_text", &got));
    EXPECT_EQ(got, "");
    EXPECT_FALSE(nanoosk::readText(base_ + "/none", "osk_text", &got));
    EXPECT_FALSE(nanoosk::readText("", "osk_text", &got));
    EXPECT_FALSE(nanoosk::writeText(base_ + "/none", "osk_out", "x"));
    EXPECT_FALSE(nanoosk::writeText("", "osk_out", "x"));
}

TEST_F(OskFiles, ALinkIsNeitherReadNorWrittenThrough) {
    put(base_ + "/secret", "theirs");
    ASSERT_EQ(symlink((base_ + "/secret").c_str(), (dir_ + "/osk_text").c_str()), 0);
    ASSERT_EQ(symlink((base_ + "/secret").c_str(), (dir_ + "/osk_out").c_str()), 0);
    ASSERT_EQ(symlink((base_ + "/secret").c_str(), (dir_ + "/osk_out.tmp").c_str()), 0);
    std::string got;
    EXPECT_FALSE(nanoosk::readText(dir_, "osk_text", &got));
    ASSERT_TRUE(nanoosk::writeText(dir_, "osk_out", "typed"));
    EXPECT_EQ(slurp(base_ + "/secret"), "theirs");
    EXPECT_EQ(slurp(dir_ + "/osk_out"), "typed");
    struct stat st;
    ASSERT_EQ(lstat((dir_ + "/osk_out").c_str(), &st), 0);
    EXPECT_TRUE(S_ISREG(st.st_mode));
    nanoosk::removeText(dir_, "osk_text");
    EXPECT_EQ(slurp(base_ + "/secret"), "theirs");
    EXPECT_NE(lstat((dir_ + "/osk_text").c_str(), &st), 0);
}

TEST_F(OskFiles, AHardLinkIsReplacedAndNotWrittenInto) {
    put(base_ + "/theirs", "theirs");
    ASSERT_EQ(link((base_ + "/theirs").c_str(), (dir_ + "/osk_out").c_str()), 0);
    ASSERT_TRUE(nanoosk::writeText(dir_, "osk_out", "typed"));
    EXPECT_EQ(slurp(base_ + "/theirs"), "theirs");
}

TEST_F(OskFiles, AFifoHoldsNobody) {
    ASSERT_EQ(mkfifo((dir_ + "/osk_text").c_str(), 0600), 0);
    std::string got;
    EXPECT_FALSE(nanoosk::readText(dir_, "osk_text", &got));
    EXPECT_EQ(errno, EINVAL);
}

TEST_F(OskFiles, AFolderUnderTheNameIsNoText) {
    ASSERT_EQ(mkdir((dir_ + "/osk_text").c_str(), 0700), 0);
    std::string got;
    EXPECT_FALSE(nanoosk::readText(dir_, "osk_text", &got));
    EXPECT_EQ(errno, EINVAL);
}

TEST_F(OskFiles, ATextOverTheLimitIsNotRead) {
    put(dir_ + "/osk_text", std::string(nanoosk::kMaxTextBytes, 'a'));
    std::string got;
    EXPECT_TRUE(nanoosk::readText(dir_, "osk_text", &got));
    EXPECT_EQ(got.size(), nanoosk::kMaxTextBytes);
    put(dir_ + "/osk_text", std::string(nanoosk::kMaxTextBytes + 1, 'a'));
    EXPECT_FALSE(nanoosk::readText(dir_, "osk_text", &got));
    EXPECT_EQ(errno, EFBIG);
    EXPECT_EQ(got, "");
}

TEST_F(OskFiles, WhoMayReadTheAnswer) {
    ASSERT_TRUE(nanoosk::writeText(dir_, "osk_out", "typed"));
    EXPECT_EQ(modeOf(dir_ + "/osk_out"), 0644u);   // the app's own folder: the app is another user
    ASSERT_EQ(chmod(dir_.c_str(), 02770), 0);      // Linux's bridge: its group alone
    ASSERT_TRUE(nanoosk::writeText(dir_, "osk_out", "typed"));
    EXPECT_EQ(modeOf(dir_ + "/osk_out"), 0640u);
}

TEST_F(OskFiles, AFieldsTextIsTakenOnce) {
    put(dir_ + "/osk_text", "a password");
    std::string got;
    ASSERT_TRUE(nanoosk::takeText(dir_, "osk_text", &got));
    EXPECT_EQ(got, "a password");
    struct stat st;
    EXPECT_NE(lstat((dir_ + "/osk_text").c_str(), &st), 0);
    EXPECT_FALSE(nanoosk::takeText(dir_, "osk_text", &got));
    EXPECT_EQ(errno, ENOENT);
    EXPECT_EQ(got, "");
    // One that is refused goes as well, and the reason stays readable.
    put(dir_ + "/osk_text", std::string(nanoosk::kMaxTextBytes + 1, 'a'));
    EXPECT_FALSE(nanoosk::takeText(dir_, "osk_text", &got));
    EXPECT_EQ(errno, EFBIG);
    EXPECT_NE(lstat((dir_ + "/osk_text").c_str(), &st), 0);
}
