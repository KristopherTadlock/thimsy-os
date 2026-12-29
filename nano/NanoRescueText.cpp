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
#include <fstream>

#include <ft2build.h>
#include FT_FREETYPE_H

#include "NanoBidi.h"
#include "NanoCjkFace.h"
#include "NanoFontStream.h"
#include "NanoI18n.h"
#include "NanoLocaleCode.h"
#include "NanoThaiMarks.h"

namespace android {
namespace nanorescuetext {

std::vector<Font> fontsFor(const std::string& lang, const FontDirs& dirs) {
    std::vector<Font> fonts{{dirs.xmb + "/ps3-rodin-regular.ttf", 0},
                            {dirs.system + "/Roboto-Regular.ttf", 0}};
    const std::string l = nanolocale::i18nCodeForLocale(lang);   // however the caller spells it
    if (l == "ja" || l == "ko" || l == "zh-tw" || l == "zh-cn")
        fonts.push_back({dirs.system + "/NotoSansCJK-Regular.ttc", nanocjk::faceFor(l)});
    else if (l == "ar") fonts.push_back({dirs.system + "/NotoNaskhArabic-Regular.ttf", 0});
    else if (l == "he") fonts.push_back({dirs.system + "/NotoSansHebrew-Regular.ttf", 0});
    else if (l == "th") fonts.push_back({dirs.system + "/NotoSansThai-Regular.ttf", 0});
    return fonts;
}

struct Text::Impl {
    struct Face {
        std::vector<uint8_t> data;
        std::shared_ptr<nanofont::OpenedFont> part;   // instead: it owns the face, and has a language's letters only
        FT_Face face = nullptr;
        int size = 0;
    };

    ~Impl() { unload(); }

    // false: no font loaded. pack: the folder of the fonts' pack, or empty.
    bool load(const std::vector<Font>& fonts, const std::string& pack) {
        unload();
        if (FT_Init_FreeType(&lib) != 0) {
            lib = nullptr;
            return false;
        }
        for (const Font& font : fonts)
            if (pack.empty() || nanocjk::faceIn(font.path, 1) == 0 || !addPart(font, pack)) addFace(font);
        if (faces.empty()) unload();   // no face: no library held either
        return !faces.empty();
    }

