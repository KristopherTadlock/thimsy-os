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

// nano-fontpack: makes nano-fonts.idx and nano-fonts.pack (NanoFontIndex.h) from the fonts an image has, on
// the machine that builds it. What a part of the pack needs is found by drawing its characters with FreeType
// and noting which places of the file it reads, so nothing here knows a font's format. The bytes are copied as
// they are: no letter is changed, and nothing is made that the font did not have.
//
//   nano-fontpack --early FONT... --font FONT... --lists DIR --i18n DIR --out DIR
//
// --early: the fonts Nano opens at its start, which are asked first: what they have needs no place in the pack.
// --font: the fonts it opens when a text needs them, in the order it asks them (openFontFaces,
// NanoMenuRender.cpp). The first one with U+4E00 is the one the languages' parts are made from.
// --lists: the characters of each part (make_lists.py). --i18n: Nano's own translations, whose characters are
// all put in.
//
// It fails rather than leave a hole: when a character the font has cannot be drawn from what was put in, or a
// font cannot be read. The same fonts and lists give the same files, byte for byte. Built by
// fontpack/fontpack.mk (Linux) and nano/Android.bp.

#include <ft2build.h>
#include FT_FREETYPE_H

#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoCjkFace.h"
#include "NanoFontIndex.h"
#include "NanoFontReader.h"
#include "NanoFontStream.h"

using namespace android::nanofont;
namespace nanocjk = android::nanocjk;

namespace {

constexpr uint32_t kPackMagic = 0x4B50464E;   // "NFPK": for whoever looks at the file; a part's sum is in the index
constexpr int64_t kWholeAtMost = 1024 * 1024;
constexpr uint32_t kJoin = 8;                 // a range costs 8 bytes in the pack: this near, one is cheaper than two
constexpr uint32_t kOpenJoin = 4096;

int fail(const std::string& why) {
    fprintf(stderr, "nano-fontpack: %s\n", why.c_str());
    return 1;
}

std::string hex(uint32_t cp) {
    char b[16];
    snprintf(b, sizeof(b), "U+%04X", (unsigned)cp);
    return b;
}

// The characters of a text file beyond ASCII. A list's lines that begin with # are remarks. JSON's \uXXXX is
// taken too. false: not read, or not UTF-8.
bool charsIn(const std::string& path, bool list, std::set<uint32_t>* out) {
    FileReader reader;
    std::vector<uint8_t> b;
    if (!readAll(reader, path, 16 * 1024 * 1024, &b)) return false;
    bool lineStart = true, remark = false;
    for (size_t i = 0; i < b.size();) {
        uint32_t cp = b[i];
        if (lineStart) remark = list && cp == '#';
        lineStart = cp == '\n';
        const size_t n = cp < 0x80 ? 1 : cp < 0xC2 ? 0 : cp < 0xE0 ? 2 : cp < 0xF0 ? 3 : cp < 0xF5 ? 4 : 0;
        if (n == 0 || i + n > b.size()) return false;
        if (n > 1) cp &= 0x7Fu >> n;
        for (size_t k = 1; k < n; k++) {
            if ((b[i + k] & 0xC0) != 0x80) return false;
            cp = cp << 6 | (b[i + k] & 0x3Fu);
        }
        if (!list && cp == '\\' && i + 1 < b.size()) {
            unsigned v = 0;
            if (b[i + 1] == 'u' && i + 6 <= b.size() &&
                sscanf(std::string(b.begin() + (long)i + 2, b.begin() + (long)i + 6).c_str(), "%4x", &v) == 1) {
                if (v >= 0x80 && !(v >= 0xD800 && v < 0xE000)) out->insert(v);
                i += 6;
            } else {
                i += 2;
            }
            continue;
        }
        if (cp >= 0x80 && !remark) out->insert(cp);
        i += n;
    }
    return true;
}

struct Source {
    std::string path;
    std::set<uint32_t> has;
    int64_t size = 0;
};

struct Maker {
    std::shared_ptr<FileReader> reader = std::make_shared<FileReader>();
    std::vector<Source> early, fonts;
    IndexMaker index;
    std::vector<uint8_t> pack;
    std::string why;

    bool say(const std::string& w) {
        why = w;
        return false;
    }

    std::shared_ptr<OpenedFont> open(const std::string& path, int face, bool whole, std::vector<Range>* log) {
        OpenRequest q;
        q.path = path;
        q.face = face;
        q.whole = whole;
        q.readsOnDemand = true;
        q.log = log;
        OpenFailure failure;
        std::string w;
        auto f = openFont(reader, q, &failure, &w);
        if (!f) say("cannot open " + path + ": " + w);
        return f;
    }

