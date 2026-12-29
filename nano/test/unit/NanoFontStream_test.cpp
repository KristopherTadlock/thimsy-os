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

#include <stdlib.h>
#include <string.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoFontStream.h"
#include "nano_test_font.h"

using namespace android::nanofont;
namespace tf = nanotestfont;

namespace {

// Files in memory that can fail, end early, and say what was read.
class MemReader : public FontReader {
 public:
    std::map<std::string, std::vector<uint8_t>> files;
    std::vector<Range> reads;
    bool broken = false;
    int failFrom = -1;   // the read of this number, and all after it, fail

    int64_t size(const std::string& path) override {
        if (broken) return kError;
        const auto it = files.find(path);
        return it == files.end() ? kNoFile : (int64_t)it->second.size();
    }
    bool read(const std::string& path, uint32_t off, void* dst, uint32_t n) override {
        reads.push_back(Range{off, n});
        const auto it = files.find(path);
        if (broken || it == files.end() || (failFrom >= 0 && (int)reads.size() > failFrom)) return false;
        if ((uint64_t)off + n > it->second.size()) return false;
        memcpy(dst, it->second.data() + off, n);
        return true;
    }
    uint64_t bytesRead() const {
        uint64_t n = 0;
        for (const Range& r : reads) n += r.len;
        return n;
    }
};

struct Picture {
    int error = 0, w = 0, h = 0, left = 0, top = 0;
    long advance = 0;
    std::vector<uint8_t> px;
    bool operator==(const Picture& o) const {
        return error == o.error && w == o.w && h == o.h && left == o.left && top == o.top && advance == o.advance && px == o.px;
    }
};

Picture draw(FT_Face face, uint32_t cp, int size, FT_Int32 target = FT_LOAD_TARGET_LIGHT) {
    Picture p;
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)size);
    p.error = FT_Load_Glyph(face, FT_Get_Char_Index(face, cp), FT_LOAD_RENDER | FT_LOAD_NO_BITMAP | target);
    if (p.error) return p;
    const FT_Bitmap& b = face->glyph->bitmap;
    p.w = (int)b.width, p.h = (int)b.rows, p.left = face->glyph->bitmap_left, p.top = face->glyph->bitmap_top;
    p.advance = face->glyph->advance.x;
    for (int y = 0; y < p.h; y++) p.px.insert(p.px.end(), b.buffer + y * b.pitch, b.buffer + y * b.pitch + p.w);
    return p;
}

// Draws; what is missing is read and put in, as the menu does over several frames. *asked counts.
Picture drawAsking(OpenedFont* f, MemReader* r, const std::string& path, uint32_t cp, int size, int* asked = nullptr) {
    for (int i = 0; i < 50; i++) {
        const Picture p = draw(f->face(), cp, size);
        Range missing;
        if (!p.error || !f->takeMissing(&missing)) return p;
        if (asked) ++*asked;
        f->store().add(FontBlock::read({missing}, [&](const Range& at, uint8_t* to) { return r->read(path, at.off, to, at.len); }),
                       FontStore::Kind::Single, 0, 0);
    }
    return Picture{-1, 0, 0, 0, 0, 0, {}};
}

const char kPath[] = "/fonts/Test.ttc";

// A collection of two faces, 3000 glyphs in the same outlines, the second with other glyphs for the same
// characters; far larger than what opening it or a few letters read.
tf::Bytes collection() {
    tf::Font f;
    f.glyphs = 3000;
    f.faces = {{{0x20, 0x7E, 1}, {0x4E00, 0x4E00 + 1999, 100}}, {{0x20, 0x7E, 1}, {0x4E00, 0x4E00 + 1999, 900}}};
    f.filler = 100000;
    return tf::makeFont(f);
}

struct Opened {
    std::shared_ptr<MemReader> reader = std::make_shared<MemReader>();
    OpenRequest request;
    OpenFailure failure = OpenFailure::None;
    std::string why;
    std::shared_ptr<OpenedFont> font;
    std::shared_ptr<OpenedFont> open() {
        why.clear();
        font = openFont(reader, request, &failure, &why);
        return font;
    }
};

