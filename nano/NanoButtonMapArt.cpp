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

#include "NanoButtonMapArt.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>

#include "NanoBidi.h"
#include "NanoCjkFace.h"
#include "NanoFontSet.h"
#include "NanoJson.h"
#include "NanoTextWrap.h"   // where Chinese, Japanese and Thai text may break
#include "NanoThaiMarks.h"  // where a Thai tone mark goes over a vowel

extern "C" {
#include "nanosvg.h"
#include "nanosvgrast.h"
}

namespace android {
namespace bmart {

using bmap::MapResult;
using bmap::PadModel;

// ---- palettes (NanoBiosUi's per-theme modal colours) ----

Palette paletteXmb() { return Palette(); }

Palette paletteDsi() {
    Palette p;
    p.dim = {0, 0, 0, 110};
    p.panel = {246, 246, 246, 250};
    p.accent = {52, 130, 214, 255};
    p.text = {40, 40, 40, 255};
    p.textDim = {120, 120, 120, 255};
    p.ink = {0x2E, 0x2E, 0x2E, 255};
    p.body = {0xED, 0xED, 0xED, 255};
    p.chip = {52, 130, 214, 255};
    p.chipText = {255, 255, 255, 255};
    p.chipDim = {214, 228, 244, 255};
    p.line = {90, 120, 160, 255};
    p.radius = 60;
    p.accentBar = false;
    return p;
}

Palette paletteMinima() {
    Palette p;
    p.dim = {0, 0, 0, 140};
    p.panel = {34, 34, 38, 245};
    p.accent = {255, 196, 0, 255};
    p.text = {240, 240, 240, 255};
    p.textDim = {160, 160, 160, 255};
    p.chip = {255, 196, 0, 255};
    p.chipText = {20, 20, 20, 255};
    p.chipDim = {90, 70, 10, 255};
    p.line = {200, 180, 120, 255};
    p.radius = 45;
    p.accentBar = false;
    return p;
}

std::string chipLabel(const std::string& label, size_t chars) {
    size_t i = 0, n = 0;
    while (i < label.size() && n < chars) {
        const unsigned char c = (unsigned char)label[i];
        i += c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
        n++;
    }
    if (i >= label.size()) return label;
    std::string out = label.substr(0, i);
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out + "\xE2\x80\xA6";
}

// ---- scenes ----

Scene sceneFor(const MapResult& r, const PadModel& pad) {
    Scene s;
    char buf[256];
    s.title = r.consoleName;
    s.subtitle = r.emulatorName;
    // The pad's own name for itself, of any length.
    if (!r.padName.empty()) s.subtitle += (s.subtitle.empty() ? "" : " \xC2\xB7 ") + chipLabel(r.padName, 60);
    s.drawing = r.drawing;
    switch (r.source) {
        case bmap::Source::kConfig:
            if (r.ctx.kind != bmap::Context::kBrowser) {
                std::string emu = r.emulatorName.substr(0, r.emulatorName.find(' '));
                snprintf(buf, sizeof(buf), "From your %s settings", emu.c_str());
                s.badge = buf;
            }
            break;
        case bmap::Source::kDefaults: s.badge = "Default mapping"; break;
        case bmap::Source::kNotMapped:
            snprintf(buf, sizeof(buf), "Not mapped in %s", r.emulatorName.c_str());
            s.badge = buf;
            if (!r.notMappedWhere.empty()) {
                snprintf(buf, sizeof(buf), "Map it in %s", r.notMappedWhere.c_str());
                s.hint = buf;
            }
            break;
        case bmap::Source::kUnknown: break;
    }
    if (!r.notes.empty() && r.source != bmap::Source::kNotMapped)
        s.badge += (s.badge.empty() ? "" : " \xC2\xB7 ") + r.notes[0];
    if (r.source != bmap::Source::kNotMapped) s.notes = r.headerNotes;
    // A known game whose labels can't be changed now (the card with the library is out): why, in the
    // header, as there is no Edit key in the footer to ask (wiibmap53 review).
    if (!r.gameKey.empty() && !r.labelsEditable && !r.labelsWhyNot.empty()) s.notes.push_back(r.labelsWhyNot);
    if (r.ctx.kind == bmap::Context::kBrowser) s.consoleHeader = "Action";
    if (r.browserGreyed) {
        s.greyed = true;
        s.hint = r.browserHint;
    }
    // Not mapped too: the drawing's controls, each dimmed with "—" (build() gives them unbound).
    for (const auto& row : r.rows) {
        SceneRow sr;
        sr.anchor = row.consoleId;
        sr.console = row.consoleName;
        sr.keys = bmap::rowKeys(row, pad);
        sr.dim = row.dim || (row.unbound() && row.keys.empty());
        sr.label = row.label();
        sr.labelUser = !row.labelUser.empty();
        sr.labelDefault = row.labelDefault;
        sr.control = row.control;
        sr.aliases = row.aliases;
        sr.labelTranslatable = row.labelTranslatable;
        s.rows.push_back(sr);
    }
    for (const auto& h : r.hotkeys) s.hotkeys.push_back({h.keys, h.action});
    const bmap::NavConfig nc = bmap::navNamesFor(pad);
    if (nc.back != bmap::Phys::kCount) s.footer.push_back(pad.labelOf(nc.back) + " Close");
    if (nc.toggle != bmap::Phys::kCount && !s.drawing.empty()) s.footer.push_back(pad.labelOf(nc.toggle) + " Table");
    if (nc.edit != bmap::Phys::kCount && r.labelsEditable) s.footer.push_back(pad.labelOf(nc.edit) + " Edit labels");
    s.pageHint = pad.labelOf(bmap::Phys::L1) + "/" + pad.labelOf(bmap::Phys::R1) + " Page";
    return s;
}

void translateScene(Scene* s, const bmap::Translator& tr) {
    auto t = [&](std::string& x) { x = bmap::translate(x, tr); };
    for (std::string* x : {&s->title, &s->badge, &s->hint, &s->controlsTitle, &s->hotkeysTitle,
                           &s->consoleHeader, &s->padHeader, &s->labelHeader, &s->defaultFormat, &s->defaultNone,
                           &s->confirmText, &s->noText, &s->yesText})
        t(*x);
    // In edit mode the subtitle is the game's title, never looked up (a game called "Reset" stays so).
    if (!s->editing) t(s->subtitle);
    // A row's label (wiibmap53) is looked up only when it is an arcade game's own name (below).
    for (auto& n : s->notes) t(n);
    for (auto& r : s->rows) {
        r.dir = bmap::directionWord(r.console, tr);   // from the English name, so before it is translated
        t(r.console);
        t(r.keys);
        // Thimsy's arcade names, as the console column translated them before wiibmap53; the user's own
        // labels and the Wii actions (games.json, owner question Q6) are never looked up.
        if (r.labelTranslatable) {
            if (!r.labelUser) t(r.label);
            t(r.labelDefault);
        }
    }
    for (auto& h : s->hotkeys) { t(h.keys); t(h.action); }
    auto hint = [&](std::string& x) {
        const size_t sp = x.find(' ');
        if (sp == std::string::npos) { t(x); return; }
        x = bmap::translate(x.substr(0, sp), tr) + " " + bmap::translate(x.substr(sp + 1), tr);
    };
    for (auto& f : s->footer) hint(f);
    hint(s->pageHint);
}

namespace {

Rgba jsonColor(const njson::Value* v, Rgba def) {
    if (!v || !v->isString() || v->str.size() < 7 || v->str[0] != '#') return def;
    const unsigned long n = strtoul(v->str.c_str() + 1, nullptr, 16);
    Rgba c;
    if (v->str.size() >= 9) { c.r = n >> 24; c.g = (n >> 16) & 255; c.b = (n >> 8) & 255; c.a = n & 255; }
    else { c.r = (n >> 16) & 255; c.g = (n >> 8) & 255; c.b = n & 255; c.a = 255; }
    return c;
}

}  // namespace

bool sceneFromJson(const std::string& json, Scene* out) {
    njson::Value v;
    if (json.size() > (1u << 20) || !njson::parse(json, &v) || !v.isObject()) return false;
    Scene s;
    const std::string pal = v.getString("palette", "xmb");
    s.pal = pal == "dsi" ? paletteDsi() : pal == "minima" ? paletteMinima() : paletteXmb();
    s.title = v.getString("title");
    s.subtitle = v.getString("subtitle");
    s.badge = v.getString("badge");
    s.hint = v.getString("hint");
    if (const njson::Value* n = v.find("notes"); n && n->isArray())
        for (const auto& x : n->arr) if (x.isString() && !x.str.empty()) s.notes.push_back(x.str);
    s.drawing = v.getString("drawing");
    s.table = v.getBool("table");
    s.greyed = v.getBool("greyed");
    s.rtl = v.getBool("rtl");
    s.controlsTitle = v.getString("controlsTitle", s.controlsTitle);
    s.hotkeysTitle = v.getString("hotkeysTitle", s.hotkeysTitle);
    s.consoleHeader = v.getString("consoleHeader", s.consoleHeader);
    s.padHeader = v.getString("padHeader", s.padHeader);
    if (const njson::Value* fs = v.find("fontScale")) s.fontScale = (float)fs->asNumber(1.0);
    if (const njson::Value* rows = v.find("rows"); rows && rows->isArray())
        for (const auto& r : rows->arr) {
            if (!r.isObject()) continue;
            SceneRow sr;
            sr.anchor = r.getString("anchor");
            sr.console = r.getString("console");
            sr.keys = r.getString("keys");
            sr.dim = r.getBool("dim");
            sr.label = r.getString("label");
            sr.labelUser = r.getBool("labelUser");
            sr.labelDefault = r.getString("labelDefault");
            sr.control = r.getString("control");
            sr.labelTranslatable = r.getBool("labelTranslatable");
            s.rows.push_back(sr);
        }
    if (const njson::Value* hk = v.find("hotkeys"); hk && hk->isArray())
        for (const auto& h : hk->arr)
            if (h.isObject()) s.hotkeys.push_back({h.getString("keys"), h.getString("action")});
    if (const njson::Value* f = v.find("footer"); f && f->isArray())
        for (const auto& x : f->arr) if (x.isString()) s.footer.push_back(x.str);
    s.pageHint = v.getString("pageHint", s.pageHint);
    s.labelHeader = v.getString("labelHeader", s.labelHeader);
    s.editing = v.getBool("editing");
    s.selRow = v.getInt("selRow", -1);
    s.confirm = v.getBool("confirm");
    s.confirmYes = v.getBool("confirmYes");
    if (const njson::Value* c = v.find("colors"); c && c->isObject()) {
        s.pal.panel = jsonColor(c->find("panel"), s.pal.panel);
        s.pal.accent = jsonColor(c->find("accent"), s.pal.accent);
    }
    *out = std::move(s);
    return true;
}

// ---- text ----

namespace {

// The fonts in their order. One of Nano's own set (Assets::fonts) is lent by it, and lacks what has not been read
// yet; any other is opened when a letter needs it, as Nano's memory is locked and an open file is in it whole.
struct Font {
    struct One {
        std::string path;
        int number = 0;        // the face in a collection
        const std::vector<uint8_t>* held = nullptr;   // the file, where the caller has it (Assets::held)
        int inSet = -1;        // lent: its number in the set
        FT_Face face = nullptr;
        bool tried = false;
        int px = 0;            // the size the face was last given here
    };
    FT_Library lib = nullptr;
    std::vector<One> fonts;
    One* base = nullptr;   // the first that opens: its lines, and the mark for what no font has
    nanofont::FontSet* set;
    int64_t nowMs;
    int px = 16;

