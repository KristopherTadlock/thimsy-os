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

// The CPU Quick Menu's drawing (PLAN.md section 4.4): nano-rescue paints the menu into a CPU-locked
// buffer, so the menu appears while a game holds the GPU. Everything here is plain integer code on a
// pixel array: opaque fills, a selected band, a frame, and anti-aliased text blended from 8-bit
// coverage images. No GPU, no Android code (the host tests run it).
//
//   - Scale: s = clamp(min(W, H) / 240, 2, 4) after rotation, so 640x480 draws at 2, 720x720 at 3
//     and 1080p at 4. Text is 16*s pixels tall, rows 18*s apart, margins 8*s. Long lines wrap.
//   - Rotation: the canvas maps the menu's (logical) coordinates onto the buffer for the panel's
//     rotation (0, 90, 180, 270 degrees clockwise), so the buffer is written in scan-out order and the
//     composer never rotates it.
//   - Dirty rectangles: the first frame paints everything; a cursor move repaints two rows, a move in
//     a dialog repaints the dialog.
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

namespace android {
namespace nanoraster {

// RGBX_8888 as SurfaceFlinger takes it: bytes R, G, B, X in memory (little-endian uint32 0xXXBBGGRR).
using Pixel = uint32_t;
constexpr Pixel rgb(uint32_t r, uint32_t g, uint32_t b) { return 0xFF000000u | (b << 16) | (g << 8) | r; }
inline uint32_t red(Pixel p) { return p & 0xFF; }
inline uint32_t green(Pixel p) { return (p >> 8) & 0xFF; }
inline uint32_t blue(Pixel p) { return (p >> 16) & 0xFF; }

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool empty() const { return w <= 0 || h <= 0; }
    int right() const { return x + w; }
    int bottom() const { return y + h; }
    bool contains(const Rect& o) const {
        return o.x >= x && o.y >= y && o.right() <= right() && o.bottom() <= bottom();
    }
    bool overlaps(const Rect& o) const {
        return !empty() && !o.empty() && o.x < right() && x < o.right() && o.y < bottom() && y < o.bottom();
    }
    bool operator==(const Rect& o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};
Rect intersect(const Rect& a, const Rect& b);

// A pixel buffer (stride in pixels) seen through a rotation: logical (x, y) maps onto it as
//   0:   (x, y)                90:  (W - 1 - y, x)
//   180: (W - 1 - x, H - 1 - y) 270: (y, H - 1 - x)
// where W x H is the buffer. The logical size is W x H for 0/180 and H x W for 90/270.
struct Canvas {
    Pixel* px = nullptr;
    int w = 0, h = 0;   // the buffer
    int stride = 0;     // pixels per buffer row
    int rot = 0;        // 0, 90, 180, 270

