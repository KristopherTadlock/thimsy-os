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

// NanoAtomicFile.h: a whole file replaced through a temporary one of the call's own.

#include <gtest/gtest.h>

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <thread>
#include <vector>

#include "NanoAtomicFile.h"
#include "nano_test_util.h"

using android::atomicfile::copyFile;
using android::atomicfile::Sync;
using android::atomicfile::writeFile;

namespace {

std::string slurp(const std::string& path) {
    std::string s;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "<none>";
    char b[4096];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
    fclose(f);
    return s;
}

std::vector<std::string> names(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n != "." && n != "..") out.push_back(n);
        }
        closedir(d);
    }
    return out;
}

}  // namespace

TEST(AtomicFile, ReplacesTheWholeFileWithTheModeAndLeavesNothingBeside) {
    const std::string dir = nanotest::makeTempDir("atomicfile");
    ASSERT_FALSE(dir.empty());
    const std::string file = dir + "/a.json";
    for (Sync sync : {Sync::None, Sync::File, Sync::Folder}) {
        ASSERT_TRUE(writeFile(file, "a long first text\n", 0600, sync));
        ASSERT_TRUE(writeFile(file, "short", 0644, sync));
        EXPECT_EQ("short", slurp(file));
        struct stat st;
        ASSERT_EQ(0, stat(file.c_str(), &st));
        EXPECT_EQ(0644u, (unsigned)(st.st_mode & 0777));
    }
    ASSERT_TRUE(writeFile(file, ""));
    EXPECT_EQ("", slurp(file));
    EXPECT_EQ(std::vector<std::string>{"a.json"}, names(dir));
    unlink(file.c_str());
    rmdir(dir.c_str());
}

TEST(AtomicFile, AFailureSaysWhyAndLeavesTheFolderAsItWas) {
    const std::string dir = nanotest::makeTempDir("atomicfile");
    ASSERT_FALSE(dir.empty());
    errno = 0;
    EXPECT_FALSE(writeFile(dir + "/missing/a.json", "x"));
    EXPECT_EQ(ENOENT, errno);
    // A folder has the target's name: the rename fails, and the temporary file goes.
    ASSERT_EQ(0, mkdir((dir + "/taken").c_str(), 0755));
    EXPECT_FALSE(writeFile(dir + "/taken", "x"));
    EXPECT_NE(0, errno);
    EXPECT_EQ(std::vector<std::string>{"taken"}, names(dir));
    rmdir((dir + "/taken").c_str());
    rmdir(dir.c_str());
}

// The home and the overlay save the same files: each write has its own temporary file, so the result
// is always one of the texts, whole.
TEST(AtomicFile, WritesAtTheSameTimeNeverMix) {
    const std::string dir = nanotest::makeTempDir("atomicfile");
    ASSERT_FALSE(dir.empty());
    const std::string file = dir + "/a.json";
    const std::string a(20000, 'a'), b(30000, 'b');
    ASSERT_TRUE(writeFile(file, a));
    auto writer = [&file](const std::string& text) {
        for (int i = 0; i < 100; i++) EXPECT_TRUE(writeFile(file, text, 0644, Sync::None));
    };
    std::thread ta(writer, a), tb(writer, b);
    for (int i = 0; i < 100; i++) {
        const std::string now = slurp(file);
        EXPECT_TRUE(now == a || now == b) << now.size();
    }
    ta.join();
    tb.join();
    EXPECT_EQ(std::vector<std::string>{"a.json"}, names(dir));
    unlink(file.c_str());
    rmdir(dir.c_str());
}

TEST(AtomicFile, CopiesAWholeFileAndRefusesWhatIsNoFile) {
    const std::string dir = nanotest::makeTempDir("atomicfile");
    ASSERT_FALSE(dir.empty());
    const std::string src = dir + "/cover.png", dst = dir + "/kept.png";
    const std::string bytes(300000, 'p');   // more than one read
    ASSERT_TRUE(writeFile(src, bytes));
    ASSERT_TRUE(writeFile(dst, "old"));
    ASSERT_TRUE(copyFile(src, dst, 0600));
    EXPECT_EQ(bytes, slurp(dst));
    EXPECT_EQ(bytes, slurp(src));
    // Missing, a folder, a FIFO with no writer: refused at once, what was there kept.
    ASSERT_EQ(0, mkfifo((dir + "/fifo").c_str(), 0600));
    for (const std::string& bad : {dir + "/missing", dir, dir + "/fifo"}) {
        errno = 0;
        EXPECT_FALSE(copyFile(bad, dst)) << bad;
        EXPECT_NE(0, errno);
        EXPECT_EQ(bytes, slurp(dst));
    }
    EXPECT_EQ(3u, names(dir).size());   // no temporary file left
    for (const char* n : {"/cover.png", "/kept.png", "/fifo"}) unlink((dir + n).c_str());
    rmdir(dir.c_str());
}

// Something else took the temporary name (a link to a file elsewhere): that file is never written.
TEST(AtomicFile, NeverWritesThroughALink) {
    const std::string dir = nanotest::makeTempDir("atomicfile");
    ASSERT_FALSE(dir.empty());
    const std::string other = dir + "/other", file = dir + "/a.json";
    ASSERT_TRUE(writeFile(other, "theirs"));
    ASSERT_EQ(0, symlink(other.c_str(), file.c_str()));
    ASSERT_TRUE(writeFile(file, "mine"));   // the link is replaced, not followed
    EXPECT_EQ("theirs", slurp(other));
    EXPECT_EQ("mine", slurp(file));
    unlink(other.c_str());
    unlink(file.c_str());
    rmdir(dir.c_str());
}
