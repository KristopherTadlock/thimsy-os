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

// The startup worker's work (NanoStartupWork.h, BOOT-1500): the icons it shrinks are the ones the render
// thread would make, and files shared by two threads are each parsed once and come back in order. What the
// first picture does not need (BOOT-1S) is made once, when it is first used or a step at a time.

#include <gtest/gtest.h>

#include <stdlib.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "NanoStartupWork.h"

using namespace android::startupwork;

namespace {
std::vector<uint8_t> picture(int w, int h) {
    std::vector<uint8_t> px((size_t)w * h * 4);
    for (size_t i = 0; i < px.size(); i++) px[i] = (uint8_t)(i * 31 + i / 7);
    return px;
}

std::vector<std::string> names(int n) {
    std::vector<std::string> out;
    for (int i = 0; i < n; i++) out.push_back("file" + std::to_string(i));
    return out;
}
}  // namespace

TEST(ShrinkIcon, TheMeanOfEachBox) {
    const std::vector<uint8_t> px = {0, 10, 20, 255,  4, 10, 20, 255,   8, 0, 0, 0,  8, 0, 0, 0,
                                     0, 10, 20, 255,  4, 10, 20, 255,   8, 0, 0, 0,  8, 0, 0, 100};
    std::vector<uint8_t> out;
    int w = 0, h = 0;
    ASSERT_TRUE(shrinkIcon(px.data(), 4, 2, 2, &out, &w, &h));
    EXPECT_EQ(w, 2);
    EXPECT_EQ(h, 1);
    EXPECT_EQ(out, (std::vector<uint8_t>{2, 10, 20, 255, 8, 0, 0, 25}));
}

TEST(ShrinkIcon, TheLongerSideIsTheLimitAndNoneIsLost) {
    std::vector<uint8_t> out;
    int w = 0, h = 0;
    ASSERT_TRUE(shrinkIcon(picture(256, 128).data(), 256, 128, 64, &out, &w, &h));
    EXPECT_EQ(w, 64);
    EXPECT_EQ(h, 32);
    ASSERT_TRUE(shrinkIcon(picture(100, 256).data(), 100, 256, 64, &out, &w, &h));
    EXPECT_EQ(w, 25);
    EXPECT_EQ(h, 64);
    ASSERT_TRUE(shrinkIcon(picture(300, 1).data(), 300, 1, 64, &out, &w, &h));
    EXPECT_EQ(h, 1);
    EXPECT_EQ(out.size(), 64u * 4);
}

TEST(ShrinkIcon, OneThatFitsIsLeftAlone) {
    // So the worker's copy is not shrunk again when it is made a texture.
    std::vector<uint8_t> small, again;
    int w = 0, h = 0;
    ASSERT_TRUE(shrinkIcon(picture(256, 200).data(), 256, 200, 64, &small, &w, &h));
    EXPECT_FALSE(shrinkIcon(small.data(), w, h, 64, &again, &w, &h));
    EXPECT_TRUE(again.empty());
    EXPECT_FALSE(shrinkIcon(small.data(), w, h, 0, &again, &w, &h));   // no limit
    EXPECT_EQ(w, 64);
    EXPECT_EQ(h, 50);
}

