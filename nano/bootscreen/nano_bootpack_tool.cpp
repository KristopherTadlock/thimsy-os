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
// nano-bootpack: draws the boot screen's pack (NanoBootPack.h) for one screen size, on the machine
// that builds the image, with the functions Android draws its boot screen with (NanoBootArt) and the
// translations Nano ships. Every status line of NanoBootStatus.h goes in, in English and in each
// language that translates it. It fails rather than leave a hole: on a character no font has, on a
// line that does not fit the screen, on a language file it cannot read.
//
//   nano-bootpack --svg LOGO.svg --font TEXT.ttf [--title-font TITLE.ttf] [--fallback FONT]...
//                 --i18n DIR --size WxH [--start] [--preview KEY LANG OUT.ppm] OUT.pack
//
// --start: the start system's pack instead (kStartTexts, broken into rows, and the characters of a
// file's name); its preview shows a step at 42 %, or a file's name under a text that asks for one.
// --title-font: the title is drawn at weight 600, which --font gives only when it is a variable font.
// --preview: the picture with that line, as a PPM, to look at.
//
// Its own program beside nano-bootlogo, which Android builds and this leaves as it is. Built by
// bootscreen/pack.mk.

#include <dirent.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "NanoBidi.h"
#include "NanoBootArt.h"
#include "NanoCjkFace.h"
#include "splash/NanoBootPack.h"
#include "splash/StartScreen.h"
#include "NanoBootStatus.h"
#include "NanoI18n.h"

namespace {

int fail(const std::string& why) {
    fprintf(stderr, "nano-bootpack: %s\n", why.c_str());
    return 1;
}

std::string hex(uint32_t cp) {
    char b[16];
    snprintf(b, sizeof(b), "U+%04X", (unsigned)cp);
    return b;
}

// Every character of the text has a glyph in one of the fonts (a missing one would be drawn as a box).
class Coverage {
 public:
    explicit Coverage(const nanoboot::Art& art) {
        if (FT_Init_FreeType(&lib_) != 0) return;
        std::vector<std::string> paths = {art.fontPath};
        paths.insert(paths.end(), art.fallbackFonts.begin(), art.fallbackFonts.end());
        for (size_t i = 0; i < paths.size(); i++) {
            const std::string& p = paths[i];
            FT_Face f = nullptr;
            // The face renderStatus draws from.
            if (!android::nanocjk::openFace(i ? android::nanocjk::faceIn(p, art.cjkFace) : 0,
                                            [&](int face) { return FT_New_Face(lib_, p.c_str(), face, &f) == 0; })) {
                bad_ = p;
                return;
            }
            faces_.push_back(f);
        }
    }
    ~Coverage() {
        for (FT_Face f : faces_) FT_Done_Face(f);
        if (lib_) FT_Done_FreeType(lib_);
    }
    const std::string& unreadable() const { return bad_; }
    // "" when all are there, else the first that is not.
    std::string missing(const std::string& utf8) const {
        for (size_t i = 0; i < utf8.size();) {
            uint32_t cp = (unsigned char)utf8[i];
            const int n = cp < 0x80 ? 1 : cp < 0xE0 ? 2 : cp < 0xF0 ? 3 : 4;
            if (n > 1) cp &= (0x7Fu >> n);
            for (int k = 1; k < n && i + k < utf8.size(); k++) cp = (cp << 6) | ((unsigned char)utf8[i + k] & 0x3F);
            i += n;
            if (std::none_of(faces_.begin(), faces_.end(), [cp](FT_Face f) { return FT_Get_Char_Index(f, cp) != 0; }))
                return hex(cp);
        }
        return "";
    }

