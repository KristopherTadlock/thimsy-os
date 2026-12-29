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

// NanoLibraryFile.h: a media library's file, written by a worker, with the other Nano writing it too.

#include "NanoLibraryFile.h"

#include <gtest/gtest.h>

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "nano_test_util.h"

using android::libraryfile::gWaiting;
using android::libraryfile::LibraryFile;
using android::libraryfile::Put;
using android::libraryfile::stampOf;

namespace {

struct Library { std::string text; };

std::string textOf(const Library& l) { return l.text; }

std::unique_ptr<Library> lib(const std::string& text) { return std::make_unique<Library>(Library{text}); }

std::string slurp(const std::string& path) {
    std::string s;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "<none>";
    char b[256];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n);
    fclose(f);
    return s;
}

// The file as a Nano reads it: its text, and its stamp told to `file`.
std::string load(LibraryFile<Library>* file) {
    struct stat st;
    file->wasRead(stat(file->path().c_str(), &st) == 0 ? stampOf(st) : -1);
    return slurp(file->path());
}

// Written a moment after what is there, so that the stamp differs on a file system with coarse times.
void later() { std::this_thread::sleep_for(std::chrono::milliseconds(20)); }

struct LibraryFileTest : ::testing::Test {
    std::string dir = nanotest::makeTempDir("libraryfile");
    std::string path = dir + "/nano_video.json";
    void TearDown() override {
        unlink(path.c_str());
        rmdir(dir.c_str());
        EXPECT_EQ(0, gWaiting.load());
    }
};

}  // namespace

TEST_F(LibraryFileTest, ManyChangesWriteTheNewestOnce) {
    LibraryFile<Library> file(path);
    file.hand(lib("position 10"));
    file.hand(lib("position 20"));
    file.hand(lib("position 30"));
    EXPECT_EQ(1, gWaiting.load());   // one write waits, however many changes
    EXPECT_EQ(Put::Written, file.put(textOf));
    EXPECT_EQ("position 30", slurp(path));
    EXPECT_EQ(0, gWaiting.load());
    EXPECT_EQ(Put::Nothing, file.put(textOf));   // the turns of the other two
    EXPECT_EQ(Put::Nothing, file.put(textOf));
    EXPECT_EQ("position 30", slurp(path));
}

TEST_F(LibraryFileTest, ItsOwnWriteIsNoChangeToRead) {
    LibraryFile<Library> file(path);
    EXPECT_FALSE(file.changed());   // none there, none known
    file.hand(lib("a"));
    ASSERT_EQ(Put::Written, file.put(textOf));
    EXPECT_FALSE(file.changed());
    later();
    file.hand(lib("b"));
    ASSERT_EQ(Put::Written, file.put(textOf));   // its own earlier write does not stop it
    EXPECT_FALSE(file.changed());
    EXPECT_EQ("b", slurp(path));
}

// The menu over a game and the home's Nano both have the library. The home still holds the older one when
// a scan of its own ends.
TEST_F(LibraryFileTest, AnOlderCopyNeverGoesOverTheOtherNanosNewerFile) {
    LibraryFile<Library> home(path), overGame(path);
    home.hand(lib("old"));
    ASSERT_EQ(Put::Written, home.put(textOf));
    ASSERT_EQ("old", load(&overGame));
    later();
    overGame.hand(lib("new position"));
    ASSERT_EQ(Put::Written, overGame.put(textOf));

    home.hand(lib("old, scanned"));
    EXPECT_EQ(Put::Changed, home.put(textOf));
    EXPECT_EQ("new position", slurp(path));
    EXPECT_TRUE(home.changed());   // so the menu reads it again, and can save from there
    ASSERT_EQ("new position", load(&home));
    later();
    home.hand(lib("new position, scanned"));
    EXPECT_EQ(Put::Written, home.put(textOf));
    EXPECT_EQ("new position, scanned", slurp(path));
    EXPECT_TRUE(overGame.changed());
}

TEST_F(LibraryFileTest, AFileNeverReadIsNotReplaced) {
    LibraryFile<Library> first(path), second(path);
    first.hand(lib("the library"));
    ASSERT_EQ(Put::Written, first.put(textOf));
    second.hand(lib("empty"));   // saved before the library was loaded
    EXPECT_EQ(Put::Changed, second.put(textOf));
    EXPECT_EQ("the library", slurp(path));
}

TEST_F(LibraryFileTest, AFailedWriteLeavesTheFileAndTheNextOneIsMade) {
    LibraryFile<Library> file(dir + "/gone/nano_video.json");
    file.hand(lib("a"));
    const Put did = file.put(textOf);
    const int err = errno;
    EXPECT_EQ(Put::Failed, did);
    EXPECT_EQ(ENOENT, err);
    EXPECT_EQ(0, gWaiting.load());
    ASSERT_EQ(0, mkdir((dir + "/gone").c_str(), 0700));
    file.hand(lib("b"));
    EXPECT_EQ(Put::Written, file.put(textOf));
    EXPECT_EQ("b", slurp(file.path()));
    unlink(file.path().c_str());
    rmdir((dir + "/gone").c_str());
}

// The overlay ended while a position is being written (SIGTERM as the game ends): the handler waits for it.
TEST_F(LibraryFileTest, AnEndingProcessWaitsForTheWrite) {
    const pid_t pid = fork();
    ASSERT_GE(pid, 0);
    if (pid == 0) {
        LibraryFile<Library> file(path);
        file.hand(lib("the last position"));
        std::thread([&file] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            file.put(textOf);
        }).detach();
        signal(SIGTERM, [](int) {
            android::libraryfile::waitWritten(5000);
            _exit(0);
        });
        raise(SIGTERM);
        _exit(1);
    }
    int status = 0;
    ASSERT_EQ(pid, waitpid(pid, &status, 0));
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    EXPECT_EQ("the last position", slurp(path));
}

TEST_F(LibraryFileTest, AWriteThatHangsHoldsTheEndNoLongerThanAsked) {
    LibraryFile<Library> file(path);
    file.hand(lib("a"));
    const auto from = std::chrono::steady_clock::now();
    android::libraryfile::waitWritten(50);
    EXPECT_GE(std::chrono::steady_clock::now() - from, std::chrono::milliseconds(50));
    EXPECT_EQ(Put::Written, file.put(textOf));
}
