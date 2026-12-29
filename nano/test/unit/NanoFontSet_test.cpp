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

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "NanoCjkFace.h"
#include "NanoFontSet.h"
#include "nano_test_font.h"

using namespace android::nanofont;
namespace tf = nanotestfont;
using Has = FontSet::Has;
using Script = FontSet::Script;

namespace {

constexpr char kCjk[] = "/f/Cjk.ttc", kThai[] = "/f/Thai.ttf", kSymbols[] = "/f/Symbols.ttf", kPack[] = "/f/pack";
constexpr uint32_t kCommon = 0x4E00, kRare = 0x5000, kKorean = 0xAC00;   // in a part; in none; in the Korean one

// The card: files in memory, whose reads can be held up, or fail.
class Card : public FontReader {
 public:
    int64_t size(const std::string& path) override {
        const auto it = files.find(path);
        return it == files.end() ? kNoFile : (int64_t)it->second.size();
    }
    bool read(const std::string& path, uint32_t off, void* dst, uint32_t n) override {
        std::unique_lock<std::mutex> lk(mu);
        reads++;
        go.wait(lk, [&] { return held.empty() || path.find(held) == std::string::npos; });
        const auto it = files.find(path);
        if (broken || it == files.end() || (uint64_t)off + n > it->second.size()) return false;
        memcpy(dst, it->second.data() + off, n);
        return true;
    }
    void hold(const std::string& what) {   // the files with this in their path; "": none
        std::lock_guard<std::mutex> lk(mu);
        held = what;
        go.notify_all();
    }
    void breakIt(bool b) {
        std::lock_guard<std::mutex> lk(mu);
        broken = b;
    }
    int readCount() {
        std::lock_guard<std::mutex> lk(mu);
        return reads;
    }
    std::map<std::string, std::vector<uint8_t>> files;   // before the first ask

 private:
    std::mutex mu;
    std::condition_variable go;
    std::string held;
    bool broken = false;
    int reads = 0;
};

tf::Bytes cjkFile(int faces) {
    tf::Font f;
    f.glyphs = 6000;
    f.faces.clear();
    // Each face has other forms for the same Chinese characters, and the same Korean ones.
    for (int i = 0; i < faces; i++)
        f.faces.push_back({{0x20, 0x7E, 1}, {0x4E00, 0x4E00 + 999, 100 + 1000 * (uint32_t)i}, {kKorean, kKorean + 99, 5000}});
    return tf::makeFont(f);
}

// The ranges drawing these characters reads, for a part of the pack.
std::vector<Range> rangesFor(const std::shared_ptr<Card>& card, int face, const std::vector<uint32_t>& chars) {
    std::vector<Range> log;
    OpenRequest q;
    q.path = kCjk;
    q.face = face;
    q.readsOnDemand = true;
    q.log = &log;
    OpenFailure failure;
    const auto o = openFont(card, q, &failure, nullptr);
    if (!o) return {};
    log.clear();
    FT_Set_Pixel_Sizes(o->face(), 0, 32);
    for (const uint32_t cp : chars) FT_Load_Glyph(o->face(), FT_Get_Char_Index(o->face(), cp), FT_LOAD_NO_BITMAP);
    return joined(log, 64);
}

constexpr uint32_t kSymbol = kCommon + 98;   // among the common letters and among the symbols, with the one after

struct Rig {
    std::shared_ptr<Card> card = std::make_shared<Card>();
    std::shared_ptr<std::atomic<int64_t>> now = std::make_shared<std::atomic<int64_t>>(1000);
    std::shared_ptr<std::atomic<int>> wakes = std::make_shared<std::atomic<int>>(0);
    std::shared_ptr<const FontIndex> index;
    std::unique_ptr<FontSet> set;
    int cjk = -1, thai = -1, symbols = -1;

    explicit Rig(bool withPack = true, int faces = 4) {
        card->files[kCjk] = cjkFile(faces);
        card->files[kThai] = tf::makeFont({{{{0xE01, 0xE3A, 1}}}, 100, true, 0});
        card->files[kSymbols] = tf::makeFont({{{{0x20, 0x7E, 1}, {0x2190, 0x21FF, 1}}}, 200, true, 0});
        if (withPack) index = makeIndex(faces);
    }