 private:
    FT_Library lib_ = nullptr;
    std::vector<FT_Face> faces_;
    std::string bad_;
};

bool writeFile(const std::string& path, const void* data, size_t n) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

size_t charLength(unsigned char c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

// Chinese and Japanese are broken between any two characters, but a row never begins with one of these.
bool startsNoRow(const std::string& c) {
    for (const char* s : {"、", "。", "，", "．", "！", "？", "：", "；", "）", "」", "』", "ー", "・", "ゃ", "ゅ", "ょ", "っ", "ャ", "ュ", "ョ", "ッ", "%", ".", ","})
        if (c == s) return true;
    return false;
}

// The text in rows that `fits` takes, as few as go; empty when it does not go into `most`.
template <typename Fits>
std::vector<std::string> inRows(const std::string& text, bool anywhere, int most, const Fits& fits) {
    std::vector<std::string> parts;   // what is never broken, with the space before it
    for (size_t i = 0; i < text.size();) {
        const size_t n = charLength((unsigned char)text[i]);
        const std::string c = text.substr(i, n);
        i += n;
        const bool wide = anywhere && n > 1, afterWide = anywhere && !parts.empty() && (unsigned char)parts.back()[0] >= 0x80;
        if (parts.empty() || c == " " || ((wide || afterWide) && !startsNoRow(c))) parts.push_back(c);
        else parts.back() += c;
    }
    std::vector<std::string> rows(1);
    for (const std::string& p : parts) {
        if (rows.back().empty() || fits(rows.back() + p)) rows.back() += p;
        else rows.push_back(p[0] == ' ' ? p.substr(1) : p);
        if (!fits(rows.back()) || (int)rows.size() > most) return {};
    }
    return rows;
}

}  // namespace

int main(int argc, char** argv) {
    nanoboot::Art art;
    std::string titleFont, i18nDir, out, previewKey, previewLang, preview;
    int w = 0, h = 0;
    bool start = false;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--svg") art.svgPath = next();
        else if (a == "--font") art.fontPath = next();
        else if (a == "--title-font") titleFont = next();
        else if (a == "--fallback") art.fallbackFonts.push_back(next());
        else if (a == "--i18n") i18nDir = next();
        else if (a == "--size") {
            if (sscanf(next().c_str(), "%dx%d", &w, &h) != 2) return fail("--size takes WIDTHxHEIGHT");
        } else if (a == "--start") {
            start = true;
        } else if (a == "--preview") {
            previewKey = next();
            previewLang = next();
            preview = next();
        } else if (a.compare(0, 2, "--") == 0 || !out.empty()) return fail("unknown argument " + a);
        else out = a;
    }
    if (art.svgPath.empty() || art.fontPath.empty() || i18nDir.empty() || out.empty() || w <= 0 || h <= 0 ||
        w > 65535 || h > 65535)
        return fail("needs --svg, --font, --i18n, --size WxH and the file to write");

    const std::string unreadable = Coverage(art).unreadable();
    if (!unreadable.empty()) return fail("cannot read the font " + unreadable);

    nanoboot::Art titled = art;
    if (!titleFont.empty()) titled.fontPath = titleFont;
    std::vector<uint8_t> rgba;
    if (!nanoboot::renderBase(titled, w, h, &rgba)) return fail("cannot draw " + art.svgPath + " with " + titled.fontPath);
    nanoboot::BootPackWriter pack(w, h, art.background);
    pack.base(rgba);

