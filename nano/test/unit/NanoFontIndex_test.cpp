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

#include <string.h>

#include <string>
#include <vector>

#include "NanoFontIndex.h"

using namespace android::nanofont;

namespace {

// Two faces with the same characters, one of them with other widths, and a font read whole.
IndexMaker sample() {
    IndexMaker m;
    IndexMaker::Font cjk;
    cjk.name = "NotoSansCJK-Regular.ttc";
    cjk.size = 100000;
    cjk.headLen = 300;
    cjk.headCrc = 0x1234;
    cjk.mode = Mode::Ranges;
    IndexMaker::Face f;
    f.unitsPerEm = 1000;
    f.runs = IndexMaker::runsOf({{0x3000, 1000}, {0x3001, 1000}, {0x3002, 500}, {0x4E00, 1000}, {0xAC00, 920}});
    f.open = {{0, 300}, {5000, 70}};
    f.keep = {{5000, 70}, {9000, 10}};
    cjk.faces.push_back(f);
    f.number = 2;
    cjk.faces.push_back(f);
    f.number = 3;
    f.runs = IndexMaker::runsOf({{0x4E00, 1000}});
    cjk.faces.push_back(f);
    m.fonts.push_back(cjk);
    IndexMaker::Font thai;
    thai.name = "Thai.ttf";
    thai.size = 400;
    thai.headLen = 100;
    IndexMaker::Face t;
    t.unitsPerEm = 2048;
    t.runs = IndexMaker::runsOf({{0xE01, 1200}, {0x1F600, -4}});
    thai.faces.push_back(t);
    m.fonts.push_back(thai);
    m.parts.push_back({PartKind::Japanese, 0, 1, 16, 5000, 77, {0x3000, 0x4E00, 0x3001}});
    m.parts.push_back({PartKind::Symbols, 0, 1 | 4 | 8, 5024, 10, 78, {0x3000, 0x3002}});
    m.parts.push_back({PartKind::Simplified, 0, 4, 5040, 10, 79, {0x4E00}});
    return m;
}

}  // namespace

TEST(NanoFontIndex, CrcIsZlibs) {
    EXPECT_EQ(crc32Of("123456789", 9), 0xCBF43926u);
    EXPECT_EQ(crc32Of("6789", 4, crc32Of("12345", 5)), 0xCBF43926u);
    EXPECT_EQ(crc32Of("", 0), 0u);
}

TEST(NanoFontIndex, JoinedRanges) {
    EXPECT_TRUE(joined({}, 10).empty());
    const std::vector<Range> got = joined({{50, 10}, {0, 10}, {12, 8}, {20, 5}, {5, 2}, {80, 0}}, 2);
    ASSERT_EQ(got.size(), 2u);
    EXPECT_TRUE((got[0] == Range{0, 25}));
    EXPECT_TRUE((got[1] == Range{50, 10}));
    // A gap at the end of the numbers does not wrap round.
    EXPECT_EQ(joined({{0xFFFFFFF0u, 15}, {0, 4}}, 100).size(), 2u);
}

TEST(NanoFontIndex, ComesBackAsMade) {
    std::string why;
    const auto x = FontIndex::parse(sample().bytes(), &why);
    ASSERT_TRUE(x != nullptr) << why;
    ASSERT_EQ(x->fonts().size(), 2u);
    const FontIndex::Font& f = x->fonts()[0];
    EXPECT_EQ(f.name, "NotoSansCJK-Regular.ttc");
    EXPECT_EQ(f.size, 100000u);
    EXPECT_EQ(f.headLen, 300u);
    EXPECT_EQ(f.headCrc, 0x1234u);
    EXPECT_TRUE(f.mode == Mode::Ranges);
    ASSERT_EQ(f.faces.size(), 3u);
    EXPECT_EQ(f.faces[1].number, 2);
    EXPECT_EQ(f.faces[0].unitsPerEm, 1000);
    ASSERT_EQ(f.faces[0].keep.size(), 2u);
    EXPECT_TRUE((f.faces[0].keep[1] == Range{9000, 10}));
    EXPECT_TRUE((f.faces[0].open[1] == Range{5000, 70}));
    // Faces with the same characters and widths share one table.
    EXPECT_TRUE(f.faces[0].runs == f.faces[1].runs);
    EXPECT_FALSE(f.faces[0].runs == f.faces[2].runs);
    EXPECT_TRUE(x->fonts()[1].mode == Mode::Whole);
    ASSERT_EQ(x->parts().size(), 3u);
    EXPECT_EQ(x->parts()[0].len, 5000u);
    EXPECT_EQ(x->parts()[0].chars, 3u);
}