    std::shared_ptr<const FontIndex> makeIndex(int faces) {
        IndexMaker m;
        std::vector<Range> recorded;
        for (const auto& [path, mode] : {std::pair<const char*, Mode>{kCjk, Mode::Ranges}, {kThai, Mode::Whole}, {kSymbols, Mode::Recorded}}) {
            const std::vector<uint8_t>& file = card->files[path];
            FontLayout layout;
            EXPECT_TRUE(layoutOf(*card, path, &layout));
            IndexMaker::Font f;
            f.name = std::string(path).substr(3);
            f.size = (uint32_t)file.size();
            f.headLen = layout.headLen;
            f.headCrc = crc32Of(file.data(), layout.headLen);
            f.mode = mode;
            for (int n = 0; n < (mode == Mode::Ranges ? faces : 1); n++) {
                std::vector<Range> log;
                OpenRequest q;
                q.path = path;
                q.face = n;
                q.readsOnDemand = true;
                q.log = &log;
                OpenFailure failure;
                const auto o = openFont(card, q, &failure, nullptr);
                if (!o) return nullptr;
                IndexMaker::Face a;
                a.number = n;
                a.unitsPerEm = o->face()->units_per_EM;
                a.runs = IndexMaker::runsOf(charsOf(o->face()));
                if (mode == Mode::Ranges) a.open = joined(log, 64);
                if (mode == Mode::Ranges) a.keep = keepRanges(*card, path, n);
                f.faces.push_back(a);
            }
            m.fonts.push_back(f);
            if (mode != Mode::Recorded) continue;
            // What opening it and drawing one symbol reads, as the pack's maker finds it (nano/fontpack).
            f.mode = Mode::Ranges;
            IndexMaker one;
            one.fonts.push_back(f);
            std::vector<Range> log;
            OpenRequest q;
            q.path = path;
            q.index = FontIndex::parse(one.bytes());
            q.readsOnDemand = true;
            q.log = &log;
            OpenFailure failure;
            const auto o = openFont(card, q, &failure, nullptr);
            if (!o) return nullptr;
            FT_Set_Pixel_Sizes(o->face(), 0, 32);
            FT_Load_Glyph(o->face(), FT_Get_Char_Index(o->face(), 0x2190), FT_LOAD_RENDER | FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT);
            recorded = joined(log, 8);
        }
        std::vector<uint8_t>& pack = card->files[kPack];
        pack.assign(16, 0);
        const auto part = [&](PartKind kind, uint32_t bits, int face, uint32_t first, uint32_t count) {
            std::vector<uint32_t> chars;
            for (uint32_t i = 0; i < count; i++) chars.push_back(first + i);
            const auto b = FontBlock::read(rangesFor(card, face, chars), [&](const Range& r, uint8_t* to) {
                memcpy(to, card->files[kCjk].data() + r.off, r.len);
                return true;
            });
            m.parts.push_back({kind, 0, bits, (uint32_t)pack.size(), (uint32_t)b->memory().size(),
                               crc32Of(b->memory().data(), b->memory().size()), chars});
            pack.insert(pack.end(), b->memory().begin(), b->memory().end());
        };
        const auto symbol = FontBlock::read(recorded, [&](const Range& r, uint8_t* to) {
            memcpy(to, card->files[kSymbols].data() + r.off, r.len);
            return true;
        });
        m.parts.push_back({PartKind::Symbols, 2, 1, (uint32_t)pack.size(), (uint32_t)symbol->memory().size(),
                           crc32Of(symbol->memory().data(), symbol->memory().size()), {0x2190}});
        pack.insert(pack.end(), symbol->memory().begin(), symbol->memory().end());
        part(PartKind::Japanese, 1, 0, kCommon, 100);
        part(PartKind::Korean, faces > 1 ? 0xF : 1, 0, kKorean, 100);
        if (faces > 2) part(PartKind::Simplified, 4, 2, kCommon, 100);
        part(PartKind::Symbols, 1, 0, kSymbol, 2);
        return FontIndex::parse(m.bytes());
    }

    // As the menu adds them. With the language, as at the start.
    void start(const std::string& language = "en") {
        FontWorker::Setup s;
        s.reader = card;
        s.index = index;
        s.pack = kPack;
        s.open = fontOpener(index, kPack);
        s.wake = [w = wakes] { ++*w; };
        s.nowMs = [n = now] { return n->load(); };
        set = std::make_unique<FontSet>(s);
        cjk = set->add(kCjk, Script::Cjk, android::nanocjk::menuFaceFor(language));
        thai = set->add(kThai, Script::Thai);
        symbols = set->add(kSymbols, Script::Other);
        set->setLanguage(language, *now);
    }

