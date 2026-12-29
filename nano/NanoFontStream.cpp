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

#include "NanoFontStream.h"

#include FT_ADVANCES_H

#include <string.h>

#include <algorithm>
#include <utility>

#include "NanoCjkFace.h"

namespace android {
namespace nanofont {

namespace {

constexpr uint32_t kPage = 4096;                 // a font without an index is read in pieces of this size
constexpr uint32_t kOpenGap = 32 * 1024;         // places to be read for opening that lie this near are read as one
constexpr int64_t kLargest = 64 * 1024 * 1024;   // no font file is larger; a damaged size must not ask for the memory

uint32_t be(const uint8_t* p, int n) {
    uint32_t v = 0;
    while (n-- > 0) v = v << 8 | *p++;
    return v;
}
uint32_t tag(const char* t) { return be(reinterpret_cast<const uint8_t*>(t), 4); }

// Reads numbers and lists out of a font file; after one failed read all are 0 and ok is false.
struct FontBytes {
    FontReader& reader;
    const std::string& path;
    int64_t size;
    bool ok = true;

    FontBytes(FontReader& r, const std::string& p) : reader(r), path(p), size(r.size(p)) {
        if (size < 12 || size > kLargest) ok = false;
    }
    std::vector<uint8_t> get(uint64_t off, uint32_t n) {
        std::vector<uint8_t> b(n, 0);
        if (ok && (off + n > (uint64_t)size || !reader.read(path, (uint32_t)off, b.data(), n))) ok = false;
        return b;
    }
    uint32_t num(uint64_t off, int n) { return be(get(off, (uint32_t)n).data(), n); }
};

struct Table {
    uint32_t tag, off, len;
};

// The places of the faces' table directories; empty: not a TrueType or OpenType file.
std::vector<uint32_t> directories(FontBytes* f) {
    std::vector<uint32_t> out;
    const std::vector<uint8_t> head = f->get(0, 12);
    if (!f->ok) return out;
    const uint32_t kind = be(head.data(), 4);
    if (kind == tag("ttcf")) {
        const uint32_t n = be(&head[8], 4);
        if (n == 0 || n > 64) return out;
        const std::vector<uint8_t> list = f->get(12, n * 4);
        for (uint32_t i = 0; f->ok && i < n; i++) out.push_back(be(&list[i * 4], 4));
    } else if (kind == 0x00010000 || kind == tag("OTTO") || kind == tag("true")) {
        out.push_back(0);
    }
    return out;
}

// The end of the directory goes to *end.
std::vector<Table> tablesAt(FontBytes* f, uint32_t dir, uint32_t* end) {
    std::vector<Table> out;
    const uint32_t n = f->num((uint64_t)dir + 4, 2);
    const std::vector<uint8_t> list = f->get((uint64_t)dir + 12, n * 16);
    for (uint32_t i = 0; f->ok && i < n; i++) {
        const uint8_t* p = &list[i * 16];
        const Table t{be(p, 4), be(p + 8, 4), be(p + 12, 4)};
        if ((uint64_t)t.off + t.len <= (uint64_t)f->size) out.push_back(t);
    }
    if (end) *end = dir + 12 + n * 16;
    return out;
}

const Table* tableOf(const std::vector<Table>& tables, const char* name) {
    for (const Table& t : tables)
        if (t.tag == tag(name)) return &t;
    return nullptr;
}

// A list in a CFF table: the length of its count, offset size and offsets goes to *head, the place after its
// data to *end.
void cffList(FontBytes* f, uint64_t at, int countBytes, uint32_t* head, uint64_t* end) {
    const uint32_t count = f->num(at, countBytes);
    *head = (uint32_t)countBytes;
    *end = at + (uint32_t)countBytes;
    if (count == 0 || !f->ok) return;
    const uint32_t each = f->num(at + (uint32_t)countBytes, 1);
    if (each < 1 || each > 4 || count > 0xFFFFFF) {
        f->ok = false;
        return;
    }
    const uint64_t offsets = at + (uint32_t)countBytes + 1;
    *head = (uint32_t)countBytes + 1 + (count + 1) * each;
    *end = at + *head - 1 + f->num(offsets + (uint64_t)count * each, (int)each);
}

// Where the outlines' list begins, from the top dictionary: its operator 17. 0: not there.
uint32_t cffOutlines(const std::vector<uint8_t>& dict) {
    uint32_t last = 0;
    for (size_t i = 0; i < dict.size();) {
        const uint8_t b = dict[i];
        if (b == 17) return last;
        if (b <= 21) {
            i += b == 12 ? 2 : 1;
            last = 0;
        } else if (b == 28 && i + 2 < dict.size()) {
            last = be(&dict[i + 1], 2);
            i += 3;
        } else if (b == 29 && i + 4 < dict.size()) {
            last = be(&dict[i + 1], 4);
            i += 5;
        } else if (b == 30) {   // a real number, to the nibble that ends it
            for (i++; i < dict.size() && (dict[i] & 0x0F) != 0x0F && (dict[i] >> 4) != 0x0F;) i++;
            i++;
        } else if (b >= 247 && b <= 254 && i + 1 < dict.size()) {
            last = b < 251 ? (b - 247u) * 256 + dict[i + 1] + 108 : 0;
            i += 2;
        } else {
            last = b >= 139 ? b - 139u : 0;
            i++;
        }
    }
    return 0;
}

Range cffOffsets(FontBytes* f, const Table& cff) {
    const std::vector<uint8_t> h = f->get(cff.off, 5);
    const bool two = h[0] == 2;
    std::vector<uint8_t> dict;
    uint64_t at = (uint64_t)cff.off + h[2];
    if (two) {
        dict = f->get(at, be(&h[3], 2));
    } else {
        uint32_t head = 0;
        uint64_t end = 0;
        cffList(f, at, 2, &head, &end);   // the font's name
        at = end;
        cffList(f, at, 2, &head, &end);   // one top dictionary
        if (!f->ok || end - at < head || end - at > kPage) return {};
        dict = f->get(at + head, (uint32_t)(end - at) - head);
    }
    const uint32_t outlines = f->ok ? cffOutlines(dict) : 0;
    if (outlines == 0 || outlines >= cff.len) return {};
    uint32_t head = 0;
    uint64_t end = 0;
    cffList(f, (uint64_t)cff.off + outlines, two ? 4 : 2, &head, &end);
    if (!f->ok) return {};
    return Range{cff.off + outlines, head};
}

}  // namespace

bool layoutOf(FontReader& reader, const std::string& path, FontLayout* out) {
    FontBytes f(reader, path);
    const std::vector<uint32_t> dirs = directories(&f);
    if (!f.ok || dirs.empty()) return false;
    out->headLen = (uint32_t)(dirs.size() > 1 ? 12 + dirs.size() * 4 : 12);
    out->faces = (int)dirs.size();
    out->ranges = true;
    for (const uint32_t dir : dirs) {
        uint32_t end = 0;
        const std::vector<Table> tables = tablesAt(&f, dir, &end);
        out->headLen = std::max(out->headLen, end);
        out->ranges = out->ranges && !tableOf(tables, "glyf") &&
                      (tableOf(tables, "CFF ") || tableOf(tables, "CFF2") || tableOf(tables, "CBDT"));
    }
    return f.ok;
}

std::vector<Range> keepRanges(FontReader& reader, const std::string& path, int face) {
    std::vector<Range> out;
    FontBytes f(reader, path);
    const std::vector<uint32_t> dirs = directories(&f);
    if (!f.ok || face < 0 || (size_t)face >= dirs.size()) return out;
    const std::vector<Table> tables = tablesAt(&f, dirs[(size_t)face], nullptr);
    for (const char* name : {"hmtx", "vmtx", "HVAR"})
        if (const Table* t = tableOf(tables, name)) out.push_back(Range{t->off, t->len});
    const Table* cff = tableOf(tables, "CFF ");
    if (!cff) cff = tableOf(tables, "CFF2");
    if (cff && f.ok) out.push_back(cffOffsets(&f, *cff));
    return f.ok ? joined(std::move(out), 0) : std::vector<Range>();
}

std::vector<std::pair<uint32_t, int>> charsOf(FT_Face face) {
    std::vector<std::pair<uint32_t, int>> out;
    FT_UInt gi = 0;
    for (FT_ULong cp = FT_Get_First_Char(face, &gi); gi != 0; cp = FT_Get_Next_Char(face, cp, &gi)) {
        FT_Fixed advance = 0;
        if (!FT_IS_SCALABLE(face) || FT_Get_Advance(face, gi, FT_LOAD_NO_SCALE, &advance) != 0) advance = 0;
        out.emplace_back((uint32_t)cp, (int)std::min<FT_Fixed>(std::max<FT_Fixed>(advance, -0x8000), 0x7FFF));
    }
    return out;
}

// --- FreeType's side ---------------------------------------------------------------------------------

OpenedFont::~OpenedFont() {
    if (mFace) FT_Done_Face(mFace);
    if (mLib) FT_Done_FreeType(mLib);
}

bool OpenedFont::takeMissing(Range* missing) {
    if (mMissing.len == 0) return false;
    const uint32_t from = mMissing.off / mGrain * mGrain;
    const uint32_t to = (uint32_t)std::min<uint64_t>(mSize, ((uint64_t)mMissing.end() + mGrain - 1) / mGrain * mGrain);
    *missing = Range{from, to - from};
    mMissing = Range{};
    return true;
}

// FreeType's read callback. n == 0 asks whether the place can be gone to: 0 is yes.
unsigned long OpenedFont::readFor(FT_Stream stream, unsigned long off, unsigned char* dst, unsigned long n) {
    OpenedFont* f = static_cast<OpenedFont*>(stream->descriptor.pointer);
    if (n == 0) return off > f->mSize;
    if (off >= f->mSize) return 0;
    n = std::min(n, f->mSize - off);
    if (f->mLog) f->mLog->push_back(Range{(uint32_t)off, (uint32_t)n});
    Range missing;
    while (!f->mStore.read((uint32_t)off, dst, (uint32_t)n, f->mNowMs, &missing)) {
        if (!f->mReader) {
            f->mMissing = missing;
            return 0;
        }
        const uint32_t from = missing.off / kPage * kPage;
        const uint32_t to = (uint32_t)std::min<uint64_t>(f->mSize, ((uint64_t)missing.end() + kPage - 1) / kPage * kPage);
        auto block = FontBlock::read({Range{from, to - from}}, [f](const Range& r, uint8_t* into) {
            return f->mReader->read(f->mPath, r.off, into, r.len);
        });
        if (!block) {
            f->mMissing = missing;
            return 0;
        }
        f->mStore.add(std::move(block), FontStore::Kind::Single, 0, f->mNowMs);
    }
    return n;
}

// Remembers whether the card failed: what was not opened then may be opened later.
class NotingReader : public FontReader {
 public:
    explicit NotingReader(std::shared_ptr<FontReader> r) : mReader(std::move(r)) {}
    int64_t size(const std::string& path) override {
        const int64_t n = mReader->size(path);
        failed = failed || n == kError;
        return n;
    }
    bool read(const std::string& path, uint32_t off, void* dst, uint32_t n) override {
        const bool ok = mReader->read(path, off, dst, n);
        failed = failed || !ok;
        return ok;
    }
    bool failed = false;