    bool look(const std::string& path, Source* s) {
        s->path = path;
        s->size = reader->size(path);
        auto f = open(path, 0, false, nullptr);
        if (!f) return false;
        for (const auto& [cp, advance] : charsOf(f->face())) s->has.insert(cp);
        return true;
    }

    bool inEarly(uint32_t cp) const {
        return std::any_of(early.begin(), early.end(), [cp](const Source& s) { return s.has.count(cp) != 0; });
    }
    // The font Nano draws a character from, or -1: one of the first ones, or none.
    int fontOf(uint32_t cp) const {
        if (inEarly(cp)) return -1;
        for (size_t i = 0; i < fonts.size(); i++)
            if (fonts[i].has.count(cp)) return (int)i;
        return -1;
    }

    // What drawing these characters reads, beyond `have`. Nano's sizes: 6 to 128 pixels.
    bool reads(OpenedFont* f, std::vector<Range>* log, const std::set<uint32_t>& chars, bool everySize,
               const std::vector<Range>& have, std::vector<Range>* out) {
        for (const uint32_t cp : chars) {
            const FT_UInt gi = FT_Get_Char_Index(f->face(), cp);
            if (gi == 0) continue;
            for (int px = everySize ? 6 : 24; px <= (everySize ? 128 : 24); px++) {
                // The two ways Nano draws text: its own light hinting, and the full one of the DSi theme's font.
                for (const FT_Int32 target : {FT_LOAD_TARGET_LIGHT, FT_LOAD_TARGET_NORMAL}) {
                    if (target != FT_LOAD_TARGET_LIGHT && !everySize) continue;
                    if (FT_Set_Pixel_Sizes(f->face(), 0, (FT_UInt)px) != 0 ||
                        FT_Load_Glyph(f->face(), gi, FT_LOAD_RENDER | FT_LOAD_NO_BITMAP | target) != 0)
                        return say("cannot draw " + hex(cp));
                }
            }
        }
        for (const Range& r : *log)
            if (std::none_of(have.begin(), have.end(), [&r](const Range& h) { return r.off >= h.off && r.end() <= h.end(); }))
                out->push_back(r);
        log->clear();
        return true;
    }

    bool addFont(const Source& s) {
        IndexMaker::Font f;
        f.name = s.path.substr(s.path.rfind('/') + 1);
        f.size = (uint32_t)s.size;
        FontLayout layout;
        if (!layoutOf(*reader, s.path, &layout)) return say("not a TrueType or OpenType font: " + s.path);
        std::vector<uint8_t> head(layout.headLen);
        if (!reader->read(s.path, 0, head.data(), layout.headLen)) return say("cannot read " + s.path);
        f.headLen = layout.headLen;
        f.headCrc = crc32Of(head.data(), head.size());
        f.mode = layout.ranges ? Mode::Ranges : Mode::Whole;
        // The faces Nano knows how to choose (NanoCjkFace.h); the others of a collection are never opened.
        for (int n = 0; n < std::min(layout.faces, nanocjk::kTraditional + 1); n++) {
            std::vector<Range> log;
            auto opened = open(s.path, n, false, &log);
            if (!opened || opened->faceNumber() != n) return say("cannot open face " + std::to_string(n) + " of " + s.path);
            IndexMaker::Face a;
            a.number = n;
            a.unitsPerEm = FT_IS_SCALABLE(opened->face()) ? opened->face()->units_per_EM : 0;
            a.runs = IndexMaker::runsOf(charsOf(opened->face()));
            if (layout.ranges) {
                a.keep = keepRanges(*reader, s.path, n);
                std::vector<Range> opening;
                if (!openNoted(s.path, f, n, &opening)) return false;
                a.open = joined(std::move(opening), kOpenJoin);
            }
            f.faces.push_back(std::move(a));
        }
        index.fonts.push_back(std::move(f));
        return true;
    }

    // The font read through FreeType's callback from its first byte on, whatever its format, with every place
    // FreeType asks for noted: an index that knows nothing but the file itself makes openFont do that.
    std::shared_ptr<OpenedFont> openNoted(const std::string& path, IndexMaker::Font entry, int face, std::vector<Range>* log) {
        IndexMaker one;
        entry.mode = Mode::Ranges;
        entry.faces.assign(1, IndexMaker::Face());
        entry.faces[0].number = face;
        one.fonts.push_back(std::move(entry));
        OpenRequest q;
        q.path = path;
        q.face = face;
        q.index = FontIndex::parse(one.bytes());
        q.readsOnDemand = true;
        q.log = log;
        OpenFailure failure;
        std::string w;
        auto f = q.index ? openFont(reader, q, &failure, &w) : nullptr;
        if (!f || f->whole()) {
            say("cannot open " + path + " in ranges: " + w);
            return nullptr;
        }
        if (FT_IS_SCALABLE(f->face())) FT_Set_Pixel_Sizes(f->face(), 0, 64);
        else if (f->face()->num_fixed_sizes > 0) FT_Select_Size(f->face(), 0);
        return f;
    }