    nanoraster::AlphaImage render(const std::string& utf8, int pxHeight) {
        nanoraster::AlphaImage img;
        const std::u32string cps = nanoraster::decodeUtf8(visual(utf8));
        img.w = std::max(1, advance(cps, pxHeight));
        const int own = pxHeight * 12 / 16;   // the rows over the baseline in the line's own height
        std::vector<nanothai::Move> moves;    // empty: a line without Thai
        if (std::any_of(cps.begin(), cps.end(), [](char32_t cp) { return cp >= 0x0E01 && cp <= 0x0E4E; })) {
            // Room for the marks raised over a vowel. Every Thai line has at least mai ek's over sara ue, the
            // highest pair, so that they all stand on the same height in their rows.
            int top = 0;
            thaiMoves(U"\u0E17\u0E36\u0E48", pxHeight, &top, &img.left);
            moves = thaiMoves(cps, pxHeight, &top, &img.left);
            img.above = std::max(0, top - own);
            img.w += img.left;
        }
        img.h = pxHeight + img.above;
        img.a.assign((size_t)img.w * img.h, 0);
        const int baseline = own + img.above;
        int pen = img.left;
        for (size_t i = 0; i < cps.size(); i++) {
            const char32_t cp = cps[i];
            const nanothai::Move move = moves.empty() ? nanothai::Move() : moves[i];
            FT_Face f = faceFor(cp);
            setSize(f, pxHeight);
            if (FT_Load_Char(f, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) continue;
            const FT_GlyphSlot g = f->glyph;
            const FT_Bitmap& b = g->bitmap;
            if (b.pixel_mode == FT_PIXEL_MODE_GRAY) {
                for (unsigned y = 0; y < b.rows; y++) {
                    const int py = baseline - g->bitmap_top - move.up + (int)y;
                    if (py < 0 || py >= img.h) continue;
                    for (unsigned x = 0; x < b.width; x++) {
                        const int px = pen + g->bitmap_left + move.dx + (int)x;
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

    // Where the glyphs of a line with Thai in it go (NanoThaiMarks.h), one for each code point; *top: the
    // highest pixel row over the baseline, if it is above what *top holds; *left: how far a mark moved off a
    // tall letter's stem reaches before the line's start (ปิด), if it is more than *left holds.
    std::vector<nanothai::Move> thaiMoves(const std::u32string& cps, int pxHeight, int* top, int* left) {
        std::vector<nanothai::Move> moves(cps.size());
        std::vector<int> tops(cps.size(), 0);
        nanothai::Marks marks;
        int pen = 0;
        for (size_t i = 0; i < cps.size(); i++) {
            FT_Face f = faceFor(cps[i]);
            setSize(f, pxHeight);
            if (FT_Load_Char(f, cps[i], FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) continue;
            const FT_GlyphSlot g = f->glyph;
            moves[i] = marks.next(cps[i], {g->bitmap_left, g->bitmap_top, (int)g->bitmap.width, (int)g->bitmap.rows,
                                           (int)(g->advance.x >> 6)}, emPx(pxHeight));
            tops[i] = g->bitmap_top;
            if (moves[i].dx < 0) *left = std::max(*left, -(pen + g->bitmap_left + moves[i].dx));
            pen += (int)(g->advance.x >> 6);
            if (i > 0) moves[i - 1].up += marks.before();
        }
        for (size_t i = 0; i < cps.size(); i++) *top = std::max(*top, tops[i] + moves[i].up);
        return moves;
    }

    // Whether a face has each character of the text, and its outline is here: one that none has is drawn as a
    // box, one that is not here not at all.
    bool covers(const std::string& utf8) {
        for (char32_t cp : nanoraster::decodeUtf8(visual(utf8))) {
            const auto f = std::find_if(faces.begin(), faces.end(), [cp](const std::unique_ptr<Face>& face) {
                return FT_Get_Char_Index(face->face, cp) != 0;
            });
            if (f == faces.end()) return false;
            if ((*f)->part && FT_Load_Char((*f)->face, cp, FT_LOAD_NO_SCALE) != 0) return false;
        }
        return true;
    }

    // The font's size in a line of pxHeight.
    static int emPx(int pxHeight) { return std::max(1, pxHeight * 13 / 16); }

    // The CJK file (18 MB, which would be locked memory): what every letter needs, and the language's letters and
    // the symbols out of the pack. Every text of the menu is in there (nano/fontpack). false: read the file.
    bool addPart(const Font& font, const std::string& pack) {
        using nanofont::PartKind;
        const auto reader = std::make_shared<nanofont::FileReader>();
        nanofont::OpenRequest q;
        q.path = font.path;
        q.face = font.index;
        q.pack = pack + "/" + nanofont::kPackName;
        q.index = nanofont::readIndex(*reader, pack);
        const int n = q.index ? q.index->fontNamed(font.path) : -1;
        const PartKind kind = font.index == nanocjk::kKorean ? PartKind::Korean
                              : font.index == nanocjk::kSimplified ? PartKind::Simplified
                              : font.index == nanocjk::kTraditional ? PartKind::Traditional : PartKind::Japanese;
        if (n < 0 || q.index->partOf(n, kind) < 0) return false;
        nanofont::OpenFailure failure;
        auto f = std::make_unique<Face>();
        f->part = nanofont::openFont(reader, q, &failure, nullptr);
        if (!f->part || f->part->whole() || f->part->ownIndex()) return false;   // not the font of the pack
        for (const PartKind k : {kind, PartKind::Symbols}) {
            const int part = q.index->partOf(n, k);
            bool damaged = false;
            auto block = part < 0 ? nullptr : nanofont::readPart(*reader, q.pack, q.index->parts()[(size_t)part], &damaged);
            if (!block && k == kind) return false;
            f->part->store().add(std::move(block), nanofont::FontStore::Kind::Part, part, 0);
        }
        f->face = f->part->face();
        faces.push_back(std::move(f));
        return true;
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
        if (!nanocjk::openFace(font.index, [&](int face) {
                return FT_New_Memory_Face(lib, f->data.data(), (FT_Long)f->data.size(), face, &f->face) == 0;
            }))
            return;
        faces.push_back(std::move(f));
    }

    void unload() {
        for (auto& f : faces)
            if (!f->part) FT_Done_Face(f->face);
        faces.clear();
        if (lib) FT_Done_FreeType(lib);
        lib = nullptr;
    }

    // Also a text with no Arabic or Hebrew in it: a direction mark has no glyph.
    static std::string visual(const std::string& s) { return nanoBidiVisual(s); }

    FT_Face faceFor(char32_t cp) {
        for (auto& f : faces)
            if (FT_Get_Char_Index(f->face, cp) != 0) return f->face;
        return faces.front()->face;
    }

    void setSize(FT_Face face, int pxHeight) {
        for (auto& f : faces) {
            if (f->face != face) continue;
            if (f->size != pxHeight &&
                FT_Set_Pixel_Sizes(face, 0, emPx(pxHeight)) == 0)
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

bool Text::load(const std::string& lang, const FontDirs& dirs) {
    const std::string folder = nanofont::kPackFolder;
    return mFt = mImpl->load(fontsFor(lang, dirs), dirs.xmb.substr(0, dirs.xmb.rfind('/')) + folder.substr(folder.rfind('/')));
}

bool Text::loadFonts(const std::vector<Font>& fonts) {
    mFt = mImpl->load(fonts, "");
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

bool Text::covers(const std::string& utf8) {
    return mFt ? mImpl->covers(utf8) : mBitmap.covers(utf8);
}

std::string loadLocale(Text& text, const std::string& persistSysLocale, const FontDirs& dirs) {
    const std::string lang = nanolocale::i18nCodeForLocale(persistSysLocale);
    i18nLoad(lang.c_str());
    text.load(lang, dirs);
    return lang;
}

}  // namespace nanorescuetext
}  // namespace android