TEST(NanoFontIndex, TheSameIsMadeTwice) { EXPECT_TRUE(sample().bytes() == sample().bytes()); }

TEST(NanoFontIndex, FindsACharacterAndItsWidth) {
    const auto x = FontIndex::parse(sample().bytes());
    ASSERT_TRUE(x != nullptr);
    const FontIndex::Face& f = x->fonts()[0].faces[0];
    int w = 0;
    EXPECT_TRUE(FontIndex::find(f, 0x3001, &w));
    EXPECT_EQ(w, 1000);
    EXPECT_TRUE(FontIndex::find(f, 0x3002, &w));
    EXPECT_EQ(w, 500);
    EXPECT_TRUE(FontIndex::find(f, 0xAC00));
    for (const uint32_t cp : {0u, 0x2FFFu, 0x3003u, 0x4DFFu, 0x4E01u, 0xAC01u, 0x10FFFFu, 0xFFFFFFFFu})
        EXPECT_FALSE(FontIndex::find(f, cp)) << cp;
    EXPECT_TRUE(FontIndex::find(x->fonts()[1].faces[0], 0x1F600, &w));
    EXPECT_EQ(w, -4);
}

TEST(NanoFontIndex, RunsEndAtAGapAnotherWidthAndTheirLongest) {
    std::vector<std::pair<uint32_t, int>> chars;
    for (uint32_t c = 0; c < 70000; c++) chars.emplace_back(0x10000 + c, 600);
    chars.emplace_back(0x30000, 600);
    chars.emplace_back(0x30001, 601);
    const auto r = IndexMaker::runsOf(chars);   // Run is a member of gtest's Test too
    ASSERT_EQ(r.size(), 4u);
    EXPECT_EQ(r[0].count, 0xFFFF);
    EXPECT_EQ(r[1].first, 0x10000u + 0xFFFF);
    EXPECT_EQ(r[1].count, 70000 - 0xFFFF);
}

TEST(NanoFontIndex, TheFontOfAPathAndTheFaceOfANumber) {
    const auto x = FontIndex::parse(sample().bytes());
    ASSERT_TRUE(x != nullptr);
    EXPECT_EQ(x->fontNamed("/system/fonts/NotoSansCJK-Regular.ttc"), 0);
    EXPECT_EQ(x->fontNamed("Thai.ttf"), 1);
    EXPECT_EQ(x->fontNamed("/a/NotThai.ttf"), -1);
    const FontIndex::Font& f = x->fonts()[0];
    EXPECT_EQ(FontIndex::faceOf(f, 3)->number, 3);
    EXPECT_EQ(FontIndex::faceOf(f, 1)->number, 0);   // no such face: the first, as NanoCjkFace.h opens it
}

TEST(NanoFontIndex, AnotherFontUnderTheSameNameIsNoticed) {
    IndexMaker m = sample();
    std::vector<uint8_t> head(300, 7);
    m.fonts[0].headCrc = crc32Of(head.data(), head.size());
    const auto x = FontIndex::parse(m.bytes());
    ASSERT_TRUE(x != nullptr);
    const FontIndex::Font& f = x->fonts()[0];
    EXPECT_TRUE(FontIndex::same(f, 100000, head.data(), head.size()));
    EXPECT_FALSE(FontIndex::same(f, 100001, head.data(), head.size()));
    EXPECT_FALSE(FontIndex::same(f, 100000, head.data(), head.size() - 1));
    head[299] ^= 1;
    EXPECT_FALSE(FontIndex::same(f, 100000, head.data(), head.size()));
}

