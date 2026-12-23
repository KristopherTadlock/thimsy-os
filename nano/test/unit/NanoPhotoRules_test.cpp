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