TEST(LaterTest, TheWorkerWaitsForTheNumber) {
    Later size;
    std::atomic<int> got{-1};
    std::thread t([&] { got = size.wait(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    EXPECT_EQ(got.load(), -1);
    size.set(128);
    t.join();
    EXPECT_EQ(got.load(), 128);
    size.giveUp();   // too late to take it back
    EXPECT_EQ(size.wait(), 128);
}

TEST(LaterTest, AStartWithoutASizeDoesNotHoldTheWorker) {
    Later size;
    std::thread t([&] { EXPECT_EQ(size.wait(), 0); });
    size.giveUp();
    t.join();
    size.set(64);
    EXPECT_EQ(size.wait(), 0);
}

TEST(SharedFilesTest, WithoutAWorkerTheCallerDoesItAll) {
    SharedFiles<std::string> files([] { return names(5); }, [](const std::string& f) { return f + "!"; });
    std::vector<std::string> listed;
    EXPECT_EQ(files.take(&listed), (std::vector<std::string>{"file0!", "file1!", "file2!", "file3!", "file4!"}));
    EXPECT_EQ(listed, names(5));
}

TEST(SharedFilesTest, NoFiles) {
    SharedFiles<std::string> files([] { return names(0); }, [](const std::string& f) { return f; });
    files.help();
    EXPECT_TRUE(files.take().empty());
}

TEST(SharedFilesTest, AFinishedWorkerLeavesNothingToDo) {
    std::thread::id by;
    SharedFiles<int> files([] { return names(1); }, [&by](const std::string&) {
        by = std::this_thread::get_id();
        return 7;
    });
    std::thread::id worker;
    std::thread t([&] { worker = std::this_thread::get_id(); files.help(); });
    t.join();
    EXPECT_EQ(files.take(), std::vector<int>{7});
    EXPECT_EQ(by, worker);
    files.help();   // a worker that comes after the results were taken touches nothing
}

TEST(SharedFilesTest, TheFileTheWorkerIsAtIsWaitedFor) {
    std::atomic<bool> begun{false}, go{false};
    SharedFiles<std::string> files([] { return names(3); }, [&](const std::string& f) {
        if (f == "file0") {
            begun = true;
            while (!go) std::this_thread::yield();
        }
        if (f == "file2") go = true;   // only the caller can come here: the worker sits in file0
        return f;
    });
    std::thread t([&] { files.help(); });
    while (!begun) std::this_thread::yield();
    EXPECT_EQ(files.take(), names(3));
    t.join();
}

TEST(SharedFilesTest, EachFileOnceAndInOrderWithSeveralThreads) {
    for (int round = 0; round < 50; round++) {
        std::mutex m;
        std::map<std::string, int> times;
        std::atomic<int> lists{0};
        SharedFiles<std::string> files([&] { lists++; return names(40); }, [&](const std::string& f) {
            std::lock_guard<std::mutex> l(m);
            times[f]++;
            return f;
        });
        std::thread a([&] { files.help(); }), b([&] { files.help(); });
        EXPECT_EQ(files.take(), names(40));
        a.join();
        b.join();
        EXPECT_EQ(lists.load(), 1);
        EXPECT_EQ(times.size(), 40u);
        for (const auto& t : times) EXPECT_EQ(t.second, 1) << t.first;
    }
}

TEST(FirstUseTest, OnlyWhatIsUsedIsMade) {
    std::vector<size_t> made;
    FirstUse late;
    late.start(4, [&](size_t i) { made.push_back(i); });
    EXPECT_TRUE(late.pending());
    EXPECT_TRUE(made.empty());
    late.need(2);
    late.need(2);
    EXPECT_EQ(made, (std::vector<size_t>{2}));
}

TEST(FirstUseTest, AStepMakesOneThatIsLeft) {
    std::vector<size_t> made;
    FirstUse late;
    late.start(3, [&](size_t i) { made.push_back(i); });
    late.need(1);
    late.step();
    EXPECT_EQ(made, (std::vector<size_t>{1, 0}));
    EXPECT_TRUE(late.pending());
    late.step();
    EXPECT_FALSE(late.pending());
    late.step();
    late.need(0);
    EXPECT_EQ(made, (std::vector<size_t>{1, 0, 2}));
}

TEST(FirstUseTest, AllAtOnceInOrder) {   // Nano through SurfaceFlinger, and the overlay
    std::vector<size_t> made;
    FirstUse late;
    late.start(3, [&](size_t i) { made.push_back(i); });
    late.all();
    EXPECT_EQ(made, (std::vector<size_t>{0, 1, 2}));
    EXPECT_FALSE(late.pending());
}

TEST(FirstUseTest, BeforeItsStartAndPastItsEndThereIsNothingToMake) {
    FirstUse late;
    late.need(0);
    late.step();
    late.all();
    EXPECT_FALSE(late.pending());
    int made = 0;
    late.start(1, [&](size_t) { made++; });
    late.need(1);
    EXPECT_EQ(made, 0);
}

TEST(FirstUseTest, OneThatNeedsItselfIsNotMadeTwice) {
    int made = 0;
    FirstUse late;
    late.start(1, [&](size_t i) { made++; late.need(i); });
    late.need(0);
    EXPECT_EQ(made, 1);
}

TEST(LateHandlesTest, AreReadLikeAnArray) {
    LateHandles<unsigned, 3> icons;
    EXPECT_EQ(icons[1], 0u);   // before the start's setup: none, as in an empty array
    int made = 0;
    icons.late.start(3, [&](size_t i) {
        made++;
        icons.made[i] = i == 2 ? 0 : (unsigned)(100 + i);   // the last one's file cannot be read
    });
    EXPECT_EQ(icons[1], 101u);
    EXPECT_EQ(icons[1], 101u);
    EXPECT_EQ(icons[2], 0u);
    EXPECT_EQ(icons[2], 0u);   // and is not tried again
    EXPECT_EQ(made, 2);
    icons.late.all();
    EXPECT_EQ(icons[0], 100u);
    EXPECT_EQ(made, 3);
}

class ReadAheadTest : public ::testing::Test {
protected:
    void SetUp() override {
        char t[] = "/tmp/nano_readahead_XXXXXX";
        ASSERT_NE(mkdtemp(t), nullptr);
        top = t;
        for (const char* d : {"/gamelists", "/gamelists/nes", "/gamelists/snes", "/gamelists/.old"})
            ASSERT_EQ(mkdir((top + d).c_str(), 0755), 0) << d;
        write("/gamelists/nes/gamelist.xml", 100 * 1000);
        write("/gamelists/.old/gamelist.xml", 5);
    }
    void TearDown() override {
        if (!top.empty()) EXPECT_EQ(system(("rm -rf '" + top + "'").c_str()), 0);
    }
    void write(const std::string& name, size_t size) {
        FILE* f = fopen((top + name).c_str(), "w");
        ASSERT_NE(f, nullptr);
        const std::string text(size, 'x');
        EXPECT_EQ(fwrite(text.data(), 1, size, f), size);
        fclose(f);
    }
    std::string top;
};

TEST_F(ReadAheadTest, EachSystemsGamelist) {
    std::vector<std::string> files = gamelistFiles(top);
    std::sort(files.begin(), files.end());
    EXPECT_EQ(files, (std::vector<std::string>{top + "/gamelists/nes/gamelist.xml", top + "/gamelists/snes/gamelist.xml"}));
    EXPECT_EQ(readAhead(files, SIZE_MAX), 100000u);   // snes has none: passed over
}

TEST_F(ReadAheadTest, ACardThatIsNotInHasNone) {
    EXPECT_TRUE(gamelistFiles(top + "/other").empty());
    EXPECT_EQ(readAhead({}, SIZE_MAX), 0u);
}

TEST_F(ReadAheadTest, AVeryLargeLibraryStopsAtTheLimit) {
    write("/gamelists/snes/gamelist.xml", 100 * 1000);
    EXPECT_EQ(readAhead(gamelistFiles(top), 130 * 1000), 130000u);
    EXPECT_EQ(readAhead(gamelistFiles(top), 100 * 1000), 100000u);
}

TEST_F(ReadAheadTest, AFolderInAFilesPlaceIsPassedOver) {
    ASSERT_EQ(mkdir((top + "/gamelists/snes/gamelist.xml").c_str(), 0755), 0);
    EXPECT_EQ(readAhead(gamelistFiles(top), SIZE_MAX), 100000u);
}
