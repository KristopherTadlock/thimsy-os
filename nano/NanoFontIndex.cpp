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

#include "NanoFfiCall.h"

namespace android {
namespace nanofont {

namespace {

constexpr size_t kPageBytes = 34;   // a page's number and its 256 bits

// An index as the Rust gives it: the tables by their places in the file.
struct FaceAt {
    FontIndex::Face face;
    uint32_t runs = 0;
};
template <class W>
void wire(W& w, FaceAt& f) { w(f.face.number, f.face.unitsPerEm, f.runs, f.face.runCount, f.face.open, f.face.keep); }
struct FontAt {
    FontIndex::Font font;
    std::vector<FaceAt> faces;
};
template <class W>
void wire(W& w, FontAt& f) { w(f.font.name, f.font.size, f.font.headLen, f.font.headCrc, f.font.mode, f.faces); }
struct PartAt {
    FontIndex::Part part;
    uint32_t pages = 0;
};
template <class W>
void wire(W& w, PartAt& p) {
    FontIndex::Part& a = p.part;
    w(a.kind, a.font, a.faces, a.off, a.len, a.crc, a.chars, p.pages, a.pageCount);
}

// Runs as they lie in the file.
std::string bytesOf(const std::vector<Run>& runs) {
    return std::string(reinterpret_cast<const char*>(runs.data()), runs.size() * sizeof(Run));
}

}  // namespace

// For IndexMaker::bytes. Only written.
static void wire(nanoffi::Out& w, IndexMaker::Face& f) { w(f.number, f.unitsPerEm, bytesOf(f.runs), f.open, f.keep); }
static void wire(nanoffi::Out& w, IndexMaker::Font& f) { w(f.name, f.size, f.headLen, f.headCrc, f.mode, f.faces); }
static void wire(nanoffi::Out& w, IndexMaker::Part& p) { w(p.kind, p.font, p.faces, p.off, p.len, p.crc, p.chars); }

uint32_t crc32Of(const void* data, size_t n, uint32_t crc) {
    // In pieces, so that a part of the pack is not in memory twice.
    constexpr size_t kPiece = 64 * 1024;
    const char* p = static_cast<const char*>(data);
    for (size_t at = 0; at < n; at += kPiece)
        crc = nanoffi::call<uint32_t>(nano_ffi_font_crc32, std::string(p + at, std::min(kPiece, n - at)), crc);
    return crc;
}

std::vector<Range> joined(std::vector<Range> ranges, uint32_t gap) {
    return nanoffi::call<std::vector<Range>>(nano_ffi_font_joined, ranges, gap);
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
    auto [fonts, parts, wrong] =
        nanoffi::call<std::tuple<std::vector<FontAt>, std::vector<PartAt>, std::string>>(nano_ffi_font_index_parse, bytes);
    if (!wrong.empty()) {
        if (why) *why = wrong;
        return nullptr;
    }
    std::shared_ptr<FontIndex> x(new FontIndex);
    x->mBytes = std::move(bytes);
    const uint8_t* base = x->mBytes.data();
    for (FontAt& f : fonts) {
        for (FaceAt& a : f.faces) {
            a.face.runs = reinterpret_cast<const Run*>(base + a.runs);
            f.font.faces.push_back(std::move(a.face));
        }
        x->mFonts.push_back(std::move(f.font));
    }
    for (PartAt& p : parts) {
        p.part.pages = base + p.pages;
        x->mParts.push_back(p.part);
    }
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
    const auto bytes = nanoffi::call<std::string>(nano_ffi_font_index_runs, chars);
    std::vector<Run> runs(bytes.size() / sizeof(Run));
    if (!runs.empty()) memcpy(runs.data(), bytes.data(), bytes.size());
    return runs;
}

std::vector<uint8_t> IndexMaker::bytes() const {
    return nanoffi::call<std::vector<uint8_t>>(nano_ffi_font_index_make, fonts, parts);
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
