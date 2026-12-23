#include <gtest/gtest.h>

#include "NanoTextWrap.h"

using namespace android;

namespace {

// A stand-in for measureText: 10 px a character, 20 px a CJK one, nothing for a combining mark.
float width(const std::string& s) {
    float w = 0;
    for (size_t k = 0; k < s.size();) {
        const unsigned char b = (unsigned char)s[k];
        const size_t len = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        uint32_t cp = len == 1 ? b : (uint32_t)(b & (0x7F >> len));
        for (size_t j = 1; j < len && k + j < s.size(); j++) cp = (cp << 6) | ((unsigned char)s[k + j] & 0x3F);
        k += len;
        if (cp == 0xE31 || (cp >= 0xE34 && cp <= 0xE3A) || (cp >= 0xE47 && cp <= 0xE4E)) continue;
        w += textwrap::cjk(cp) ? 20.0f : 10.0f;
    }
    return w;
}

const textwrap::Measure kMeas = width;

std::vector<std::string> lines(std::initializer_list<const char*> l) {
    return std::vector<std::string>(l.begin(), l.end());
}

// The code point of the 3-byte UTF-8 character (Thai) at byte at of s.
uint32_t char3(const std::string& s, size_t at) {
    const unsigned char* p = (const unsigned char*)s.data() + at;
    return ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
}

}  // namespace

TEST(TextWrap, BreaksAtSpaces) {
    EXPECT_EQ(textwrap::wrap("aaa bbb ccc", 75, kMeas), lines({"aaa bbb", "ccc"}));
    EXPECT_EQ(textwrap::wrap("aaa  bbb", 75, kMeas), lines({"aaa bbb"}));
    EXPECT_EQ(textwrap::wrap(" aaa bbb ", 30, kMeas), lines({"aaa", "bbb"}));
    EXPECT_EQ(textwrap::wrap("aaa", 75, kMeas), lines({"aaa"}));
    EXPECT_TRUE(textwrap::wrap("", 75, kMeas).empty());
}

TEST(TextWrap, NewlinesStartLines) {
    EXPECT_EQ(textwrap::wrap("a\nb", 75, kMeas), lines({"a", "b"}));
    EXPECT_EQ(textwrap::wrap("a\n\nb", 75, kMeas), lines({"a", "", "b"}));
}

TEST(TextWrap, ChineseAndJapaneseBreakBetweenCharacters) {
    EXPECT_EQ(textwrap::wrap("一二三四五六七八", 70, kMeas), lines({"一二三", "四五六", "七八"}));
    // Latin words in the text stay whole; the text around them breaks anywhere.
    EXPECT_EQ(textwrap::wrap("ゲームに Start + Select を渡す", 150, kMeas),
              lines({"ゲームに Start", "+ Select を渡す"}));
    EXPECT_EQ(textwrap::wrap("設定Select設定", 100, kMeas), lines({"設定Select", "設定"}));
}

TEST(TextWrap, KinsokuRules) {
    // No line starts with closing punctuation, a small kana or the long vowel mark.
    EXPECT_EQ(textwrap::wrap("一二。三四", 40, kMeas), lines({"一", "二。", "三四"}));
    EXPECT_EQ(textwrap::wrap("一二ョ三", 40, kMeas), lines({"一", "二ョ", "三"}));
    EXPECT_EQ(textwrap::wrap("一二ー三", 40, kMeas), lines({"一", "二ー", "三"}));
    EXPECT_EQ(textwrap::wrap("一二）三", 40, kMeas), lines({"一", "二）", "三"}));
    // No line ends with an opening bracket.
    EXPECT_EQ(textwrap::wrap("一「二三", 40, kMeas), lines({"一", "「二", "三"}));
    EXPECT_FALSE(textwrap::cjkBreak(0x4E00, 0x3002));   // before 。
    EXPECT_FALSE(textwrap::cjkBreak(0x300C, 0x4E00));   // after 「
    EXPECT_TRUE(textwrap::cjkBreak(0x3002, 0x4E00));    // after 。
    EXPECT_FALSE(textwrap::cjkBreak(0x4E00, 0xFF61));   // before half-width ｡
    EXPECT_FALSE(textwrap::cjkBreak(0x4E00, 0xFF64));   // before half-width ､
    EXPECT_FALSE(textwrap::cjkBreak(0xFF62, 0x4E00));   // after half-width ｢
    EXPECT_TRUE(textwrap::cjkBreak('t', 0x3092));        // Select|を
    EXPECT_FALSE(textwrap::cjkBreak('a', 'b'));
}