// An index made as the pack's maker makes it: what opening asked for, found by opening.
std::shared_ptr<const FontIndex> indexOf(const std::string& name, const std::vector<uint8_t>& file, Mode mode, int faces) {
    auto r = std::make_shared<MemReader>();
    r->files[name] = file;
    FontLayout layout;
    if (!layoutOf(*r, name, &layout)) return nullptr;
    IndexMaker m;
    IndexMaker::Font f;
    f.name = name.substr(name.rfind('/') + 1);
    f.size = (uint32_t)file.size();
    f.headLen = layout.headLen;
    f.headCrc = crc32Of(file.data(), layout.headLen);
    f.mode = mode;
    for (int n = 0; n < faces; n++) {
        std::vector<Range> log;
        OpenRequest q;
        q.path = name;
        q.face = n;
        q.readsOnDemand = true;
        q.log = &log;
        OpenFailure failure;
        auto o = openFont(r, q, &failure, nullptr);
        if (!o) return nullptr;
        IndexMaker::Face a;
        a.number = n;
        a.unitsPerEm = o->face()->units_per_EM;
        a.runs = IndexMaker::runsOf(charsOf(o->face()));
        if (mode == Mode::Ranges) {
            a.open = joined(log, 64);
            a.keep = keepRanges(*r, name, n);
        }
        f.faces.push_back(a);
    }
    m.fonts.push_back(f);
    return FontIndex::parse(m.bytes());
}

}  // namespace

TEST(NanoFontStream, TheLayoutTellsHowAFontIsRead) {
    MemReader r;
    r.files["cff"] = collection();
    r.files["tt"] = tf::makeFont({{{{0x20, 0x7E, 1}}}, 100, true, 0});
    r.files["text"] = std::vector<uint8_t>(5000, 'x');
    r.files["short"] = {0, 1, 0, 0, 0, 9};
    FontLayout l;
    ASSERT_TRUE(layoutOf(r, "cff", &l));
    EXPECT_EQ(l.faces, 2);
    EXPECT_TRUE(l.ranges);
    EXPECT_EQ(l.headLen, 12u + 8 + 2 * (12 + 16 * 9));
    ASSERT_TRUE(layoutOf(r, "tt", &l));
    EXPECT_EQ(l.faces, 1);
    EXPECT_FALSE(l.ranges);
    EXPECT_FALSE(layoutOf(r, "text", &l));
    EXPECT_FALSE(layoutOf(r, "short", &l));
    EXPECT_FALSE(layoutOf(r, "none", &l));
}

TEST(NanoFontStream, EveryLetterIsTheWholeFilesOne) {
    Opened o;
    o.reader->files[kPath] = collection();
    o.request.path = kPath;
    o.request.index = indexOf(kPath, collection(), Mode::Ranges, 2);
    ASSERT_TRUE(o.request.index != nullptr);
    for (const int face : {0, 1}) {
        o.request.face = face;
        o.request.whole = true;
        const auto whole = o.open();
        ASSERT_TRUE(whole != nullptr) << o.why;
        ASSERT_TRUE(whole->whole());
        o.request.whole = false;
        const auto part = o.open();
        ASSERT_TRUE(part != nullptr) << o.why;
        EXPECT_EQ(o.why, "");
        EXPECT_FALSE(part->whole());
        EXPECT_EQ(part->faceNumber(), face);
        // Letters met at different sizes, in both orders, each after failed tries.
        for (const int size : {32, 9, 77, 18})
            for (uint32_t cp = 0x4E00; cp < 0x4E00 + 1999; cp += 53)
                EXPECT_TRUE(draw(whole->face(), cp, size) == drawAsking(part.get(), o.reader.get(), kPath, cp, size))
                    << face << " " << size << " " << cp;
        EXPECT_LT(part->bytes(), whole->bytes() / 3);
    }
}