    // What the menu does with a letter: true: drawn. Else it waits for it, or has no such letter (*never).
    bool draw(int font, uint32_t cp, bool* never = nullptr, int size = 32) {
        set->use(font, *now);
        if (const FT_Face f = set->face(font)) {
            FT_Set_Pixel_Sizes(f, 0, (FT_UInt)size);
            if (FT_Load_Glyph(f, FT_Get_Char_Index(f, cp), FT_LOAD_RENDER | FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT) == 0) {
                set->drawn(key(cp));
                return true;
            }
        }
        const bool waits = set->wait(font, key(cp), cp, *now);
        if (never) *never = !waits;
        return false;
    }
    static uint64_t key(uint32_t cp) { return (uint64_t)32 << 32 | cp; }
    bool held(uint32_t cp) { return set->held(key(cp), *now); }

    // Takes what comes until done() or 20 s have gone by.
    FontSet::News until(const std::function<bool(const FontSet::News&)>& done) {
        FontSet::News all;
        for (int i = 0; i < 20000 && !done(all); i++) {
            if (!set->due(*now)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            const FontSet::News n = set->take(*now);
            all.redraw = all.redraw || n.redraw;
            all.forms = all.forms || n.forms;
            all.letters.insert(all.letters.end(), n.letters.begin(), n.letters.end());
        }
        EXPECT_TRUE(done(all));
        return all;
    }
    FontSet::News untilIdle() {
        return until([this](const FontSet::News&) { return set->idle(); });
    }
};

int glyphOf(const Rig& r, uint32_t cp) { return (int)FT_Get_Char_Index(r.set->face(r.cjk), cp); }

}  // namespace

TEST(NanoFontSet, NothingIsReadUntilATextNeedsIt) {
    Rig r;
    r.start();
    const int reads = r.card->readCount();
    EXPECT_FALSE(r.set->due(*r.now));
    EXPECT_TRUE(r.set->languageReady());
    EXPECT_EQ(r.set->nextMs(), INT64_MAX);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    EXPECT_EQ(r.card->readCount(), reads);
    EXPECT_EQ(r.set->bytes(), 0u);
    // Which font has a letter, and how wide it is, is known all the same.
    EXPECT_TRUE(r.set->has(r.cjk, kCommon) == Has::Yes);
    EXPECT_TRUE(r.set->has(r.cjk, 0xE01) == Has::No);
    EXPECT_TRUE(r.set->has(r.thai, 0xE01) == Has::Yes);
    EXPECT_EQ(r.set->add("/f/none.ttf", Script::Other), -1);
}

TEST(NanoFontSet, TheWidthBeforeIsTheWidthAfter) {
    for (const bool withPack : {true, false}) {
        Rig r(withPack);
        r.start();
        if (!withPack) {   // the first letter opens the font, whose widths are then known
            EXPECT_EQ(r.set->width(r.cjk, kCommon, 32 * 64), -1);
            r.draw(r.cjk, kRare);
            r.untilIdle();
        }
        for (const int size : {9, 32, 47, 128})
            for (uint32_t cp = kCommon; cp < kCommon + 60; cp += 7) {
                const int before = r.set->width(r.cjk, cp, size * 64);
                for (int i = 0; i < 20 && !r.draw(r.cjk, cp, nullptr, size); i++) r.untilIdle();
                EXPECT_EQ(before, (int)(r.set->face(r.cjk)->glyph->advance.x >> 6)) << size << " " << cp;
            }
    }
}

TEST(NanoFontSet, ACommonLetterComesWithItsPartAndARareOneAlone) {
    Rig r;
    r.start();
    EXPECT_FALSE(r.draw(r.cjk, kCommon));
    EXPECT_TRUE(r.held(kCommon));
    const FontSet::News n = r.untilIdle();
    EXPECT_TRUE(n.redraw);
    EXPECT_FALSE(n.forms);
    EXPECT_EQ(n.letters, std::vector<uint64_t>{Rig::key(kCommon)});
    EXPECT_GE(r.wakes->load(), 1);
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
    const int reads = r.card->readCount();
    for (uint32_t i = 1; i < 100; i++) EXPECT_TRUE(r.draw(r.cjk, kCommon + i)) << i;
    EXPECT_EQ(r.card->readCount(), reads);   // the part had them all
    EXPECT_FALSE(r.draw(r.cjk, kRare));
    EXPECT_TRUE(r.held(kRare));
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kRare));
    // And then the menu sleeps.
    r.set->take(*r.now);
    EXPECT_FALSE(r.set->due(*r.now));
    EXPECT_EQ(r.set->nextMs(), INT64_MAX);
}