 private:
    const std::shared_ptr<FontReader> mReader;
};

struct FontOpener {
    std::shared_ptr<NotingReader> reader;
    const OpenRequest& q;
    std::string* why;
    std::shared_ptr<OpenedFont> font;
    const FontIndex* index = nullptr;
    int inIndex = -1;

    void say(const std::string& what) {
        if (!why) return;
        if (!why->empty()) *why += "; ";
        *why += what;
    }

    std::shared_ptr<const FontBlock> readRanges(const std::vector<Range>& ranges) {
        return FontBlock::read(ranges, [this](const Range& r, uint8_t* into) {
            return reader->read(q.path, r.off, into, r.len);
        });
    }

    bool newLibrary() {
        font.reset(new OpenedFont);
        font->mPath = q.path;
        font->mLog = q.log;
        return FT_Init_FreeType(&font->mLib) == 0;
    }

    bool openWhole(int64_t size) {
        if (!newLibrary()) return false;
        font->mSize = (uint32_t)size;
        std::vector<uint8_t> all((size_t)size);
        if (!reader->read(q.path, 0, all.data(), (uint32_t)size)) return false;
        font->mWhole = std::move(all);
        return nanocjk::openFace(q.face, [this](int face) {
            return FT_New_Memory_Face(font->mLib, font->mWhole.data(), (FT_Long)font->mWhole.size(), face, &font->mFace) == 0;
        });
    }