TEST(NanoFontStream, WhatIsMissingFailsAtOnceAndReadsNothing) {
    Opened o;
    o.reader->files[kPath] = collection();
    o.request.path = kPath;
    o.request.index = indexOf(kPath, collection(), Mode::Ranges, 2);
    ASSERT_TRUE(o.open() != nullptr) << o.why;
    o.reader->reads.clear();
    const Picture p = draw(o.font->face(), 0x4E10, 32);
    EXPECT_NE(p.error, 0);
    EXPECT_TRUE(o.reader->reads.empty());
    Range missing;
    ASSERT_TRUE(o.font->takeMissing(&missing));
    EXPECT_LT(missing.len, 300u);   // one letter's outline, no more
    EXPECT_FALSE(o.font->takeMissing(&missing));
    // The widths and every outline's place are here, so one read is all a letter needs.
    int asked = 0;
    EXPECT_EQ(drawAsking(o.font.get(), o.reader.get(), kPath, 0x4E20, 32, &asked).error, 0);
    EXPECT_EQ(asked, 1);
}

TEST(NanoFontStream, OpeningReadsLittleOfTheFile) {
    Opened o;
    o.reader->files[kPath] = collection();
    o.request.path = kPath;
    o.request.index = indexOf(kPath, collection(), Mode::Ranges, 2);
    ASSERT_TRUE(o.open() != nullptr) << o.why;
    EXPECT_LT(o.reader->bytesRead(), collection().size() / 2);
    EXPECT_LE(o.reader->reads.size(), 8u);
}

TEST(NanoFontStream, AThreadThatMayWaitReadsForItself) {
    Opened o;
    o.reader->files[kPath] = collection();
    o.request.path = kPath;
    o.request.readsOnDemand = true;
    o.request.index = indexOf(kPath, collection(), Mode::Ranges, 2);
    ASSERT_TRUE(o.open() != nullptr) << o.why;
    o.reader->reads.clear();
    EXPECT_EQ(draw(o.font->face(), 0x4E10, 32).error, 0);
    EXPECT_FALSE(o.reader->reads.empty());
    // Its card fails: the letter is not drawn, and comes when the card answers again.
    o.reader->broken = true;
    EXPECT_NE(draw(o.font->face(), 0x4E00 + 1500, 32).error, 0);
    o.reader->broken = false;
    EXPECT_EQ(draw(o.font->face(), 0x4E00 + 1500, 32).error, 0);
}

TEST(NanoFontStream, WithoutAnIndexItMakesItsOwn) {
    for (const bool wrongIndex : {false, true}) {
        Opened o;
        o.reader->files[kPath] = collection();
        o.request.path = kPath;
        o.request.face = 1;
        if (wrongIndex) {   // the pack was made from another version of the font: one table's sum differs
            tf::Bytes other = collection();
            other[12 + 8 + 12 + 4] ^= 1;
            o.request.index = indexOf(kPath, other, Mode::Ranges, 2);
            ASSERT_TRUE(o.request.index != nullptr);
        }
        ASSERT_TRUE(o.open() != nullptr) << o.why;
        EXPECT_EQ(o.why, wrongIndex ? "not the font the pack was made from" : "");
        const auto x = o.font->ownIndex();
        ASSERT_TRUE(x != nullptr);
        ASSERT_EQ(x->fonts().size(), 1u);
        const FontIndex::Face* a = FontIndex::faceOf(x->fonts()[0], 1);
        ASSERT_TRUE(a != nullptr);
        EXPECT_EQ(a->number, 1);
        int w = 0;
        ASSERT_TRUE(FontIndex::find(*a, 0x4E05, &w));
        EXPECT_EQ(w, tf::advanceOf(905));
        EXPECT_FALSE(FontIndex::find(*a, 0x3000));
        // It asks for whole pages: the letters near one another come together.
        EXPECT_NE(draw(o.font->face(), 0x4E05, 32).error, 0);
        Range missing;
        ASSERT_TRUE(o.font->takeMissing(&missing));
        EXPECT_EQ(missing.off % 4096, 0u);
        EXPECT_EQ(missing.len % 4096, 0u);
        EXPECT_EQ(drawAsking(o.font.get(), o.reader.get(), kPath, 0x4E05, 32).error, 0);
        EXPECT_EQ(draw(o.font->face(), 0x4E06, 32).error, 0);
    }
}

