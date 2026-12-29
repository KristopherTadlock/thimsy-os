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

#include "NanoFontIndex.h"

#include <string.h>

#include <algorithm>
#include <array>

namespace android {
namespace nanofont {

namespace {

constexpr uint32_t kMagic = 0x5849464E;   // "NFIX"
constexpr uint32_t kVersion = 1;
constexpr size_t kHeader = 24;            // magic, version, size, CRC of the rest, fonts, parts
constexpr size_t kPageBytes = 34;         // a page's number and its 256 bits

std::array<uint32_t, 256> crcTable() {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        t[i] = c;
    }
    return t;
}

// Reads the index's numbers one after the other; after a read past the end, ok is false and all are 0.
struct Cursor {
    const uint8_t* base;
    size_t size, at;
    bool ok = true;

    const uint8_t* take(size_t n) {
        if (!ok || n > size - at) {
            ok = false;
            return nullptr;
        }
        const uint8_t* p = base + at;
        at += n;
        return p;
    }
    uint32_t u32() {
        const uint8_t* p = take(4);
        uint32_t v = 0;
        if (p) memcpy(&v, p, 4);
        return v;
    }
    // A count of things of `each` bytes that follow: more than there is room for is damage, not a reason to
    // ask for the memory.
    uint32_t count(size_t each) {
        const uint32_t n = u32();
        if (n > (size - at) / each) ok = false;
        return ok ? n : 0;
    }
    void align() { take((4 - at % 4) % 4); }
};

struct Out {
    std::vector<uint8_t> b;
    void raw(const void* p, size_t n) {
        const uint8_t* q = static_cast<const uint8_t*>(p);
        b.insert(b.end(), q, q + n);
    }
    void u32(uint32_t v) { raw(&v, 4); }
    void align() { b.resize((b.size() + 3) / 4 * 4, 0); }
};

bool readRanges(Cursor* c, uint32_t fileSize, std::vector<Range>* out) {
    const uint32_t n = c->count(8);
    uint32_t end = 0;
    for (uint32_t i = 0; i < n; i++) {
        Range r;
        r.off = c->u32();
        r.len = c->u32();
        if (r.off < end || r.len == 0 || r.off > fileSize || r.len > fileSize - r.off) return false;
        end = r.end();
        out->push_back(r);
    }
    return c->ok;
}

}  // namespace

uint32_t crc32Of(const void* data, size_t n, uint32_t crc) {
    static const std::array<uint32_t, 256> kTable = crcTable();
    const uint8_t* p = static_cast<const uint8_t*>(data);
    crc = ~crc;
    while (n--) crc = kTable[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

std::vector<Range> joined(std::vector<Range> ranges, uint32_t gap) {
    std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.off < b.off; });
    std::vector<Range> out;
    for (const Range& r : ranges) {
        if (r.len == 0) continue;
        if (!out.empty() && r.off <= (uint64_t)out.back().end() + gap)
            out.back().len = std::max(out.back().end(), r.end()) - out.back().off;
        else
            out.push_back(r);
    }
    return out;
}

bool FontIndex::Part::has(uint32_t cp) const {
    const uint32_t page = cp >> 8;
    uint32_t lo = 0, hi = pageCount;
    while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2;
        const uint8_t* p = pages + (size_t)mid * kPageBytes;
        const uint32_t v = p[0] | (uint32_t)p[1] << 8;
        if (v == page) return (p[2 + ((cp & 0xFF) >> 3)] >> (cp & 7)) & 1;
        if (v < page) lo = mid + 1;
        else hi = mid;
    }
    return false;
}

