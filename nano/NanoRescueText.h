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

// The CPU Quick Menu's text (PLAN.md section 4), shared by Android's nano-rescue
// (rescue/nano_rescue.cpp) and Linux's thimsy-rescue (platform/linux/rescue/rescue_main.cpp):
// FreeType over the XMB and system fonts, read into memory at start-up (locked with the rest:
// nothing is read from disk while a game has the system stalled), with Nano's translations
// (NanoI18n); the built-in bitmap font in English when no font loads. Which font files serve a
// language is this file's rule; the folders they are in are the platform's, so each program names
// its own (FontDirs, OA-4).

#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "NanoCpuRaster.h"

namespace android {
namespace nanorescuetext {

// One font file and the face in it (a .ttc holds several).
struct Font {
    std::string path;
    int index = 0;
};

// The folders the fonts are in, without a trailing '/'.
struct FontDirs {
    std::string xmb;      // Nano's own (ps3-rodin-regular.ttf)
    std::string system;   // the system's (Roboto and the Noto faces)
};

// The fonts for a translation code ("en", "ja", "zh-tw", ...), best first: a code point is
// drawn from the first face that has it.
std::vector<Font> fontsFor(const std::string& lang, const FontDirs& dirs);

// persist.sys.locale ("en-US", "zh-Hant-TW", "iw-IL", ...) to Nano's translation file code:
// nano-rescue's reading of nanoInitLocaleFromSystem's rule (the language, iw/no spelled the
// new way, Chinese split by script and region). Empty, and anything that is not a plain
// language code, is English: the code names a translation file.
std::string localeCode(const std::string& persistSysLocale);

// Either FreeType or the bitmap font, swapped on a locale change.
class Text : public nanoraster::TextRasterizer {
public:
    Text();
    ~Text() override;
    Text(const Text&) = delete;
    Text& operator=(const Text&) = delete;

    // The fonts for lang (fontsFor). false: none loaded, the bitmap font draws.
    bool load(const std::string& lang, const FontDirs& dirs);
    // The given fonts instead (tests, tools). false: none loaded.
    bool loadFonts(const std::vector<Font>& fonts);
    size_t faceCount() const;
    // The bitmap font has Latin-1 only: English strings with it.
    bool translatable() const { return mFt; }
    // key in the loaded language (trDyn), or key itself with the bitmap font.
    std::string translate(const char* key) const;

    nanoraster::AlphaImage render(const std::string& utf8, int pxHeight) override;
    int measure(const std::string& utf8, int pxHeight) override;

private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
    nanoraster::BitmapText mBitmap;
    bool mFt = false;
};

// A locale change whole: its translations (i18nLoad) and its fonts (Text::load), for the
// persist.sys.locale value given. Returns the translation code loaded, for the caller's log.
// Call it only while the menu is down, on the thread that renders: it frees the old faces.
std::string loadLocale(Text& text, const std::string& persistSysLocale, const FontDirs& dirs);

}  // namespace nanorescuetext
}  // namespace android