TEST(NanoFontStream, TrueTypeIsReadWhole) {
    const tf::Bytes file = tf::makeFont({{{{0x20, 0x7E, 1}}}, 100, true, 0});
    Opened o;
    o.reader->files["/f/a.ttf"] = file;
    o.request.path = "/f/a.ttf";
    for (const bool indexed : {false, true}) {
        o.request.index = indexed ? indexOf("/f/a.ttf", file, Mode::Whole, 1) : nullptr;
        ASSERT_EQ(o.request.index != nullptr, indexed);
        ASSERT_TRUE(o.open() != nullptr) << o.why;
        EXPECT_TRUE(o.font->whole());
        EXPECT_EQ(o.font->ownIndex() != nullptr, !indexed);
        o.reader->reads.clear();
        for (uint32_t cp = 0x21; cp <= 0x7E; cp++) EXPECT_EQ(draw(o.font->face(), cp, 20).error, 0) << cp;
        EXPECT_TRUE(o.reader->reads.empty());
    }
}

TEST(NanoFontStream, AFaceTheFileLacksIsItsFirst) {
    Opened o;
    o.reader->files["/f/a.otf"] = tf::makeFont({});
    o.request.path = "/f/a.otf";
    o.request.face = 2;
    ASSERT_TRUE(o.open() != nullptr) << o.why;
    EXPECT_EQ(o.font->faceNumber(), 0);
    EXPECT_EQ(FontIndex::faceOf(o.font->ownIndex()->fonts()[0], 2)->number, 0);
}

TEST(NanoFontStream, NoFileOrNoFontNeverComes) {
    Opened o;
    o.request.path = "/none.ttf";
    EXPECT_TRUE(o.open() == nullptr);
    EXPECT_TRUE(o.failure == OpenFailure::Never);
    o.reader->files["/text.ttf"] = std::vector<uint8_t>(9000, 'x');
    o.request.path = "/text.ttf";
    EXPECT_TRUE(o.open() == nullptr);
    EXPECT_TRUE(o.failure == OpenFailure::Never);
    o.reader->files["/empty.ttf"] = {};
    o.request.path = "/empty.ttf";
    EXPECT_TRUE(o.open() == nullptr);
    EXPECT_TRUE(o.failure == OpenFailure::Never);
}

TEST(NanoFontStream, ACardThatFailsAtAnyReadMayDoBetterLater) {
    for (const bool indexed : {true, false}) {
        Opened o;
        o.reader->files[kPath] = collection();
        o.request.path = kPath;
        if (indexed) o.request.index = indexOf(kPath, collection(), Mode::Ranges, 2);
        ASSERT_TRUE(o.open() != nullptr) << o.why;
        const int all = (int)o.reader->reads.size();
        for (int i = 0; i < all; i += indexed ? 1 : 1 + all / 40) {
            o.reader->reads.clear();
            o.reader->failFrom = i;
            const auto f = o.open();
            if (f) continue;   // FreeType did without what it could not read
            EXPECT_TRUE(o.failure == OpenFailure::Again) << indexed << " " << i << " " << o.why;
        }
        o.reader->reads.clear();
        o.reader->failFrom = 0;
        EXPECT_TRUE(o.open() == nullptr);
        EXPECT_TRUE(o.failure == OpenFailure::Again);
        o.reader->failFrom = -1;
        o.reader->broken = true;
        EXPECT_TRUE(o.open() == nullptr);
        EXPECT_TRUE(o.failure == OpenFailure::Again);
        o.reader->broken = false;
        EXPECT_TRUE(o.open() != nullptr);
    }
}

