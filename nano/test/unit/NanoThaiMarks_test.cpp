// Where Thai's marks go in a line drawn glyph by glyph (NanoThaiMarks.h), on the glyph boxes of the font
// both builds draw Thai with: a tone mark clear of the vowel or ring under it, a mark clear of a tall
// consonant's stem, and nothing moved that need not be.

#include "NanoThaiMarks.h"

#include <cmath>
#include <string>
#include <vector>

#include <gtest/gtest.h>

using namespace android::nanothai;

namespace {

// Noto Sans Thai 2.002's boxes, in 1/1000 em from the pen: left, bottom, right, top, advance.
struct Glyph { char32_t cp; int l, b, r, t, adv; };
const Glyph kFont[] = {
    {U'ก', 66, 0, 519, 558, 600},      {U'ข', 54, -10, 466, 554, 547},   {U'ท', 84, 0, 528, 558, 609},
    {U'น', 81, -10, 525, 548, 613},    {U'ป', 81, -10, 523, 745, 605},   {U'ฝ', 86, 0, 561, 745, 652},
    {U'ฟ', 41, 0, 661, 745, 682},      {U'า', 10, 0, 325, 558, 406},
    {0x0E31, -331, 635, 42, 779, 0},   {0x0E33, -268, 0, 325, 791, 406}, {0x0E34, -514, 635, -89, 706, 0},
    {0x0E35, -514, 635, -88, 787, 0},  {0x0E36, -514, 635, -76, 800, 0}, {0x0E37, -514, 635, -89, 787, 0},
    {0x0E38, -219, -261, -90, -64, 0}, {0x0E47, -447, 620, -99, 846, 0}, {0x0E48, -178, 635, -90, 846, 0},
    {0x0E49, -368, 635, -58, 840, 0},  {0x0E4C, -269, 606, -27, 751, 0}, {0x0E4D, -268, 611, -50, 791, 0},
    {U'a', 50, -10, 480, 545, 560},    {U' ', 0, 0, 0, 0, 260},
};

Box box(char32_t cp, int em) {
    for (const Glyph& g : kFont) {
        if (g.cp != cp) continue;
        const auto down = [em](int v) { return (int)std::floor(v * em / 1000.0); };
        const auto up = [em](int v) { return (int)std::ceil(v * em / 1000.0); };
        const int adv = (int)std::lround(g.adv * em / 1000.0);
        if (g.l == g.r) return {0, 0, 0, 0, adv};
        return {down(g.l), up(g.t), up(g.r) - down(g.l), up(g.t) - down(g.b), adv};
    }
    ADD_FAILURE() << "no box for " << (uint32_t)cp;
    return {0, 0, 0, 0, 0};
}

// A line's glyphs as a drawing place lays them: left and right edges on the line, foot and top over the
// baseline, and how each was moved.
struct Placed { int left, right, foot, top; Move move; };

std::vector<Placed> lay(const std::u32string& text, int em) {
    std::vector<Placed> out;
    Marks marks;
    int pen = 0;
    for (char32_t cp : text) {
        const Box b = box(cp, em);
        const Move m = marks.next(cp, b, em);
        if (marks.before() > 0 && !out.empty()) {
            out.back().move.up += marks.before();
            out.back().foot += marks.before();
            out.back().top += marks.before();
        }
        const int left = pen + b.left + m.dx, top = b.top + m.up;
        out.push_back({left, left + b.w, top - b.h, top, m});
        pen += b.advance;
    }
    return out;
}

const int kSizes[] = {13, 20, 24, 26, 32, 39, 52, 64, 128};

}  // namespace

TEST(ThaiMarks, AToneMarkStandsClearOfTheVowelUnderIt) {
    for (int em : kSizes)
        for (const char32_t* word : {U"ที่", U"กิ่", U"ขึ้", U"กื้", U"กั้", U"กิ์", U"กํ้"}) {
            SCOPED_TRACE(em);
            const std::vector<Placed> g = lay(word, em);
            ASSERT_EQ(g.size(), 3u);
            EXPECT_EQ(g[1].move.up, 0);
            EXPECT_GE(g[2].foot - g[1].top, 1);                       // a gap,
            EXPECT_LE(g[2].foot - g[1].top, std::max(1, em / 12));    // and a small one
            EXPECT_EQ(g[2].move.dx, 0);
            EXPECT_LE(g[2].top, (int)std::ceil(em * (0.8 + kAboveLine)));   // the room a clip gives it
        }
}