    int lw() const { return (rot == 90 || rot == 270) ? h : w; }
    int lh() const { return (rot == 90 || rot == 270) ? w : h; }
    // The buffer pixel of logical (x, y).
    Pixel* at(int x, int y) const;
    // A logical rectangle's buffer rectangle (clipped to the buffer).
    Rect toBuffer(const Rect& r) const;
};

// The rotation for a panel mounted at mountDeg (its install orientation) showing userRot (the
// display's rotation) degrees: their sum, normalised to 0/90/180/270.
int canvasRotation(int mountDeg, int userRot);

void fill(Canvas& c, const Rect& r, Pixel color);
// One-pixel-wide (t pixels) frame inside r.
void frame(Canvas& c, const Rect& r, int t, Pixel color);

// An 8-bit coverage image (text).
struct AlphaImage {
    int w = 0, h = 0;
    std::vector<uint8_t> a;   // w * h, row-major
    int above = 0;            // of h: rows over the line's own height, for raised Thai marks (0: none)
    int left = 0;             // of w: columns before the line's start, for a Thai mark moved there (0: none)
    bool empty() const { return w <= 0 || h <= 0; }
    uint8_t at(int x, int y) const { return a[(size_t)y * w + x]; }
};

// Blends color into the canvas through img's coverage, img's top-left at logical (x, y), clipped to
// the logical clip rectangle.
void blit(Canvas& c, const AlphaImage& img, int x, int y, Pixel color, const Rect& clip);

// Code points of a UTF-8 string (malformed bytes become U+FFFD).
std::u32string decodeUtf8(const std::string& s);

// Turns text into coverage images at a pixel height. nano-rescue uses FreeType with the XMB fonts
// (every language); BitmapText is the fallback and what the host tests draw with.
class TextRasterizer {
public:
    virtual ~TextRasterizer() = default;
    virtual AlphaImage render(const std::string& utf8, int pxHeight) = 0;
    virtual int measure(const std::string& utf8, int pxHeight) = 0;
    // Whether every character of the text can be drawn: with false, some are boxes or '?'.
    virtual bool covers(const std::string& utf8) = 0;
};

// The 8x16 Latin-1 font (NanoBitmapFont.h) scaled by an integer: pxHeight / 16, at least 1. Other
// code points draw as '?'.
class BitmapText : public TextRasterizer {
public:
    AlphaImage render(const std::string& utf8, int pxHeight) override;
    int measure(const std::string& utf8, int pxHeight) override;
    bool covers(const std::string& utf8) override;
    // Up to 512 pixels tall, as the FreeType text.
    static int scaleFor(int pxHeight) { return pxHeight < 16 ? 1 : pxHeight < 512 ? pxHeight / 16 : 32; }
};

// Breaks text into lines no wider than maxW at pxHeight, by the rules of Nano's other wrapped text
// (NanoTextWrap.h): at spaces, between Chinese and Japanese characters, and inside a word or a Thai
// phrase wider than a line on its own. A '\n' counts as a space. At most maxLines lines (0: all); the
// last one ends with "..." when text was left out.
std::vector<std::string> wrap(TextRasterizer& tr, const std::string& text, int maxW, int pxHeight, int maxLines);

// ---- Layout -------------------------------------------------------------------------------------

int scaleFor(int lw, int lh);

struct Layout {
    int s = 2;          // scale
    int textH = 32;     // 16 * s
    int rowH = 36;      // 18 * s
    int margin = 16;    // 8 * s
    Rect screen;        // the whole logical screen
    Rect panel;         // the menu's box
    Rect title;
    std::vector<Rect> header;   // status lines under the title
    std::vector<Rect> rows;     // the menu rows
    int textMaxW = 0;   // widest text that fits a row
};

// The menu laid out for a logical screen: a title, headerLines status lines, then rows. The panel is
// centred; its width is the screen's less margins, up to 40 glyph cells.
Layout layoutMenu(int lw, int lh, int headerLines, int rowCount);

struct DialogLayout {
    Rect box;
    Rect title;
    std::vector<Rect> body;
    Rect no, yes;   // the two buttons, No on the left
};

// The confirmation dialog centred over the menu's panel, bodyLines lines of body text.
DialogLayout layoutDialog(const Layout& l, int bodyLines);

// ---- Painting -----------------------------------------------------------------------------------

struct Theme {
    Pixel background = rgb(0x0E, 0x10, 0x14);
    Pixel panel = rgb(0x1C, 0x20, 0x28);
    Pixel panelEdge = rgb(0x3A, 0x42, 0x52);
    Pixel selected = rgb(0xCA, 0x1B, 0x22);   // the other menus' red (menuaccent::kOriginal)
    Pixel text = rgb(0xFF, 0xFF, 0xFF);
    Pixel dimText = rgb(0xB8, 0xC0, 0xCC);
    Pixel dialog = rgb(0x24, 0x29, 0x33);
    Pixel button = rgb(0x30, 0x36, 0x42);
};

struct MenuTexts {
    AlphaImage title;
    std::vector<AlphaImage> header;
    std::vector<AlphaImage> rows;
};

struct DialogTexts {
    AlphaImage title;
    std::vector<AlphaImage> body;
    AlphaImage no, yes;
};

// Paints the menu with row sel selected. prevSel < 0 paints everything (returns the whole screen);
// otherwise only rows prevSel and sel are repainted and their rectangles returned (logical).
std::vector<Rect> paintMenu(Canvas& c, const Layout& l, const MenuTexts& t, int sel, int prevSel,
                            const Theme& th = Theme());

// Paints the dialog box over the menu; choice 0 is No, 1 Yes. Returns the box (logical).
Rect paintDialog(Canvas& c, const DialogLayout& d, const DialogTexts& t, int choice, const Theme& th = Theme());

}  // namespace nanoraster
}  // namespace android