    // Over what the store has; what it lacks is read as FreeType comes to it.
    bool openStream(int64_t size) {
        font->mSize = (uint32_t)size;
        font->mReader = reader;
        font->mStream.size = (unsigned long)size;
        font->mStream.descriptor.pointer = font.get();
        font->mStream.read = OpenedFont::readFor;
        FT_Open_Args args = {};
        args.flags = FT_OPEN_STREAM;
        args.stream = &font->mStream;
        return nanocjk::openFace(q.face, [&](int face) { return FT_Open_Face(font->mLib, &args, face, &font->mFace) == 0; });
    }

    // What every letter needs stays, the rest of what opening read goes.
    bool keepOnly(const std::vector<Range>& keep) {
        std::shared_ptr<const FontBlock> block;
        if (!keep.empty()) {
            FontStore& s = font->mStore;
            block = FontBlock::read(keep, [&](const Range& r, uint8_t* into) {
                return s.read(r.off, into, r.len, 0, nullptr) || reader->read(q.path, r.off, into, r.len);
            });
            if (!block) return false;
        }
        font->mStore.letGoKept();
        font->mStore.letGoSingles(INT64_MAX);
        font->mStore.add(std::move(block), FontStore::Kind::Kept, 0, 0);
        return true;
    }

    bool openRanges(int64_t size, const FontIndex::Font& f) {
        const FontIndex::Face* face = FontIndex::faceOf(f, q.face);
        if (!face || !newLibrary()) return false;
        std::vector<Range> first = face->open;
        first.insert(first.end(), face->keep.begin(), face->keep.end());
        auto block = readRanges(joined(std::move(first), kOpenGap));
        if (!block) return false;
        font->mStore.add(std::move(block), FontStore::Kind::Kept, 0, 0);
        return openStream(size) && keepOnly(face->keep);
    }