TEST(NanoFontSet, ASymbolInAnEnglishMenuReadsNoLanguage) {
    Rig r;
    r.start();
    EXPECT_FALSE(r.draw(r.cjk, kSymbol));
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kSymbol));
    EXPECT_TRUE(r.set->here(r.cjk, kSymbol + 1));
    EXPECT_FALSE(r.set->here(r.cjk, kCommon));
    Rig j;   // in the owner's language's own letters
    j.start("ja");
    j.untilIdle();
    const int reads = j.card->readCount();
    EXPECT_TRUE(j.draw(j.cjk, kSymbol));
    j.untilIdle();
    EXPECT_EQ(j.card->readCount(), reads);
}

// From Japanese to English before the Japanese letters could be read: a star no longer brings them.
TEST(NanoFontSet, ASymbolAfterTheLanguageWasLeft) {
    Rig r;
    r.card->breakIt(true);
    r.start("ja");
    r.untilIdle();
    r.card->breakIt(false);
    r.set->setLanguage("en", *r.now);
    *r.now += 60000;
    EXPECT_FALSE(r.draw(r.cjk, kSymbol));
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kSymbol));
    EXPECT_TRUE(r.set->here(r.cjk, kSymbol + 1));
    EXPECT_FALSE(r.set->here(r.cjk, kCommon));
}

TEST(NanoFontSet, WithoutAPackTheLettersComeOutOfTheFont) {
    Rig r(false);
    r.start();
    EXPECT_TRUE(r.set->has(r.cjk, kCommon) == Has::Unknown);
    EXPECT_FALSE(r.draw(r.cjk, kCommon));
    for (int i = 0; i < 20 && !r.draw(r.cjk, kCommon); i++) r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
    EXPECT_TRUE(r.set->has(r.cjk, kCommon) == Has::Yes);
    EXPECT_TRUE(r.set->has(r.cjk, 0x2605) == Has::No);
    EXPECT_FALSE(r.draw(r.thai, 0xE05));
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.thai, 0xE05));
}

TEST(NanoFontSet, AFontOfAnotherSizeIsNotTheIndexs) {
    Rig r;
    r.card->files[kCjk].resize(r.card->files[kCjk].size() + 4);
    r.start();
    EXPECT_TRUE(r.set->has(r.cjk, kCommon) == Has::Unknown);
    for (int i = 0; i < 20 && !r.draw(r.cjk, kCommon); i++) r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
}

TEST(NanoFontSet, AFontOfTheSameSizeButOtherContents) {
    // The head tells only once it is opened: the parts and the index are then of no use for it.
    Rig r;
    r.card->files[kCjk][12 + 16 + 12 + 4] ^= 1;   // a table's own sum
    r.start();
    for (int i = 0; i < 20 && !r.draw(r.cjk, kCommon); i++) r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
    for (int i = 0; i < 20 && !r.draw(r.cjk, kCommon + 90); i++) r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kCommon + 90));
}

TEST(NanoFontSet, ASlowCardHoldsATextForThreeSeconds) {
    Rig r;
    r.start();
    r.card->hold("Cjk");
    EXPECT_FALSE(r.draw(r.cjk, kCommon));
    EXPECT_TRUE(r.held(kCommon));
    EXPECT_EQ(r.set->nextMs(), 1000 + FontHolds::kHoldMs);
    *r.now = 3999;
    EXPECT_FALSE(r.set->due(*r.now));
    EXPECT_TRUE(r.held(kCommon));
    *r.now = 4000;
    ASSERT_TRUE(r.set->due(*r.now));
    const FontSet::News n = r.set->take(*r.now);
    EXPECT_TRUE(n.redraw);
    EXPECT_TRUE(n.letters.empty());
    EXPECT_FALSE(r.held(kCommon));   // drawn with a gap from here on
    EXPECT_EQ(r.set->nextMs(), INT64_MAX);
    EXPECT_FALSE(r.set->due(*r.now));
    // However late it comes, it is drawn.
    *r.now = 60000;
    r.card->hold("");
    EXPECT_EQ(r.untilIdle().letters, std::vector<uint64_t>{Rig::key(kCommon)});
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
}