    explicit Font(const Assets& as) : set(as.fonts.get()), nowMs(as.nowMs) {
        if (FT_Init_FreeType(&lib) != 0) { lib = nullptr; return; }
        const auto add = [&](const std::string& path, int number, int inSet) {
            One o{path, number};
            o.inSet = inSet;
            for (const auto& [name, bytes] : as.held)
                if (name == path) o.held = bytes.get();
            fonts.push_back(std::move(o));
        };
        add(as.fontPath, 0, -1);
        for (const auto& m : as.fallbackFonts) add(m, nanocjk::faceIn(m, as.cjkFace), set ? set->find(m) : -1);
        for (One& o : fonts)
            if (o.inSet < 0 && open(&o)) { base = &o; break; }   // a theme's font that does not read leaves the others
    }
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;
    ~Font() {
        for (One& o : fonts)
            if (o.inSet < 0 && o.face) FT_Done_Face(o.face);
        if (lib) FT_Done_FreeType(lib);
    }
    bool ok() const { return base != nullptr; }
    void size(int to) { px = to; }

    // Its face at the size wanted. nullptr: it does not open, or not yet. Outlines only: a font of bitmaps has the
    // sizes it has, in formats shapeLine does not draw.
    FT_Face open(One* o) {
        if (o->inSet >= 0) {
            o->face = set->face(o->inSet);
            if (o->face) set->use(o->inSet, nowMs);
        } else if (!o->tried) {
            o->tried = true;
            if (!nanocjk::openFace(o->number, [&](int i) {
                    return (o->held ? FT_New_Memory_Face(lib, o->held->data(), (FT_Long)o->held->size(), i, &o->face)
                                    : FT_New_Face(lib, o->path.c_str(), i, &o->face)) == 0;
                }))
                o->face = nullptr;
            else if (!FT_IS_SCALABLE(o->face)) {
                FT_Done_Face(o->face);
                o->face = nullptr;
            }
        }
        if (o->face && o->px != px) {
            FT_Set_Char_Size(o->face, 0, (FT_F26Dot6)px * 64, 72, 72);
            o->px = px;
        }
        return o->face;
    }
    // The first font with the letter, open or lent and not here yet (face nullptr); the first one's mark if none has it.
    One* fontFor(uint32_t cp, FT_UInt* glyph) {
        *glyph = 0;
        for (One& o : fonts) {
            if (o.inSet >= 0 && set->has(o.inSet, cp) == nanofont::FontSet::Has::No) continue;
            const FT_Face f = open(&o);
            if (f ? (*glyph = FT_Get_Char_Index(f, cp)) != 0 : o.inSet >= 0) return &o;
        }
        open(base);
        return base;
    }
    int ascent(int to) {
        size(to);
        return (int)((open(base)->size->metrics.ascender + 63) >> 6);
    }
    int descent(int to) {
        size(to);
        return (int)((-open(base)->size->metrics.descender + 63) >> 6);
    }
};

uint32_t nextCp(const std::string& t, size_t* i) {
    uint32_t cp = (unsigned char)t[*i];
    const int n = cp < 0x80 ? 1 : cp < 0xE0 ? 2 : cp < 0xF0 ? 3 : 4;
    if (n > 1) cp &= (0x7F >> n);
    for (int k = 1; k < n && *i + k < t.size(); k++) cp = (cp << 6) | ((unsigned char)t[*i + k] & 0x3F);
    *i = std::min(*i + n, t.size());   // a sequence the text's end cuts
    return cp;
}

struct Glyph { int x, y, w, h; std::vector<uint8_t> a; bool moved = false; };   // moved: a Thai mark
struct Shaped { std::vector<Glyph> g; int advance = 0; };

constexpr uint64_t kAwaited = 1ull << 63;   // FontSet's keys for this panel's letters, apart from the menu's own

// One line, visual order, pen from 0 at the baseline. measureOnly skips the bitmaps.
Shaped shapeLine(Font& f, const std::string& logical, int px, bool measureOnly) {
    Shaped out;
    if (!f.ok() || logical.empty()) return out;
    const std::string text = nanoBidiVisual(logical);
    f.size(px);
    long pen = 0;
    FT_UInt prev = 0;
    FT_Face prevFace = nullptr;
    nanothai::Marks thai;
    bool waits = false;
    for (size_t i = 0; i < text.size();) {
        const uint32_t cp = nextCp(text, &i);
        FT_UInt gi = 0;
        const Font::One* const one = f.fontFor(cp, &gi);
        const FT_Face face = one->face;
        // A letter Nano's fonts have not read yet: asked for, and its place kept. The text is drawn once it is
        // whole, or has waited long enough (NanoFontSet.h); Nano then lays the panel out again.
        const uint64_t key = kAwaited | cp;
        const auto missing = [&] {
            if (one->inSet < 0 || !f.set->wait(one->inSet, key, cp, f.nowMs)) return;
            waits = waits || f.set->held(key, f.nowMs);
            const int w = f.set->width(one->inSet, cp, px * 64);
            pen += (w >= 0 ? w : cp >= 0x1100 ? px : px / 2) * 64;
        };
        if (!face) { missing(); prev = 0; continue; }
        if (prev && gi && face == prevFace && FT_HAS_KERNING(face)) {
            FT_Vector k;
            if (FT_Get_Kerning(face, prev, gi, FT_KERNING_UNFITTED, &k) == 0) pen += k.x;
        }
        prev = gi;
        prevFace = face;
        FT_Vector shift = {pen & 63, 0};
        FT_Set_Transform(face, nullptr, &shift);
        const bool loaded = FT_Load_Glyph(face, gi, FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING) == 0;
        const bool drawn = loaded && !measureOnly && FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) == 0;
        FT_Set_Transform(face, nullptr, nullptr);
        if (!loaded) { missing(); continue; }
        if (one->inSet >= 0) f.set->drawn(key);
        const FT_GlyphSlot s = face->glyph;
        if (drawn && s->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY && s->bitmap.pitch >= (int)s->bitmap.width) {
            Glyph g;
            g.w = (int)s->bitmap.width;
            g.h = (int)s->bitmap.rows;
            const nanothai::Move move =
                thai.next(cp, {s->bitmap_left, s->bitmap_top, g.w, g.h, (int)(s->advance.x >> 6)}, px);
            if (thai.before() > 0 && !out.g.empty()) {   // the tone mark before sara am, over its ring
                out.g.back().y -= thai.before();
                out.g.back().moved = true;
            }
            g.x = (int)(pen >> 6) + s->bitmap_left + move.dx;
            g.y = -s->bitmap_top - move.up;
            g.moved = move.up > 0 || move.dx < 0;
            g.a.resize((size_t)g.w * g.h);
            for (int r = 0; r < g.h; r++) memcpy(&g.a[(size_t)r * g.w], s->bitmap.buffer + r * s->bitmap.pitch, g.w);
            out.g.push_back(std::move(g));
        }
        pen += s->advance.x;
    }
    if (waits) out.g.clear();
    out.advance = (int)((pen + 63) >> 6);
    return out;
}

int measure(Font& f, const std::string& t, int px) { return shapeLine(f, t, px, true).advance; }

// The end of the character at i with what stays with it: its marks, a Thai vowel.
size_t clusterEnd(const std::string& s, size_t i) {
    uint32_t prev = nextCp(s, &i);
    while (i < s.size()) {
        size_t next = i;
        const uint32_t cp = nextCp(s, &next);
        if (textwrap::clusterBreak(prev, cp)) break;
        prev = cp;
        i = next;
    }
    return i;
}

// The next place after i where a line may break inside a word without spaces (Chinese, Japanese), or its end.
size_t breakEnd(const std::string& s, size_t i) {
    uint32_t prev = nextCp(s, &i);
    while (i < s.size()) {
        size_t next = i;
        const uint32_t cp = nextCp(s, &next);
        if (textwrap::cjkBreak(prev, cp)) break;
        prev = cp;
        i = next;
    }
    return i;
}

// Greedy word wrap, by textwrap's rules for a script without spaces; a word wider than the line is split
// between characters. Not textwrap::wrap itself: it makes one space of the footer's five. Splitting measures
// every start of the word, so a text past any the panel is given (a page of it) is cut, not measured for
// minutes.
std::vector<std::string> wrap(Font& f, const std::string& whole, int px, int maxW) {
    const std::string text = whole.size() > 1024 ? chipLabel(whole, 512) : whole;
    std::vector<std::string> lines;
    if (measure(f, text, px) <= maxW || maxW <= 0) { lines.push_back(text); return lines; }
    std::string cur;
    size_t i = 0;
    while (i < text.size()) {
        size_t sp = text.find(' ', i);
        if (sp == std::string::npos) sp = text.size();
        const std::string word = text.substr(i, sp - i);
        i = sp + 1;
        size_t a = 0;
        do {   // each part of the word a line may break after: all of it, but for Chinese and Japanese
            const size_t e = word.empty() ? 0 : breakEnd(word, a);
            std::string part = word.substr(a, e - a);
            const std::string trial = cur.empty() ? part : cur + (a == 0 ? " " : "") + part;
            a = e;
            if (measure(f, trial, px) <= maxW) { cur = trial; continue; }
            if (!cur.empty()) { lines.push_back(cur); cur.clear(); }
            while (measure(f, part, px) > maxW && part.size() > 1) {   // split a long word
                size_t cut = 0, j = 0;
                while (j < part.size()) {
                    const size_t k = clusterEnd(part, j);
                    if (measure(f, part.substr(0, k), px) > maxW) break;
                    cut = j = k;
                }
                if (cut == 0) cut = clusterEnd(part, 0);
                lines.push_back(part.substr(0, cut));
                part = part.substr(cut);
            }
            cur = part;
        } while (a < word.size());
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

}  // namespace

int bodyPxFor(int w, int h, float fontScale) {
    const int unit = std::min(w, h);
    return std::clamp((int)lroundf(unit / 30.0f * fontScale), 14, 40);
}

bmap::NavModel Layout::nav() const {
    bmap::NavModel m;
    for (const auto& it : items) { m.itemY.push_back(it.y); m.itemH.push_back(it.h); }
    m.sections = sections;
    m.viewH = body.h;
    m.panel = {(float)panel.x, (float)panel.y, (float)panel.w, (float)panel.h};
    m.body = {(float)body.x, (float)body.y, (float)body.w, (float)body.h};
    const int unit = std::min(w, h);
    m.slop = std::max(10.0f, unit / 60.0f);
    m.swipeMin = unit * 0.08f;
    return m;
}

// ---- layout ----

namespace {

struct Metrics {
    int body, title, small, pad, rowH;
};

int lineH(Font& f, int px) { return f.ascent(px) + f.descent(px); }

TextBox textBox(Font& f, const std::string& t, int px, Role role, int x, int y, int w, int align = 0, bool dim = false) {
    TextBox b;
    b.text = t;
    b.px = px;
    b.role = role;
    b.textW = measure(f, t, px);
    b.r = {x, y, std::max(w, b.textW), lineH(f, px)};
    b.baseline = f.ascent(px);
    b.align = align;
    b.dim = dim;
    return b;
}

// Several lines of one text, stacked; returns the height used.
int addWrapped(Font& f, std::vector<TextBox>* out, const std::string& t, int px, Role role, int x, int y, int w,
               int align, bool dim, bool* wrapped) {
    const std::vector<std::string> lines = wrap(f, t, px, w);
    if (lines.size() > 1 && wrapped) *wrapped = true;
    int yy = y;
    for (const auto& l : lines) {
        TextBox b = textBox(f, l, px, role, x, yy, w, align, dim);
        if (b.textW > w) b.r.w = b.textW;   // one glyph wider than the line: never clipped
        out->push_back(b);
        yy += b.r.h;
    }
    return yy - y;
}

struct Cell { std::string left, right; bool dimLeft = false, dimRight = false; Role leftRole, rightRole; };

// A two-column grid of cells as items; k column pairs, each under the header when there is one.
void addGrid(Font& f, const Metrics& m, std::vector<Item>* items, const std::vector<Cell>& cells, int x0, int bodyW,
             int viewH, int section, bool rtl, bool* wrapped, int* y, const Cell* header = nullptr) {
    if (cells.empty()) return;
    const int px = m.body;
    int leftW = 0, rightW = 0;
    for (const auto& c : cells) {
        leftW = std::max(leftW, measure(f, c.left, px));
        rightW = std::max(rightW, measure(f, c.right, px));
    }
    if (*y > 0 && *y < viewH) viewH -= *y;   // what is above it on the first page (the section title)
    if (header) {
        leftW = std::max(leftW, measure(f, header->left, m.small));
        rightW = std::max(rightW, measure(f, header->right, m.small));
        viewH -= m.rowH;
    }
    const int gap = m.pad, colGap = m.pad * 2;
    const int pairW = leftW + gap + rightW;
    const int n = (int)cells.size();
    const int kmax = std::max(1, (bodyW + colGap) / std::max(1, pairW + colGap));
    const int kneed = std::max(1, (n * m.rowH + viewH - 1) / std::max(1, viewH));
    const int k = std::max(1, std::min(kmax, kneed));
    const int colW = (bodyW - (k - 1) * colGap) / k;
    int lw = leftW, rw = rightW;
    if (lw + gap + rw > colW) {   // wrap both, in proportion, the left at least a third
        lw = std::max(colW / 3, (colW - gap) * leftW / std::max(1, leftW + rightW));
        rw = colW - gap - lw;
    } else {
        rw = colW - gap - lw;
    }
    const int R = (n + k - 1) / k;
    const bool columnMajor = R * m.rowH <= viewH;
    const int lh = lineH(f, px);
    if (header) {
        Item it;
        it.section = section;
        it.y = *y;
        it.h = m.rowH;
        const int ty = it.y + (m.rowH - lineH(f, m.small)) / 2;
        for (int c = 0; c < k && c < n; c++) {
            const int cx = rtl ? x0 + bodyW - (c + 1) * colW - c * colGap : x0 + c * (colW + colGap);
            const int lx = rtl ? cx + rw + gap : cx;
            const int rx = rtl ? cx : cx + lw + gap;
            addWrapped(f, &it.texts, header->left, m.small, Role::kHeader, lx, ty, lw, rtl ? 2 : 0, true, wrapped);
            addWrapped(f, &it.texts, header->right, m.small, Role::kHeader, rx, ty, rw, rtl ? 2 : 0, true, wrapped);
        }
        *y += it.h;
        items->push_back(std::move(it));
    }
    for (int r = 0; r < R; r++) {
        Item it;
        it.section = section;
        it.y = *y;
        int maxH = m.rowH;
        for (int c = 0; c < k; c++) {
            const int idx = columnMajor ? c * R + r : r * k + c;
            if (idx >= n) continue;
            const Cell& cell = cells[idx];
            const int cx = rtl ? x0 + bodyW - (c + 1) * colW - c * colGap : x0 + c * (colW + colGap);
            const int lx = rtl ? cx + rw + gap : cx;
            const int rx = rtl ? cx : cx + lw + gap;
            const int pad = (m.rowH - lh) / 2;
            int h1 = addWrapped(f, &it.texts, cell.left, px, cell.leftRole, lx, it.y + pad, lw, rtl ? 2 : 0, cell.dimLeft, wrapped);
            int h2 = addWrapped(f, &it.texts, cell.right, px, cell.rightRole, rx, it.y + pad, rw, rtl ? 2 : 0, cell.dimRight, wrapped);
            maxH = std::max(maxH, std::max(h1, h2) + 2 * pad);
        }
        it.h = maxH;
        *y += it.h;
        items->push_back(std::move(it));
    }
}

// The table with the "In game" column (wiibmap53): one row a line, console | your controller | in
// game at 34 / 30 / 36 % of the width, each wrapping; in portrait the label goes under the console name.
// The edit mode's selected row is marked, with "Default: ..." under its label when the user's differs.
// rowItem gets each row's item; rows: the scene rows shown, in order.
void addTable3(Font& f, const Metrics& m, std::vector<Item>* items, const Scene& sc, const std::vector<int>& rows,
               int x0, int bodyW, int section, bool portrait, bool* wrapped, int* y, bool header,
               std::vector<int>* rowItem) {
    if (rows.empty()) return;
    const int px = m.body, gap = m.pad;
    const bool rtl = sc.rtl;
    int w0, w1, w2;
    if (portrait) {
        w0 = (bodyW - gap) * 55 / 100;
        w1 = bodyW - gap - w0;
        w2 = w0;
    } else {
        w0 = (bodyW - 2 * gap) * 34 / 100;
        w1 = (bodyW - 2 * gap) * 30 / 100;
        w2 = bodyW - 2 * gap - w0 - w1;
    }
    // Column x by its place (0 console, 1 keys, 2 label), mirrored right to left.
    auto colX = [&](int c) {
        int x = c == 0 ? 0 : c == 1 ? w0 + gap : portrait ? 0 : w0 + gap + w1 + gap;
        int w = c == 0 ? w0 : c == 1 ? w1 : w2;
        return rtl ? x0 + bodyW - x - w : x0 + x;
    };
    const int align = rtl ? 2 : 0;
    const int lh = lineH(f, px);
    if (header) {
        Item it;
        it.section = section;
        it.y = *y;
        it.h = m.rowH;
        const int ty = it.y + (m.rowH - lineH(f, m.small)) / 2;
        addWrapped(f, &it.texts, sc.consoleHeader, m.small, Role::kHeader, colX(0), ty, w0, align, true, wrapped);
        addWrapped(f, &it.texts, sc.padHeader, m.small, Role::kHeader, colX(1), ty, w1, align, true, wrapped);
        if (!portrait) addWrapped(f, &it.texts, sc.labelHeader, m.small, Role::kHeader, colX(2), ty, w2, align, true, wrapped);
        *y += it.h;
        items->push_back(std::move(it));
    }
    for (int i : rows) {
        const SceneRow& r = sc.rows[i];
        Item it;
        it.section = section;
        it.y = *y;
        const bool sel = sc.editing && i == sc.selRow;
        it.selected = sel;
        const int pad = (m.rowH - lh) / 2;
        int h0 = addWrapped(f, &it.texts, r.console, px, Role::kBody, colX(0), it.y + pad, w0, align, sc.greyed, wrapped);
        const int h1 = addWrapped(f, &it.texts, r.keys, px, Role::kKeys, colX(1), it.y + pad, w1, align, r.dim || sc.greyed,
                                  wrapped);
        // The label: the user's in the accent colour, Thimsy's as text, none a dim dash.
        const std::string shown = r.label.empty() ? std::string("\xE2\x80\x94") : r.label;
        const int ly = portrait ? it.y + pad + h0 : it.y + pad;
        int h2 = addWrapped(f, &it.texts, shown, px, r.labelUser ? Role::kLabelUser : Role::kBody, colX(2), ly, w2, align,
                            r.label.empty(), wrapped);
        if (sel && r.labelUser && r.labelDefault != r.label) {
            // Built whole (a translated format and a long arcade default can pass any fixed buffer,
            // which would cut a character's bytes), and the format's "%s" replaced, never printf'd.
            std::string line;
            if (r.labelDefault.empty()) {
                line = sc.defaultNone;
            } else {
                line = sc.defaultFormat;
                const size_t at = line.find("%s");
                if (at != std::string::npos) line.replace(at, 2, r.labelDefault);
                else line = r.labelDefault;
            }
            h2 += addWrapped(f, &it.texts, line, m.small, Role::kHint, colX(2), ly + h2, w2, align, true, nullptr);
        }
        if (portrait) { h0 += h2; h2 = 0; }
        it.h = std::max(m.rowH, std::max(h0, std::max(h1, h2)) + 2 * pad);
        *y += it.h;
        if (rowItem) (*rowItem)[i] = (int)items->size();
        items->push_back(std::move(it));
    }
}

struct Lab {
    int row;
    const bmap::Anchor* a;
    std::string text;
    int cw, ch;
    char side;
    int prio;          // lower moves to the strip first
    float x = 0, y = 0;   // chip top-left, drawing-local px
};

int prioOf(const bmap::Anchor* a) {
    const std::string& id = a->id;
    if (id == "btn-start" || id == "btn-select" || id == "btn-home" || id == "btn-mode" || id == "btn-back" ||
        id == "btn-plus" || id == "btn-minus" || id == "btn-capture")
        return 0;
    if (id == "btn-l3" || id == "btn-r3") return 1;
    // Shoulders and triggers before the face buttons, sticks and D-pad (review 2026-12-16: on a tie the
    // first in the list left, so the Switch's B went before its shoulders).
    if (a->kind == "shoulder" || a->kind == "trigger") return 2;
    return 3;
}

// Chips pushed apart along one axis, keeping their mean (the art's own label layout).
void spread(std::vector<Lab*>& g, bool vertical, int gap) {
    if (g.size() < 2) return;
    std::sort(g.begin(), g.end(), [&](const Lab* a, const Lab* b) { return vertical ? a->y < b->y : a->x < b->x; });
    float before = 0, after = 0;
    for (Lab* l : g) before += vertical ? l->y : l->x;
    for (size_t i = 1; i < g.size(); i++) {
        if (vertical) {
            const float min = g[i - 1]->y + g[i - 1]->ch + gap;
            if (g[i]->y < min) g[i]->y = min;
        } else {
            const float min = g[i - 1]->x + g[i - 1]->cw + gap;
            if (g[i]->x < min) g[i]->x = min;
        }
    }
    for (Lab* l : g) after += vertical ? l->y : l->x;
    const float shift = (before - after) / g.size();
    for (Lab* l : g) (vertical ? l->y : l->x) += shift;
}

struct Placed { float minX, minY, maxX, maxY; };

// Where a chip's leader leaves it: the middle of the side that faces its control.
void attachOf(const Lab& l, float* x, float* y) {
    switch (l.side) {
        case 'w': *x = l.x + l.cw; *y = l.y + l.ch / 2.0f; break;
        case 'e': *x = l.x; *y = l.y + l.ch / 2.0f; break;
        case 'n': *x = l.x + l.cw / 2.0f; *y = l.y + l.ch; break;
        default: *x = l.x + l.cw / 2.0f; *y = l.y; break;
    }
}

// A chip's leader as drawn: from the chip to its control's edge.
void leaderOf(const Lab& l, const bmap::Drawing& dr, float s, float* sx, float* sy, float* ex, float* ey) {
    attachOf(l, sx, sy);
    const float ax = (l.a->x - dr.vb[0]) * s, ay = (l.a->y - dr.vb[1]) * s;
    const float dx = *sx - ax, dy = *sy - ay, d = sqrtf(dx * dx + dy * dy);
    const float rr = std::min(l.a->r * s, d);
    *ex = d > 0 ? ax + dx / d * rr : ax;
    *ey = d > 0 ? ay + dy / d * rr : ay;
}

// Whether segments p0p1 and q0q1 cross; touching at an end does not count.
bool segsCross(float p0x, float p0y, float p1x, float p1y, float q0x, float q0y, float q1x, float q1y) {
    auto orient = [](float ax, float ay, float bx, float by, float cx, float cy) {
        const float v = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        return fabsf(v) < 1e-4f ? 0 : v > 0 ? 1 : -1;
    };
    if (std::max(p0x, p1x) < std::min(q0x, q1x) || std::max(q0x, q1x) < std::min(p0x, p1x)) return false;
    if (std::max(p0y, p1y) < std::min(q0y, q1y) || std::max(q0y, q1y) < std::min(p0y, p1y)) return false;
    return orient(p0x, p0y, p1x, p1y, q0x, q0y) * orient(p0x, p0y, p1x, p1y, q1x, q1y) < 0 &&
           orient(q0x, q0y, q1x, q1y, p0x, p0y) * orient(q0x, q0y, q1x, q1y, p1x, p1y) < 0;
}

// The chips of one side trade places while two of their leaders cross (the owner's 3DS map, 2026-12-16:
// the face buttons' lines crossed). A swap shortens the two leaders together, so it ends; the cap is
// a guard. Once at layout, never per frame.
void uncross(std::vector<Lab*>& g, bool vertical, const bmap::Drawing& dr, float s, int gap) {
    const size_t n = g.size();
    for (size_t pass = 0; pass <= n * n; pass++) {
        bool swapped = false;
        for (size_t i = 0; i < n; i++)
            for (size_t j = i + 1; j < n; j++) {
                Lab* a = g[i];
                Lab* b = g[j];
                const float ax = (a->a->x - dr.vb[0]) * s, ay = (a->a->y - dr.vb[1]) * s;
                const float bx = (b->a->x - dr.vb[0]) * s, by = (b->a->y - dr.vb[1]) * s;
                if (ax == bx && ay == by) continue;   // two chips of one control (a stick's directions)
                float sax, say, sbx, sby;
                attachOf(*a, &sax, &say);
                attachOf(*b, &sbx, &sby);
                if (!segsCross(sax, say, ax, ay, sbx, sby, bx, by)) continue;
                if (vertical) {
                    std::swap(a->y, b->y);
                } else {
                    const float ma = a->x + a->cw / 2.0f, mb = b->x + b->cw / 2.0f;
                    a->x = mb - a->cw / 2.0f;
                    b->x = ma - b->cw / 2.0f;
                }
                swapped = true;
            }
        if (!swapped) return;
        spread(g, vertical, gap);
    }
}

// Two arrows of one D-pad or stick (dpad-up, dpad-left): one control, its chips' lines may cross it.
bool sameControl(const bmap::Anchor& a, const bmap::Anchor& b) {
    if (a.kind != "dpad-dir" || b.kind != "dpad-dir") return false;
    return a.id.substr(0, a.id.find('-')) == b.id.substr(0, b.id.find('-'));
}

// How many other controls a chip's leader runs over (its line touches their circle, a pixel of line
// width included: the line cuts through them and reads as pointing at them; review 2026-12-16, half
// the radius let a face button's line cut its neighbour). A control that overlaps the chip's own is
// part of it (a D-pad's arrows) and a touch screen is a surface. A number keypad's middle keys are
// reached only over a neighbour: the checks allow one key under a key's line, but it still counts here
// so the layout keeps to the fewest. middle: only the leaders through a control's middle half.
// own: the leader's control; dx, dy: the drawing's corner; keys gets how many of them are keys under a key's
// line.
int oversOn(const bmap::Anchor& own, const Leader& line, const bmap::Drawing& dr, float s, float dx, float dy,
            bool middle, int* keys = nullptr) {
    const float ax = dx + (own.x - dr.vb[0]) * s, ay = dy + (own.y - dr.vb[1]) * s;
    const float vx = line.x0 - line.x1, vy = line.y0 - line.y1, vv = vx * vx + vy * vy;
    int n = 0;
    for (const auto& b : dr.anchors) {
        if (&b == &own || b.kind == "touch" || sameControl(own, b)) continue;
        const float bx = dx + (b.x - dr.vb[0]) * s, by = dy + (b.y - dr.vb[1]) * s, br = b.r * s;
        if (hypotf(bx - ax, by - ay) < br + own.r * s) continue;
        const float t = vv > 0 ? std::clamp(((bx - line.x1) * vx + (by - line.y1) * vy) / vv, 0.0f, 1.0f) : 0.0f;
        if (hypotf(line.x1 + t * vx - bx, line.y1 + t * vy - by) >= (middle ? br * 0.5f : br + kLeaderOverPx)) continue;
        n++;
        if (keys && own.kind == "key" && b.kind == "key") ++*keys;
    }
    return n;
}

// The same for a chip where the layout has it, the drawing's corner at 0, 0.
int oversOf(const Lab& l, const bmap::Drawing& dr, float s, bool middle = false) {
    Leader line;
    leaderOf(l, dr, s, &line.x0, &line.y0, &line.x1, &line.y1);
    return oversOn(*l.a, line, dr, s, 0, 0, middle);
}

// How many pairs of these leaders cross (as drawn; two chips of one control never count).
int crossingsOf(const std::vector<Lab*>& g, const bmap::Drawing& dr, float s) {
    int n = 0;
    for (size_t i = 0; i < g.size(); i++)
        for (size_t j = i + 1; j < g.size(); j++) {
            const Lab* a = g[i];
            const Lab* b = g[j];
            if (a->a->x == b->a->x && a->a->y == b->a->y) continue;
            float sax, say, eax, eay, sbx, sby, ebx, eby;
            leaderOf(*a, dr, s, &sax, &say, &eax, &eay);
            leaderOf(*b, dr, s, &sbx, &sby, &ebx, &eby);
            n += segsCross(sax, say, eax, eay, sbx, sby, ebx, eby);
        }
    return n;
}

// How many other leaders a chip's leader crosses.
int crossingsWith(Lab* l, const std::vector<Lab*>& all, const bmap::Drawing& dr, float s) {
    int n = 0;
    for (Lab* o : all)
        if (o != l) n += crossingsOf({l, o}, dr, s);
    return n;
}

// Leaders kept off each other and off the other controls (the owner's 3DS map: a face button's line
// ran across its neighbour): two neighbouring chips of a column trade places when that helps, then
// each chip slides within the room its neighbours leave it (at most two chip heights) to where its
// leader crosses the fewest leaders of any side, then runs over the fewest controls. A row (chips above
// or below) keeps its order unless a leader still goes through a control's middle (the Classic
// Controller's + through L on the Cube, with labels): two neighbours then trade places where that leaves
// fewer such leaders and fewer over any part of a control. Once at layout, never per frame.
void unobstruct(std::vector<Lab*>& g, const std::vector<Lab*>& all, bool vertical, const bmap::Drawing& dr, float s,
                int gap) {
    const size_t n = g.size();
    if (n == 0) return;
    auto pos = [&](Lab* l) -> float& { return vertical ? l->y : l->x; };
    auto size = [&](const Lab* l) { return (float)(vertical ? l->ch : l->cw); };
    // Crossings first, then controls run over (the other chips' leaders do not change).
    auto cost = [&](Lab* l) { return crossingsWith(l, all, dr, s) * 1000 + oversOf(*l, dr, s); };
    std::sort(g.begin(), g.end(), [&](Lab* a, Lab* b) { return pos(a) < pos(b); });
    if (vertical)
        for (size_t i = 0; i + 1 < n; i++) {
            Lab* a = g[i];
            Lab* b = g[i + 1];
            const int before = cost(a) + cost(b);
            std::swap(a->y, b->y);
            if (cost(a) + cost(b) < before) std::swap(g[i], g[i + 1]);
            else std::swap(a->y, b->y);
        }
    const float extent = (vertical ? dr.vb[3] : dr.vb[2]) * s;
    auto slide = [&] {
        for (size_t i = 0; i < n; i++) {
            Lab* l = g[i];
            const float cur = pos(l);
            int best = cost(l);
            if (best == 0) continue;   // nothing of its own to mend
            const float reach = 2 * size(l);
            float lo = i > 0 ? pos(g[i - 1]) + size(g[i - 1]) + gap : std::min(cur, 0.0f);
            float hi = i + 1 < n ? pos(g[i + 1]) - gap - size(l) : std::max(cur, extent - size(l));
            lo = std::max(lo, cur - reach);
            hi = std::min(hi, cur + reach);
            float bestPos = cur;
            const int steps = 16;
            for (int k = 0; k <= steps && lo <= hi; k++) {
                const float p = lo + (hi - lo) * k / steps;
                pos(l) = p;
                const int c = cost(l);
                if (c < best || (c == best && fabsf(p - cur) < fabsf(bestPos - cur))) {
                    best = c;
                    bestPos = p;
                }
            }
            pos(l) = bestPos;
        }
    };
    slide();
    if (vertical) return;
    auto throughMiddle = [&] {
        int c = 0;
        for (const Lab* l : g) c += oversOf(*l, dr, s, true);
        return c;
    };
    auto total = [&] {
        int c = 0;
        for (Lab* l : g) c += cost(l);
        return c;
    };
    int through = throughMiddle(), sum = total();
    for (size_t i = 0; i + 1 < n && through > 0; i++) {
        const std::vector<Lab*> order = g;
        std::vector<float> at;
        for (const Lab* l : g) at.push_back(l->x);
        Lab* a = g[i];
        Lab* b = g[i + 1];
        const float left = a->x;
        a->x = b->x + b->cw - a->cw;   // the two keep the room they had, and the gap between them
        b->x = left;
        std::swap(g[i], g[i + 1]);
        slide();
        const int nowThrough = throughMiddle(), nowSum = total();
        if (nowThrough < through && nowSum < sum) {
            through = nowThrough;
            sum = nowSum;
            continue;
        }
        g = order;
        for (size_t k = 0; k < n; k++) g[k]->x = at[k];
    }
}

// A column's places given to its chips in their controls' order from the top (the art's label points
// break a tie): the chips read down the side as the controls do. The chips are all one height.
void inControlOrder(std::vector<Lab*>& g) {
    std::vector<float> ys;
    for (const Lab* l : g) ys.push_back(l->y);
    std::sort(ys.begin(), ys.end());
    std::stable_sort(g.begin(), g.end(), [](const Lab* a, const Lab* b) {
        return a->a->y != b->a->y ? a->a->y < b->a->y : a->a->ly < b->a->ly;
    });
    for (size_t i = 0; i < g.size(); i++) g[i]->y = ys[i];
}

// A side's chips kept beside the drawing: a column within its height (a row within its width) when it
// fits, else centred on it; never past its bottom when there is room (the owner's 3DS map, 2026-12-16:
// the last chips hung below the drawing).
void clampToDrawing(std::vector<Lab*>& g, bool vertical, float lo, float hi) {
    if (g.empty()) return;
    float a = 1e9f, b = -1e9f;
    for (const Lab* l : g) {
        a = std::min(a, vertical ? l->y : l->x);
        b = std::max(b, vertical ? l->y + l->ch : l->x + l->cw);
    }
    float shift = 0;
    if (b - a > hi - lo) shift = (lo + hi) / 2 - (a + b) / 2;
    else if (a < lo) shift = lo - a;
    else if (b > hi) shift = hi - b;
    for (Lab* l : g) (vertical ? l->y : l->x) += shift;
}

// Chips around the drawing at scale s; drawing-local px (the viewBox's origin at 0,0). polish: the
// leaders kept off each other and the controls (unobstruct; only at the scale chosen, as the chips
// it slides stay within their room).
Placed place(std::vector<Lab>& labs, const bmap::Drawing& dr, float s, int gap, bool polish = false) {
    for (Lab& l : labs) {
        const float lx = (l.a->lx - dr.vb[0]) * s, ly = (l.a->ly - dr.vb[1]) * s;
        switch (l.side) {
            case 'w': l.x = lx - l.cw; l.y = ly - l.ch / 2.0f; break;
            case 'e': l.x = lx; l.y = ly - l.ch / 2.0f; break;
            case 'n': l.x = lx - l.cw / 2.0f; l.y = ly - l.ch; break;
            default: l.x = lx - l.cw / 2.0f; l.y = ly; break;
        }
    }
    for (char side : {'w', 'e', 'n', 's'}) {
        std::vector<Lab*> g;
        for (Lab& l : labs) if (l.side == side) g.push_back(&l);
        const bool vertical = side == 'w' || side == 'e';
        spread(g, vertical, gap);
        clampToDrawing(g, vertical, 0, (vertical ? dr.vb[3] : dr.vb[2]) * s);
        if (vertical) inControlOrder(g);
        uncross(g, vertical, dr, s, gap);
    }
    std::vector<Lab*> all;
    for (Lab& l : labs) all.push_back(&l);
    for (char side : {'w', 'e', 'n', 's'}) {
        if (!polish) break;
        std::vector<Lab*> g;
        for (Lab& l : labs) if (l.side == side) g.push_back(&l);
        unobstruct(g, all, side == 'w' || side == 'e', dr, s, gap);
    }
    Placed p{0, 0, dr.vb[2] * s, dr.vb[3] * s};
    for (const Lab& l : labs) {
        p.minX = std::min(p.minX, l.x); p.minY = std::min(p.minY, l.y);
        p.maxX = std::max(p.maxX, l.x + l.cw); p.maxY = std::max(p.maxY, l.y + l.ch);
    }
    return p;
}

bool segHitsRect(float x0, float y0, float x1, float y1, const Rect& r) {
    // Liang-Barsky against the whole rect: the chips are placed in whole pixels after this check, so
    // a pixel's margin keeps a line that grazes a chip here out of it when drawn.
    const float rx0 = r.x, ry0 = r.y, rx1 = r.r(), ry1 = r.b();
    if (rx1 <= rx0 || ry1 <= ry0) return false;
    float t0 = 0, t1 = 1;
    const float dx = x1 - x0, dy = y1 - y0;
    const float p[4] = {-dx, dx, -dy, dy}, q[4] = {x0 - rx0, rx1 - x0, y0 - ry0, ry1 - y0};
    for (int i = 0; i < 4; i++) {
        if (p[i] == 0) { if (q[i] < 0) return false; continue; }
        const float t = q[i] / p[i];
        if (p[i] < 0) t0 = std::max(t0, t); else t1 = std::min(t1, t);
        if (t0 > t1) return false;
    }
    return true;
}

// The direction on a chip: translateScene's, else (a scene in English) the name's last word.
std::string dirWord(const SceneRow& r) {
    if (!r.dir.empty()) return r.dir;
    const std::string& console = r.console;
    const size_t sp = console.find_last_of(' ');
    return sp == std::string::npos ? console : console.substr(sp + 1);
}

// The chips around the drawing at the largest scale at which they and the drawing fit in availW x
// availH; a chip that still collides, or whose leader crosses another leader or chip, goes to the strip
// (least important first). Once at layout, never per frame.
struct Fitted {
    std::vector<Lab> labs;
    std::vector<int> strip;
    float s = 0;
    Placed p{};
};
Fitted fitChips(std::vector<Lab> labs, const bmap::Drawing& dr, int availW, int availH, int gap) {
    Fitted out;
    float s = 0;
    Placed p{};
    for (;;) {   // each round takes one chip off, or is the last
        float lo = 0.01f, hi = std::min(availW / dr.vb[2], availH / dr.vb[3]);
        // To a quarter pixel of the drawing's longer side (more steps move nothing on screen).
        const float extent = std::max(dr.vb[2], dr.vb[3]);
        for (int k = 0; k < 24 && (hi - lo) * extent > 0.25f; k++) {
            const float mid = (lo + hi) / 2;
            const Placed q = place(labs, dr, mid, gap);
            if (q.maxX - q.minX <= availW && q.maxY - q.minY <= availH) lo = mid; else hi = mid;
        }
        s = lo;
        p = place(labs, dr, s, gap, true);
        int worst = -1;
        auto consider = [&](int i) {
            if (worst < 0 || labs[i].prio < labs[worst].prio) worst = i;
        };
        auto rectOf = [&](const Lab& l) {
            return Rect{(int)floorf(l.x), (int)floorf(l.y), l.cw, l.ch};
        };
        for (size_t i = 0; i < labs.size(); i++)
            for (size_t j = i + 1; j < labs.size(); j++)
                if (rectOf(labs[i]).intersects(rectOf(labs[j]))) consider(labs[i].prio <= labs[j].prio ? (int)i : (int)j);
        if (worst < 0) {
            for (size_t i = 0; i < labs.size() && worst < 0; i++) {
                const Lab& l = labs[i];
                const float ax = (l.a->x - dr.vb[0]) * s, ay = (l.a->y - dr.vb[1]) * s;
                float sx, sy;
                attachOf(l, &sx, &sy);
                for (size_t j = 0; j < labs.size(); j++)
                    if (j != i && segHitsRect(sx, sy, ax, ay, rectOf(labs[j]))) { consider(labs[i].prio <= labs[j].prio ? (int)i : (int)j); break; }
            }
        }
        // Two leaders that still cross (chips of two sides the layout could not part): one leaves.
        for (size_t i = 0; i < labs.size() && worst < 0; i++)
            for (size_t j = i + 1; j < labs.size() && worst < 0; j++)
                if (crossingsOf({&labs[i], &labs[j]}, dr, s)) consider(labs[i].prio <= labs[j].prio ? (int)i : (int)j);
        // A drawing squeezed below a fifth of its room: the chips leave first.
        if (worst < 0 && !labs.empty() && s < 0.2f * std::min(availW / dr.vb[2], availH / dr.vb[3])) {
            for (size_t i = 0; i < labs.size(); i++) consider((int)i);
        }
        if (worst < 0) break;
        out.strip.push_back(labs[worst].row);
        labs.erase(labs.begin() + worst);
    }
    out.labs = std::move(labs);
    out.s = s;
    out.p = p;
    return out;
}

// A chip's leader as drawn: from the chip where it stands to its button's edge, not its centre. ox, oy: the
// drawing's corner before it is rounded.
Leader drawnLine(const Lab& l, const Rect& chip, const bmap::Drawing& dr, float s, float ox, float oy) {
    const float ax = ox + (l.a->x - dr.vb[0]) * s, ay = oy + (l.a->y - dr.vb[1]) * s;
    float sx, sy;
    switch (l.side) {
        case 'w': sx = chip.r(); sy = chip.y + chip.h / 2.0f; break;
        case 'e': sx = chip.x; sy = chip.y + chip.h / 2.0f; break;
        case 'n': sx = chip.x + chip.w / 2.0f; sy = chip.b(); break;
        default: sx = chip.x + chip.w / 2.0f; sy = chip.y; break;
    }
    const float dx = sx - ax, dy = sy - ay, d = sqrtf(dx * dx + dy * dy);
    const float rr = std::min(l.a->r * s, d);
    const float ex = d > 0 ? ax + dx / d * rr : ax, ey = d > 0 ? ay + dy / d * rr : ay;
    return {sx, sy, ex, ey};
}

// The chips and the drawing stand on whole pixels, which moves a line by up to one from where place() weighed
// it: enough to put it on a control it passed (the original Xbox's A on Black, the Wii U's Touch screen on -,
// not mapped). A chip whose line runs over a control now (with labels: through its middle half; a number
// keypad's key line may pass one other key), or which lies on another chip, moves by at most kSettlePx along
// its side, the chips in its way along with it, where that leaves fewer such chips and no more lines that
// cross a line or a chip. ox, oy: the drawing's corner before the rounding; box: where it stands; band: the
// room of the drawing and its chips. Once at layout, never per frame, and nothing where no chip is wrong.
void settle(const std::vector<Lab>& labs, const bmap::Drawing& dr, float s, float ox, float oy, const Rect& box,
            const Rect& band, int gap, bool labelled, std::vector<Rect>* chips) {
    const size_t n = labs.size();
    std::vector<Rect>& c = *chips;
    auto line = [&](size_t i) { return drawnLine(labs[i], c[i], dr, s, ox, oy); };
    auto wrong = [&](size_t i) {
        int keys = 0;
        int k = oversOn(*labs[i].a, line(i), dr, s, (float)box.x, (float)box.y, labelled, &keys);
        if (keys > 0) k--;
        for (size_t j = 0; j < n; j++) k += j != i && c[i].intersects(c[j]);
        return k;
    };
    auto allWrong = [&] {
        int k = 0;
        for (size_t i = 0; i < n; i++) k += wrong(i);
        return k;
    };
    auto clashes = [&] {
        int k = 0;
        for (size_t i = 0; i < n; i++) {
            const Leader a = line(i);
            for (size_t j = 0; j < n; j++) {
                k += j != i && segHitsRect(a.x0, a.y0, a.x1, a.y1, c[j]);
                if (j <= i || (labs[i].a->x == labs[j].a->x && labs[i].a->y == labs[j].a->y)) continue;
                const Leader b = line(j);
                k += segsCross(a.x0, a.y0, a.x1, a.y1, b.x0, b.y0, b.x1, b.y1);
            }
        }
        return k;
    };
    int now = allWrong();
    if (now == 0) return;
    const int clash = clashes();
    for (char side : {'w', 'e', 'n', 's'}) {
        const bool vertical = side == 'w' || side == 'e';
        const int lo = vertical ? band.y : band.x, hi = vertical ? band.b() : band.r();
        auto at = [&](size_t i) -> int& { return vertical ? c[i].y : c[i].x; };
        auto len = [&](size_t i) { return vertical ? c[i].h : c[i].w; };
        std::vector<size_t> g;
        for (size_t i = 0; i < n; i++) if (labs[i].side == side) g.push_back(i);
        std::sort(g.begin(), g.end(), [&](size_t a, size_t b) { return at(a) < at(b); });
        // The side's chip p moved by d, and the ones in its way; false when one would leave the band.
        auto shove = [&](size_t p, int d) {
            at(g[p]) += d;
            size_t q = p;
            if (d > 0) {
                for (; q + 1 < g.size() && at(g[q + 1]) < at(g[q]) + len(g[q]) + gap; q++)
                    at(g[q + 1]) = at(g[q]) + len(g[q]) + gap;
            } else {
                for (; q > 0 && at(g[q - 1]) > at(g[q]) - gap - len(g[q - 1]); q--)
                    at(g[q - 1]) = at(g[q]) - gap - len(g[q - 1]);
            }
            return at(g[q]) >= lo && at(g[q]) + len(g[q]) <= hi;
        };
        for (size_t p = 0; p < g.size(); p++) {
            if (wrong(g[p]) == 0) continue;
            const std::vector<Rect> was = c;
            std::vector<Rect> best = c;
            for (int step = 1; step <= kSettlePx; step++)
                for (int d : {-step, step}) {
                    if (shove(p, d)) {
                        const int k = allWrong();
                        if (k < now && clashes() <= clash) {
                            now = k;
                            best = c;
                        }
                    }
                    c = was;
                }
            c = best;
        }
    }
}

// The chips' text is px (the panel's own size before the hotkeys' wrapping shrank it: readable on the
// 720x720 screen, owner 2026-12-16). In-game labels are shortened only as far as the drawing needs,
// the widest chips first (review 2026-12-16: a fixed share of the width cut every stick label to 4
// letters): the chips' width is capped at falling steps of the widest, each chip keeping the longest
// label (kChipLabelChars down to kChipLabelMinChars) within the cap, until the drawing keeps as many
// chips as with the shortest labels and kChipLabelKeepScale of that size. At most a few fits, once at
// layout, never per frame.
bool buildDrawing(Font& f, const Metrics& m, const Scene& sc, const bmap::Drawing& dr, int x0, int availW, int availH,
                  int y, Item* it, std::vector<int>* strip, int* labelledOut, int px) {
    (void)m;
    const int cpad = std::max(4, (int)lroundf(px * 0.45f)), ch = (int)lroundf(px * 1.35f), gap = 3;
    bool anyLabel = false;
    // Each row's chip text without and with its label at each length (kChipLabelChars down).
    struct Texts { const bmap::Anchor* a; char side; std::vector<std::pair<std::string, int>> byLen; };
    std::vector<std::pair<int, Texts>> rows;
    for (size_t i = 0; i < sc.rows.size(); i++) {
        const SceneRow& r = sc.rows[i];
        if (r.anchor.empty()) continue;
        const size_t colon = r.anchor.find(':');
        const bmap::Anchor* a = dr.find(r.anchor.substr(0, colon));
        if (!a) { strip->push_back((int)i); continue; }
        std::string keys = r.keys;
        const bool dir = colon != std::string::npos || a->kind == "dpad-dir";
        if (dir) keys = dirWord(r) + ": " + r.keys;
        // Not mapped: the control's name with the dash, not a dash alone ("ZL: —").
        else if (r.keys == "\xE2\x80\x94" && !r.console.empty()) keys = r.console + ": " + r.keys;
        Texts t{a, a->side.empty() ? 'e' : a->side[0], {}};
        if (r.label.empty()) {
            t.byLen.push_back({keys, measure(f, keys, px) + 2 * cpad});
        } else {
            anyLabel = true;
            std::string last;
            for (size_t n = kChipLabelChars; n >= kChipLabelMinChars; n--) {
                const std::string text = keys + " \xC2\xB7 " + chipLabel(r.label, n);   // "B · Jump"
                if (text == last) continue;
                last = text;
                t.byLen.push_back({text, measure(f, text, px) + 2 * cpad});
            }
        }
        rows.push_back({(int)i, std::move(t)});
    }
    // The chips with each one's longest text within cap px (its shortest when none is).
    auto labsFor = [&](int cap) {
        std::vector<Lab> labs;
        for (const auto& rt : rows) {
            const Texts& t = rt.second;
            size_t k = 0;
            while (k + 1 < t.byLen.size() && t.byLen[k].second > cap) k++;
            Lab l{rt.first, t.a, t.byLen[k].first, t.byLen[k].second, ch, t.side, prioOf(t.a)};
            labs.push_back(l);
        }
        return labs;
    };
    Fitted fit = fitChips(labsFor(INT32_MAX), dr, availW, availH, gap);
    // Full labels with every chip on the drawing at kChipLabelKeepScale of the most it could have: no
    // shorter label could do better by the rule below, so no more fits.
    const float most = std::min(availW / dr.vb[2], availH / dr.vb[3]);
    if (anyLabel && !(fit.strip.empty() && fit.s >= kChipLabelKeepScale * most)) {
        int widest = 0;
        for (const Lab& l : fit.labs) widest = std::max(widest, l.cw);
        for (int i : fit.strip)
            for (const auto& rt : rows)
                if (rt.first == i) widest = std::max(widest, rt.second.byLen[0].second);
        Fitted shortest = fitChips(labsFor(0), dr, availW, availH, gap);
        auto good = [&](const Fitted& c) {
            return c.strip.size() <= shortest.strip.size() && c.s >= kChipLabelKeepScale * shortest.s;
        };
        if (!good(fit)) {
            bool found = false;
            for (const float step : kChipCapSteps) {
                Fitted c = fitChips(labsFor((int)(widest * step)), dr, availW, availH, gap);
                if (good(c)) { fit = std::move(c); found = true; break; }
            }
            if (!found) fit = std::move(shortest);
        }
    }
    strip->insert(strip->end(), fit.strip.begin(), fit.strip.end());
    std::vector<Lab>& labs = fit.labs;
    const float s = fit.s;
    const Placed p = fit.p;
    const float bw = p.maxX - p.minX, bh = p.maxY - p.minY;
    const float ox = x0 + (availW - bw) / 2.0f - p.minX;
    const float oy = y - p.minY;
    it->drawing = true;
    it->drawScale = s;
    it->drawBox = {(int)lroundf(ox), (int)lroundf(oy), (int)ceilf(dr.vb[2] * s), (int)ceilf(dr.vb[3] * s)};
    it->y = y;
    it->h = (int)ceilf(bh);
    const int lh = lineH(f, px);
    for (const Lab& l : labs) it->chips.push_back({(int)lroundf(ox + l.x), (int)lroundf(oy + l.y), l.cw, l.ch});
    settle(labs, dr, s, ox, oy, it->drawBox, {x0, y, availW, it->h}, gap, anyLabel, &it->chips);
    for (size_t i = 0; i < labs.size(); i++) {
        const Lab& l = labs[i];
        const Rect& chip = it->chips[i];
        TextBox t = textBox(f, l.text, px, Role::kChip, chip.x + cpad, chip.y + (chip.h - lh) / 2, l.cw - 2 * cpad, 1,
                            sc.rows[l.row].dim);
        it->texts.push_back(t);
        it->lines.push_back(drawnLine(l, chip, dr, s, ox, oy));
        it->anchors.push_back(l.a->id);
        if (!sc.rows[l.row].dim) it->lit.push_back(l.a->id);
    }
    *labelledOut = (int)labs.size();
    return true;
}

bool doLayout(Font& f, const Scene& sc, const Assets& as, int w, int h, int px, int chipPx, Layout* out) {
    Layout L;
    L.w = w; L.h = h;
    Metrics m;
    m.body = px;
    m.title = (int)lroundf(px * 1.3f);
    m.small = std::max(13, (int)lroundf(px * 0.85f));
    m.pad = (int)lroundf(px * 0.75f);
    m.rowH = (int)lroundf(px * 1.55f);
    L.bodyPx = m.body; L.titlePx = m.title; L.smallPx = m.small; L.pad = m.pad; L.rowH = m.rowH;
    const int unit = std::min(w, h);
    const float aspect = (float)w / h;
    const bool portrait = aspect < 0.8f;
    int pw, ph, margin = 0;
    if (aspect >= 1.70f) {
        ph = (int)lroundf(h * 0.90f);
        pw = std::min((int)lroundf(w * 0.80f), (int)lroundf(ph * 1.5f));
        L.centred = true;
    } else {
        margin = std::max(4, (int)lroundf(unit * 0.02f));
        pw = w - 2 * margin;
        ph = h - 2 * margin;
    }
    const int iw = pw - 2 * m.pad;
    bool wrapped = false;

    // Header and footer, relative to the panel's top and bottom.
    const int bar = sc.pal.accentBar ? std::max(2, m.pad / 3) : 0;
    std::vector<TextBox> head, foot;
    int hy = bar + m.pad;
    const int pageW = measure(f, "88/88", m.small) + m.pad;
    hy += addWrapped(f, &head, sc.title, m.title, Role::kTitle, m.pad, hy, iw - pageW, sc.rtl ? 2 : 0, false, nullptr);
    if (!sc.subtitle.empty()) hy += addWrapped(f, &head, sc.subtitle, m.small, Role::kSubtitle, m.pad, hy, iw, sc.rtl ? 2 : 0, false, nullptr);
    if (!sc.badge.empty()) hy += addWrapped(f, &head, sc.badge, m.small, Role::kBadge, m.pad, hy, iw, sc.rtl ? 2 : 0, false, nullptr);
    if (!sc.notes.empty()) {
        std::string line;
        for (const auto& n : sc.notes) line += (line.empty() ? "" : " \xC2\xB7 ") + n;
        hy += addWrapped(f, &head, line, m.small, Role::kHint, m.pad, hy, iw, sc.rtl ? 2 : 0, false, nullptr);
    }
    if (!sc.hint.empty()) hy += addWrapped(f, &head, sc.hint, m.small, Role::kHint, m.pad, hy, iw, sc.rtl ? 2 : 0, false, nullptr);
    const int headerH = hy + m.pad / 2;
    std::string footText, footPaged;
    for (const auto& s : sc.footer) footText += (footText.empty() ? "" : "     ") + s;
    footPaged = sc.pageHint.empty() ? footText : footText + (footText.empty() ? "" : "     ") + sc.pageHint;
    int footH = 0;
    if (!footPaged.empty()) {
        std::vector<TextBox> probe;
        footH = addWrapped(f, &probe, footPaged, m.small, Role::kFooter, m.pad, 0, iw, 1, false, nullptr);
    }
    const int footerH = footH + m.pad;

    // The body's width is known; its height is the panel's less the header and footer.
    const int bodyX = m.pad;
    const int viewMax = (portrait ? h - 2 * margin : ph) - headerH - footerH - m.pad / 2;
    int viewH = std::max(m.rowH * 2, viewMax);

    std::vector<Item> items;
    std::vector<int> sections;
    int y = 0;
    const bool titled = !sc.hotkeys.empty();
    auto sectionTitle = [&](const std::string& t, int section) {
        Item it;
        it.section = section;
        it.y = y;
        it.h = m.rowH;
        it.texts.push_back(textBox(f, t, m.body, Role::kSection, bodyX, y + (m.rowH - lineH(f, m.body)) / 2, iw, sc.rtl ? 2 : 0));
        y += it.h;
        items.push_back(std::move(it));
    };

    sections.push_back(0);
    if (titled) sectionTitle(sc.controlsTitle, 0);
    bool labelled = false;
    for (const auto& r : sc.rows) labelled = labelled || !r.label.empty();
    L.rowItem.assign(sc.rows.size(), -1);
    const bmap::Drawing* dr = as.catalog && !sc.drawing.empty() && !sc.table ? as.catalog->drawing(sc.drawing) : nullptr;
    std::vector<int> stripRows;
    if (dr) {
        // Rows with no anchor and the ones the drawing can't hold go to a strip under it.
        for (size_t i = 0; i < sc.rows.size(); i++) if (sc.rows[i].anchor.empty()) stripRows.push_back((int)i);
        const int titleH = titled ? m.rowH : 0;
        int availH = viewH - titleH - m.pad / 2;
        const int stripGuess = (int)stripRows.size() * m.rowH;
        if (stripGuess > 0 && stripGuess <= availH * 35 / 100) availH -= stripGuess;
        // The hotkeys share the first page when the drawing keeps at least 40 % of it.
        if (titled) {
            std::vector<Cell> hk;
            for (const auto& k : sc.hotkeys) hk.push_back({k.keys, k.action, false, false, Role::kKeys, Role::kBody});
            std::vector<Item> probe;
            int py = 0;
            bool w2 = false;
            addGrid(f, m, &probe, hk, bodyX, iw, viewH / 2, 1, sc.rtl, &w2, &py);
            if (availH - m.rowH - py >= viewH * 40 / 100) availH -= m.rowH + py;
        }
        if (portrait) {
            const float lbw = dr->labelBounds[2] - dr->labelBounds[0], lbh = dr->labelBounds[3] - dr->labelBounds[1];
            availH = std::min(availH, (int)(iw * lbh / std::max(1.0f, lbw)) + 4 * m.rowH);
        }
        Item it;
        std::vector<int> extra;
        buildDrawing(f, m, sc, *dr, bodyX, iw, std::max(availH, m.rowH * 3), y, &it, &extra, &L.labelled, chipPx);
        y += it.h + m.pad / 2;
        it.h += m.pad / 2;
        items.push_back(std::move(it));
        L.stripRows = (int)extra.size();
        stripRows.insert(stripRows.end(), extra.begin(), extra.end());
        std::sort(stripRows.begin(), stripRows.end());
        L.rowsPlaced = L.labelled + (int)stripRows.size();
        bool stripLabels = false;
        for (int i : stripRows) stripLabels = stripLabels || !sc.rows[i].label.empty();
        if (stripLabels) {   // the strip's rows with their labels (wiibmap53)
            L.labelColumn = true;
            addTable3(f, m, &items, sc, stripRows, bodyX, iw, 0, portrait, &wrapped, &y, false, &L.rowItem);
        } else {
            std::vector<Cell> cells;
            for (int i : stripRows) {
                const SceneRow& r = sc.rows[i];
                cells.push_back({r.console, r.keys, false, r.dim || sc.greyed, Role::kBody, Role::kKeys});
            }
            addGrid(f, m, &items, cells, bodyX, iw, viewH, 0, sc.rtl, &wrapped, &y);
        }
    } else if (!sc.rows.empty() && (labelled || sc.editing)) {
        // The table with the "In game" column (wiibmap53), one row a line.
        std::vector<int> all;
        for (size_t i = 0; i < sc.rows.size(); i++) all.push_back((int)i);
        L.rowsPlaced = (int)all.size();
        L.labelColumn = true;
        addTable3(f, m, &items, sc, all, bodyX, iw, 0, portrait, &wrapped, &y, true, &L.rowItem);
    } else if (!sc.rows.empty()) {
        std::vector<Cell> cells;
        for (const auto& r : sc.rows)
            cells.push_back({r.console, r.keys, sc.greyed, r.dim || sc.greyed, Role::kBody, Role::kKeys});
        L.rowsPlaced = (int)cells.size();
        const Cell header{sc.consoleHeader, sc.padHeader, true, true, Role::kHeader, Role::kHeader};
        addGrid(f, m, &items, cells, bodyX, iw, viewH, 0, sc.rtl, &wrapped, &y, &header);
    } else {
        Item it;
        it.y = y;
        const int hgt = addWrapped(f, &it.texts, sc.hint.empty() ? sc.badge : sc.hint, m.body, Role::kHint, bodyX, y, iw,
                                   1, false, &wrapped);
        it.h = std::max(m.rowH, hgt);
        y += it.h;
        items.push_back(std::move(it));
    }
    if (titled) {
        sections.push_back((int)items.size());
        sectionTitle(sc.hotkeysTitle, 1);
        std::vector<Cell> cells;
        for (const auto& hk : sc.hotkeys) cells.push_back({hk.keys, hk.action, false, false, Role::kKeys, Role::kBody});
        L.hotkeysPlaced = (int)cells.size();
        addGrid(f, m, &items, cells, bodyX, iw, dr ? viewH / 2 : viewH, 1, sc.rtl, &wrapped, &y);
    }
    const int contentH = y;

    // Portrait: the panel is only as tall as its content, centred.
    if (portrait) {
        const int need = headerH + std::min(contentH, viewMax) + m.pad / 2 + footerH;
        ph = std::min(h - 2 * margin, need);
        viewH = std::max(0, std::min(contentH, viewMax));
    }
    const int px0 = (w - pw) / 2, py0 = (h - ph) / 2;
    L.panel = {px0, py0, pw, ph};
    L.header = {px0, py0, pw, headerH};
    L.footer = {px0, py0 + ph - footerH, pw, footerH};
    L.body = {px0 + bodyX, py0 + headerH, iw, std::max(0, ph - headerH - footerH - m.pad / 2)};
    if (!portrait) viewH = L.body.h;
    L.body.h = viewH;
    L.pageBox = {px0 + pw - m.pad - pageW, py0 + bar + m.pad, pageW, lineH(f, m.small)};
    if (sc.rtl) L.pageBox.x = px0 + m.pad;
    for (auto& t : head) { t.r.x += px0; t.r.y += py0; if (sc.rtl && t.role == Role::kTitle) t.r.x += pageW; L.fixed.push_back(t); }
    const std::string& footShown = contentH > viewH ? footPaged : footText;
    if (!footShown.empty()) addWrapped(f, &foot, footShown, m.small, Role::kFooter, m.pad, 0, iw, 1, false, nullptr);
    for (auto& t : foot) { t.r.x += px0; t.r.y += L.footer.y + m.pad / 2; L.fixed.push_back(t); }
    // Items: x already includes bodyX (panel-relative); make them absolute.
    for (auto& it : items) {
        for (auto& t : it.texts) t.r.x += px0;
        for (auto& c : it.chips) c.x += px0;
        for (auto& l : it.lines) { l.x0 += px0; l.x1 += px0; }
        if (it.drawing) it.drawBox.x += px0;
    }
    // The "Reset all" box (wiibmap53): centred over the body, the question, then No and Yes.
    if (sc.confirm) {
        const int bw = std::min(iw, std::max(measure(f, sc.confirmText, m.body) + 4 * m.pad, iw * 2 / 3));
        std::vector<TextBox> q;
        const int qh = addWrapped(f, &q, sc.confirmText, m.body, Role::kBody, 0, 0, bw - 2 * m.pad, 1, false, nullptr);
        const int bh = m.pad + qh + m.pad + m.rowH + m.pad;
        L.confirmBox = {px0 + (pw - bw) / 2, L.body.y + std::max(0, (L.body.h - bh) / 2), bw, bh};
        for (auto& t : q) {
            t.r.x += L.confirmBox.x + m.pad;
            t.r.y += L.confirmBox.y + m.pad;
            L.confirmTexts.push_back(t);
        }
        const int cw = (bw - 3 * m.pad) / 2, cy = L.confirmBox.y + m.pad + qh + m.pad;
        // No first in reading order (left, or right in a right-to-left language).
        const Rect left{L.confirmBox.x + m.pad, cy, cw, m.rowH}, right{L.confirmBox.x + 2 * m.pad + cw, cy, cw, m.rowH};
        L.noBox = sc.rtl ? right : left;
        L.yesBox = sc.rtl ? left : right;
        for (const auto& b : {std::make_pair(&L.noBox, &sc.noText), std::make_pair(&L.yesBox, &sc.yesText)}) {
            TextBox t = textBox(f, *b.second, m.body, Role::kBody, b.first->x, b.first->y + (m.rowH - lineH(f, m.body)) / 2,
                                b.first->w, 1);
            L.confirmTexts.push_back(t);
        }
    }
    L.items = std::move(items);
    L.sections = sections;
    L.contentH = contentH;
    L.wrapped = wrapped;
    *out = std::move(L);
    return true;
}

}  // namespace

bool layout(const Scene& sc, const Assets& as, int w, int h, Layout* out) {
    if (w <= 0 || h <= 0) return false;
    Font f(as);
    if (!f.ok()) return false;
    const int base = bodyPxFor(w, h, sc.fontScale);
    // Shrink in 8 % steps while some body text needs a second line, never below 14 px. The header
    // and footer may wrap: a long game or file name should not shrink the whole panel.
    for (float scale = 1.0f;; scale *= 0.92f) {
        const int px = std::max(14, (int)lroundf(base * scale));
        if (!doLayout(f, sc, as, w, h, px, std::max(px, base), out)) return false;
        if (!out->wrapped || px == 14) return true;
    }
}

// ---- drawing ----

namespace {

struct Canvas {
    std::vector<uint8_t>* px;
    int w, h;
    Rect clip;
    void blend(int x, int y, Rgba c, float cov) {
        if (x < clip.x || y < clip.y || x >= clip.r() || y >= clip.b() || x < 0 || y < 0 || x >= w || y >= h) return;
        const float a = c.a / 255.0f * std::clamp(cov, 0.0f, 1.0f);
        if (a <= 0) return;
        uint8_t* p = &(*px)[((size_t)y * w + x) * 4];
        const float da = p[3] / 255.0f;
        const float oa = a + da * (1 - a);
        if (oa <= 0) return;
        p[0] = (uint8_t)lroundf((c.r * a + p[0] * da * (1 - a)) / oa);
        p[1] = (uint8_t)lroundf((c.g * a + p[1] * da * (1 - a)) / oa);
        p[2] = (uint8_t)lroundf((c.b * a + p[2] * da * (1 - a)) / oa);
        p[3] = (uint8_t)lroundf(oa * 255);
    }
    void roundRect(const Rect& r, int rad, Rgba c) {
        rad = std::min(rad, std::min(r.w, r.h) / 2);
        for (int y = r.y; y < r.b(); y++)
            for (int x = r.x; x < r.r(); x++) {
                float cov = 1;
                if (rad > 0) {
                    const float cx = x + 0.5f < r.x + rad ? r.x + rad : x + 0.5f > r.r() - rad ? r.r() - rad : x + 0.5f;
                    const float cy = y + 0.5f < r.y + rad ? r.y + rad : y + 0.5f > r.b() - rad ? r.b() - rad : y + 0.5f;
                    const float d = hypotf(x + 0.5f - cx, y + 0.5f - cy);
                    cov = std::clamp(rad - d + 0.5f, 0.0f, 1.0f);
                }
                blend(x, y, c, cov);
            }
    }
    void line(float x0, float y0, float x1, float y1, float width, Rgba c) {
        const int minX = (int)floorf(std::min(x0, x1) - width), maxX = (int)ceilf(std::max(x0, x1) + width);
        const int minY = (int)floorf(std::min(y0, y1) - width), maxY = (int)ceilf(std::max(y0, y1) + width);
        const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
        for (int y = minY; y <= maxY; y++)
            for (int x = minX; x <= maxX; x++) {
                const float px0 = x + 0.5f, py0 = y + 0.5f;
                float t = len2 > 0 ? ((px0 - x0) * dx + (py0 - y0) * dy) / len2 : 0;
                t = std::clamp(t, 0.0f, 1.0f);
                const float d = hypotf(px0 - (x0 + t * dx), py0 - (y0 + t * dy));
                blend(x, y, c, width / 2 + 0.5f - d);
            }
    }
    void dot(float cx, float cy, float r, Rgba c) {
        for (int y = (int)floorf(cy - r - 1); y <= (int)ceilf(cy + r + 1); y++)
            for (int x = (int)floorf(cx - r - 1); x <= (int)ceilf(cx + r + 1); x++)
                blend(x, y, c, r + 0.5f - hypotf(x + 0.5f - cx, y + 0.5f - cy));
    }
    void triangle(float cx, float cy, float s, bool up, Rgba c) {
        for (int y = (int)floorf(cy - s); y <= (int)ceilf(cy + s); y++)
            for (int x = (int)floorf(cx - s); x <= (int)ceilf(cx + s); x++) {
                const float fy = up ? (y + 0.5f - (cy - s / 2)) / s : ((cy + s / 2) - (y + 0.5f)) / s;
                const float half = fy * s;
                if (fy < 0 || fy > 1) continue;
                blend(x, y, c, std::clamp(half - fabsf(x + 0.5f - cx) + 0.5f, 0.0f, 1.0f));
            }
    }
    void text(Font& f, const TextBox& t, int dy, Rgba c) {
        const Shaped s = shapeLine(f, t.text, t.px, false);
        int x = t.r.x;
        if (t.align == 1) x = t.r.x + (t.r.w - s.advance) / 2;
        else if (t.align == 2) x = t.r.r() - s.advance;
        const int base = t.r.y + dy + t.baseline;
        const Rect edge = clip;
        for (const auto& g : s.g) {
            // A line at the body's top or left edge keeps its moved marks, which stand outside the line's box.
            if (g.moved && t.r.y + dy >= edge.y && base + g.y < edge.y) {
                clip.y = base + g.y;
                clip.h = edge.b() - clip.y;
            }
            if (g.moved && t.r.x >= edge.x && x + g.x < edge.x) {
                clip.x = x + g.x;
                clip.w = edge.r() - clip.x;
            }
            for (int r = 0; r < g.h; r++)
                for (int k = 0; k < g.w; k++) {
                    const int a = g.a[(size_t)r * g.w + k];
                    if (a) blend(x + g.x + k, base + g.y + r, c, a / 255.0f);
                }
            clip = edge;
        }
    }
};

uint32_t abgr(Rgba c) { return (uint32_t)c.a << 24 | (uint32_t)c.b << 16 | (uint32_t)c.g << 8 | c.r; }

// The text on a fill: dark on a light one (as Nano's own dialogs do on their accent).
Rgba onFill(Rgba c) {
    return 299 * c.r + 587 * c.g + 114 * c.b > 128 * 1000 ? Rgba{20, 20, 20, 255} : Rgba{255, 255, 255, 255};
}

// a with this share of b in it, opaque.
Rgba mixed(Rgba a, Rgba b, float share) {
    auto m = [share](uint8_t x, uint8_t y) { return (uint8_t)lroundf(x + ((float)y - (float)x) * share); };
    return {m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), 255};
}

Rgba roleColor(const Scene& sc, const TextBox& t) {
    const Palette& p = sc.pal;
    Rgba c = p.text;
    switch (t.role) {
        case Role::kSubtitle: case Role::kHeader: case Role::kFooter: case Role::kPage: c = p.textDim; break;
        case Role::kBadge: case Role::kSection: case Role::kKeys: case Role::kLabelUser: c = p.accent; break;
        case Role::kChip: return t.dim ? p.chipDim : p.chipText;
        default: break;
    }
    if (t.dim || (sc.greyed && (t.role == Role::kBody || t.role == Role::kKeys))) c = p.textDim;
    return c;
}

}  // namespace

bool render(const Scene& sc, const Assets& as, const Layout& L, float scrollPx, std::vector<uint8_t>* rgba, bool moving) {
    Font f(as);
    if (!f.ok() || L.w <= 0 || L.h <= 0) return false;
    rgba->assign((size_t)L.w * L.h * 4, 0);
    for (size_t i = 0; i < rgba->size(); i += 4) {
        (*rgba)[i] = sc.pal.dim.r; (*rgba)[i + 1] = sc.pal.dim.g; (*rgba)[i + 2] = sc.pal.dim.b; (*rgba)[i + 3] = sc.pal.dim.a;
    }
    Canvas cv{rgba, L.w, L.h, {0, 0, L.w, L.h}};
    const int rad = sc.pal.radius * L.bodyPx / 100;
    cv.roundRect(L.panel, rad, sc.pal.panel);
    if (sc.pal.accentBar) cv.roundRect({L.panel.x, L.panel.y, L.panel.w, std::max(2, L.pad / 3)}, 0, sc.pal.accent);
    for (const auto& t : L.fixed) cv.text(f, t, 0, roleColor(sc, t));

    bmap::Nav nav;
    nav.setModel(L.nav());
    nav.scrollTo(scrollPx);
    const float scroll = nav.scroll();
    if (nav.pageCount() > 1) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d/%d", nav.page(), nav.pageCount());
        TextBox pg;
        pg.text = buf;
        pg.px = L.smallPx;
        pg.r = L.pageBox;
        pg.baseline = f.ascent(L.smallPx);
        pg.align = sc.rtl ? 0 : 2;
        pg.role = Role::kPage;
        cv.text(f, pg, 0, sc.pal.textDim);
    }