TEST(ThaiMarks, AToneMarkBeforeSaraAmStandsOverItsRing) {
    for (int em : kSizes) {
        SCOPED_TRACE(em);
        const std::vector<Placed> g = lay(U"น้ำ", em);
        EXPECT_GE(g[1].foot - g[2].top, 1);
        EXPECT_EQ(g[2].move.up, 0);
        // Sara aa has no ring: the mark stays down.
        EXPECT_EQ(lay(U"น้า", em)[1].move.up, 0);
    }
}

TEST(ThaiMarks, AMarkAfterATallConsonantStandsBesideItsStem) {
    for (int em : kSizes)
        for (const char32_t* word : {U"ปิ", U"ปี", U"ปั", U"ป่", U"ป้", U"ป์", U"ฝั", U"ฝ่", U"ฟื", U"ฟ้", U"ฟ์"}) {
            SCOPED_TRACE(em);
            const std::vector<Placed> g = lay(word, em);
            EXPECT_LE(g[1].right, g[0].right - (int)std::lround(em * 0.09));   // the stem's width
            EXPECT_EQ(g[1].move.up, 0);
        }
}

TEST(ThaiMarks, BothAtOnceAndAVowelUnderTheConsonantBetween) {
    for (int em : kSizes) {
        SCOPED_TRACE(em);
        const std::vector<Placed> pi = lay(U"ปี่", em);
        EXPECT_GE(pi[2].foot - pi[1].top, 1);
        EXPECT_EQ(pi[2].right, pi[1].right);
        const std::vector<Placed> pu = lay(U"ปุ่", em);   // ปุ่ม
        EXPECT_EQ(pu[1].move.dx, 0);
        EXPECT_LT(pu[2].move.dx, 0);
        EXPECT_EQ(pu[2].move.up, 0);
    }
}

TEST(ThaiMarks, WhatDoesNotCollideStaysWhereTheFontPutsIt) {
    for (const char32_t* text : {U"ก่า", U"กิน", U"ก็", U"กุ่น", U"นา ปา", U"aท่a", U"กิ ก่", U"ปน่", U"ป น่"}) {
        for (const Placed& g : lay(text, 26)) {
            EXPECT_EQ(g.move.dx, 0);
            EXPECT_EQ(g.move.up, 0);
        }
    }
}

TEST(ThaiMarks, AFontWhoseToneMarksAreHighAlreadyKeepsThem) {
    Marks m;
    m.next(0x0E17, {2, 15, 12, 15, 16}, 26);
    m.next(0x0E35, {-13, 20, 11, 4, 0}, 26);
    EXPECT_EQ(m.next(0x0E48, {-5, 30, 3, 6, 0}, 26).up, 0);
}

TEST(ThaiMarks, TheBoxesOfAFontWithoutThaiStayInTheirRow) {
    // A missing glyph's box has an advance, whichever character it stands for.
    const Box missing = {2, 19, 12, 19, 16};
    Marks m;
    for (char32_t cp : {0x0E1B, 0x0E35, 0x0E48, 0x0E33}) {
        const Move v = m.next(cp, missing, 26);
        EXPECT_EQ(v.dx, 0);
        EXPECT_EQ(v.up, 0);
        EXPECT_EQ(m.before(), 0);
    }
}

TEST(ThaiMarks, FindsTheToneMarksOfAText) {
    EXPECT_TRUE(hasToneMark("ปิดเครื่อง"));
    EXPECT_TRUE(hasToneMark("Game สิทธิ์"));
    EXPECT_FALSE(hasToneMark("ปิด"));
    EXPECT_FALSE(hasToneMark("Power Off"));
    EXPECT_FALSE(hasToneMark("ゲーム"));
    EXPECT_FALSE(hasToneMark("\xE0\xB9"));   // cut inside a character
    EXPECT_FALSE(hasToneMark(""));
}
