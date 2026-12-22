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

// The CPU Quick Menu's drawing (NanoCpuRaster.h).

#include "NanoCpuRaster.h"

#include <algorithm>

#include "NanoBitmapFont.h"

namespace android {
namespace nanoraster {

Rect intersect(const Rect& a, const Rect& b) {
    Rect r;
    r.x = std::max(a.x, b.x);
    r.y = std::max(a.y, b.y);
    const int rr = std::min(a.right(), b.right());
    const int bb = std::min(a.bottom(), b.bottom());
    r.w = std::max(0, rr - r.x);
    r.h = std::max(0, bb - r.y);
    return r;
}

Pixel* Canvas::at(int x, int y) const {
    int bx = x, by = y;
    switch (rot) {
        case 90: bx = w - 1 - y; by = x; break;
        case 180: bx = w - 1 - x; by = h - 1 - y; break;
        case 270: bx = y; by = h - 1 - x; break;
        default: break;
    }
    return px + (size_t)by * stride + bx;
}

Rect Canvas::toBuffer(const Rect& lr) const {
    const Rect r = intersect(lr, Rect{0, 0, lw(), lh()});
    if (r.empty()) return Rect{};
    Rect b;
    switch (rot) {
        case 90: b = Rect{w - r.bottom(), r.x, r.h, r.w}; break;
        case 180: b = Rect{w - r.right(), h - r.bottom(), r.w, r.h}; break;
        case 270: b = Rect{r.y, h - r.right(), r.h, r.w}; break;
        default: b = r; break;
    }
    return intersect(b, Rect{0, 0, w, h});
}

int canvasRotation(int mountDeg, int userRot) {
    int r = ((mountDeg + userRot) % 360 + 360) % 360;
    // Snap anything odd to the nearest quarter turn.
    r = ((r + 45) / 90 % 4) * 90;
    return r;
}

void fill(Canvas& c, const Rect& r, Pixel color) {
    const Rect b = c.toBuffer(r);
    if (b.empty()) return;
    for (int y = b.y; y < b.bottom(); y++) std::fill_n(c.px + (size_t)y * c.stride + b.x, b.w, color);
}

void frame(Canvas& c, const Rect& r, int t, Pixel color) {
    if (r.empty() || t <= 0) return;
    fill(c, Rect{r.x, r.y, r.w, t}, color);
    fill(c, Rect{r.x, r.bottom() - t, r.w, t}, color);
    fill(c, Rect{r.x, r.y, t, r.h}, color);
    fill(c, Rect{r.right() - t, r.y, t, r.h}, color);
}

static inline Pixel blend(Pixel dst, Pixel src, uint32_t a) {
    if (a >= 255) return src;
    const uint32_t na = 255 - a;
    const uint32_t r = (red(src) * a + red(dst) * na + 127) / 255;
    const uint32_t g = (green(src) * a + green(dst) * na + 127) / 255;
    const uint32_t b = (blue(src) * a + blue(dst) * na + 127) / 255;
    return rgb(r, g, b);
}

void blit(Canvas& c, const AlphaImage& img, int x, int y, Pixel color, const Rect& clip) {
    if (img.empty()) return;
    const Rect area = intersect(intersect(Rect{x, y, img.w, img.h}, clip), Rect{0, 0, c.lw(), c.lh()});
    if (area.empty()) return;
    for (int ly = area.y; ly < area.bottom(); ly++) {
        const uint8_t* src = img.a.data() + (size_t)(ly - y) * img.w + (area.x - x);
        if (c.rot == 0) {
            Pixel* dst = c.px + (size_t)ly * c.stride + area.x;
            for (int i = 0; i < area.w; i++)
                if (src[i]) dst[i] = blend(dst[i], color, src[i]);
        } else {
            for (int i = 0; i < area.w; i++)
                if (src[i]) {
                    Pixel* d = c.at(area.x + i, ly);
                    *d = blend(*d, color, src[i]);
                }
        }
    }
}

std::u32string decodeUtf8(const std::string& s) {
    std::u32string out;
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        const unsigned char c = (unsigned char)s[i];
        uint32_t cp;
        int extra;
        if (c < 0x80) { cp = c; extra = 0; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
        else { out.push_back(0xFFFD); i++; continue; }
        bool ok = true;
        for (int k = 1; k <= extra; k++) {
            if (i + k >= n || ((unsigned char)s[i + k] & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        }
        // Too long for its code point (C0 AF is no '/'), a surrogate, or past the last one: malformed.
        if (ok && extra > 0)
            ok = cp >= (extra == 1 ? 0x80u : extra == 2 ? 0x800u : 0x10000u) && cp <= 0x10FFFF &&
                 !(cp >= 0xD800 && cp <= 0xDFFF);
        if (!ok) { out.push_back(0xFFFD); i++; continue; }
        out.push_back(cp);
        i += extra + 1;
    }
    return out;
}

AlphaImage BitmapText::render(const std::string& utf8, int pxHeight) {
    const int k = scaleFor(pxHeight);
    std::u32string cps = decodeUtf8(utf8);
    // Wider than any panel is enough: the rescue process locks its memory, and a name can be any length.
    const size_t most = (size_t)std::max(1, 65536 / (nanofont::kGlyphW * k));
    if (cps.size() > most) cps.resize(most);
    AlphaImage img;
    img.w = (int)cps.size() * nanofont::kGlyphW * k;
    img.h = nanofont::kGlyphH * k;
    img.a.assign((size_t)img.w * img.h, 0);
    for (size_t gi = 0; gi < cps.size(); gi++) {
        const uint8_t* g = nanofont::glyph(cps[gi]);
        const int ox = (int)gi * nanofont::kGlyphW * k;
        for (int gy = 0; gy < nanofont::kGlyphH; gy++)
            for (int gx = 0; gx < nanofont::kGlyphW; gx++) {
                const uint8_t v = g[gy * nanofont::kGlyphW + gx];
                if (!v) continue;
                for (int dy = 0; dy < k; dy++) {
                    uint8_t* row = img.a.data() + (size_t)(gy * k + dy) * img.w + ox + gx * k;
                    std::fill_n(row, k, v);
                }
            }
    }
    return img;
}

int BitmapText::measure(const std::string& utf8, int pxHeight) {
    // Capped only so that the product fits.
    return (int)std::min<size_t>(decodeUtf8(utf8).size(), 1u << 20) * nanofont::kGlyphW * scaleFor(pxHeight);
}

std::vector<std::string> wrap(TextRasterizer& tr, const std::string& text, int maxW, int pxHeight, int maxLines) {
    std::vector<std::string> words;
    {
        std::string cur;
        // A message is a few lines; the rest of a text of megabytes would be measured word by word.
        size_t end = std::min<size_t>(text.size(), 8192);
        while (end < text.size() && end > 0 && ((unsigned char)text[end] & 0xC0) == 0x80) end--;
        for (size_t c = 0; c < end; c++) {
            const char ch = text[c];
            if (ch == ' ' || ch == '\n') {
                if (!cur.empty()) words.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(ch);
            }
        }
        if (!cur.empty()) words.push_back(cur);
    }
    std::vector<std::string> lines;
    std::string line;
    size_t used = 0;
    for (size_t i = 0; i < words.size(); i++) {
        const std::string cand = line.empty() ? words[i] : line + " " + words[i];
        if (line.empty() || tr.measure(cand, pxHeight) <= maxW) {
            line = cand;
            used = i + 1;
            continue;
        }
        lines.push_back(line);
        if (maxLines > 0 && (int)lines.size() >= maxLines) break;
        line = words[i];
        used = i + 1;
    }
    if (!line.empty() && (maxLines <= 0 || (int)lines.size() < maxLines)) {
        lines.push_back(line);
    }
    if (used < words.size() && !lines.empty()) {
        // Something was left out: end the last line with "..." and make it fit.
        std::string& last = lines.back();
        std::string trial = last + "...";
        while (tr.measure(trial, pxHeight) > maxW && !last.empty()) {
            const size_t sp = last.find_last_of(' ');
            if (sp == std::string::npos) {
                // One long word: drop whole code points from its end.
                size_t cut = last.size() - 1;
                while (cut > 0 && ((unsigned char)last[cut] & 0xC0) == 0x80) cut--;
                last.erase(cut);
            } else {
                last.erase(sp);
            }
            trial = last + "...";
        }
        last = trial;
    }
    return lines;
}

int scaleFor(int lw, int lh) {
    const int m = std::min(lw, lh);
    return std::max(1, std::min(4, m / 240));
}

static Layout layoutAt(int lw, int lh, int s, int headerLines, int rowCount) {
    Layout l;
    l.s = s;
    l.textH = 16 * s;
    l.rowH = 18 * s;
    l.margin = 8 * s;
    l.screen = Rect{0, 0, lw, lh};
    const int maxPanelW = 40 * 8 * s + 2 * l.margin;
    const int pw = std::min(lw - 2 * l.margin, maxPanelW);
    const int ph = l.margin + l.rowH * (1 + headerLines) + l.rowH / 2 + l.rowH * rowCount + l.margin;
    l.panel = Rect{(lw - pw) / 2, (lh - ph) / 2, pw, ph};
    const int innerX = l.panel.x + l.margin / 2;
    const int innerW = l.panel.w - l.margin;
    int y = l.panel.y + l.margin;
    l.title = Rect{innerX, y, innerW, l.rowH};
    y += l.rowH;
    for (int i = 0; i < headerLines; i++, y += l.rowH) l.header.push_back(Rect{innerX, y, innerW, l.rowH});
    y += l.rowH / 2;
    for (int i = 0; i < rowCount; i++, y += l.rowH) l.rows.push_back(Rect{innerX, y, innerW, l.rowH});
    l.textMaxW = innerW - l.margin;
    return l;
}

Layout layoutMenu(int lw, int lh, int headerLines, int rowCount) {
    int s = scaleFor(lw, lh);
    Layout l = layoutAt(lw, lh, s, headerLines, rowCount);
    // Too tall for the screen (many header lines on a short panel): a smaller scale.
    while (s > 1 && (l.panel.h > lh || l.panel.y < 0)) {
        s--;
        l = layoutAt(lw, lh, s, headerLines, rowCount);
    }
    return l;
}

DialogLayout layoutDialog(const Layout& l, int bodyLines) {
    DialogLayout d;
    const int m = l.margin;
    const int bw = std::max(l.panel.w - 2 * m, 16 * 8 * l.s);
    const int bh = m + l.rowH + bodyLines * l.rowH + l.rowH / 2 + l.rowH + m / 2 + m;
    d.box = Rect{l.screen.x + (l.screen.w - std::min(bw, l.screen.w)) / 2, l.screen.y + (l.screen.h - bh) / 2,
                 std::min(bw, l.screen.w), bh};
    const int innerX = d.box.x + m / 2;
    const int innerW = d.box.w - m;
    int y = d.box.y + m;
    d.title = Rect{innerX, y, innerW, l.rowH};
    y += l.rowH;
    for (int i = 0; i < bodyLines; i++, y += l.rowH) d.body.push_back(Rect{innerX, y, innerW, l.rowH});
    y += l.rowH / 2;
    const int btnW = std::min((innerW - m) / 2, 12 * 8 * l.s);
    const int btnH = l.rowH + m / 2;
    const int gap = m;
    const int total = 2 * btnW + gap;
    const int bx = d.box.x + (d.box.w - total) / 2;
    d.no = Rect{bx, y, btnW, btnH};
    d.yes = Rect{bx + btnW + gap, y, btnW, btnH};
    return d;
}

// Text in a rectangle: left-aligned (inset by margin/2) or centred, vertically centred, clipped.
static void drawText(Canvas& c, const AlphaImage& img, const Rect& r, int inset, bool centre, Pixel color) {
    if (img.empty()) return;
    const int x = centre ? r.x + std::max(0, (r.w - img.w) / 2) : r.x + inset;
    const int y = r.y + (r.h - img.h) / 2;
    blit(c, img, x, y, color, Rect{r.x + (centre ? 0 : inset), r.y, r.w - (centre ? 0 : 2 * inset), r.h});
}

static void paintRow(Canvas& c, const Layout& l, const MenuTexts& t, int i, bool selected, const Theme& th) {
    if (i < 0 || i >= (int)l.rows.size()) return;
    const Rect& r = l.rows[i];
    fill(c, r, selected ? th.selected : th.panel);
    if (i < (int)t.rows.size()) drawText(c, t.rows[i], r, l.margin / 2, false, th.text);
}

std::vector<Rect> paintMenu(Canvas& c, const Layout& l, const MenuTexts& t, int sel, int prevSel, const Theme& th) {
    std::vector<Rect> dirty;
    if (prevSel < 0) {
        fill(c, l.screen, th.background);
        fill(c, l.panel, th.panel);
        frame(c, l.panel, std::max(1, l.s / 2), th.panelEdge);
        drawText(c, t.title, l.title, l.margin / 2, false, th.text);
        for (size_t i = 0; i < l.header.size() && i < t.header.size(); i++)
            drawText(c, t.header[i], l.header[i], l.margin / 2, false, th.dimText);
        for (int i = 0; i < (int)l.rows.size(); i++) paintRow(c, l, t, i, i == sel, th);
        dirty.push_back(l.screen);
        return dirty;
    }
    if (prevSel == sel) return dirty;
    paintRow(c, l, t, prevSel, false, th);
    paintRow(c, l, t, sel, true, th);
    if (prevSel >= 0 && prevSel < (int)l.rows.size()) dirty.push_back(l.rows[prevSel]);
    if (sel >= 0 && sel < (int)l.rows.size()) dirty.push_back(l.rows[sel]);
    return dirty;
}

Rect paintDialog(Canvas& c, const DialogLayout& d, const DialogTexts& t, int choice, const Theme& th) {
    const int s = std::max(1, d.title.h / 18);
    fill(c, d.box, th.dialog);
    frame(c, d.box, std::max(1, s / 2), th.panelEdge);
    const int inset = s * 4;
    drawText(c, t.title, d.title, inset, false, th.text);
    for (size_t i = 0; i < d.body.size() && i < t.body.size(); i++)
        drawText(c, t.body[i], d.body[i], inset, false, th.dimText);
    fill(c, d.no, choice == 0 ? th.selected : th.button);
    fill(c, d.yes, choice == 1 ? th.selected : th.button);
    drawText(c, t.no, d.no, 0, true, th.text);
    drawText(c, t.yes, d.yes, 0, true, th.text);
    return d.box;
}

}  // namespace nanoraster
}  // namespace android