namespace {

// The DSi theme's font: a large TrueType file of which the menu draws one arrow.
struct Recorded {
    tf::Bytes file = tf::makeFont({{{{0x20, 0x7E, 1}, {0x21EA, 0x21EA, 700}}}, 800, true, 0});
    Opened o;
    std::vector<uint8_t> pack = std::vector<uint8_t>(16, 1);

    Recorded() {
        std::vector<Range> log;
        auto noting = std::make_shared<MemReader>();
        noting->files["/n/ds.ttf"] = file;
        OpenRequest q;
        q.path = "/n/ds.ttf";
        q.readsOnDemand = true;
        q.log = &log;
        const auto plain = indexOf("/n/ds.ttf", file, Mode::Whole, 1);
        IndexMaker m = copy(*plain, Mode::Ranges);
        q.index = FontIndex::parse(m.bytes());
        OpenFailure failure;
        auto f = openFont(noting, q, &failure, nullptr);
        if (!f) return;
        draw(f->face(), 0x21EA, 32);
        const auto b = FontBlock::read(joined(log, 8), [&](const Range& r, uint8_t* to) {
            return noting->read("/n/ds.ttf", r.off, to, r.len);
        });
        m = copy(*plain, Mode::Recorded);
        m.parts.push_back({PartKind::Symbols, 0, 1, 16, (uint32_t)b->memory().size(),
                           crc32Of(b->memory().data(), b->memory().size()), {0x21EA}});
        pack.insert(pack.end(), b->memory().begin(), b->memory().end());
        o.reader->files["/n/ds.ttf"] = file;
        o.reader->files["/n/pack"] = pack;
        o.request.path = "/n/ds.ttf";
        o.request.pack = "/n/pack";
        o.request.index = FontIndex::parse(m.bytes());
    }
    static IndexMaker copy(const FontIndex& x, Mode mode) {
        IndexMaker m;
        const FontIndex::Font& f = x.fonts()[0];
        IndexMaker::Font g;
        g.name = f.name, g.size = f.size, g.headLen = f.headLen, g.headCrc = f.headCrc, g.mode = mode;
        IndexMaker::Face a;
        a.unitsPerEm = f.faces[0].unitsPerEm;
        a.runs.assign(f.faces[0].runs, f.faces[0].runs + f.faces[0].runCount);
        g.faces.push_back(a);
        m.fonts.push_back(g);
        return m;
    }
};

}  // namespace

TEST(NanoFontStream, ASymbolOfALargeTrueTypeFontFromThePackAlone) {
    Recorded r;
    ASSERT_TRUE(r.o.request.index != nullptr);
    ASSERT_TRUE(r.o.open() != nullptr) << r.o.why;
    EXPECT_EQ(r.o.why, "");
    EXPECT_TRUE(r.o.font->recorded());
    EXPECT_LT(r.o.font->bytes(), r.file.size() / 2);
    const Picture arrow = draw(r.o.font->face(), 0x21EA, 32);
    EXPECT_EQ(arrow.error, 0);
    // Another letter: it says so, and the whole file has both.
    Range missing;
    EXPECT_FALSE(r.o.font->takeMissing(&missing));
    EXPECT_NE(draw(r.o.font->face(), 'A', 32).error, 0);
    EXPECT_TRUE(r.o.font->takeMissing(&missing));
    r.o.request.whole = true;
    ASSERT_TRUE(r.o.open() != nullptr) << r.o.why;
    EXPECT_FALSE(r.o.font->recorded());
    EXPECT_TRUE(r.o.font->whole());
    EXPECT_TRUE(draw(r.o.font->face(), 0x21EA, 32) == arrow);
    EXPECT_EQ(draw(r.o.font->face(), 'A', 32).error, 0);
}

TEST(NanoFontStream, ADamagedOrMissingPackMeansTheWholeFile) {
    Recorded r;
    r.o.reader->files["/n/pack"][100] ^= 1;
    ASSERT_TRUE(r.o.open() != nullptr) << r.o.why;
    EXPECT_TRUE(r.o.font->whole());
    EXPECT_NE(r.o.why, "");
    r.o.reader->files["/n/pack"].resize(50);
    ASSERT_TRUE(r.o.open() != nullptr);
    EXPECT_TRUE(r.o.font->whole());
    r.o.reader->files.erase("/n/pack");
    ASSERT_TRUE(r.o.open() != nullptr);
    EXPECT_TRUE(r.o.font->whole());
}

