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

#include <gtest/gtest.h>

#include "NanoPhotoRules.h"

namespace nanophoto = android::nanophoto;
namespace njson = android::njson;

TEST(NanoPhotoRules, AgesAndDeadlinesHoldAcrossTheClocksWrap) {
    EXPECT_FLOAT_EQ(nanophoto::sinceS(12.0f, 10.0f), 2.0f);
    EXPECT_FLOAT_EQ(nanophoto::sinceS(1.0f, 499.5f), 1.5f);
    EXPECT_FLOAT_EQ(nanophoto::untilS(10.0f, 14.0f), 4.0f);
    EXPECT_FLOAT_EQ(nanophoto::untilS(14.0f, 10.0f), -4.0f);
    // A slide due at 502 s: 4 s away at 498, 1 s away at 1 (the clock went back), past at 3.
    EXPECT_FLOAT_EQ(nanophoto::untilS(498.0f, 502.0f), 4.0f);
    EXPECT_FLOAT_EQ(nanophoto::untilS(1.0f, 502.0f), 1.0f);
    EXPECT_FLOAT_EQ(nanophoto::untilS(3.0f, 502.0f), -1.0f);
    // One due just before the clock goes back, looked at just after.
    EXPECT_FLOAT_EQ(nanophoto::untilS(1.0f, 499.0f), -2.0f);
}

// On a 480-line screen the card was made for 20 px letters and the text came out at 9.
TEST(NanoPhotoRules, TheMessagesLettersAreAsHighAsTheirCardExpects) {
    for (float size : {0.85f, 1.0f, 1.3f, 1.6f}) {
        const auto c = nanophoto::bannerCard(640, 480, size);
        EXPECT_FLOAT_EQ(16.0f * c.scale * size, c.textPx);   // what drawText draws
        EXPECT_FLOAT_EQ(c.textPx, 20.0f * size);
    }
    EXPECT_FLOAT_EQ(nanophoto::bannerCard(720, 720, 1.0f).textPx, 21.6f);
    EXPECT_FLOAT_EQ(nanophoto::bannerCard(1920, 1080, 1.0f).textPx, 32.4f);
}

TEST(NanoPhotoRules, AShortMessagesCardFitsItsText) {
    const auto c = nanophoto::bannerCard(640, 480, 1.0f);
    EXPECT_FLOAT_EQ(nanophoto::bannerColumn(c, 640, 120.0f), 120.0f);
}

TEST(NanoPhotoRules, ALongMessagesCardStaysOnTheScreen) {
    const float panels[][2] = {{480, 320}, {640, 480}, {720, 720}, {480, 640}, {1024, 768}, {1920, 1080}};
    for (const auto& p : panels)
        for (float size : {0.85f, 1.0f, 1.6f}) {
            const auto c = nanophoto::bannerCard(p[0], p[1], size);
            const float w = nanophoto::bannerColumn(c, p[0], 5000.0f);
            EXPECT_GT(w, p[0] * 0.44f);   // wider than a short message's card, so that more can be read
            EXPECT_LE(w + (c.padX + c.margin) * 2.0f, p[0] + 0.01f);
        }
    // One that just fits between the margins does not scroll.
    const auto c = nanophoto::bannerCard(640, 480, 1.0f);
    EXPECT_FLOAT_EQ(nanophoto::bannerColumn(c, 640, 570.0f), 570.0f);
}

// At the largest Font Size the letters sat 5 to 10 px too low in the card.
TEST(NanoPhotoRules, TheMessageSitsInTheMiddleOfItsCardAtEveryFontSize) {
    for (float size : {0.85f, 1.0f, 1.3f, 1.6f}) {
        const auto c = nanophoto::bannerCard(640, 480, size);
        const float cardH = c.textPx + c.padY * 2.0f;
        const float baseline = nanophoto::bannerTextY(c, 64.0f, cardH) + 0.8f * 16.0f * c.scale * size;   // drawText's
        EXPECT_NEAR(baseline, 64.0f + cardH * 0.5f + 0.34f * c.textPx, 0.01f);
        EXPECT_LT(baseline + 0.5f * c.textPx, 64.0f + cardH);   // room for deep descenders too
    }
}

TEST(NanoPhotoRules, APictureCoversTheSquare) {
    int64_t w = 0, h = 0;
    nanophoto::coverSize(4000, 3000, 150, &w, &h);
    EXPECT_EQ(w, 200);
    EXPECT_EQ(h, 150);
    nanophoto::coverSize(3000, 4000, 150, &w, &h);
    EXPECT_EQ(w, 150);
    EXPECT_EQ(h, 200);
    // A strip one pixel high asks for gigabytes: the numbers stay right, for the size limit to refuse.
    nanophoto::coverSize(65535, 1, 2048, &w, &h);
    EXPECT_EQ(w, 65535LL * 2048);
    EXPECT_EQ(h, 2048);
}