TEST(NanoFontIndex, ThePartOfACharacter) {
    const auto x = FontIndex::parse(sample().bytes());
    ASSERT_TRUE(x != nullptr);
    EXPECT_EQ(x->partFor(0, 0, 0x4E00), 0);
    EXPECT_EQ(x->partFor(0, 2, 0x4E00), 2);    // the other face's own forms
    EXPECT_EQ(x->partFor(0, 3, 0x4E00), -1);   // a rare one there
    EXPECT_EQ(x->partFor(0, 0, 0x3000), 0);    // in the language's part and the symbols: the language's
    EXPECT_EQ(x->partFor(0, 3, 0x3000), 1);
    EXPECT_EQ(x->partFor(0, 0, 0x3002), 1);
    EXPECT_EQ(x->partFor(0, 0, 0x5000), -1);
    EXPECT_EQ(x->partFor(1, 0, 0x4E00), -1);
    EXPECT_EQ(x->partFor(0, 40, 0x4E00), -1);
    EXPECT_EQ(x->partOf(0, PartKind::Symbols), 1);
    EXPECT_EQ(x->partOf(0, PartKind::Korean), -1);
}

TEST(NanoFontIndex, CutShortAnywhereIsRefused) {
    const std::vector<uint8_t> whole = sample().bytes();
    for (size_t n = 0; n < whole.size(); n++) {
        std::string why;
        EXPECT_TRUE(FontIndex::parse(std::vector<uint8_t>(whole.begin(), whole.begin() + (long)n), &why) == nullptr) << n;
        EXPECT_FALSE(why.empty()) << n;
    }
}

TEST(NanoFontIndex, AnyWrongByteIsRefused) {
    const std::vector<uint8_t> whole = sample().bytes();
    for (size_t i = 0; i < whole.size(); i++) {
        std::vector<uint8_t> b = whole;
        b[i] ^= 0x10;
        EXPECT_TRUE(FontIndex::parse(b) == nullptr) << i;
    }
}

// A sum made to fit wrong bytes: nothing outside the index is read (the memory checks watch), whatever it says.
TEST(NanoFontIndex, WrongNumbersUnderARightSumDoNotReachOutside) {
    const std::vector<uint8_t> whole = sample().bytes();
    size_t taken = 0;
    for (size_t i = 16; i + 4 <= whole.size(); i += 2) {
        for (const uint32_t v : {0xFFFFFFFFu, 0u, 0x7FFFFFFFu, (uint32_t)whole.size() - 4}) {
            std::vector<uint8_t> b = whole;
            memcpy(&b[i], &v, 4);
            const uint32_t crc = crc32Of(&b[16], b.size() - 16);
            memcpy(&b[12], &crc, 4);
            const auto x = FontIndex::parse(b);
            if (!x) continue;
            taken++;
            for (size_t f = 0; f < x->fonts().size(); f++)
                for (const FontIndex::Face& a : x->fonts()[f].faces)
                    for (const uint32_t cp : {0x20u, 0x3001u, 0x4E00u, 0xFFFFu, 0x1F600u}) {
                        FontIndex::find(a, cp);
                        x->partFor((int)f, a.number, cp);
                    }
        }
    }
    EXPECT_GT(taken, 0u);
}

TEST(NanoFontIndex, AnotherVersionIsRefused) {
    std::vector<uint8_t> b = sample().bytes();
    b[4]++;
    std::string why;
    EXPECT_TRUE(FontIndex::parse(b, &why) == nullptr);
    EXPECT_EQ(why, "another version");
}

TEST(NanoFontIndex, Widths) {
    // A full-width letter is the size itself; half of an odd size rounds up, as FreeType's does.
    for (int px = 6; px <= 128; px++) {
        EXPECT_EQ(widthAt(1000, scaleFor(px * 64, 1000)), px);
        EXPECT_EQ(widthAt(2048, scaleFor(px * 64, 2048)), px);
        EXPECT_EQ(widthAt(500, scaleFor(px * 64, 1000)), (px + 1) / 2) << px;
        EXPECT_EQ(widthAt(0, scaleFor(px * 64, 1000)), 0);
    }
    EXPECT_EQ(scaleFor(64, 0), 0);   // pictures have no size of their own
    EXPECT_EQ(widthAt(1000, 0), 0);
}