    bool addPart(int font, PartKind kind, std::set<uint32_t> chars, uint32_t faces) {
        const Source& s = fonts[(size_t)font];
        IndexMaker::Font& f = index.fonts[(size_t)font];
        const bool recorded = f.mode == Mode::Recorded;
        std::vector<Range> want;
        for (const IndexMaker::Face& a : f.faces) {
            if (!(faces >> a.number & 1)) continue;
            std::vector<Range> log;
            if (recorded) {   // the opening's reads too: the file itself is then asked for nothing
                auto opened = openNoted(s.path, f, a.number, &log);
                if (!opened || !reads(opened.get(), &log, chars, true, {}, &want)) return false;
            } else {
                auto opened = open(s.path, a.number, false, &log);
                log.clear();
                if (!opened || !reads(opened.get(), &log, chars, false, a.keep, &want)) return false;
            }
        }
        want = joined(std::move(want), kJoin);
        if (want.empty()) return true;
        auto block = FontBlock::read(want, [&](const Range& r, uint8_t* into) { return reader->read(s.path, r.off, into, r.len); });
        if (!block) return say("cannot read " + s.path);
        IndexMaker::Part p;
        p.kind = kind;
        p.font = font;
        p.faces = faces;
        pack.resize((pack.size() + 15) / 16 * 16, 0);
        p.off = (uint32_t)pack.size();
        p.len = (uint32_t)block->memory().size();
        p.crc = crc32Of(block->memory().data(), block->memory().size());
        p.chars.assign(chars.begin(), chars.end());
        pack.insert(pack.end(), block->memory().begin(), block->memory().end());
        static const char* const kNames[] = {"Japanese", "Korean", "Simplified Chinese", "Traditional Chinese", "symbols"};
        printf("%-20s %5zu characters, %7u bytes in %5u ranges, from %s\n", kNames[(int)kind], chars.size(), p.len,
               block->count(), f.name.c_str());
        index.parts.push_back(std::move(p));
        return true;
    }

    // Every character of every part drawn from what the files have, and nothing else.
    bool check(const std::shared_ptr<const FontIndex>& x, const std::string& packPath) {
        for (size_t i = 0; i < x->parts().size(); i++) {
            const FontIndex::Part& p = x->parts()[i];
            const std::string& path = fonts[(size_t)p.font].path;
            for (const FontIndex::Face& a : x->fonts()[(size_t)p.font].faces) {
                if (!(p.faces >> a.number & 1)) continue;
                OpenRequest q;
                q.path = path;
                q.face = a.number;
                q.index = x;
                q.pack = packPath;
                OpenFailure failure;
                auto f = openFont(reader, q, &failure, &why);
                if (!f || !why.empty()) return say(path + ": " + why);
                bool damaged = false;
                f->store().add(readPart(*reader, packPath, p, &damaged), FontStore::Kind::Part, (int)i, 0);
                for (const uint32_t cp : index.parts[i].chars) {
                    if (!p.has(cp) || !FontIndex::find(a, cp)) return say("the index lacks " + hex(cp));
                    const FT_UInt gi = FT_Get_Char_Index(f->face(), cp);
                    FT_Set_Pixel_Sizes(f->face(), 0, 32);
                    if (gi == 0 || FT_Load_Glyph(f->face(), gi, FT_LOAD_RENDER | FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT) != 0)
                        return say("the pack lacks something of " + hex(cp) + " of " + path);
                }
            }
        }
        return true;
    }

