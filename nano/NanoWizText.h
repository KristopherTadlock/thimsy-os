// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// Where the text of the Bluetooth and Wi-Fi setup pages goes (NanoMenuPS3Menu.cpp's three painters): no
// text lies on another or on a button, in any language and at any Font Size. A text that is too wide goes
// on over more lines (NanoTextWrap), what is below moves down or its row grows, and only what still does
// not fit is drawn smaller. A device's or network's own name may end in "..."; nothing else is ever cut.
//
// A painter works in its own units and gives how it measures a text in them. Every height here is of the
// letters' box, from its top. No Android code: host tested.
#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "NanoTextWrap.h"

namespace android {
namespace wiztext {

using Strings = std::vector<std::string>;
using Pair = std::pair<std::string, std::string>;

// Lines closer than this many letter heights touch.
constexpr float kLine = 1.025f;

// How a painter measures a text.
struct Meas {
    std::function<float(const std::string&, float)> width;   // of a text at a size
    float em = 1.0f;                                          // the letters' height at size 1 (Font Size is in it)
    textwrap::Measure at(float px) const {
        return [this, px](const std::string& s) { return width(s, px); };
    }
};

// The distance between two lines at px: base, or more when the letters need it.
inline float pitch(const Meas& m, float px, float base) { return std::max(base, px * m.em * kLine); }

// ---- the last page's layout, kept while nothing it depends on changes: these pages draw every frame ----

struct Key {
    std::string s;
    Key& operator<<(float v) {
        s.append(reinterpret_cast<const char*>(&v), sizeof(v));
        return *this;
    }
    Key& operator<<(const std::string& v) {
        *this << (float)v.size();
        s += v;
        return *this;
    }
    Key& operator<<(const std::vector<Pair>& v) {
        *this << (float)v.size();
        for (const Pair& p : v) *this << p.first << p.second;
        return *this;
    }
};

template <typename T>
class Kept {
public:
    template <typename Make>
    const T& get(const Key& key, Make make) {
        if (!mSet || key.s != mKey) {
            mValue = make();
            mKey = key.s;
            mSet = true;
        }
        return mValue;
    }

private:
    std::string mKey;
    T mValue{};
    bool mSet = false;
};

// ---- names ----

// A row's text: as it is when it fits w, else wrapped.
inline Strings rowLines(const Meas& m, const std::string& s, float px, float w) {
    if (s.empty() || m.width(s, px) <= w) return {s};
    return textwrap::wrap(s, w, m.at(px));
}

// name + suffix in at most maxLines lines: the name's end becomes "..." when it is too long.
inline std::string cutName(const Meas& m, const std::string& name, const std::string& suffix, float px, float w,
                           size_t maxLines) {
    auto fits = [&](const std::string& t) { return rowLines(m, t, px, w).size() <= maxLines; };
    if (fits(name + suffix)) return name + suffix;
    std::vector<size_t> ends;   // where the name may end: never inside a character
    uint32_t prev = 0;
    for (size_t k = 0; k < name.size();) {
        const unsigned char b = (unsigned char)name[k];
        size_t len = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        if (k + len > name.size()) len = name.size() - k;
        uint32_t cp = len == 1 ? b : (uint32_t)(b & (0x7F >> len));
        for (size_t j = 1; j < len; j++) cp = (cp << 6) | ((unsigned char)name[k + j] & 0x3F);
        if (k > 0 && textwrap::clusterBreak(prev, cp)) ends.push_back(k);
        prev = cp;
        k += len;
    }
    size_t lo = 0, hi = ends.size();   // the first lo ends fit
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (fits(name.substr(0, ends[mid]) + "..." + suffix)) lo = mid + 1;
        else hi = mid;
    }
    std::string cut = lo > 0 ? name.substr(0, ends[lo - 1]) : std::string();
    while (!cut.empty() && cut.back() == ' ') cut.pop_back();
    return cut + "..." + suffix;
}

// ---- a paragraph or more ----

struct Block {
    Strings lines;
    float px = 0.0f, em = 0.0f;            // the size, and the letters' height at it
    float lineH = 0.0f, blankH = 0.0f;     // from a line to the next one; an empty line's
    bool fits = true;
    float step(size_t i) const { return lines[i].empty() ? blankH : lineH; }
    // From the top of the first line's letters to the bottom of the last one's.
    float height() const {
        if (lines.empty()) return 0.0f;
        float h = em;
        for (size_t i = 0; i + 1 < lines.size(); i++) h += step(i);
        return h;
    }
};

// text at px, its lines at least baseLine apart, in w x maxH. When it is too high: its empty lines are
// halved, then the lines move closer, then the text gets smaller, down to floorK of its size.
inline Block fitBlock(const Meas& m, const std::string& text, float px, float baseLine, float w, float maxH,
                      float floorK = 0.55f) {
    Block b;
    for (float k = 1.0f;; k = std::max(k * 0.95f, floorK)) {
        b.px = px * k;
        b.em = b.px * m.em;
        b.lines = textwrap::wrap(text, w, m.at(b.px));
        const float full = std::max(baseLine * k, b.em * kLine);
        b.lineH = b.blankH = full;
        if (b.height() <= maxH) return b;
        b.blankH = full * 0.5f;
        if (b.height() <= maxH) return b;
        b.lineH = std::min(full, b.em * 1.1f);
        b.blankH = b.lineH * 0.5f;
        if (b.height() <= maxH) return b;
        if (k <= floorK) {
            b.fits = false;
            return b;
        }
    }
}

// A text with a device's or network's name in it (make(name)). The name gets three lines at most; it is
// cut further only when the text is too high at three quarters of its size. The rest is never cut.
template <typename Make>
Block fitNamed(const Meas& m, Make make, const std::string& name, float px, float baseLine, float w, float maxH) {
    for (size_t n = 3; n > 0; n--) {
        const Block b = fitBlock(m, make(cutName(m, name, "", px, w, n)), px, baseLine, w, maxH, 0.75f);
        if (b.fits) return b;
    }
    return fitBlock(m, make(cutName(m, name, "", px, w, 1)), px, baseLine, w, maxH);
}

// The top of a block that is centred where a text of one line would have its top at one, moved so that
// it stays between lo and hi.
inline float placed(const Block& b, float one, float lo, float hi) {
    const float h = b.height();
    return std::max(lo, std::min(one - (h - b.em) * 0.5f, hi - h));
}

// ---- lists ----

// A row: its name's lines, and under them what else it says (a device's type). Empty detail: beside it.
struct Item {
    Strings name, detail;
    float h = 0.0f;
};

struct ItemSpec {
    float w;                          // the room for a line
    float rowH;                       // a row of one line
    float namePx, nameLine;           // nameLine, detailLine: pitch()
    float detailPx = 0.0f, detailLine = 0.0f;
};

// The rows of a menu, {text, what follows it}: over more lines where they are too long, with the first
// part cut when that would take more than three.
inline std::vector<Item> fitLabels(const Meas& m, const std::vector<Pair>& rows, const ItemSpec& s) {
    std::vector<Item> out;
    for (const Pair& r : rows) {
        Item it;
        it.name = rowLines(m, cutName(m, r.first, r.second, s.namePx, s.w, 3), s.namePx, s.w);
        it.h = s.rowH + (float)(it.name.size() - 1) * s.nameLine;
        out.push_back(std::move(it));
    }
    return out;
}

// The rows of a list {name, detail}. beside: each fits on one line with its detail next to it. Else every
// row has its detail under the name, so the list reads the same from row to row.
inline std::vector<Item> fitItems(const Meas& m, const std::vector<Pair>& rows, bool beside, const ItemSpec& s) {
    std::vector<Item> out;
    for (const Pair& r : rows) {
        Item it;
        if (beside) {
            it.name = {r.first};
            it.h = s.rowH;
        } else {
            it.name = rowLines(m, cutName(m, r.first, "", s.namePx, s.w, 2), s.namePx, s.w);
            if (!r.second.empty()) it.detail = rowLines(m, r.second, s.detailPx, s.w);
            it.h = s.rowH + (float)(it.name.size() - 1) * s.nameLine + (float)it.detail.size() * s.detailLine;
        }
        out.push_back(std::move(it));
    }
    return out;
}

// Whether every {name, detail} has room on one line of w, gap apart.
inline bool allBeside(const Meas& m, const std::vector<Pair>& rows, float namePx, float detailPx, float gap,
                      float w) {
    for (const Pair& r : rows)
        if (m.width(r.first, namePx) + gap + m.width(r.second, detailPx) > w) return false;
    return true;
}

// Rows of their own heights under each other, scrolled so that the chosen one shows. Drawing and touch
// both read this.
struct List {
    std::vector<float> h;
    float top = 0.0f, gap = 0.0f, avail = 0.0f;   // the first shown row's top, between rows, the room
    int first = 0, last = -1;                     // the rows shown

