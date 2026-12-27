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

// Tests the on-screen keyboard's Japanese, Chinese and Korean input (NanoOskInput.h).

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "NanoOskInput.h"

namespace android {
namespace {

// A field and one engine, driven as NanoOsk.cpp drives them.
template <class Engine>
struct Field {
    std::string text;
    int caret = 0;
    Engine im;
    bool fileName = false;   // File Explorer's Rename

    explicit Field(const std::string& before = "") : text(before), caret((int)before.size()) {}
    OskBuffer buf() { return OskBuffer{ &text, &caret, fileName }; }
    void key(uint32_t cp) {
        OskBuffer b = buf();
        if (!im.onCodepoint(cp, b)) nanoosk::insertAtCaret(text, caret, hangul::encodeUtf8(cp));
    }
    Field& type(const std::string& ascii) {
        for (char c : ascii) key((unsigned char)c);
        return *this;
    }
    Field& back() {
        OskBuffer b = buf();
        EXPECT_TRUE(im.onBackspace(b));   // each test only deletes what is being composed
        return *this;
    }
    bool offers(const std::string& s) const {
        const std::vector<std::string>& c = im.candidates();
        return std::find(c.begin(), c.end(), s) != c.end();
    }
    Field& pick(const std::string& s) {
        const std::vector<std::string>& c = im.candidates();
        const auto it = std::find(c.begin(), c.end(), s);
        EXPECT_TRUE(it != c.end()) << s;
        OskBuffer b = buf();
        if (it != c.end()) im.chooseCandidate((int)(it - c.begin()), b);
        return *this;
    }
    std::string done() {
        OskBuffer b = buf();
        im.commitComposing(b);
        return text;
    }
};
using Ja = Field<JapaneseInput>;
using Zh = Field<PinyinInput>;
using Ko = Field<HangulInput>;

std::string kana(const std::string& romaji) { return Ja().type(romaji).im.composingText(); }

TEST(NanoOskInput, JapaneseWordsFromTheirRomaji) {
    EXPECT_EQ(kana("nihon"), "にほん");
    EXPECT_EQ(kana("gakkou"), "がっこう");
    EXPECT_EQ(kana("toukyou"), "とうきょう");
    EXPECT_EQ(kana("shinbun"), "しんぶん");
    EXPECT_EQ(kana("Sakana"), "さかな");
}

TEST(NanoOskInput, JapaneseSpellingsThatUsedToStop) {
    EXPECT_EQ(kana("matcha"), "まっちゃ");
    EXPECT_EQ(kana("maccha"), "まっちゃ");
    EXPECT_EQ(kana("fan"), "ふぁん");
    EXPECT_EQ(kana("jetto"), "じぇっと");
    EXPECT_EQ(kana("shea"), "しぇあ");
    EXPECT_EQ(kana("chekku"), "ちぇっく");
    EXPECT_EQ(kana("pa-thi-"), "ぱーてぃー");
    EXPECT_EQ(kana("cafe"), "かふぇ");
    EXPECT_EQ(kana("webu"), "うぇぶ");
    EXPECT_EQ(kana("xtsu"), "っ");
    EXPECT_TRUE(Ja().type("vaiorin").offers("ヴァイオリン"));
}

TEST(NanoOskInput, LettersThatAreNoKanaDoNotStopTheNextOnes) {
    EXPECT_EQ(kana("tkanji"), "tかんじ");
    EXPECT_EQ(kana("shka"), "shか");
}

TEST(NanoOskInput, JapaneseSyllabicN) {
    EXPECT_EQ(kana("konnichiha"), "こんにちは");
    EXPECT_EQ(kana("konnnichiha"), "こんにちは");
    EXPECT_EQ(kana("honnda"), "ほんだ");
    EXPECT_EQ(kana("hon'ya"), "ほんや");
    EXPECT_EQ(kana("honn"), "ほん");
    EXPECT_EQ(kana("nnnn"), "んん");
    EXPECT_TRUE(Ja().type("honn").offers("本"));
    EXPECT_EQ(Ja().type("honn").done(), "ほん");
    EXPECT_EQ(Ja().type("honn").back().im.composingText(), "ほ");
    EXPECT_EQ(Ja().type("hon").back().im.composingText(), "ほ");
}

TEST(NanoOskInput, TheSecondNStaysTheSameKeyAfterAY) {
    Ja f;
    f.type("honny").back();   // the y was a slip
    EXPECT_EQ(f.im.composingText(), "ほん");
    EXPECT_TRUE(f.offers("本"));
    EXPECT_EQ(f.done(), "ほん");
    EXPECT_EQ(Ja().type("honny").back().back().im.composingText(), "ほ");
    EXPECT_EQ(Ja().type("honny").back().type("da").im.composingText(), "ほんだ");
    EXPECT_EQ(Ja().type("honnyan").im.composingText(), "ほんにゃん");   // the last n is a new one
    EXPECT_EQ(Ja().type("honny").pick("本").type("a").im.composingText(), "や");   // 本 took both n
}

TEST(NanoOskInput, NnBeforeAVowelOffersBothWords) {
    EXPECT_TRUE(Ja().type("gennin").offers("原因"));
    EXPECT_TRUE(Ja().type("tanni").offers("単位"));
    EXPECT_TRUE(Ja().type("honnya").offers("本屋"));
    EXPECT_FALSE(Ja().type("honnya").offers("ほんや"));   // only words the table has
}

TEST(NanoOskInput, AChosenWordKeepsTheLettersAfterIt) {
    Ja f;
    f.type("kanak").pick("仮名");
    EXPECT_EQ(f.text, "仮名");
    EXPECT_EQ(f.im.composingText(), "k");
    f.type("u");
    EXPECT_EQ(f.im.composingText(), "く");

    Ja n;
    n.type("nihon").pick("日本");   // its last n was part of the word
    EXPECT_EQ(n.text, "日本");
    EXPECT_EQ(n.im.composingText(), "");
}

TEST(NanoOskInput, JapaneseMarksFollowJapaneseText) {
    EXPECT_EQ(kana("ra-men"), "らーめん");
    EXPECT_TRUE(Ja().type("ra-men").offers("ラーメン"));
    EXPECT_EQ(Ja().type("hai,desu.").done(), "はい、です。");
    EXPECT_EQ(Ja().type("ra").pick("ラ").type("-").text, "ラー");
    EXPECT_EQ(Ja().type("nihon").pick("日本").type(".").text, "日本。");
}

TEST(NanoOskInput, MarksInAddressesAndNumbersStayAscii) {
    EXPECT_EQ(Ja().type("192.168.1.10").text, "192.168.1.10");
    EXPECT_EQ(Ja("example").type(".-,").text, "example.-,");
    EXPECT_EQ(Ja("日本").type("-").text, "日本-");   // ー follows kana only
    EXPECT_EQ(Ja().type("-.").text, "-.");
}

TEST(NanoOskInput, AFileNameKeepsTheDotOfItsExtension) {
    Ja f;
    f.fileName = true;
    EXPECT_EQ(f.type("mario").pick("マリオ").type(".gb").done(), "マリオ.gb");
    Ja g;
    g.fileName = true;
    EXPECT_EQ(g.type("ge-mu.7z").done(), "げーむ.7z");   // ー is part of a name
}

TEST(NanoOskInput, ALongLineLosesNoKey) {
    std::string all;
    for (int i = 0; i < 100; i++) all += "あ";
    EXPECT_EQ(Ja().type(std::string(100, 'a')).done(), all);

    std::string ma;
    for (int i = 0; i < 20; i++) ma += "吗";
    std::string typed;
    for (int i = 0; i < 20; i++) typed += "ma";
    const std::string text = Zh().type(typed).done();
    EXPECT_EQ(text.size(), ma.size());   // 20 characters, none left as letters
    EXPECT_EQ(text.find('a'), std::string::npos);
}

TEST(NanoOskInput, ChineseBySyllable) {
    Zh f;
    f.type("nihao").pick("你");
    EXPECT_EQ(f.im.composingText(), "hao");
    f.pick("好");
    EXPECT_EQ(f.text, "你好");
    EXPECT_EQ(Zh().type("zhongguo").done(), "中国");
    EXPECT_EQ(Zh().type("women").back().im.composingText(), "wome");
}

TEST(NanoOskInput, AMarkEndsAllTheChineseSyllables) {
    Zh f;
    f.type("nihao.");
    EXPECT_EQ(f.text, "你好.");
    EXPECT_EQ(f.im.composingText(), "");
    EXPECT_TRUE(f.im.candidates().empty());
    EXPECT_EQ(Zh().type("nihao ").text, "你好 ");
}

TEST(NanoOskInput, ChineseLettersSplitIntoWholeSyllables) {
    // fang and ping would leave "uan" and "uo" behind as letters.
    EXPECT_EQ(Zh().type("fanguan").pick("饭").pick("馆").text, "饭馆");
    EXPECT_EQ(Zh().type("canguan").pick("餐").pick("馆").text, "餐馆");
    EXPECT_EQ(Zh().type("nver").pick("女").pick("儿").text, "女儿");
    // Both ways to split are offered, the longer syllable first.
    EXPECT_EQ(Zh().type("henan").pick("河").pick("南").text, "河南");
    EXPECT_EQ(Zh().type("henan").pick("很").im.composingText(), "an");
    EXPECT_EQ(Zh().type("xian").pick("西").pick("安").text, "西安");
    EXPECT_TRUE(Zh().type("xian").offers("先"));
}

TEST(NanoOskInput, AHalfTypedChineseWordOffersItsFirstSyllable) {
    // On the way to bieren and tiangong; bi + er and ti + ang are whole too.
    EXPECT_TRUE(Zh().type("bier").offers("比"));
    EXPECT_EQ(Zh().type("bier").pick("别").type("en").pick("人").text, "别人");
    EXPECT_TRUE(Zh().type("tiang").offers("天"));
    // A whole split stays in front: ban + gong, not bang.
    EXPECT_EQ(Zh().type("bangong").im.candidates()[0], Zh().type("ban").im.candidates()[0]);
}

TEST(NanoOskInput, AnApostropheSplitsChineseSyllables) {
    Zh f;
    f.type("xi'an");
    EXPECT_FALSE(f.offers("先"));
    EXPECT_EQ(f.pick("西").pick("安").text, "西安");
    EXPECT_EQ(Zh().type("'").text, "'");         // nothing to split
    EXPECT_EQ(Zh().type("don't").done(), "don't");
}

TEST(NanoOskInput, ChineseUmlautSyllablesUnderBothSpellings) {
    EXPECT_TRUE(Zh().type("lve").offers("略"));
    EXPECT_TRUE(Zh().type("lue").offers("略"));
    EXPECT_TRUE(Zh().type("nue").offers("虐"));
}

TEST(NanoOskInput, KoreanSyllables) {
    Ko f;
    for (uint32_t jamo : { 0x314Eu, 0x314Fu, 0x3134u, 0x3131u, 0x3161u, 0x3139u }) f.key(jamo);   // h a n g eu r
    EXPECT_EQ(f.text, "한");
    EXPECT_EQ(f.im.composingText(), "글");
    f.key('.');
    EXPECT_EQ(f.text, "한글.");
    EXPECT_EQ(f.im.composingText(), "");
}

TEST(NanoOskInput, KoreanBackspaceTakesOneKeyAtATime) {
    Ko f;
    for (uint32_t jamo : { 0x3131u, 0x3157u, 0x314Fu, 0x3142u, 0x3145u }) f.key(jamo);   // g o a b s
    EXPECT_EQ(f.im.composingText(), "괎");
    EXPECT_EQ(f.back().im.composingText(), "괍");
    EXPECT_EQ(f.back().im.composingText(), "과");
    EXPECT_EQ(f.back().im.composingText(), "고");
    EXPECT_EQ(f.back().im.composingText(), "ㄱ");
    EXPECT_EQ(f.back().im.composingText(), "");
}

// The engines look the tables up by halving, so a row out of order is never found.
TEST(NanoOskInput, TheTablesAreSorted) {
    ASSERT_EQ((size_t)kOskKanaCount, sizeof(kOskKana) / sizeof(kOskKana[0]));
    ASSERT_EQ((size_t)kPySylCount, sizeof(kPySyl) / sizeof(kPySyl[0]));
    ASSERT_EQ((size_t)kKjEntryCount, sizeof(kKjEntry) / sizeof(kKjEntry[0]));
    for (int i = 1; i < kOskKanaCount; i++) EXPECT_LT(std::string(kOskKana[i - 1].romaji), kOskKana[i].romaji);
    for (int i = 1; i < kPySylCount; i++) EXPECT_LT(std::string(kPySyl[i - 1].syl), kPySyl[i].syl);
    for (int i = 1; i < kKjEntryCount; i++) EXPECT_LT(std::string(kKjEntry[i - 1].reading), kKjEntry[i].reading);
}

} // namespace
} // namespace android
