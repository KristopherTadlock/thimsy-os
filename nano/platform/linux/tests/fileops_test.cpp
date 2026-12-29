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

// Linux's FileOps (platform/seams/FileOps.h over FileOpsPosix.h; CU-HTTP-SEAM) on a scratch folder:
// mkdir -p, rm -rf without following links, the refused paths, the move (a file over a file, a
// folder to a missing name, never across into an existing folder), fixOwnership doing nothing, and
// the diagnostics line.

#include "platform/seams/FileOps.h"

#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "compat_test_util.h"

namespace fo = nanoseam::fileops;
using compat_test::ScratchDir;

namespace {

bool exists(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

bool isDir(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool writeText(const std::string& path, const char* text) {
    FILE* f = fopen(path.c_str(), "w");
    if (f == nullptr) return false;
    fputs(text, f);
    return fclose(f) == 0;
}

}  // namespace

TEST(FileOpsRules, RemovablePath) {
    EXPECT_TRUE(fo::removablePath("/data/system/nano_esde_themes/.dl_stage"));
    EXPECT_TRUE(fo::removablePath("/a"));
    EXPECT_TRUE(fo::removablePath("/a/"));
    EXPECT_FALSE(fo::removablePath(""));
    EXPECT_FALSE(fo::removablePath("/"));
    EXPECT_FALSE(fo::removablePath("//"));
    EXPECT_FALSE(fo::removablePath("/./"));
    EXPECT_FALSE(fo::removablePath("relative/path"));
    EXPECT_FALSE(fo::removablePath("/themes/../.."));
    EXPECT_FALSE(fo::removablePath("/themes/.."));
    EXPECT_TRUE(fo::removablePath("/themes/..x"));  // a name, not a climb
}

TEST(FileOps, MakeDirs) {
    ScratchDir d;
    ASSERT_FALSE(d.path().empty());
    EXPECT_TRUE(fo::makeDirs(d / "a/b/c"));
    EXPECT_TRUE(isDir(d / "a/b/c"));
    EXPECT_TRUE(fo::makeDirs(d / "a/b/c"));  // already there
    EXPECT_TRUE(fo::makeDirs(d / "a/b/c/"));
    ASSERT_TRUE(writeText(d / "file", "x"));
    EXPECT_FALSE(fo::makeDirs(d / "file/sub"));  // a file in the way
    EXPECT_FALSE(fo::makeDirs(d / "file"));
    EXPECT_FALSE(fo::makeDirs(""));
}

TEST(FileOps, RemoveTreeDoesNotFollowLinks) {
    ScratchDir d;
    ASSERT_TRUE(fo::makeDirs(d / "keep"));
    ASSERT_TRUE(writeText(d / "keep/precious", "x"));
    ASSERT_TRUE(fo::makeDirs(d / "stage/theme/art"));
    ASSERT_TRUE(writeText(d / "stage/theme/art/a.png", "png"));
    ASSERT_TRUE(writeText(d / "stage/theme.zip", "zip"));
    ASSERT_EQ(symlink((d / "keep").c_str(), (d / "stage/link").c_str()), 0);
    EXPECT_TRUE(fo::removeTree(d / "stage"));
    EXPECT_FALSE(exists(d / "stage"));
    EXPECT_TRUE(exists(d / "keep/precious"));
    EXPECT_TRUE(fo::removeTree(d / "stage"));  // missing: rm -rf succeeds
    ASSERT_TRUE(writeText(d / "lone", "x"));
    EXPECT_TRUE(fo::removeTree(d / "lone"));  // a file
    EXPECT_FALSE(exists(d / "lone"));
    EXPECT_FALSE(fo::removeTree("/"));
    EXPECT_FALSE(fo::removeTree(""));
    EXPECT_FALSE(fo::removeTree(d / "keep/.."));
    EXPECT_TRUE(exists(d / "keep/precious"));
}

TEST(FileOps, MoveTo) {
    ScratchDir d;
    ASSERT_TRUE(fo::makeDirs(d / "stage/repo-main"));
    ASSERT_TRUE(writeText(d / "stage/repo-main/capabilities.xml", "<theme/>"));
    EXPECT_TRUE(fo::moveTo(d / "stage/repo-main", d / "theme"));  // a folder to a missing name
    EXPECT_TRUE(exists(d / "theme/capabilities.xml"));
    EXPECT_FALSE(exists(d / "stage/repo-main"));

    ASSERT_TRUE(writeText(d / "new.json", "new"));
    ASSERT_TRUE(writeText(d / "themes.json", "old"));
    EXPECT_TRUE(fo::moveTo(d / "new.json", d / "themes.json"));  // a file over a file
    EXPECT_EQ(compat_test::readFile(d / "themes.json"), "new");

    ASSERT_TRUE(fo::makeDirs(d / "other/x"));
    EXPECT_FALSE(fo::moveTo(d / "other", d / "theme"));  // never into or over a full folder
    EXPECT_TRUE(exists(d / "theme/capabilities.xml"));
    EXPECT_TRUE(exists(d / "other/x"));
    EXPECT_FALSE(fo::moveTo(d / "missing", d / "y"));
}

// Android's restorecon gets -D for these alone (platform/firmware/FileOps.cpp).
TEST(FileOps, AnAppsPrivateDataIsToldFromSharedStorage) {
    EXPECT_TRUE(fo::inAppData("/data/data/com.rfandango.haku_x/files/native/hdd"));
    EXPECT_TRUE(fo::inAppData("/data/user/0/com.rfandango.haku_x/files"));
    EXPECT_FALSE(fo::inAppData("/data/data/"));  // every app's: never as one
    EXPECT_FALSE(fo::inAppData("/data/data"));
    EXPECT_FALSE(fo::inAppData("/data/media/0/Android/data/org.vita3k.emulator/files"));
    EXPECT_FALSE(fo::inAppData("/storage/emulated/0/ROMs"));
    EXPECT_FALSE(fo::inAppData("/mnt/media_rw/1234-5678/emulator_config"));
    EXPECT_FALSE(fo::inAppData("/data/system/nano_esde_themes/mini-es-de"));
    EXPECT_FALSE(fo::inAppData(""));
}

TEST(FileOps, FixOwnershipChangesNothing) {
    ScratchDir d;
    ASSERT_TRUE(writeText(d / "f", "x"));
    struct stat before, after;
    ASSERT_EQ(stat((d / "f").c_str(), &before), 0);
    EXPECT_TRUE(fo::fixOwnership(d / "f", fo::Owner::System, true));
    EXPECT_TRUE(fo::fixOwnership(d / "f", fo::Owner::Unchanged, false));
    ASSERT_EQ(stat((d / "f").c_str(), &after), 0);
    EXPECT_EQ(before.st_uid, after.st_uid);
    EXPECT_EQ(before.st_gid, after.st_gid);
    EXPECT_EQ(before.st_mode, after.st_mode);
    EXPECT_FALSE(fo::fixOwnership("", fo::Owner::System, true));
}

TEST(FileOps, DiagnosticsLine) {
    ScratchDir d;
    fo::Options opt;
    opt.diagLog = d / "esde_dl.log";
    EXPECT_FALSE(fo::moveTo(d / "missing", d / "y", opt));
    EXPECT_FALSE(fo::removeTree("/", opt));
    const std::string log = compat_test::readFile(opt.diagLog);
    EXPECT_NE(log.find("fileops: move " + (d / "missing") + " -> "), std::string::npos) << log;
    EXPECT_NE(log.find("fileops: remove (refused) /"), std::string::npos) << log;
}