    int count() const { return (int)h.size(); }
    float total(float g) const {
        float t = h.empty() ? 0.0f : g * (float)(h.size() - 1);
        for (float v : h) t += v;
        return t;
    }
    // The rows shown when sel is chosen: as many as fit, sel in their middle or as near as the ends allow.
    std::pair<int, int> window(int sel) const {
        const int n = count();
        if (n == 0) return {0, -1};
        int a = std::max(0, std::min(sel, n - 1)), b = a;
        float used = h[(size_t)a];
        for (bool grew = true; grew;) {
            grew = false;
            if (a > 0 && used + gap + h[(size_t)a - 1] <= avail + 0.01f) {
                used += gap + h[(size_t)--a];
                grew = true;
            }
            if (b + 1 < n && used + gap + h[(size_t)b + 1] <= avail + 0.01f) {
                used += gap + h[(size_t)++b];
                grew = true;
            }
        }
        return {a, b};
    }
    void show(int sel) {
        const std::pair<int, int> w = window(sel);
        first = w.first;
        last = w.second;
    }
    bool scrolling() const { return total(gap) > avail + 0.01f; }
    float y(int i) const {
        float v = top;
        for (int k = first; k < i; k++) v += h[(size_t)k] + gap;
        return v;
    }
    // The bottom of the last row shown.
    float bottom() const { return last < first ? top : y(last) + h[(size_t)last]; }
    // The row at yy, -1 for none.
    int at(float yy) const {
        for (int i = first; i <= last; i++)
            if (yy >= y(i) && yy <= y(i) + h[(size_t)i]) return i;
        return -1;
    }
    // The choice that scrolls the list by one row up (-1) or down (+1) from sel's place, -1 at the end.
    int scrolledBy(int sel, int dir) const {
        const int from = window(sel).first;
        for (int s = sel + dir; s >= 0 && s < count(); s += dir)
            if (window(s).first != from) return s;
        return -1;
    }
    // The first choice with row or a later one at the top.
    int choiceFor(int row) const {
        int s = 0;
        while (s + 1 < count() && window(s).first < row) s++;
        return s;
    }
};

inline List listOf(const std::vector<Item>& items) {
    List l;
    for (const Item& i : items) l.h.push_back(i.h);
    return l;
}

// The DSi's buttons between top and bot: in the middle and well apart when they are few, else closer, else
// scrolled from the top. When scrolled, a further row shows if it ends by spill, a little below bot.
inline void layoutButtons(List& l, int sel, float top, float bot, float spill) {
    constexpr float kApart = 16.0f, kClose = 8.0f;
    l.avail = bot - top;
    l.gap = l.count() < 4 && l.total(kApart) <= l.avail ? kApart : kClose;
    const float t = l.total(l.gap);
    l.top = t <= l.avail ? (float)(int)(0.5f * (top + bot) - 0.5f * t + 0.5f) : top;
    l.show(sel);
    while (l.last + 1 < l.count() && l.bottom() + l.gap + l.h[(size_t)l.last + 1] <= spill) l.last++;
}

// ---- pages of "label   value" rows ----

struct PairRow {
    Strings label, value;
    float y = 0.0f;        // of the label's first line, from the first row's top
    float valueY = 0.0f;   // of the value's: the same line, or under the label
};

struct Pairs {
    std::vector<PairRow> rows;
    float px = 0.0f, lineH = 0.0f, height = 0.0f;
    bool stacked = false;   // a value is under its label
    bool fits = true;
};

// The rows, rowPitch apart, in w x maxH: a label and a value that don't fit next to each other go under
// each other. When there are too many lines: the rows move closer, then the text gets smaller.
inline Pairs fitPairs(const Meas& m, const std::vector<Pair>& in, float px, float rowPitch, float w, float gap,
                      float maxH, float floorK = 0.55f) {
    Pairs p;
    for (float k = 1.0f;; k = std::max(k * 0.95f, floorK)) {
        p.px = px * k;
        p.lineH = p.px * m.em * kLine;
        p.rows.clear();
        p.stacked = false;
        size_t total = 0;
        for (const Pair& r : in) {
            PairRow row;
            if (m.width(r.first, p.px) + gap + m.width(r.second, p.px) <= w) {
                row.label = {r.first};
                row.value = {r.second};
                total++;
            } else {
                row.label = rowLines(m, r.first, p.px, w);
                row.value = rowLines(m, cutName(m, r.second, "", p.px, w, 3), p.px, w);
                p.stacked = true;
                total += row.label.size() + row.value.size();
            }
            p.rows.push_back(std::move(row));
        }
        const float n = (float)std::max<size_t>(1, in.size());
        const float spare = (maxH - (float)total * p.lineH) / n;
        p.fits = spare >= 0.0f;
        if (!p.fits && k > floorK) continue;
        const float extra = std::max(0.0f, std::min(rowPitch - p.lineH, spare));
        float y = 0.0f;
        for (PairRow& row : p.rows) {
            const bool beside = row.label.size() == 1 && row.value.size() == 1
                                && m.width(row.label[0], p.px) + gap + m.width(row.value[0], p.px) <= w;
            row.y = y;
            row.valueY = beside ? y : y + (float)row.label.size() * p.lineH;
            y = row.valueY + (float)row.value.size() * p.lineH + extra;
        }
        p.height = std::max(0.0f, y - extra);
        return p;
    }
}

// ---- a text field: its label over the box, what was wrong with the last entry under it ----

struct FieldSpec {
    float top, bottom;                       // the room, down to the keyboard
    float w;                                 // of the texts and the box
    float labelPx, labelLine, labelGap;      // labelGap: from the label to the box
    float boxY, boxH;                        // where the box is when the room allows
    float errorPx, errorLine, errorGap;
};

struct Field {
    Strings label, error;
    float k = 1.0f;                          // the page's scale: below 1 when the room is too small
    float w = 0.0f;
    float labelPx = 0.0f, labelLine = 0.0f, labelY = 0.0f;
    float boxY = 0.0f, boxH = 0.0f;
    float errorPx = 0.0f, errorLine = 0.0f, errorY = 0.0f;
    bool fits = true;
};

// The label grows upwards from its box; the box moves down when that is not enough, and back up when
// the keyboard is in the way. Then the gaps close, then everything gets smaller.
inline Field fitField(const Meas& m, const std::string& label, const std::string& error, const FieldSpec& s) {
    Field f;
    f.w = s.w;
    for (float k = 1.0f;; k = std::max(k * 0.95f, 0.5f)) {
        f.k = k;
        f.labelPx = s.labelPx * k;
        f.labelLine = pitch(m, f.labelPx, s.labelLine * k);
        f.errorPx = s.errorPx * k;
        f.errorLine = pitch(m, f.errorPx, s.errorLine * k);
        f.label = textwrap::wrap(label, s.w, m.at(f.labelPx));
        f.error = textwrap::wrap(error, s.w, m.at(f.errorPx));
        const float labelH = f.label.empty() ? 0.0f
                             : f.labelPx * m.em + (float)(f.label.size() - 1) * f.labelLine;
        const float errorH = f.error.empty() ? 0.0f
                             : f.errorPx * m.em + (float)(f.error.size() - 1) * f.errorLine;
        f.boxH = s.boxH * k;
        for (float g : {1.0f, 0.2f}) {
            const float over = s.labelGap * k * g, under = f.error.empty() ? 0.0f : s.errorGap * k * g;
            f.boxY = std::max(s.boxY, s.top + labelH + over);
            f.boxY = std::min(f.boxY, s.bottom - errorH - under - f.boxH);
            f.labelY = f.boxY - over - labelH;
            f.errorY = f.boxY + f.boxH + under;
            f.fits = f.labelY >= s.top - 0.01f;
            if (f.fits) return f;
        }
        if (k <= 0.5f) return f;
    }
}

// The same with a button at the right end of the room, from buttonX and buttonY on (the keyboard's "Touch
// keyboard"): the page ends above it, or else the texts and the box end left of it. x: their left end.
inline Field fitFieldBeside(const Meas& m, const std::string& label, const std::string& error, FieldSpec s,
                            float x, float buttonX, float buttonY, float gap) {
    if (buttonY >= s.bottom) return fitField(m, label, error, s);
    FieldSpec above = s;
    above.bottom = buttonY - gap;
    const Field a = fitField(m, label, error, above);
    if (a.fits && a.k >= 1.0f) return a;
    if (buttonX - gap - x < s.w) s.w = buttonX - gap - x;
    if (s.w < above.w * 0.4f) return a;
    const Field b = fitField(m, label, error, s);
    return b.fits && (!a.fits || b.k > a.k) ? b : a;
}

// ---- the row of button hints at the bottom ----

struct Slots {
    std::vector<float> c;   // the centres
    float k = 1.0f;         // the scale the hints are drawn at
};

// Hints w wide centred at want, in left..right: as wanted when that keeps them gap apart, else spread
// evenly, and smaller when they are too wide together.
inline Slots spread(const std::vector<float>& want, const std::vector<float>& w, float left, float right,
                    float gap) {
    Slots s;
    s.c = want;
    bool ok = true;
    float sum = 0.0f, end = left;
    for (size_t i = 0; i < w.size(); i++) {
        ok = ok && want[i] - w[i] * 0.5f >= end;
        end = want[i] + w[i] * 0.5f + gap;
        sum += w[i];
    }
    if (w.empty() || (ok && end - gap <= right)) return s;
    const float gaps = gap * (float)(w.size() - 1);
    s.k = std::min(1.0f, std::max(0.4f, (right - left - gaps) / sum));
    const float spare = std::max(0.0f, right - left - gaps - sum * s.k) / (float)(w.size() + 1);
    float x = left + spare;
    for (size_t i = 0; i < w.size(); i++) {
        s.c[i] = x + w[i] * s.k * 0.5f;
        x += w[i] * s.k + gap + spare;
    }
    return s;
}

// The scale at which a text at the left (or right) end of a bar stays clear of the one in its middle.
// half: from that end to the middle; fixed: what does not scale (badges, padding, the gap); mid: the
// middle text, 0 for none.
inline float barScale(float half, float fixed, float side, float mid) {
    const float text = side + mid * 0.5f;
    return text <= half - fixed ? 1.0f : std::max(0.4f, (half - fixed) / text);
}

// The size at which text fits w on its one line (a button's word, the DSi's title).
inline float fitOne(const Meas& m, const std::string& text, float px, float w) {
    const float t = m.width(text, px);
    return t > w && t > 0.0f ? px * w / t : px;
}

}  // namespace wiztext
}  // namespace android