TEST(NanoPhotoRules, ResizingAveragesAndRepeats) {
    const std::vector<uint8_t> px = {0, 0, 0, 255, 100, 0, 0, 255, 200, 0, 0, 255, 100, 40, 0, 255};
    std::vector<uint8_t> out;
    nanophoto::resizeRgba(px.data(), 2, 2, 1, 1, &out);
    EXPECT_EQ(out, (std::vector<uint8_t>{100, 10, 0, 255}));
    nanophoto::resizeRgba(px.data(), 2, 2, 2, 2, &out);
    EXPECT_EQ(out, px);
    nanophoto::resizeRgba(px.data(), 1, 1, 2, 1, &out);
    EXPECT_EQ(out, (std::vector<uint8_t>{0, 0, 0, 255, 0, 0, 0, 255}));
}

TEST(NanoPhotoRules, AFilesTimeKeepsEveryNanosecondInJson) {
    const int64_t ns = 1766440000123456789LL;
    njson::Value root = njson::Value::makeObject();
    root.set("mtime") = nanophoto::stampValue(ns);
    njson::Value back;
    ASSERT_TRUE(njson::parse(njson::serialize(root, true), &back));
    EXPECT_EQ(nanophoto::stampOf(back.find("mtime")), ns);
    EXPECT_EQ(nanophoto::stampOf(back.find("other")), 0);
    ASSERT_TRUE(njson::parse("{\"mtime\": 1.76644e+18, \"bad\": 1e300}", &back));   // an older version's
    EXPECT_EQ(nanophoto::stampOf(back.find("mtime")), 1766440000000000000LL);
    EXPECT_EQ(nanophoto::stampOf(back.find("bad")), 0);
}

TEST(NanoPhotoRules, AFolderHoldsOnlyItsOwnFiles) {
    EXPECT_TRUE(nanophoto::inFolder("/s/photos/a.jpg", "/s/photos"));
    EXPECT_TRUE(nanophoto::inFolder("/s/photos/2024/a.jpg", "/s/photos/"));
    EXPECT_FALSE(nanophoto::inFolder("/s/photos2/a.jpg", "/s/photos"));
    EXPECT_FALSE(nanophoto::inFolder("/s/photos", "/s/photos"));
}

TEST(NanoPhotoRules, FoldersOfOneNameShowTheOneAbove) {
    EXPECT_EQ(nanophoto::folderLabels({"/s/a/2024", "/s/b/2024", "/s/Camera", "/2024", ""}),
              (std::vector<std::string>{"a/2024", "b/2024", "Camera", "/2024", "/"}));
}

TEST(NanoPhotoRules, TheChosenRowStaysInView) {
    EXPECT_EQ(nanophoto::firstRow(5, 8, 4), 0);
    EXPECT_EQ(nanophoto::firstRow(20, 8, 0), 0);
    EXPECT_EQ(nanophoto::firstRow(20, 8, 10), 6);
    EXPECT_EQ(nanophoto::firstRow(20, 8, 19), 12);
}

TEST(NanoPhotoRules, AHugeSourceIsReadInsideItsBounds) {
    // 9,000,000 x 1 to 256 x 1: x * sw passes 2^31 from x = 239 on.
    std::vector<uint8_t> px(9000000u * 4, 255);
    px[px.size() - 4] = 0;   // the last pixel's red: one of 35157 in the last column
    std::vector<uint8_t> out;
    nanophoto::resizeRgba(px.data(), 9000000, 1, 256, 1, &out);
    EXPECT_EQ(out, std::vector<uint8_t>(256 * 4, 255));
}

TEST(NanoPhotoRules, APictureFitsWithinASide) {
    int w = 0, h = 0;
    nanophoto::fitWithin(4000, 3000, 256, &w, &h);
    EXPECT_EQ(w, 256);
    EXPECT_EQ(h, 192);
    nanophoto::fitWithin(200, 256, 256, &w, &h);
    EXPECT_EQ(w, 200);
    EXPECT_EQ(h, 256);
    nanophoto::fitWithin(3, 16384, 256, &w, &h);   // never 0
    EXPECT_EQ(w, 1);
    EXPECT_EQ(h, 256);
}

TEST(NanoPhotoRules, APictureWithNothingSeeThroughIsSolid) {
    EXPECT_TRUE(nanophoto::solidRgba({1, 2, 3, 255, 0, 0, 0, 255}));
    EXPECT_FALSE(nanophoto::solidRgba({1, 2, 3, 255, 0, 0, 0, 254}));
}