    // From its part of the pack alone. false: the whole file is to be read.
    bool openRecorded(int64_t size) {
        const int part = index->partOf(inIndex, PartKind::Symbols);
        if (part < 0) return false;
        bool damaged = false;
        auto block = readPart(*reader, q.pack, index->parts()[(size_t)part], &damaged);
        if (!block) {
            say(damaged ? "its part of the pack is missing or damaged" : "its part of the pack was not read");
            return false;
        }
        if (!newLibrary()) return false;
        font->mStore.add(std::move(block), FontStore::Kind::Kept, 0, 0);
        if (!openStream(size) || font->mStore.bytes(FontStore::Kind::Single) != 0) {
            say("opening it needs more than its part of the pack has");
            return false;
        }
        font->mRecorded = true;
        return true;
    }

    // Without an index: the same is made from the font's own tables.
    bool openUnknown(int64_t size) {
        FontLayout layout;
        const bool known = layoutOf(*reader, q.path, &layout);
        if (known && layout.ranges) {
            if (!newLibrary() || !openStream(size)) return false;
        } else if (!openWhole(size)) {
            return false;
        }
        IndexMaker m;
        IndexMaker::Font f;
        f.name = "font";
        f.size = (uint32_t)size;
        f.headLen = known ? layout.headLen : (uint32_t)std::min<int64_t>(size, 12);
        f.mode = font->whole() ? Mode::Whole : Mode::Ranges;
        IndexMaker::Face face;
        face.number = font->faceNumber();
        face.unitsPerEm = FT_IS_SCALABLE(font->mFace) ? font->mFace->units_per_EM : 0;
        face.runs = IndexMaker::runsOf(charsOf(font->mFace));
        if (!font->whole()) {
            face.keep = keepRanges(*reader, q.path, face.number);
            font->mGrain = kPage;
            if (!keepOnly(face.keep)) return false;
        }
        f.faces.push_back(std::move(face));
        m.fonts.push_back(std::move(f));
        font->mOwnIndex = FontIndex::parse(m.bytes());
        return font->mOwnIndex != nullptr;
    }

