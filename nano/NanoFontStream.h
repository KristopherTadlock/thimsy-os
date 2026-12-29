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

// FreeType drawing from a font of which Nano holds only some bytes (NanoFontStore.h). FreeType asks for a place
// of the file through a callback; what is here it gets, and what is not makes FT_Load_Glyph fail at once, with
// the missing place noted. Once that has been read, the same call succeeds. FreeType sees the original font
// file at its original places, so the face, the hinting and the pictures are those of the whole file.
//
// FreeType allows a library and its faces one thread at a time. A font is opened by the thread that may wait
// for the card, in an FT_Library of its own, and then belongs to the thread it is handed to.
#pragma once

#include <ft2build.h>
#include FT_FREETYPE_H

#include <memory>
#include <string>
#include <vector>

#include "NanoFontIndex.h"
#include "NanoFontReader.h"
#include "NanoFontStore.h"

namespace android {
namespace nanofont {

// A font's face and what of its file is in memory. One thread's, never copied: FreeType holds pointers into it.
class OpenedFont {
 public:
    ~OpenedFont();
    OpenedFont(const OpenedFont&) = delete;
    OpenedFont& operator=(const OpenedFont&) = delete;

    FT_Face face() const { return mFace; }
    int faceNumber() const { return (int)(mFace->face_index & 0xFFFF); }   // above it: a variable font's instance

    // The whole file is in memory: no letter of it is ever missing.
    bool whole() const { return !mWhole.empty(); }
    size_t bytes() const { return whole() ? mWhole.size() : mStore.bytes(); }
    // It holds what a few symbols need (Mode::Recorded). If anything else is missing the face is of no more
    // use, as the hinter keeps what it made of the gap: ask for the whole file, and drop this.
    bool recorded() const { return mRecorded; }
    FontStore& store() { return mStore; }

    // The time that what is read from now on counts as used.
    void setNow(int64_t nowMs) { mNowMs = nowMs; }

    // After FT_Load_Glyph failed: the place that was not here, to be asked for. false: it failed for another
    // reason, and trying again does not help. Forgets it.
    bool takeMissing(Range* missing);

    // Made from the font itself, where the pack's index has no such font: in it, this is font 0. Else nullptr.
    const std::shared_ptr<const FontIndex>& ownIndex() const { return mOwnIndex; }

 private:
    friend struct FontOpener;
    OpenedFont() = default;
    static unsigned long readFor(FT_Stream stream, unsigned long off, unsigned char* dst, unsigned long n);

    FT_Library mLib = nullptr;
    FT_Face mFace = nullptr;
    FT_StreamRec mStream = {};
    std::string mPath;
    std::vector<uint8_t> mWhole;
    FontStore mStore;
    std::shared_ptr<FontReader> mReader;   // set: what is missing is read there and then
    std::vector<Range>* mLog = nullptr;    // set: every place FreeType asked for
    uint32_t mSize = 0;
    uint32_t mGrain = 1;                   // what is missing is asked for in pieces of this size
    int64_t mNowMs = 0;
    Range mMissing;
    bool mRecorded = false;
    std::shared_ptr<const FontIndex> mOwnIndex;
};

struct OpenRequest {
    std::string path;
    int face = 0;                             // in a collection; its first face where it has no such one
    std::shared_ptr<const FontIndex> index;   // may be null
    std::string pack;                         // nano-fonts.pack
    bool whole = false;                       // read the file whole, whatever the index says
    // The font reads by itself what it lacks, whenever it is drawn with: for threads that may wait for the card.
    // Else FT_Load_Glyph fails for what is missing.
    bool readsOnDemand = false;
    std::vector<Range>* log = nullptr;        // for the pack's maker, with readsOnDemand
};

enum class OpenFailure {
    None,
    Again,   // the card did not answer; a later try may work
    Never,   // no such file, or nothing FreeType can open
};

// Opens a font. It reads the card, so never on the thread that draws. *why: what went another way than planned,
// also when it was opened after all; empty when all was as the index says.
std::shared_ptr<OpenedFont> openFont(std::shared_ptr<FontReader> reader, const OpenRequest& request, OpenFailure* failure,
                                     std::string* why);

// openFont for the background reader.
OpenFontFn fontOpener(std::shared_ptr<const FontIndex> index, std::string pack);

// --- What an index is made from, for the pack's maker and for a font without a pack ---------------------

// The file's first bytes with every table directory in them, and whether the font is read in ranges. false: the
// file is not such a font, or was not read.
struct FontLayout {
    uint32_t headLen = 0;
    int faces = 0;
    bool ranges = false;   // outlines in the CFF format, or pictures: no letter's reading touches another letter
};
bool layoutOf(FontReader& reader, const std::string& path, FontLayout* out);
// What drawing any letter of a face reads besides the letter's own bytes: the widths, and where each outline is.
std::vector<Range> keepRanges(FontReader& reader, const std::string& path, int face);
// Every character of a face with its width in the font's units, in rising order.
std::vector<std::pair<uint32_t, int>> charsOf(FT_Face face);

}  // namespace nanofont
}  // namespace android