    cv.clip = L.body;
    const int dy = L.body.y - (int)lroundf(scroll);
    const float lw = std::max(2.0f, L.bodyPx / 9.0f);   // 2.1 px on the Cube, 4 px at 1080p (owner, test 54)
    std::unique_ptr<NSVGrasterizer, void (*)(NSVGrasterizer*)> rast(nullptr, nsvgDeleteRasterizer);
    for (const auto& it : L.items) {
        if (it.y + it.h <= scroll || it.y >= scroll + L.body.h) continue;
        // At rest only whole items show (one taller than the body never is: the edge cuts it); while the
        // content moves the body's edge cuts them.
        if (!moving && it.h <= L.body.h && (it.y < scroll - 0.5f || it.y + it.h > scroll + L.body.h + 0.5f)) continue;
        if (it.selected) {   // the edit mode's row: a bar of the accent colour behind it
            Rgba bar = sc.pal.accent;
            bar.a = 70;
            cv.roundRect({L.body.x - L.pad / 2, it.y + dy, L.body.w + L.pad, it.h}, rad, bar);
        }
        if (it.drawing && as.catalog) {
            const bmap::Drawing* dr = as.catalog->drawing(sc.drawing);
            std::string svg;
            if (dr) {
                if (FILE* fp = fopen((as.artDir + "/" + dr->file).c_str(), "rb")) {
                    char tmp[16384];
                    size_t n;
                    while ((n = fread(tmp, 1, sizeof(tmp), fp)) > 0 && svg.size() < (2u << 20)) svg.append(tmp, n);
                    fclose(fp);
                }
            }
            if (!svg.empty()) {
                std::vector<char> buf(svg.begin(), svg.end());
                buf.push_back('\0');
                NSVGimage* img = nsvgParse(buf.data(), "px", 96.0f);
                if (img) {
                    // The art's two tones to the theme's, and labelled buttons in the accent colour.
                    const uint32_t ink = 0xEDEDED, body = 0x2E2E2E;
                    for (NSVGshape* s = img->shapes; s; s = s->next) {
                        const bool lit = std::find(it.lit.begin(), it.lit.end(), std::string(s->id)) != it.lit.end();
                        for (NSVGpaint* pnt : {&s->fill, &s->stroke}) {
                            if (pnt->type != NSVG_PAINT_COLOR) continue;
                            const uint32_t rgb = pnt->color & 0xFFFFFF;
                            if (rgb == ink) pnt->color = abgr(lit && pnt == &s->fill ? sc.pal.accent : sc.pal.ink);
                            else if (rgb == body) pnt->color = abgr(sc.pal.body);
                        }
                    }
                    const Rect box = it.drawBox;
                    if (!rast) rast.reset(nsvgCreateRasterizer());
                    if (rast && box.w > 0 && box.h > 0 && box.w < 8192 && box.h < 8192) {
                        std::vector<uint8_t> pix((size_t)box.w * box.h * 4, 0);
                        nsvgRasterize(rast.get(), img, -dr->vb[0] * it.drawScale, -dr->vb[1] * it.drawScale, it.drawScale,
                                      pix.data(), box.w, box.h, box.w * 4);
                        for (int y = 0; y < box.h; y++)
                            for (int x = 0; x < box.w; x++) {
                                const uint8_t* q = &pix[((size_t)y * box.w + x) * 4];
                                if (!q[3]) continue;
                                // nsvgRasterize's colour is not premultiplied.
                                const Rgba c{q[0], q[1], q[2], 255};
                                cv.blend(box.x + x, box.y + dy + y, c, (sc.greyed ? 0.5f : 1.0f) * (q[3] / 255.0f));
                            }
                    }
                    nsvgDelete(img);
                }
            }
        }
        for (const auto& l : it.lines) {
            cv.line(l.x0, l.y0 + dy, l.x1, l.y1 + dy, lw, sc.pal.line);
            cv.dot(l.x1, l.y1 + dy, lw * 1.2f, sc.pal.line);
        }
        for (size_t i = 0; i < it.chips.size(); i++) {
            Rect c = it.chips[i];
            c.y += dy;
            cv.roundRect(c, c.h / 2, sc.pal.chip);
        }
        for (const auto& t : it.texts) cv.text(f, t, dy, roleColor(sc, t));
    }
    // More above or below: small arrows at the body's edge.
    cv.clip = {0, 0, L.w, L.h};
    if (sc.confirm && L.confirmBox.w > 0) {
        cv.roundRect(L.confirmBox, rad, sc.pal.accent);
        cv.roundRect({L.confirmBox.x + 2, L.confirmBox.y + 2, L.confirmBox.w - 4, L.confirmBox.h - 4}, rad, sc.pal.panel);
        // The answer the box is on in the accent colour, the other a shade off the panel: two of the
        // looks draw their chips in the accent, and the two answers looked alike.
        const Rgba on = sc.pal.accent, off = mixed(sc.pal.panel, sc.pal.text, 0.18f);
        cv.roundRect(L.noBox, L.noBox.h / 2, sc.confirmYes ? off : on);
        cv.roundRect(L.yesBox, L.yesBox.h / 2, sc.confirmYes ? on : off);
        // The question's lines, then No and Yes (doLayout).
        const size_t n = L.confirmTexts.size();
        for (size_t i = 0; i < n; i++) {
            Rgba c = sc.pal.text;
            if (i + 2 >= n) c = onFill((i + 1 == n) == sc.confirmYes ? on : off);
            cv.text(f, L.confirmTexts[i], 0, c);
        }
    }
    const float ts = std::max(6.0f, L.smallPx * 0.6f);
    const float ax = sc.rtl ? L.body.x + ts : L.body.r() - ts;
    if (nav.canUp()) cv.triangle(ax, L.body.y + ts * 0.6f, ts, true, sc.pal.accent);
    if (nav.canDown()) cv.triangle(ax, L.body.b() - ts * 0.6f, ts, false, sc.pal.accent);
    return true;
}

}  // namespace bmart
}  // namespace android