std::shared_ptr<const FontIndex> FontIndex::parse(std::vector<uint8_t> bytes, std::string* why) {
    auto bad = [why](const char* what) {
        if (why) *why = what;
        return nullptr;
    };
    if (bytes.size() < kHeader) return bad("too short");
    std::shared_ptr<FontIndex> x(new FontIndex);
    x->mBytes = std::move(bytes);
    Cursor c{x->mBytes.data(), x->mBytes.size(), 0};
    if (c.u32() != kMagic) return bad("not a font index");
    if (c.u32() != kVersion) return bad("another version");
    if (c.u32() != c.size) return bad("cut short");
    if (c.u32() != crc32Of(c.base + 16, c.size - 16)) return bad("damaged");
    const uint32_t fonts = c.count(4);
    const uint32_t parts = c.count(4);
    for (uint32_t i = 0; i < fonts && c.ok; i++) {
        Font f;
        const uint32_t nameLen = c.count(1);
        const uint8_t* name = c.take(nameLen);
        if (name) f.name.assign(reinterpret_cast<const char*>(name), nameLen);
        c.align();
        f.size = c.u32();
        f.headLen = c.u32();
        f.headCrc = c.u32();
        const uint32_t mode = c.u32();
        if (mode > (uint32_t)Mode::Recorded || f.headLen == 0 || f.headLen > f.size) return bad("a font's entry");
        f.mode = (Mode)mode;
        const uint32_t faces = c.count(4);
        for (uint32_t k = 0; k < faces && c.ok; k++) {
            Face a;
            a.number = (int)c.u32();
            a.unitsPerEm = (int)c.u32();
            // Faces with the same characters and widths share one table; this is its place.
            const uint32_t at = c.u32();
            a.runCount = c.u32();
            if (at % 4 != 0 || at > c.size || a.runCount > (c.size - at) / sizeof(Run)) return bad("a face's characters");
            a.runs = reinterpret_cast<const Run*>(c.base + at);
            uint32_t next = 0;
            for (uint32_t r = 0; r < a.runCount; r++) {
                if (a.runs[r].first < next || a.runs[r].count == 0 || a.runs[r].first > 0x10FFFF)
                    return bad("a face's characters");
                next = a.runs[r].first + a.runs[r].count;
            }
            if (a.unitsPerEm < 0 || !readRanges(&c, f.size, &a.open) || !readRanges(&c, f.size, &a.keep))
                return bad("a face's ranges");
            f.faces.push_back(std::move(a));
        }
        if (c.ok && f.faces.empty()) return bad("a font without faces");
        x->mFonts.push_back(std::move(f));
    }
    for (uint32_t i = 0; i < parts && c.ok; i++) {
        Part p;
        const uint32_t kind = c.u32();
        const uint32_t font = c.u32();
        if (kind > (uint32_t)PartKind::Symbols || font >= fonts) return bad("a part's entry");
        p.kind = (PartKind)kind;
        p.font = (int)font;
        p.faces = c.u32();
        p.off = c.u32();
        p.len = c.u32();
        p.crc = c.u32();
        p.chars = c.u32();
        p.pageCount = c.count(kPageBytes);
        p.pages = c.take((size_t)p.pageCount * kPageBytes);
        c.align();
        x->mParts.push_back(p);
    }
    if (!c.ok) return bad("cut short inside");
    return x;
}

int FontIndex::fontNamed(const std::string& path) const {
    const size_t slash = path.rfind('/');
    const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    for (size_t i = 0; i < mFonts.size(); i++)
        if (mFonts[i].name == name) return (int)i;
    return -1;
}

bool FontIndex::same(const Font& font, uint64_t size, const uint8_t* head, size_t n) {
    return size == font.size && n == font.headLen && crc32Of(head, n) == font.headCrc;
}

const FontIndex::Face* FontIndex::faceOf(const Font& font, int number) {
    for (const Face& f : font.faces)
        if (f.number == number) return &f;
    return font.faces.empty() ? nullptr : &font.faces[0];
}

bool FontIndex::find(const Face& face, uint32_t cp, int* advance) {
    // The last run that begins at or before cp.
    const Run* end = face.runs + face.runCount;
    const Run* r = std::upper_bound(face.runs, end, cp, [](uint32_t v, const Run& a) { return v < a.first; });
    if (r == face.runs) return false;
    r--;
    if (cp - r->first >= r->count) return false;
    if (advance) *advance = r->advance;
    return true;
}

int FontIndex::partFor(int font, int face, uint32_t cp) const {
    // The symbols last: they are few, and in the languages' parts too.
    int symbols = -1;
    for (size_t i = 0; i < mParts.size(); i++) {
        const Part& p = mParts[i];
        if (p.font != font || face < 0 || face > 31 || !(p.faces >> face & 1) || !p.has(cp)) continue;
        if (p.kind != PartKind::Symbols) return (int)i;
        symbols = (int)i;
    }
    return symbols;
}

int FontIndex::partOf(int font, PartKind kind) const {
    for (size_t i = 0; i < mParts.size(); i++)
        if (mParts[i].font == font && mParts[i].kind == kind) return (int)i;
    return -1;
}

