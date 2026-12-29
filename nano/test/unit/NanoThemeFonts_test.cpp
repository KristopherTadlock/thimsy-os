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

// NanoThemeFonts.h: a theme's font files are read once, by the threads that build the theme, and the thread that
// draws finds them or learns that they do not read. And the names of a font's file (NanoFontReader.h).

#include <gtest/gtest.h>

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "NanoThemeFonts.h"

using namespace android::nanofont;

namespace {

// A card whose reads can be held or fail.
class Card : public FontReader {
 public:
    int64_t size(const std::string& path) override {
        std::unique_lock<std::mutex> lk(mu);
        reads[path]++;
        go.notify_all();
        go.wait(lk, [&] { return held != path; });
        const auto it = files.find(path);
        return broken || it == files.end() ? kNoFile : (int64_t)it->second.size();
    }
    bool read(const std::string& path, uint32_t off, void* dst, uint32_t n) override {
        std::lock_guard<std::mutex> lk(mu);
        const auto it = files.find(path);
        if (broken || it == files.end() || (uint64_t)off + n > it->second.size()) return false;
        memcpy(dst, it->second.data() + off, n);
        return true;
    }
    void hold(const std::string& path) {   // "": none
        std::lock_guard<std::mutex> lk(mu);
        held = path;
        go.notify_all();
    }
    void untilAsked(const std::string& path) {
        std::unique_lock<std::mutex> lk(mu);
        go.wait(lk, [&] { return reads.count(path) != 0; });
    }
    int readCount(const std::string& path) {
        std::lock_guard<std::mutex> lk(mu);
        return reads[path];
    }
    std::map<std::string, std::string> files = {{"/a", "first"}, {"/b", "second"}};
    bool broken = false;

 private:
    std::mutex mu;
    std::condition_variable go;
    std::string held = "-";
    std::map<std::string, int> reads;
};

std::string text(const ThemeFonts::Bytes& b) { return b ? std::string(b->begin(), b->end()) : "(none)"; }

}  // namespace

TEST(NanoThemeFonts, ReadOnceAndTaken) {
    Card card;
    ThemeFonts fonts;
    ThemeFonts::Bytes b;
    EXPECT_FALSE(fonts.take("/a", &b));
    fonts.read(card, {"/a", "/b"});
    fonts.read(card, {"/a"});
    ASSERT_TRUE(fonts.take("/a", &b));
    EXPECT_EQ(text(b), "first");
    // It has it now, and a system's own theme with the same font does not read it again.
    fonts.read(card, {"/a"});
    EXPECT_EQ(card.readCount("/a"), 1);
    EXPECT_FALSE(fonts.take("/a", &b));
}

// Two systems' themes are built at once at a start, with the same fonts. The one that is done first must not be
// handed over while the other still reads its font: the thread that draws would read it a second time.
TEST(NanoThemeFonts, TheSecondThemeWaitsForTheFirstOnesRead) {
    Card card;
    ThemeFonts fonts;
    card.hold("/a");
    std::thread one([&] { fonts.read(card, {"/a"}); });
    card.untilAsked("/a");
    std::atomic<bool> done{false};
    std::thread two([&] {
        fonts.read(card, {"/a", "/b"});
        done = true;
    });
    card.untilAsked("/b");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_FALSE(done);
    ThemeFonts::Bytes b;
    EXPECT_FALSE(fonts.take("/a", &b));
    card.hold("");
    one.join();
    two.join();
    EXPECT_EQ(card.readCount("/a"), 1);
    ASSERT_TRUE(fonts.take("/a", &b));
    EXPECT_EQ(text(b), "first");
}

TEST(NanoThemeFonts, ACardThatFailsIsNotReadByTheThreadThatDraws) {
    Card card;
    card.broken = true;
    ThemeFonts fonts;
    fonts.read(card, {"/a"});
    ThemeFonts::Bytes b = std::make_shared<std::vector<uint8_t>>();
    EXPECT_TRUE(fonts.take("/a", &b));
    EXPECT_TRUE(b == nullptr);
    EXPECT_TRUE(fonts.take("/a", &b));
    // The next theme built may find the card working.
    card.broken = false;
    fonts.read(card, {"/a"});
    ASSERT_TRUE(fonts.take("/a", &b));
    EXPECT_EQ(text(b), "first");
}

TEST(NanoThemeFonts, AnotherThemesFilesAreReadAgain) {
    Card card;
    ThemeFonts fonts;
    fonts.read(card, {"/a"});
    fonts.forget();
    ThemeFonts::Bytes b;
    EXPECT_FALSE(fonts.take("/a", &b));
    card.files["/a"] = "other";
    fonts.read(card, {"/a"});
    ASSERT_TRUE(fonts.take("/a", &b));
    EXPECT_EQ(text(b), "other");
}

TEST(NanoThemeFonts, ALastThemesReadThatComesLateIsNotKept) {
    Card card;
    ThemeFonts fonts;
    card.hold("/a");
    std::thread one([&] { fonts.read(card, {"/a", "/b"}); });
    card.untilAsked("/a");
    fonts.forget();
    card.hold("");
    one.join();
    ThemeFonts::Bytes b;
    EXPECT_FALSE(fonts.take("/a", &b));
    EXPECT_EQ(card.readCount("/b"), 0);
}

TEST(NanoThemeFonts, EndingDoesNotWaitForAnothersRead) {
    Card card;
    ThemeFonts fonts;
    card.hold("/a");
    std::thread one([&] { fonts.read(card, {"/a"}); });
    card.untilAsked("/a");
    std::thread two([&] { fonts.read(card, {"/a"}); });
    fonts.stop();
    two.join();
    card.hold("");
    one.join();
}

// Android's DroidSans.ttf is a link to Roboto, and of its two emoji fonts only one has pictures.
TEST(NanoFontReader, NamesOfAFontsFile) {
    char dir[] = "/tmp/nanofonts-XXXXXX";
    ASSERT_TRUE(mkdtemp(dir) != nullptr);
    const std::string d = dir, roboto = d + "/Roboto-Regular.ttf", droid = d + "/DroidSans.ttf";
    const std::string emoji = d + "/NotoColorEmoji.ttf", legacy = d + "/NotoColorEmojiLegacy.ttf";
    std::ofstream(roboto) << "x";
    std::ofstream(emoji) << "x";
    ASSERT_EQ(symlink("Roboto-Regular.ttf", droid.c_str()), 0);
    EXPECT_TRUE(sameFile(roboto, droid));
    EXPECT_FALSE(sameFile(roboto, emoji));
    EXPECT_FALSE(sameFile(roboto, d + "/none.ttf"));
    EXPECT_EQ(emojiFile(emoji), emoji);
    std::ofstream(legacy) << "x";
    EXPECT_EQ(emojiFile(emoji), legacy);
    for (const std::string& f : {roboto, droid, emoji, legacy}) unlink(f.c_str());
    rmdir(dir);
}
