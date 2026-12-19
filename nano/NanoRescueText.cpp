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

// The CPU Quick Menu's text (NanoRescueText.h): nano-rescue's FreeType rasterizer, shared
// with thimsy-rescue so both draw in the user's language.

#include "NanoRescueText.h"

#include <algorithm>
#include <cctype>
#include <fstream>

#include <ft2build.h>
#include FT_FREETYPE_H

#include "NanoBidi.h"
#include "NanoI18n.h"

namespace android {
namespace nanorescuetext {

namespace {

std::string lowerAscii(std::string v) {
    for (char& c : v) c = (char)tolower((unsigned char)c);
    return v;
}

// The subtags of a locale, lower-cased ("zh-Hant-TW" -> zh, hant, tw;
// "es_ES" -> es, es). Empty subtags are dropped.
std::vector<std::string> subtags(const std::string& locale) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at <= locale.size()) {
        const size_t sep = locale.find_first_of("-_", at);
        const std::string part = lowerAscii(
            locale.substr(at, sep == std::string::npos ? sep : sep - at));
        if (!part.empty()) out.push_back(part);
        if (sep == std::string::npos) break;
        at = sep + 1;
    }
    return out;
}

bool hasSubtag(const std::vector<std::string>& tags, const char* want) {
    return std::find(tags.begin(), tags.end(), want) != tags.end();
}

}  // namespace

std::vector<Font> fontsFor(const std::string& lang) {
    std::vector<Font> fonts{{"/system/etc/nano_xmb/fonts/ps3-rodin-regular.ttf", 0},
                            {"/system/fonts/Roboto-Regular.ttf", 0}};
    const std::vector<std::string> tags = subtags(lang);
    const std::string l = tags.empty() ? "" : tags[0];
    // NotoSansCJK-Regular.ttc: 0 JP, 1 KR, 2 SC, 3 TC.
    if (l == "ja") fonts.push_back({"/system/fonts/NotoSansCJK-Regular.ttc", 0});
    else if (l == "ko") fonts.push_back({"/system/fonts/NotoSansCJK-Regular.ttc", 1});
    else if (l == "zh" && (hasSubtag(tags, "tw") || hasSubtag(tags, "hk") ||
                           hasSubtag(tags, "mo") || hasSubtag(tags, "hant")))
        fonts.push_back({"/system/fonts/NotoSansCJK-Regular.ttc", 3});
    else if (l == "zh") fonts.push_back({"/system/fonts/NotoSansCJK-Regular.ttc", 2});
    else if (l == "ar") fonts.push_back({"/system/fonts/NotoNaskhArabic-Regular.ttf", 0});
    else if (l == "he" || l == "iw") fonts.push_back({"/system/fonts/NotoSansHebrew-Regular.ttf", 0});
    else if (l == "th") fonts.push_back({"/system/fonts/NotoSansThai-Regular.ttf", 0});
    return fonts;
}

std::string localeCode(const std::string& persistSysLocale) {
    if (!persistSysLocale.empty() &&
        (persistSysLocale[0] == '-' || persistSysLocale[0] == '_'))
        return "en";   // a region with no language names no language
    const std::vector<std::string> tags = subtags(persistSysLocale);
    std::string lang = tags.empty() ? "" : tags[0];
    // The code names a translation file (i18nLoad): only a plain language
    // code may through, never a path. Anything else is English, as an
    // unknown language is in nanoInitLocaleFromSystem.
    if (lang.size() < 2 || lang.size() > 3 ||
        lang.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos)
        return "en";
    if (lang == "iw") lang = "he";   // Android's older spellings
    if (lang == "no") lang = "nb";
    if (lang == "zh") {
        const bool tw = hasSubtag(tags, "tw") || hasSubtag(tags, "hk") ||
                        hasSubtag(tags, "mo") || hasSubtag(tags, "hant");
        return tw ? "zh-tw" : "zh-cn";
    }
    return lang;
}

struct Text::Impl {
    struct Face {
        std::vector<uint8_t> data;
        FT_Face face = nullptr;
        int size = 0;
    };

    ~Impl() { unload(); }

    // false: no font loaded.
    bool load(const std::vector<Font>& fonts) {
        unload();
        if (FT_Init_FreeType(&lib) != 0) {
            lib = nullptr;
            return false;
        }
        for (const Font& font : fonts) addFace(font);
        if (faces.empty()) unload();   // no face: no library held either
        return !faces.empty();
    }