    // English, then the shipped languages by name.
    std::vector<std::string> langs;
    if (DIR* d = opendir(i18nDir.c_str())) {
        while (const struct dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0) langs.push_back(n.substr(0, n.size() - 5));
        }
        closedir(d);
    }
    if (langs.empty()) return fail("no translations in " + i18nDir);
    std::sort(langs.begin(), langs.end());
    langs.insert(langs.begin(), "en");

    int lines = 0;
    for (const std::string& lang : langs) {
        std::string json;
        if (lang != "en" && !android::i18nReadFile((i18nDir + "/" + lang + ".json").c_str(), &json))
            return fail("cannot read " + i18nDir + "/" + lang + ".json");
        android::i18nLoadFromText(lang.c_str(), json);
        art.cjkFace = android::nanocjk::menuFaceFor(lang);
        const Coverage fonts(art);
        const auto draw = [&](const std::string& text, int down, nanoboot::Box* box, std::vector<uint8_t>* coverage) {
            const nanoboot::Line line = nanoboot::renderStatus(art, w, h, android::nanoBidiVisual(text));
            *box = nanoboot::Box{line.x, line.y + down, line.w, line.h};
            coverage->resize((size_t)line.w * line.h);
            for (size_t p = 0; p < coverage->size(); p++) (*coverage)[p] = line.rgba[p * 4 + 3];
            return !box->empty();
        };
        const int rowHeight = nanoboot::startRowHeight(w, h);
        nanoboot::Box box;
        std::vector<uint8_t> coverage;
        for (const char* c = nanoboot::kStartChars; start && lang == "en" && *c; c++) {
            const std::string key = std::string("c") + *c;
            if (!draw(std::string(1, *c), nanoboot::kStartCharsRow * rowHeight, &box, &coverage) ||
                !pack.strip(key, lang, box, coverage))
                return fail("cannot draw the character " + key.substr(1));
        }
        for (const nanoboot::StartText& t : nanoboot::kStartTexts) {
            if (!start) break;
            const std::string where = std::string(t.key) + " in " + lang, text = android::trDyn(t.english);
            if (lang != "en" && text == t.english) return fail(lang + " does not translate \"" + t.english + "\"");
            const std::string gone = fonts.missing(android::nanoBidiVisual(text));
            if (!gone.empty()) return fail(where + ": no font has " + gone);
            const std::vector<std::string> rows =
                inRows(text, lang == "ja" || lang.compare(0, 2, "zh") == 0, t.rows, [&](const std::string& part) {
                    return nanoboot::renderStatus(art, w, h, android::nanoBidiVisual(part)).w <= w - w / 16;
                });
            if (rows.empty()) return fail(where + ": it does not go into " + std::to_string(t.rows) + " rows");
            // The rows as one picture.
            std::vector<std::pair<nanoboot::Box, std::vector<uint8_t>>> drawn;
            int x0 = w, y0 = h, x1 = 0, y1 = 0;
            for (size_t r = 0; r < rows.size(); r++) {
                if (!draw(rows[r], (t.row + (int)r) * rowHeight, &box, &coverage)) return fail(where + ": nothing was drawn");
                x0 = std::min(x0, box.x);
                y0 = std::min(y0, box.y);
                x1 = std::max(x1, box.x + box.w);
                y1 = std::max(y1, box.y + box.h);
                drawn.emplace_back(box, coverage);
            }
            std::vector<uint8_t> all((size_t)(x1 - x0) * (y1 - y0));
            for (const auto& d : drawn)
                for (int y = 0; y < d.first.h; y++)
                    for (int x = 0; x < d.first.w; x++) {
                        uint8_t& to = all[(size_t)(d.first.y - y0 + y) * (x1 - x0) + (d.first.x - x0 + x)];
                        to = std::max(to, d.second[(size_t)y * d.first.w + x]);
                    }
            if (!pack.strip(t.key, lang, nanoboot::Box{x0, y0, x1 - x0, y1 - y0}, all))
                return fail(where + ": it does not fit " + std::to_string(w) + "x" + std::to_string(h));
            lines++;
        }
        for (const nanoboot::StatusText& t : nanoboot::kStatusTexts) {
            if (start || (lang != "en" && !t.translated)) continue;
            const std::string text = android::trDyn(t.english);
            if (lang != "en" && text == t.english) return fail(lang + " does not translate \"" + t.english + "\"");
            const std::string shown = android::nanoBidiVisual(text);
            const std::string where = std::string(t.key) + " in " + lang;
            const std::string gone = fonts.missing(shown);
            if (!gone.empty()) return fail(where + ": no font has " + gone);
            const nanoboot::Line line = nanoboot::renderStatus(art, w, h, shown);
            if (line.rgba.empty()) return fail(where + ": nothing was drawn");
            std::vector<uint8_t> coverage((size_t)line.w * line.h);
            for (size_t p = 0; p < coverage.size(); p++) coverage[p] = line.rgba[p * 4 + 3];
            if (!pack.strip(t.key, lang, nanoboot::Box{line.x, line.y, line.w, line.h}, coverage))
                return fail(where + ": " + std::to_string(line.w) + "x" + std::to_string(line.h) + " at " +
                            std::to_string(line.x) + "," + std::to_string(line.y) + " does not fit " +
                            std::to_string(w) + "x" + std::to_string(h));
            lines++;
        }
    }

    const std::vector<uint8_t> bytes = pack.bytes();
    nanoboot::BootPack check;
    if (!check.parse(bytes)) return fail("the pack made does not read back");
    if (!writeFile(out, bytes.data(), bytes.size())) return fail("cannot write " + out);
    printf("nano-bootpack: %s: %dx%d, %d lines in %zu languages, %zu bytes\n", out.c_str(), w, h, lines, langs.size(),
           bytes.size());

    if (!preview.empty()) {
        std::vector<uint8_t> px((size_t)w * h * 4);
        nanoboot::Surface s;
        s.pixels = px.data();
        s.w = w;
        s.h = h;
        s.pitch = (size_t)w * 4;
        if (start) {
            nanoboot::StartView view;
            view.text = previewKey;
            if (previewKey == "file") view.file = "thimsy-linux-0.2.0-full-anbernic-rg-arc-d.update.tar";
            for (const char* step : {"check", "install", "verify", "back"})
                if (previewKey == step) view.percent = 42;
            nanoboot::paintStart(check, s, 0, previewLang, view);
        } else {
            check.paint(s, 0, previewKey, previewLang);
        }
        const std::string head = "P6 " + std::to_string(w) + " " + std::to_string(h) + " 255\n";
        std::vector<uint8_t> ppm(head.begin(), head.end());
        for (size_t p = 0; p < px.size(); p += 4) ppm.insert(ppm.end(), {px[p + 2], px[p + 1], px[p]});
        if (!writeFile(preview, ppm.data(), ppm.size())) return fail("cannot write " + preview);
    }
    return 0;
}