TEST(NanoFontSet, AFailedReadIsTriedAgainLater) {
    Rig r;
    r.start();
    r.card->breakIt(true);
    EXPECT_FALSE(r.draw(r.cjk, kCommon));
    EXPECT_TRUE(r.held(kCommon));
    FontSet::News n = r.untilIdle();
    EXPECT_TRUE(n.redraw);
    EXPECT_FALSE(r.held(kCommon));   // nothing is gained by waiting
    const int64_t again = r.set->nextMs();
    EXPECT_EQ(again, 1000 + FontQueue::kRetryMs[0]);
    *r.now = again - 1;
    EXPECT_FALSE(r.set->due(*r.now));
    r.card->breakIt(false);
    *r.now = again;
    ASSERT_TRUE(r.set->due(*r.now));
    n = r.set->take(*r.now);
    EXPECT_EQ(n.letters, std::vector<uint64_t>{Rig::key(kCommon)});
    EXPECT_FALSE(r.draw(r.cjk, kCommon));
    EXPECT_FALSE(r.held(kCommon));   // the text stands meanwhile
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
    r.set->take(*r.now);
    EXPECT_EQ(r.set->nextMs(), INT64_MAX);
}

TEST(NanoFontSet, ACardThatNeverWorksAgainDoesNotKeepTheMenuAwake) {
    Rig r;
    r.start();
    r.card->breakIt(true);
    r.draw(r.cjk, kCommon);
    r.untilIdle();
    int tries = 0;
    for (; *r.now < 1000 + 10 * 60000 && r.set->nextMs() != INT64_MAX; tries++) {
        *r.now = r.set->nextMs();
        r.set->take(*r.now);
        r.draw(r.cjk, kCommon);
        r.untilIdle();
    }
    EXPECT_LE(tries, 13);
    EXPECT_GE(tries, 9);
}

TEST(NanoFontSet, AFontThatIsNoneHasNoLetters) {
    Rig r(false);
    r.card->files[kThai] = std::vector<uint8_t>(5000, 'x');
    r.start();
    EXPECT_TRUE(r.set->has(r.thai, 0xE05) == Has::Unknown);
    r.draw(r.thai, 0xE05);
    EXPECT_EQ(r.untilIdle().letters.size(), 1u);
    EXPECT_TRUE(r.set->has(r.thai, 0xE05) == Has::No);
    bool never = false;
    EXPECT_FALSE(r.draw(r.thai, 0xE05, &never));
    EXPECT_TRUE(never);
}

TEST(NanoFontSet, ADamagedPartsLettersComeOutOfTheFont) {
    Rig r;
    for (size_t i = 40; i < r.card->files[kPack].size(); i += 64) r.card->files[kPack][i] ^= 1;   // each part
    r.start("ja");
    r.untilIdle();
    EXPECT_TRUE(r.set->languageReady());
    EXPECT_FALSE(r.draw(r.cjk, kCommon));
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
}

TEST(NanoFontSet, TheLanguagesOwnLettersAreReadAtTheStartAndStay) {
    Rig r;
    r.card->hold("Cjk");
    r.start("ja");
    EXPECT_FALSE(r.set->languageReady());
    r.card->hold("");
    r.untilIdle();
    EXPECT_TRUE(r.set->languageReady());
    EXPECT_TRUE(r.draw(r.cjk, kCommon + 5));
    Rig k;   // Korean: its own part, and the Japanese face
    k.start("ko");
    k.untilIdle();
    EXPECT_TRUE(k.draw(k.cjk, kKorean + 5));
    EXPECT_EQ(k.set->face(k.cjk)->face_index & 0xFFFF, 0);
    Rig t;
    t.start("th");
    t.untilIdle();
    EXPECT_TRUE(t.set->languageReady());
    EXPECT_TRUE(t.draw(t.thai, 0xE05));
    EXPECT_TRUE(t.set->face(t.cjk) == nullptr);
}