    int run(const std::vector<std::string>& earlyPaths, const std::vector<std::string>& paths, const std::string& lists,
            const std::string& i18n, const std::string& out) {
        for (const std::string& p : earlyPaths) {
            early.emplace_back();
            if (!look(p, &early.back())) return fail(why);
        }
        int cjk = -1;
        for (const std::string& p : paths) {
            fonts.emplace_back();
            if (!look(p, &fonts.back())) return fail(why);
            if (cjk < 0 && fonts.back().has.count(0x4E00)) cjk = (int)fonts.size() - 1;
            if (!addFont(fonts.back())) return fail(why);
        }
        const uint32_t head[4] = {kPackMagic, 1, 0, 0};
        pack.assign(reinterpret_cast<const uint8_t*>(head), reinterpret_cast<const uint8_t*>(head) + sizeof(head));

        struct Language {
            PartKind kind;
            const char* code;
            uint32_t faces;
        };
        // A Hangul syllable looks the same in every face (NanoCjkFace.h); the other three are their own face's.
        const Language kLanguages[] = {
            {PartKind::Japanese, "ja", 1u << nanocjk::kJapanese},
            {PartKind::Korean, "ko", 0xF},
            {PartKind::Simplified, "zh-cn", 1u << nanocjk::kSimplified},
            {PartKind::Traditional, "zh-tw", 1u << nanocjk::kTraditional},
        };
        for (const Language& l : kLanguages) {
            std::set<uint32_t> listed, chars;
            const std::string list = lists + "/" + l.code + ".txt", texts = i18n + "/" + l.code + ".json";
            if (!charsIn(list, true, &listed)) return fail("cannot read " + list);
            if (listed.empty()) return fail("nothing in " + list);
            if (!charsIn(texts, false, &listed)) return fail("cannot read " + texts);
            size_t none = 0;
            for (const uint32_t cp : listed) {
                if (cjk >= 0 && fontOf(cp) == cjk) chars.insert(cp);
                else if (!inEarly(cp) && fontOf(cp) < 0) none++;
            }
            if (none) printf("%s: %zu characters are in none of the fonts\n", list.c_str(), none);
            if (cjk < 0) continue;
            uint32_t faces = 0;
            for (const IndexMaker::Face& a : index.fonts[(size_t)cjk].faces) faces |= l.faces & 1u << a.number;
            if (faces && !addPart(cjk, l.kind, chars, faces)) return fail(why);
        }
        std::set<uint32_t> symbols;
        if (!charsIn(lists + "/symbols.txt", true, &symbols)) return fail("cannot read " + lists + "/symbols.txt");
        std::map<int, std::set<uint32_t>> bySource;
        for (const uint32_t cp : symbols)
            if (const int f = fontOf(cp); f >= 0) bySource[f].insert(cp);
        for (const auto& [f, chars] : bySource) {
            IndexMaker::Font& font = index.fonts[(size_t)f];
            if (font.mode == Mode::Whole && fonts[(size_t)f].size > kWholeAtMost) font.mode = Mode::Recorded;
            if (font.mode == Mode::Whole || font.faces[0].unitsPerEm == 0) continue;
            uint32_t faces = 0;
            for (const IndexMaker::Face& a : font.faces) faces |= 1u << a.number;
            if (!addPart(f, PartKind::Symbols, chars, faces)) return fail(why);
        }
        pack.resize((pack.size() + 15) / 16 * 16, 0);
        const uint32_t size = (uint32_t)pack.size();
        memcpy(&pack[8], &size, 4);

        const std::vector<uint8_t> bytes = index.bytes();
        const std::string idxPath = out + "/" + kIndexName, packPath = out + "/" + kPackName;
        if (!write(idxPath, bytes) || !write(packPath, pack)) return fail("cannot write to " + out);
        const auto x = FontIndex::parse(bytes, &why);
        if (!x) return fail("the index: " + why);
        why.clear();
        if (!check(x, packPath)) return fail(why);
        printf("%s %zu bytes, %s %zu bytes\n", kIndexName, bytes.size(), kPackName, pack.size());
        return 0;
    }

    static bool write(const std::string& path, const std::vector<uint8_t>& b) {
        FILE* f = fopen(path.c_str(), "wb");
        if (!f) return false;
        const bool ok = fwrite(b.data(), 1, b.size(), f) == b.size();
        return fclose(f) == 0 && ok;
    }
};

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> early, fonts;
    std::string lists, i18n, out;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--help") {
            puts("nano-fontpack --early FONT... --font FONT... --lists DIR --i18n DIR --out DIR");
            return 0;
        }
        const std::string v = i + 1 < argc ? argv[++i] : "";
        if (v.empty()) return fail("nothing after " + a);
        if (a == "--early") early.push_back(v);
        else if (a == "--font") fonts.push_back(v);
        else if (a == "--lists") lists = v;
        else if (a == "--i18n") i18n = v;
        else if (a == "--out") out = v;
        else return fail("unknown argument " + a);
    }
    if (fonts.empty() || lists.empty() || i18n.empty() || out.empty())
        return fail("needs --font, --lists, --i18n and --out");
    return Maker().run(early, fonts, lists, i18n, out);
}
