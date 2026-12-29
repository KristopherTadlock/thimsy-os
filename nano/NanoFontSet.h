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

// The fonts the menu opens only when a text needs them, for the thread that draws: which of them has a letter,
// how wide the letter will be, what has to be read for it, and what has come. The card is read by the
// background reader (NanoFontWorker.h) alone; nothing here waits for it.
//
// A letter that is not here yet is waited for by its key, the one the menu's cache of drawn letters has it under.
// The menu lays the text out with the letter's real width, leaves the text out while held() says so, and forgets
// the letters take() names, so that the next picture draws them.
//
// One thread's, but for foresee(). No GL and no clock: the time is given in (host-tested with FreeType).
#pragma once

#include <ft2build.h>
#include FT_FREETYPE_H

#include <stdint.h>

#include <atomic>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoFontIndex.h"
#include "NanoFontQueue.h"
#include "NanoFontReader.h"
#include "NanoFontScripts.h"
#include "NanoFontStream.h"
#include "NanoFontWorker.h"

namespace android {
namespace nanofont {

class FontSet {
 public:
    enum class Script : uint8_t { Cjk, Arabic, Thai, Hebrew, Emoji, Other };
    enum class Has : uint8_t {
        No,
        Yes,
        Unknown,   // the font has to be opened to say: neither the pack's index nor an open face describes it
    };

    // setup.open: fontOpener(setup.index, setup.pack).
    explicit FontSet(FontWorker::Setup setup);

    // A font file, asked in the order they are added. Looks at the file's size only. -1: no such file.
    int add(const std::string& path, Script script, int face = 0);

    // nullptr until it has been opened. Not to be kept: it can change with each call of wait() and take().
    FT_Face face(int font) const { return mFonts[(size_t)font].font ? mFonts[(size_t)font].font->face() : nullptr; }
    Has has(int font, uint32_t cp) const;
    // The whole-pixel width FreeType gives the letter with light hinting; `size` in 64ths of a pixel. -1: not
    // known before it is drawn.
    int width(int font, uint32_t cp, int size) const;

    // All that drawing the letter needs is in memory, as far as one can tell without trying.
    bool here(int font, uint32_t cp) const;

    // The font of this file, or -1.
    int find(const std::string& path) const;
    // Before a letter of the font is drawn.
    void use(int font, int64_t nowMs);
    // The letter cannot be drawn now: the font is not open, or FT_Load_Glyph has just failed. Asks for what is
    // missing. false: nothing is, or the font will never open; it has no such picture.
    bool wait(int font, uint64_t key, uint32_t cp, int64_t nowMs);
    // A text with this waited-for letter is about to be drawn. true: leave the text out, the letter may still
    // come. false: draw it with an empty space for the letter.
    bool held(uint64_t key, int64_t nowMs);
    void drawn(uint64_t key);   // the letter is there

    // Opens a font before a text needs it. whole: with everything in it.
    void openAhead(int font, bool whole = false);
    // The menu's language, by its translation code: which face draws Chinese characters, and which letters are
    // read now and stay. While another face is on its way the letters already drawn stand and new ones wait.
    void setLanguage(const std::string& code, int64_t nowMs);
    // Whether the language's own letters are here, or will not come now.
    bool languageReady() const;
    // Any thread: names in these scripts (scriptsIn) will be drawn soon.
    void foresee(uint32_t scripts) {
        if (scripts) mForeseen.fetch_or(scripts, std::memory_order_relaxed);
    }

    // Once a picture, before its texts. due() is what it costs when nothing has happened.
    bool due(int64_t nowMs) const {
        return mWorker.arrived() || nowMs >= mDueMs || mForeseen.load(std::memory_order_relaxed) != 0;
    }
    struct News {
        bool redraw = false;            // a text may look different now: pictures of texts are to be made again
        bool forms = false;             // another face draws the Chinese characters: every drawn letter is to go
        std::vector<uint64_t> letters;  // to be tried again
    };
    News take(int64_t nowMs);
    // When a menu at rest has to draw a picture although nothing has come: a text has waited long enough, or a
    // failed read may be tried again. INT64_MAX: no need.
    int64_t nextMs() const { return mWakeMs; }

    size_t bytes() const;   // held of the font files
    // Nothing is wanted or on its way.
    bool idle() const { return mWorker.idle(); }

 private:
    struct Font {
        std::string path;
        Script script = Script::Other;
        int file = 0;       // FontWorker's
        int face = 0;       // the one wanted
        int inIndex = -1;   // the pack's index describes this very file, as far as its name and size tell
        std::shared_ptr<OpenedFont> font;
        // The language is another, and its face is not open yet. For a while the last one is kept in `before` and
        // new letters wait; then, or when the card fails, it is `font` again until the wanted one comes.
        bool changing = false;
        std::shared_ptr<OpenedFont> before;
        int64_t changedMs = 0;
        bool whole = false;                   // a recorded font that did not suffice
        bool gone = false;                    // never opens
        int64_t usedMs = 0;
        std::set<int> badParts;               // damaged: their letters are read from the font
    };
    struct Described {   // where a font's characters and widths are listed
        const FontIndex* index = nullptr;
        const FontIndex::Face* face = nullptr;
    };

    Ask openAsk(const Font& f) const { return Ask::open(f.file, f.face, f.whole); }
    Described described(const Font& f) const;
    int languagePart(const Font& f) const;
    int partFor(const Font& f, uint32_t cp) const;
    bool pinned(const Font& f) const { return mLanguageFont >= 0 && &f == &mFonts[(size_t)mLanguageFont]; }
    Font* ofFile(int file);
    void readAhead(int font, PartKind part, Want want);
    void opened(Font* f, const Ask& ask, FontWorker::Result* r, News* news);
    void release(const Ask& ask, News* news);
    void releaseAll(const Font& f, News* news);
    void later(const Ask& ask, News* news);
    void letGo(int64_t nowMs);
    void plan();

    const std::shared_ptr<const FontIndex> mIndex;
    const std::shared_ptr<FontReader> mReader;
    FontWorker mWorker;
    std::vector<Font> mFonts;
    int mLanguageFont = -1;   // whose letters stay; -1: a language in Latin, Greek or Cyrillic letters
    PartKind mLanguagePart = PartKind::Symbols;
    FontHolds mHolds;
    std::set<std::pair<Ask, uint64_t>> mWaiting;
    std::set<uint64_t> mLater;   // failed, or no room in the queue
    std::atomic<uint32_t> mForeseen{0};
    int64_t mHoldMs = INT64_MAX;    // the next text to be drawn as it is
    int64_t mRetryMs = INT64_MAX;   // the next failed read to be tried again
    int64_t mLetGoMs = INT64_MAX;   // when too much is held: the next look at what is not in use
    int64_t mWakeMs = INT64_MAX;
    int64_t mDueMs = INT64_MAX;
};

}  // namespace nanofont
}  // namespace android