TEST(NanoFontSet, AnotherLanguagesFormsTakeOverWhole) {
    Rig r;
    r.start("ja");
    r.untilIdle();
    ASSERT_TRUE(r.draw(r.cjk, kCommon));
    EXPECT_EQ(glyphOf(r, kCommon), 100);
    r.card->hold("Cjk");
    r.set->setLanguage("zh-cn", *r.now);
    // The old forms already drawn stand; a new letter waits for the new face.
    EXPECT_TRUE(r.set->has(r.cjk, kCommon + 1) == Has::Yes);
    EXPECT_FALSE(r.draw(r.cjk, kCommon + 1));
    EXPECT_TRUE(r.held(kCommon + 1));
    r.card->hold("");
    const FontSet::News n = r.untilIdle();
    EXPECT_TRUE(n.forms);
    EXPECT_EQ(glyphOf(r, kCommon), 2100);
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
    // The parts both faces use came along: Korean ones would, the Japanese one is held until it is let go of.
    EXPECT_TRUE(r.draw(r.cjk, kCommon + 1));
}

TEST(NanoFontSet, AnotherLanguageOnASlowCardUsesTheLastFormsMeanwhile) {
    Rig r;
    r.start("ja");
    r.untilIdle();
    r.card->hold("Cjk");
    r.set->setLanguage("zh-cn", *r.now);
    EXPECT_FALSE(r.draw(r.cjk, kCommon + 1));
    *r.now += FontHolds::kHoldMs;
    ASSERT_TRUE(r.set->due(*r.now));
    EXPECT_EQ(r.set->take(*r.now).letters, std::vector<uint64_t>{Rig::key(kCommon + 1)});
    EXPECT_TRUE(r.draw(r.cjk, kCommon + 1));
    EXPECT_EQ(glyphOf(r, kCommon), 100);
    r.set->take(*r.now);
    EXPECT_EQ(r.set->nextMs(), INT64_MAX);   // and the menu sleeps
    r.card->hold("");
    EXPECT_TRUE(r.untilIdle().forms);
    EXPECT_EQ(glyphOf(r, kCommon), 2100);
}

TEST(NanoFontSet, ALanguageLeftAgainBeforeItsFaceCame) {
    Rig r;
    r.start("ja");
    r.untilIdle();
    r.card->hold("Cjk");
    r.set->setLanguage("zh-cn", *r.now);
    r.set->setLanguage("ja", *r.now);
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
    r.card->hold("");
    EXPECT_FALSE(r.untilIdle().forms);
    EXPECT_EQ(glyphOf(r, kCommon), 100);
}

TEST(NanoFontSet, AnotherLanguageWhileTheCardFails) {
    Rig r;
    r.start("ja");
    r.untilIdle();
    r.card->breakIt(true);
    r.set->setLanguage("zh-cn", *r.now);
    EXPECT_FALSE(r.draw(r.cjk, kCommon + 1));
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kCommon + 1));   // the last forms
    r.card->breakIt(false);
    *r.now = r.set->nextMs();
    ASSERT_NE(*r.now, INT64_MAX);
    EXPECT_TRUE(r.until([&](const FontSet::News& n) { return n.forms; }).forms);
    EXPECT_EQ(glyphOf(r, kCommon), 2100);
}

TEST(NanoFontSet, AFileWithOneFaceIsLeftAlone) {
    Rig r(true, 1);
    r.start("ja");
    r.untilIdle();
    ASSERT_TRUE(r.draw(r.cjk, kCommon));
    r.set->setLanguage("zh-cn", *r.now);
    EXPECT_FALSE(r.untilIdle().forms);
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
}

TEST(NanoFontSet, ARecordedFontIsReadWholeForAnythingElse) {
    Rig r;
    r.start();
    EXPECT_FALSE(r.draw(r.symbols, 0x2190));
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.symbols, 0x2190));
    const size_t few = r.set->bytes();
    EXPECT_FALSE(r.draw(r.symbols, 0x2199));
    EXPECT_TRUE(r.set->has(r.symbols, 0x2199) == Has::Yes);   // while it is on its way
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.symbols, 0x2199));
    EXPECT_TRUE(r.draw(r.symbols, 0x2190));
    EXPECT_GT(r.set->bytes(), few);
}

TEST(NanoFontSet, TheWholeRecordedFontAhead) {   // the DSi theme writes with it
    Rig r;
    r.start();
    r.set->openAhead(r.symbols, true);
    r.untilIdle();
    for (uint32_t cp = 0x21; cp < 0x7F; cp++) EXPECT_TRUE(r.draw(r.symbols, cp)) << cp;
}