TEST(NanoPhotoRules, AWidePictureIsPutInASquare) {
    int w = 3, h = 1;
    std::vector<uint8_t> px = {1, 1, 1, 255, 2, 2, 2, 255, 3, 3, 3, 255};
    const std::vector<uint8_t> none(12, 0);
    std::vector<uint8_t> want = none;
    want.insert(want.end(), px.begin(), px.end());
    want.insert(want.end(), none.begin(), none.end());
    nanophoto::squareRgba(&px, &w, &h);
    EXPECT_EQ(w, 3);
    EXPECT_EQ(h, 3);
    EXPECT_EQ(px, want);
    // A tall one, whose side leaves an odd column: it goes to the right.
    w = 1; h = 2;
    px = {1, 1, 1, 255, 2, 2, 2, 255};
    nanophoto::squareRgba(&px, &w, &h);
    EXPECT_EQ(w, 2);
    EXPECT_EQ(px, (std::vector<uint8_t>{1, 1, 1, 255, 0, 0, 0, 0, 2, 2, 2, 255, 0, 0, 0, 0}));
}

TEST(NanoPhotoRules, TheCoversOfAMusicFolderBestFirst) {
    const std::vector<std::string> names = {"thumb.png", "01 Song.mp3", "folder.webp", "Cover.JPG", "cover.png",
                                            "01 song.jpeg", "BLUE.bmp", "cover.gif", "cover", "back.jpg", "cover.jpg.txt"};
    const std::string track = "/storage/emulated/0/Music/Blue/01 Song.mp3";
    using List = std::vector<std::string>;
    EXPECT_EQ(nanophoto::coverFiles(track, false, names),
              (List{"BLUE.bmp", "Cover.JPG", "cover.png", "folder.webp", "thumb.png"}));
    EXPECT_EQ(nanophoto::coverFiles(track, true, names),
              (List{"01 song.jpeg", "BLUE.bmp", "Cover.JPG", "cover.png", "folder.webp", "thumb.png"}));
    EXPECT_EQ(nanophoto::coverFiles(track, true, {}), List{});
    EXPECT_EQ(nanophoto::coverFiles("song.mp3", true, names), List{});       // no folder
    EXPECT_EQ(nanophoto::coverFiles("/song.mp3", false, {"cover.png"}), List{"cover.png"});
}

// More photos than the thumbnail cache holds, and videos whose rows were not drawn for long.
TEST(NanoPhotoRules, TheCacheLetsGoOfOldThumbnailsNeverOfAPosterInUse) {
    using List = std::vector<std::string>;
    const std::vector<nanophoto::CachedPic> pics = {
        {"new photo", 40, 900}, {"poster", 40, 100}, {"old photo", 40, 200}, {"photo", 40, 500}, {"deleted video's", 40, 150}};
    EXPECT_EQ(nanophoto::picsToDrop(pics, {"poster"}, 100), (List{"deleted video's", "old photo"}));
    EXPECT_EQ(nanophoto::picsToDrop(pics, {"poster"}, 160), List{});   // the poster does not count
    EXPECT_EQ(nanophoto::picsToDrop(pics, {"poster"}, 0),
              (List{"deleted video's", "old photo", "photo", "new photo"}));
    EXPECT_EQ(nanophoto::picsToDrop({}, {}, 0), List{});
}

TEST(NanoPhotoRules, TheThumbnailsLeaveRoomOnASmallPartition) {
    constexpr int64_t mb = 1024 * 1024;
    EXPECT_EQ(nanophoto::thumbCacheLimit(100000ull * mb), 96 * mb);   // Android's /data
    EXPECT_EQ(nanophoto::thumbCacheLimit(960ull * mb), 96 * mb);
    EXPECT_EQ(nanophoto::thumbCacheLimit(120ull * mb), 12 * mb);
    EXPECT_EQ(nanophoto::thumbCacheLimit(0), 96 * mb);
}

TEST(NanoPhotoRules, TextIsCutAtWholeCharacters) {
    const std::string s = "\xC3\xA9" "a\xE6\x97\xA5";   // é a 日
    EXPECT_EQ(nanophoto::rotateChars(s, 0), s);
    EXPECT_EQ(nanophoto::rotateChars(s, 1), "a\xE6\x97\xA5\xC3\xA9");
    EXPECT_EQ(nanophoto::rotateChars(s, 5), "\xE6\x97\xA5\xC3\xA9" "a");
    EXPECT_EQ(nanophoto::rotateChars("", 3), "");
    std::string t = s;
    nanophoto::dropLastChar(&t);
    EXPECT_EQ(t, "\xC3\xA9" "a");
    nanophoto::dropLastChar(&t);
    nanophoto::dropLastChar(&t);
    EXPECT_EQ(t, "");
    nanophoto::dropLastChar(&t);
    EXPECT_EQ(t, "");
}
