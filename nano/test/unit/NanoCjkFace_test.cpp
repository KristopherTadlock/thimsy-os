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

// nano/NanoCjkFace.h: which face of the CJK font file draws a language, for the menus, the Button Map, the
// boot text and the CPU Quick Menu.

#include "NanoCjkFace.h"

#include <vector>

#include <gtest/gtest.h>

#include "NanoLocaleCode.h"

using namespace android::nanocjk;
using android::nanolocale::i18nCodeForLocale;

TEST(CjkFace, EachLanguageHasItsOwn) {
    EXPECT_EQ(faceFor("ja"), 0);
    EXPECT_EQ(faceFor("ko"), 1);
    EXPECT_EQ(faceFor("zh-cn"), 2);
    EXPECT_EQ(faceFor("zh-tw"), 3);
    EXPECT_EQ(faceFor("en"), 0);
    EXPECT_EQ(faceFor(""), 0);
}

// As the menu reads the system's locale.
TEST(CjkFace, ChineseFollowsTheScriptOfTheLocale) {
    EXPECT_EQ(menuFaceFor(i18nCodeForLocale("zh-CN")), 2);
    EXPECT_EQ(menuFaceFor(i18nCodeForLocale("zh-Hans-HK")), 2);
    EXPECT_EQ(menuFaceFor(i18nCodeForLocale("zh-TW")), 3);
    EXPECT_EQ(menuFaceFor(i18nCodeForLocale("zh-Hant-HK")), 3);
}

// A Japanese game's name keeps its forms in a menu in any language but Chinese.
TEST(CjkFace, OnlyAChineseMenuLeavesTheJapaneseFace) {
    for (const char* code : {"en", "ja", "ko", "th", "ar", "de"}) EXPECT_EQ(menuFaceFor(code), 0) << code;
}

TEST(CjkFace, OnlyTheCollectionIsOpenedAtAnotherFace) {
    EXPECT_EQ(faceIn("/system/fonts/NotoSansCJK-Regular.ttc", 2), 2);
    EXPECT_EQ(faceIn("/system/fonts/NotoSansThai-Regular.ttf", 2), 0);
    EXPECT_EQ(faceIn("", 2), 0);
}

TEST(CjkFace, AFileWithoutTheFaceIsDrawnFromItsFirst) {
    std::vector<int> tried;
    auto file = [&tried](int faces) {
        return [&tried, faces](int face) {
            tried.push_back(face);
            return face < faces;
        };
    };
    EXPECT_TRUE(openFace(3, file(4)));   // it has the face
    EXPECT_EQ(tried, (std::vector<int>{3}));
    tried.clear();
    EXPECT_TRUE(openFace(3, file(1)));   // a plain font under the collection's name
    EXPECT_EQ(tried, (std::vector<int>{3, 0}));
    tried.clear();
    EXPECT_FALSE(openFace(0, file(0)));  // no file: asked once
    EXPECT_EQ(tried, (std::vector<int>{0}));
}