TEST(NanoFontSet, NamesSeenInAListBringTheirPartAhead) {
    Rig r;
    r.start();
    std::thread([&] { r.set->foresee(scriptsIn("\xE4\xB8\x80 \xE3\x81\x82") | scriptsIn("abc")); }).join();
    ASSERT_TRUE(r.set->due(*r.now));
    r.set->take(*r.now);
    EXPECT_FALSE(r.untilIdle().redraw);   // nothing on the screen changes
    EXPECT_TRUE(r.draw(r.cjk, kCommon + 3));
    r.set->foresee(kTextHangul);
    r.set->take(*r.now);
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.cjk, kKorean + 3));
    EXPECT_TRUE(r.set->face(r.thai) == nullptr);
}

TEST(NanoFontSet, TooMuchIsLetGoButNotTheLanguages) {
    Rig r;
    // A Thai font of over 8 MB, which is read whole.
    tf::Font big{{{{0xE01, 0xE3A, 1}}}, 100, true, 9000000};
    r.card->files[kThai] = tf::makeFont(big);
    r.start("ja");
    r.untilIdle();
    EXPECT_FALSE(r.draw(r.thai, 0xE05));
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.thai, 0xE05));
    EXPECT_GT(r.set->bytes(), FontBudget::kLimit);
    r.set->take(*r.now);
    EXPECT_EQ(r.set->nextMs(), INT64_MAX);   // no picture is drawn for this alone
    *r.now += FontBudget::kInUseMs + 10000;
    ASSERT_TRUE(r.set->due(*r.now));
    r.set->take(*r.now);
    EXPECT_LT(r.set->bytes(), 1000000u);
    EXPECT_TRUE(r.set->face(r.thai) == nullptr);
    EXPECT_TRUE(r.draw(r.cjk, kCommon));
    EXPECT_FALSE(r.draw(r.thai, 0xE06));   // it comes again when it is needed again
    r.untilIdle();
    EXPECT_TRUE(r.draw(r.thai, 0xE06));
}

TEST(NanoFontSet, EndingDoesNotWaitForTheCard) {
    Rig r;
    r.start();
    r.card->hold("Cjk");
    r.draw(r.cjk, kCommon);
    r.set.reset();
    r.card->hold("");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
}

TEST(NanoFontScripts, WhatATextIsWrittenIn) {
    EXPECT_EQ(scriptsIn(""), 0u);
    EXPECT_EQ(scriptsIn("Pok\xC3\xA9mon \xCE\xA9 \xD0\x96 \xE2\x80\x99 \xE2\x98\x85"), 0u);   // é Ω Ж ’ ★
    EXPECT_EQ(scriptsIn("\xE3\x82\xB9"), (uint32_t)kTextHan);          // ス
    EXPECT_EQ(scriptsIn("\xEF\xBC\xA1"), (uint32_t)kTextHan);          // Ａ
    EXPECT_EQ(scriptsIn("\xF0\xA0\xAE\x9F"), (uint32_t)kTextHan);      // U+20B9F
    EXPECT_EQ(scriptsIn("\xED\x95\x9C"), (uint32_t)kTextHangul);       // 한
    EXPECT_EQ(scriptsIn("\xD9\x85"), (uint32_t)kTextArabic);
    EXPECT_EQ(scriptsIn("\xD7\xA9"), (uint32_t)kTextHebrew);
    EXPECT_EQ(scriptsIn("\xE0\xB8\x81"), (uint32_t)kTextThai);
    EXPECT_EQ(scriptsIn("\xF0\x9F\x8E\xAE"), (uint32_t)kTextEmoji);
    EXPECT_EQ(scriptsIn("\xE4\xB8\x80 \xED\x95\x9C"), (uint32_t)(kTextHan | kTextHangul));
    EXPECT_EQ(scriptsIn(std::vector<std::string>{"Zelda", "\xE3\x82\xB9", "\xD9\x85"}), (uint32_t)(kTextHan | kTextArabic));
    EXPECT_EQ(scriptsIn(std::vector<std::string>{}), 0u);
    EXPECT_EQ(scriptsIn("abc\xE4\xB8"), scriptsIn("\xE4\xB8"));        // cut off in a letter: read no further
}