std::vector<Run> IndexMaker::runsOf(const std::vector<std::pair<uint32_t, int>>& chars) {
    std::vector<Run> runs;
    for (const auto& [cp, advance] : chars) {
        if (!runs.empty()) {
            Run& r = runs.back();
            if (cp == r.first + r.count && r.advance == advance && r.count < 0xFFFF) {
                r.count++;
                continue;
            }
        }
        runs.push_back(Run{cp, 1, (int16_t)advance});
    }
    return runs;
}

std::vector<uint8_t> IndexMaker::bytes() const {
    // Twice: a face's entry names the place of its run table, which comes after all the entries.
    std::vector<const std::vector<Run>*> tables;
    auto sameRuns = [](const std::vector<Run>& a, const std::vector<Run>& b) {
        return a.size() == b.size() && (a.empty() || memcmp(a.data(), b.data(), a.size() * sizeof(Run)) == 0);
    };
    auto tableOf = [&](const std::vector<Run>& runs) {
        for (size_t i = 0; i < tables.size(); i++)
            if (sameRuns(*tables[i], runs)) return i;
        tables.push_back(&runs);
        return tables.size() - 1;
    };
    std::vector<uint32_t> places;
    Out o;
    for (int round = 0; round < 2; round++) {
        o.b.clear();
        for (int i = 0; i < 4; i++) o.u32(0);
        o.u32((uint32_t)fonts.size());
        o.u32((uint32_t)parts.size());
        for (const Font& f : fonts) {
            o.u32((uint32_t)f.name.size());
            o.raw(f.name.data(), f.name.size());
            o.align();
            o.u32(f.size);
            o.u32(f.headLen);
            o.u32(f.headCrc);
            o.u32((uint32_t)f.mode);
            o.u32((uint32_t)f.faces.size());
            for (const Face& a : f.faces) {
                const size_t t = tableOf(a.runs);
                o.u32((uint32_t)a.number);
                o.u32((uint32_t)a.unitsPerEm);
                o.u32(t < places.size() ? places[t] : 0);
                o.u32((uint32_t)a.runs.size());
                for (const std::vector<Range>* list : {&a.open, &a.keep}) {
                    o.u32((uint32_t)list->size());
                    for (const Range& r : *list) {
                        o.u32(r.off);
                        o.u32(r.len);
                    }
                }
            }
        }
        for (const Part& p : parts) {
            o.u32((uint32_t)p.kind);
            o.u32((uint32_t)p.font);
            o.u32(p.faces);
            o.u32(p.off);
            o.u32(p.len);
            o.u32(p.crc);
            std::vector<uint32_t> chars = p.chars;
            std::sort(chars.begin(), chars.end());
            chars.erase(std::unique(chars.begin(), chars.end()), chars.end());
            o.u32((uint32_t)chars.size());
            std::vector<uint8_t> pages;
            uint32_t last = ~0u;
            for (const uint32_t cp : chars) {
                if (cp >> 8 != last) {
                    last = cp >> 8;
                    pages.push_back((uint8_t)last);
                    pages.push_back((uint8_t)(last >> 8));
                    pages.resize(pages.size() + 32, 0);
                }
                pages[pages.size() - 32 + ((cp & 0xFF) >> 3)] |= (uint8_t)(1u << (cp & 7));
            }
            o.u32((uint32_t)(pages.size() / kPageBytes));
            o.raw(pages.data(), pages.size());
            o.align();
        }
        places.clear();
        for (const std::vector<Run>* t : tables) {
            places.push_back((uint32_t)o.b.size());
            if (!t->empty()) o.raw(t->data(), t->size() * sizeof(Run));
        }
    }
    auto put = [&o](size_t at, uint32_t v) { memcpy(&o.b[at], &v, 4); };
    put(0, kMagic);
    put(4, kVersion);
    put(8, (uint32_t)o.b.size());
    put(12, crc32Of(&o.b[16], o.b.size() - 16));
    return o.b;
}

// FT_DivFix(size, unitsPerEm).
int32_t scaleFor(int size, int unitsPerEm) {
    if (unitsPerEm <= 0 || size <= 0) return 0;
    return (int32_t)((((int64_t)size << 16) + unitsPerEm / 2) / unitsPerEm);
}

// FT_MulFix(advance, scale), rounded to whole pixels as FreeType rounds a letter's width.
int widthAt(int advance, int32_t scale) {
    const int64_t v = (int64_t)advance * scale;
    const int64_t size = v >= 0 ? (v + 0x8000) >> 16 : -((-v + 0x8000) >> 16);
    return (int)((size + 32) >> 6);
}

}  // namespace nanofont
}  // namespace android
