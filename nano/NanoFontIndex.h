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

// What is in the fonts Nano opens only when a text needs them: which characters each has, how wide each
// character is, and which places of the file it takes to open it. So a text can be measured and laid out
// before its letters have been read from the card.
//
// nano-fonts.idx is made at build time (fontpack/nano_fontpack_tool.cpp) and read whole at the start.
// Beside it lies nano-fonts.pack: the outlines of the common characters, copied out of the same font
// files, in parts that are each read in one go. Where the two are missing, or a font is another one than
// they were made from, the same index is made from the font itself (NanoFontStream.h), and read by the
// same code.
//
// Reading and making such a file is Rust (rust/crates/nano-core/src/font_index.rs). What is asked for each letter stays
// here, over the file's bytes, whose tables the Rust has checked.
//
// Pure: no FreeType and no files (host-tested).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace nanofont {

// The files are little-endian and read in place, as every machine Nano runs on is.
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "nano-fonts.idx is read in place");

constexpr const char* kPackFolder = "nano_xmb/fontpack";   // in the system's etc folder, on both platforms
constexpr const char* kIndexName = "nano-fonts.idx";
constexpr const char* kPackName = "nano-fonts.pack";

// zlib's CRC-32; `crc`: of the bytes before these.
uint32_t crc32Of(const void* data, size_t n, uint32_t crc = 0);

// Bytes of a font file.
struct Range {
    uint32_t off = 0;
    uint32_t len = 0;
    uint32_t end() const { return off + len; }
    bool operator==(const Range& o) const { return off == o.off && len == o.len; }
};
template <class W>
void wire(W& w, Range& r) { w(r.off, r.len); }

// Sorts them, and joins those with at most `gap` bytes between them.
std::vector<Range> joined(std::vector<Range> ranges, uint32_t gap);

// Characters that follow one another and are equally wide, in the font's own units.
struct Run {
    uint32_t first;
    uint16_t count;
    int16_t advance;
};
static_assert(sizeof(Run) == 8, "Run is the file's own layout");

// How a font is read.
enum class Mode : uint8_t {
    // Whole: small TrueType fonts. The light hinter looks at other letters than the one it draws, and keeps
    // what it made of them; a letter it could not read would leave wrong shapes behind.
    Whole = 0,
    // The places FreeType asks for, as it asks for them: outlines in the CFF format, and pictures.
    Ranges = 1,
    // A big TrueType font of which only a few symbols are wanted: its part in the pack has all that FreeType
    // reads for those. If it asks for anything else, the whole file is read instead.
    Recorded = 2,
};

// What a part of the pack is for.
enum class PartKind : uint8_t { Japanese = 0, Korean = 1, Simplified = 2, Traditional = 3, Symbols = 4 };

class FontIndex {
 public:
    struct Face {
        int number = 0;       // the face in a collection, else 0
        int unitsPerEm = 0;   // 0: pictures only (an emoji font)
        const Run* runs = nullptr;
        uint32_t runCount = 0;
        std::vector<Range> open;   // what opening it reads
        std::vector<Range> keep;   // what every letter needs besides its own outline
    };
    struct Font {
        std::string name;   // the file's name, without its folder
        uint32_t size = 0;
        uint32_t headLen = 0;   // the file's first bytes, with its table directories: they hold each table's own sum,
        uint32_t headCrc = 0;   // so another version of the font has another number here
        Mode mode = Mode::Whole;
        std::vector<Face> faces;
    };
    struct Part {
        PartKind kind = PartKind::Symbols;
        int font = 0;
        uint32_t faces = 0;   // bit n: right for face n
        uint32_t off = 0, len = 0, crc = 0;   // in nano-fonts.pack
        uint32_t chars = 0;
        const uint8_t* pages = nullptr;   // pageCount times: a u16 page number, then a bit for each of its 256 characters
        uint32_t pageCount = 0;
        bool has(uint32_t cp) const;
    };

    // nullptr when the bytes are not such an index, or are damaged; *why (may be null) says what is wrong.
    static std::shared_ptr<const FontIndex> parse(std::vector<uint8_t> bytes, std::string* why = nullptr);

    const std::vector<Font>& fonts() const { return mFonts; }
    const std::vector<Part>& parts() const { return mParts; }
    size_t bytes() const { return mBytes.size(); }

    // The font of a file by its name, whatever its folder: a number for fonts(), or -1.
    int fontNamed(const std::string& path) const;
    // Whether a file of `size` bytes that begins with `head` (headLen bytes) is the one described here.
    static bool same(const Font& font, uint64_t size, const uint8_t* head, size_t n);
    // The face with that number, or the font's first one where it has no such face, as nanocjk::openFace takes
    // it. nullptr only for a font without faces.
    static const Face* faceOf(const Font& font, int number);
    // Whether the face has a character; its width in the font's units goes to *advance (may be null).
    static bool find(const Face& face, uint32_t cp, int* advance = nullptr);

    // The part with this character for a font's face, or -1: it is a rare one, read out of the font itself.
    int partFor(int font, int face, uint32_t cp) const;
    int partOf(int font, PartKind kind) const;   // -1: none

 private:
    FontIndex() = default;
    std::vector<uint8_t> mBytes;   // runs and pages point into it
    std::vector<Font> mFonts;
    std::vector<Part> mParts;
};

// Makes an index's bytes, for the pack's maker and for a font without a pack.
struct IndexMaker {
    struct Face {
        int number = 0;
        int unitsPerEm = 0;
        std::vector<Run> runs;
        std::vector<Range> open, keep;
    };
    struct Font {
        std::string name;
        uint32_t size = 0, headLen = 0, headCrc = 0;
        Mode mode = Mode::Whole;
        std::vector<Face> faces;
    };
    struct Part {
        PartKind kind = PartKind::Symbols;
        int font = 0;
        uint32_t faces = 0, off = 0, len = 0, crc = 0;
        std::vector<uint32_t> chars;
    };
    std::vector<Font> fonts;
    std::vector<Part> parts;

    // Runs from characters in rising order, each with its width.
    static std::vector<Run> runsOf(const std::vector<std::pair<uint32_t, int>>& chars);
    std::vector<uint8_t> bytes() const;
};

// --- Widths ----------------------------------------------------------------------------------------

// A font size as FreeType keeps it: pixels per font unit, 16.16. `size` in 64ths of a pixel, as
// FT_Set_Char_Size takes it at 72 dpi; whole pixels times 64 for FT_Set_Pixel_Sizes.
int32_t scaleFor(int size, int unitsPerEm);
// The width in whole pixels that FreeType gives a letter drawn with light hinting, or unhinted.
int widthAt(int advance, int32_t scale);

}  // namespace nanofont
}  // namespace android