    nanoraster::AlphaImage render(const std::string& utf8, int pxHeight) {
        nanoraster::AlphaImage img;
        const std::u32string cps = nanoraster::decodeUtf8(visual(utf8));
        img.w = std::max(1, advance(cps, pxHeight));
        img.h = pxHeight;
        img.a.assign((size_t)img.w * img.h, 0);
        const int baseline = pxHeight * 12 / 16;
        int pen = 0;
        for (char32_t cp : cps) {
            FT_Face f = faceFor(cp);
            setSize(f, pxHeight);
            if (FT_Load_Char(f, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) continue;
            const FT_GlyphSlot g = f->glyph;
            const FT_Bitmap& b = g->bitmap;
            if (b.pixel_mode == FT_PIXEL_MODE_GRAY) {
                for (unsigned y = 0; y < b.rows; y++) {
                    const int py = baseline - g->bitmap_top + (int)y;
                    if (py < 0 || py >= img.h) continue;
                    for (unsigned x = 0; x < b.width; x++) {
                        const int px = pen + g->bitmap_left + (int)x;
                        if (px < 0 || px >= img.w) continue;
                        uint8_t& d = img.a[(size_t)py * img.w + px];
                        const uint8_t s = b.buffer[(int)y * b.pitch + (int)x];
                        if (s > d) d = s;
                    }
                }
            }
            pen += (int)(g->advance.x >> 6);
        }
        return img;
    }

    int measure(const std::string& utf8, int pxHeight) {
        return advance(nanoraster::decodeUtf8(visual(utf8)), pxHeight);
    }

    void addFace(const Font& font) {
        if (font.index < 0) return;
        std::ifstream in(font.path, std::ios::binary | std::ios::ate);
        if (!in) return;
        const std::streamoff size = in.tellg();
        // The CJK collection is the largest shipped font by far; a file
        // past this is not one of them, and its bytes are locked memory.
        if (size <= 0 || size > ((std::streamoff)256 << 20)) return;
        auto f = std::make_unique<Face>();
        f->data.resize((size_t)size);
        in.seekg(0);
        if (!in.read((char*)f->data.data(), size)) return;
        if (FT_New_Memory_Face(lib, f->data.data(), (FT_Long)f->data.size(), font.index, &f->face) != 0)
            return;
        faces.push_back(std::move(f));
    }

    void unload() {
        for (auto& f : faces) FT_Done_Face(f->face);
        faces.clear();
        if (lib) FT_Done_FreeType(lib);
        lib = nullptr;
    }

    static std::string visual(const std::string& s) {
        return nanoTextHasRtl(s.c_str()) ? nanoBidiVisual(s) : s;
    }

    FT_Face faceFor(char32_t cp) {
        for (auto& f : faces)
            if (FT_Get_Char_Index(f->face, cp) != 0) return f->face;
        return faces.front()->face;
    }

    void setSize(FT_Face face, int pxHeight) {
        for (auto& f : faces) {
            if (f->face != face) continue;
            if (f->size != pxHeight &&
                FT_Set_Pixel_Sizes(face, 0, std::max(1, pxHeight * 13 / 16)) == 0)
                f->size = pxHeight;   // a failed set is retried, not remembered
            return;
        }
    }

    int advance(const std::u32string& cps, int pxHeight) {
        long w = 0;   // a long label at a large size must not wrap the width
        for (char32_t cp : cps) {
            FT_Face f = faceFor(cp);
            setSize(f, pxHeight);
            if (FT_Load_Char(f, cp, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0) w += (int)(f->glyph->advance.x >> 6);
        }
        return (int)std::max(0L, std::min(w, 1L << 20));
    }

    FT_Library lib = nullptr;
    std::vector<std::unique_ptr<Face>> faces;
};

Text::Text() : mImpl(std::make_unique<Impl>()) {}
Text::~Text() = default;

bool Text::load(const std::string& lang) { return loadFonts(fontsFor(lang)); }

bool Text::loadFonts(const std::vector<Font>& fonts) {
    mFt = mImpl->load(fonts);
    return mFt;
}

size_t Text::faceCount() const { return mImpl->faces.size(); }

std::string Text::translate(const char* key) const {
    if (!key) return "";
    return mFt ? std::string(trDyn(key)) : std::string(key);
}

namespace {
// The menu's text height comes from the screen; anything past this is a
// caller bug, and an unbounded height is an unbounded alpha image.
constexpr int kMaxPxHeight = 512;
int clampedPx(int pxHeight) { return std::min(pxHeight, kMaxPxHeight); }
}  // namespace

nanoraster::AlphaImage Text::render(const std::string& utf8, int pxHeight) {
    pxHeight = clampedPx(pxHeight);
    if (!mFt || pxHeight <= 0) return mBitmap.render(utf8, pxHeight);
    return mImpl->render(utf8, pxHeight);
}

int Text::measure(const std::string& utf8, int pxHeight) {
    pxHeight = clampedPx(pxHeight);
    if (!mFt || pxHeight <= 0) return mBitmap.measure(utf8, pxHeight);
    return mImpl->measure(utf8, pxHeight);
}

std::string loadLocale(Text& text, const std::string& persistSysLocale) {
    const std::string lang = localeCode(persistSysLocale);
    i18nLoad(lang.c_str());
    text.load(lang);
    return lang;
}

}  // namespace nanorescuetext
}  // namespace android