    std::shared_ptr<OpenedFont> open(OpenFailure* failure) {
        const int64_t size = reader->size(q.path);
        if (size <= 0 || size > kLargest) {
            *failure = size == FontReader::kError ? OpenFailure::Again : OpenFailure::Never;
            say(size == FontReader::kNoFile ? "no such file" : size < 0 ? "not read" : "not a font's size");
            return nullptr;
        }
        index = q.index.get();
        inIndex = index ? index->fontNamed(q.path) : -1;
        if (inIndex >= 0) {
            const FontIndex::Font& f = index->fonts()[(size_t)inIndex];
            std::vector<uint8_t> head(std::min<uint64_t>((uint64_t)size, f.headLen));
            if (!reader->read(q.path, 0, head.data(), (uint32_t)head.size())) {
                *failure = OpenFailure::Again;
                say("not read");
                return nullptr;
            }
            if (!FontIndex::same(f, (uint64_t)size, head.data(), head.size())) {
                say("not the font the pack was made from");
                inIndex = -1;
            }
        }
        bool ok = false;
        if (inIndex < 0) {
            ok = openUnknown(size);
        } else {
            const FontIndex::Font& f = index->fonts()[(size_t)inIndex];
            if (!q.whole && f.mode == Mode::Recorded) ok = openRecorded(size);
            if (!ok) ok = !q.whole && f.mode == Mode::Ranges ? openRanges(size, f) : openWhole(size);
        }
        if (!ok || !font->mFace) {
            *failure = reader->failed ? OpenFailure::Again : OpenFailure::Never;
            say("not opened");
            return nullptr;
        }
        font->mMissing = Range{};
        if (!q.readsOnDemand) font->mReader.reset();
        *failure = OpenFailure::None;
        return std::move(font);
    }
};

std::shared_ptr<OpenedFont> openFont(std::shared_ptr<FontReader> reader, const OpenRequest& request, OpenFailure* failure,
                                     std::string* why) {
    FontOpener o{std::make_shared<NotingReader>(std::move(reader)), request, why, nullptr};
    return o.open(failure);
}

OpenFontFn fontOpener(std::shared_ptr<const FontIndex> index, std::string pack) {
    return [index = std::move(index), pack = std::move(pack)](std::shared_ptr<FontReader> reader, const std::string& path,
                                                              int face, bool whole, bool* never, std::string* why) {
        OpenRequest q;
        q.path = path;
        q.face = face;
        q.index = index;
        q.pack = pack;
        q.whole = whole;
        OpenFailure failure = OpenFailure::None;
        auto font = openFont(std::move(reader), q, &failure, why);
        *never = failure == OpenFailure::Never;
        return font;
    };
}

}  // namespace nanofont
}  // namespace android