TEST(TextWrap, KoreanBreaksAtSpaces) {
    EXPECT_FALSE(textwrap::cjk(0xAC00));
    EXPECT_EQ(textwrap::wrap("빠른 메뉴", 30, kMeas), lines({"빠른", "메뉴"}));
}

TEST(TextWrap, ThaiPhrasesStayWholeWhenTheyFit) {
    // Two phrases of 3 and 4 characters: the second goes to the next line whole.
    EXPECT_EQ(textwrap::wrap("ปิดเปิ ดเมนู", 50, kMeas), lines({"ปิดเปิ", "ดเมนู"}));
}

TEST(TextWrap, ThaiWiderThanALineBreaksOutsideClusters) {
    // สวัสดีครับ: never before a combining vowel or tone mark, never after a leading vowel.
    const std::string thai = "สวัสดีครับผมเอง";
    const auto got = textwrap::wrap(thai, 40, kMeas);
    ASSERT_TRUE(got.size() > 1);
    std::string joined;
    for (const auto& l : got) {
        EXPECT_TRUE(width(l) <= 40.0f) << l;
        const uint32_t first = char3(l, 0), last = char3(l, l.size() - 3);
        EXPECT_TRUE(first != 0xE31 && !(first >= 0xE34 && first <= 0xE3A) && !(first >= 0xE47 && first <= 0xE4E)
                    && first != 0xE32 && first != 0xE33)
            << l;
        EXPECT_FALSE(last >= 0xE40 && last <= 0xE44) << l;
        joined += l;
    }
    EXPECT_EQ(joined, thai);
}

TEST(TextWrap, AThaiVowelCountsWithItsConsonant) {
    // The vowel after กา's consonant, and the consonant after เก's vowel, went past the line's end.
    EXPECT_EQ(textwrap::wrap("กกกกากก", 40, kMeas), lines({"กกก", "กากก"}));
    EXPECT_EQ(textwrap::wrap("กกกเกก", 40, kMeas), lines({"กกก", "เกก"}));
}

TEST(TextWrap, ALongWordBreaksBetweenCharacters) {
    EXPECT_EQ(textwrap::wrap("ab abcdefghij c", 35, kMeas), lines({"ab", "abc", "def", "ghi", "j c"}));
    // One character wider than the line gets a line of its own.
    EXPECT_EQ(textwrap::wrap("一二", 15, kMeas), lines({"一", "二"}));
}

TEST(TextWrap, ClipCutsTheLastLineWithAnEllipsis) {
    EXPECT_EQ(textwrap::clip(lines({"aaa bbb", "ccc ddd", "eee"}), 2, 70, kMeas), lines({"aaa bbb", "ccc..."}));
    EXPECT_EQ(textwrap::clip(lines({"aaa bbb", "ccc ddd"}), 2, 70, kMeas), lines({"aaa bbb", "ccc ddd"}));
    EXPECT_EQ(textwrap::clip(lines({"一二三", "四五六", "七"}), 2, 60, kMeas), lines({"一二三", "四..."}));
    // A line without a break is cut at a character.
    EXPECT_EQ(textwrap::clip(lines({"abcdefg", "h"}), 1, 70, kMeas), lines({"abcd..."}));
    EXPECT_EQ(textwrap::clip(lines({"a", "b"}), 0, 70, kMeas), lines({}));
}

// A description may go on until the next item of the list would leave the screen.
TEST(TextWrap, DescriptionLinesWhileTheNextItemStaysOnTheScreen) {
    EXPECT_EQ(textwrap::descLineCap(480, 246, 14.7f, 2.6f), 10);     // 640x480: the 10th ends at 381
    EXPECT_EQ(textwrap::descLineCap(720, 370, 18.4f, 3.3f), 12);     // 720x720 and 1280x720
    EXPECT_EQ(textwrap::descLineCap(640, 300, 18.1f, 3.2f), 13);     // 480x640
    EXPECT_EQ(textwrap::descLineCap(1280, 510, 15.1f, 2.7f), 14);    // 720x1280: the most there is
    // Lower on the screen: fewer, never under 4.
    EXPECT_EQ(textwrap::descLineCap(640, 400, 18.1f, 3.2f), 7);
    EXPECT_EQ(textwrap::descLineCap(480, 450, 14.7f, 2.6f), 4);
}