TEST(NanoFontStream, APartReadFromThePack) {
    Recorded r;
    const FontIndex::Part& part = r.o.request.index->parts()[0];
    bool damaged = true;
    EXPECT_TRUE(readPart(*r.o.reader, "/n/pack", part, &damaged) != nullptr);
    EXPECT_FALSE(damaged);
    r.o.reader->broken = true;
    EXPECT_TRUE(readPart(*r.o.reader, "/n/pack", part, &damaged) == nullptr);
    EXPECT_FALSE(damaged);   // the card, which may do better
    r.o.reader->broken = false;
    r.o.reader->files["/n/pack"].back() ^= 1;
    EXPECT_TRUE(readPart(*r.o.reader, "/n/pack", part, &damaged) == nullptr);
    EXPECT_TRUE(damaged);
}

// The real fonts, where NANO_TEST_FONTS names a folder with them and the pack made from them (nano-fonts.idx
// and nano-fonts.pack beside them): every font's characters and widths in the index are FreeType's own, and
// letters drawn from the pack are the whole file's.
TEST(NanoFontStream, TheRealPack) {
    const char* dir = getenv("NANO_TEST_FONTS");
    if (!dir) GTEST_SKIP();
    auto reader = std::make_shared<FileReader>();
    std::string why;
    const auto index = readIndex(*reader, dir, &why);
    if (!index) GTEST_SKIP();
    const std::string pack = std::string(dir) + "/" + kPackName;
    for (size_t i = 0; i < index->fonts().size(); i++) {
        const FontIndex::Font& f = index->fonts()[i];
        for (const FontIndex::Face& a : f.faces) {
            OpenRequest q;
            q.path = std::string(dir) + "/" + f.name;
            q.face = a.number;
            q.whole = true;
            q.index = index;
            q.pack = pack;
            OpenFailure failure;
            const auto whole = openFont(reader, q, &failure, &why);
            ASSERT_TRUE(whole != nullptr) << f.name << why;
            const auto chars = charsOf(whole->face());
            size_t wrong = 0;
            for (const auto& [cp, advance] : chars) {
                int w = -1;
                if (!FontIndex::find(a, cp, &w) || w != advance) wrong++;
            }
            EXPECT_EQ(wrong, 0u) << f.name << " " << a.number;
            size_t inRuns = 0;
            for (uint32_t k = 0; k < a.runCount; k++) inRuns += a.runs[k].count;
            EXPECT_EQ(inRuns, chars.size()) << f.name;
            if (f.mode != Mode::Ranges || a.unitsPerEm == 0) continue;
            q.whole = false;
            const auto part = openFont(reader, q, &failure, &why);
            ASSERT_TRUE(part != nullptr && why.empty()) << f.name << why;
            printf("%s face %d: %zu bytes kept\n", f.name.c_str(), a.number, part->bytes());
            for (size_t p = 0; p < index->parts().size(); p++) {
                bool damaged = false;
                if (index->parts()[p].font == (int)i)
                    part->store().add(readPart(*reader, pack, index->parts()[p], &damaged), FontStore::Kind::Part, (int)p, 0);
            }
            size_t drawn = 0, different = 0;
            for (size_t k = 0; k < chars.size(); k += 7) {
                const uint32_t cp = chars[k].first;
                if (index->partFor((int)i, a.number, cp) < 0) continue;
                const int size = 9 + (int)(k % 60);
                drawn++;
                const Picture got = draw(part->face(), cp, size);
                if (got.error || !(got == draw(whole->face(), cp, size))) different++;
            }
            EXPECT_GT(drawn, 200u);
            EXPECT_EQ(different, 0u) << a.number;
        }
    }
}
