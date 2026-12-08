// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Picture.h"

#include <algorithm>

namespace thimsy {
namespace charge {

namespace {

// 5x7 glyphs, top row first; bit 4 is the leftmost column. Drawn for Thimsy.
const uint8_t kDigits[10][7] = {
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},  // 0
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},  // 1
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},  // 2
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},  // 3
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},  // 4
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},  // 5
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},  // 6
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},  // 7
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},  // 8
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},  // 9
};
const uint8_t kPercent[7] = {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03};
const uint8_t kQuestion[7] = {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04};

constexpr int kGlyphW = 5;
constexpr int kGlyphH = 7;

}  // namespace

Canvas::Canvas(uint32_t* pixels, int width, int height, int stride, int rotation)
    : px_(pixels), width_(width), height_(height), stride_(stride),
      rotation_(rotation == 90 || rotation == 180 || rotation == 270 ? rotation : 0),
      turned_(rotation_ == 90 || rotation_ == 270) {}

// The panel buffer is the picture turned clockwise by the rotation (the device tree's value, as
// libthimsy-plane/tests/fixtures/panel_rotation.txt anchors it on the ARC-D and docs/linux/
// global-shaders.md 4.2 says): for 90, picture (u, v) is buffer (W - 1 - v, u), with W the buffer's
// width, so the picture's top-left is the buffer's top-right.
bool Canvas::toBuffer(int u, int v, int* x, int* y) const {
    if (u < 0 || v < 0 || u >= viewWidth() || v >= viewHeight()) return false;
    switch (rotation_) {
        case 90:
            *x = width_ - 1 - v;
            *y = u;
            break;
        case 180:
            *x = width_ - 1 - u;
            *y = height_ - 1 - v;
            break;
        case 270:
            *x = v;
            *y = height_ - 1 - u;
            break;
        default:
            *x = u;
            *y = v;
            break;
    }
    return true;
}

void Canvas::put(int u, int v, uint32_t colour) {
    int x = 0, y = 0;
    if (toBuffer(u, v, &x, &y)) px_[static_cast<size_t>(y) * static_cast<size_t>(stride_) + static_cast<size_t>(x)] = colour;
}

void Canvas::fill(int u, int v, int w, int h, uint32_t colour) {
    const int u0 = std::max(0, u), v0 = std::max(0, v);
    const int u1 = std::min(viewWidth(), u + w), v1 = std::min(viewHeight(), v + h);
    for (int j = v0; j < v1; ++j) {
        for (int i = u0; i < u1; ++i) put(i, j, colour);
    }
}

void Canvas::clear(uint32_t colour) {
    for (int y = 0; y < height_; ++y) {
        uint32_t* row = px_ + static_cast<size_t>(y) * static_cast<size_t>(stride_);
        std::fill(row, row + width_, colour);
    }
}

Layout layoutFor(int viewWidth, int viewHeight) {
    Layout l;
    // The battery is 3/8 of the width (and no taller than a third of the height), twice as wide as
    // tall; the text's glyphs are about an eighth of the height, half a glyph under the battery.
    int bodyW = viewWidth * 3 / 8;
    int bodyH = bodyW / 2;
    if (bodyH > viewHeight / 3) {
        bodyH = viewHeight / 3;
        bodyW = bodyH * 2;
    }
    l.scale = std::max(1, viewHeight / 60);
    const int textH = kGlyphH * l.scale;
    const int gap = textH / 2;
    const int nubW = std::max(2, bodyW / 16);
    const int top = std::max(0, (viewHeight - (bodyH + gap + textH)) / 2);
    l.body = Rect{(viewWidth - bodyW - nubW) / 2, top, bodyW, bodyH};
    l.nub = Rect{l.body.x + bodyW, top + bodyH * 3 / 10, nubW, bodyH - 2 * (bodyH * 3 / 10)};
    l.border = std::max(2, bodyH / 16);
    const int inset = 2 * l.border;
    l.fillArea = Rect{l.body.x + inset, top + inset, std::max(0, bodyW - 2 * inset), std::max(0, bodyH - 2 * inset)};
    l.textY = top + bodyH + gap;
    return l;
}

std::string levelText(const Reading& r) {
    if (!r.known()) return "?";
    return std::to_string(r.percent) + "%";
}

int textWidth(const std::string& text, int scale) {
    if (text.empty()) return 0;
    return static_cast<int>(text.size()) * (kGlyphW + 1) * scale - scale;
}

const uint8_t* glyph(char ch) {
    if (ch >= '0' && ch <= '9') return kDigits[ch - '0'];
    if (ch == '%') return kPercent;
    if (ch == '?') return kQuestion;
    return nullptr;
}

void drawText(Canvas& c, int u, int v, const std::string& text, int scale, uint32_t colour) {
    for (size_t k = 0; k < text.size(); ++k) {
        const uint8_t* g = glyph(text[k]);
        const int gx = u + static_cast<int>(k) * (kGlyphW + 1) * scale;
        if (!g) continue;
        for (int row = 0; row < kGlyphH; ++row) {
            for (int col = 0; col < kGlyphW; ++col) {
                if (g[row] & (0x10 >> col)) c.fill(gx + col * scale, v + row * scale, scale, scale, colour);
            }
        }
    }
}

void drawChargeScreen(Canvas& c, const Reading& r) {
    c.clear(kBlack);
    const Layout l = layoutFor(c.viewWidth(), c.viewHeight());
    // The outline: the outer rectangle in white, its inside black again.
    c.fill(l.body.x, l.body.y, l.body.w, l.body.h, kWhite);
    c.fill(l.body.x + l.border, l.body.y + l.border, l.body.w - 2 * l.border, l.body.h - 2 * l.border, kBlack);
    c.fill(l.nub.x, l.nub.y, l.nub.w, l.nub.h, kWhite);
    if (r.known() && r.percent > 0) {
        const int w = l.fillArea.w * r.percent / 100;
        c.fill(l.fillArea.x, l.fillArea.y, std::max(1, w), l.fillArea.h, r.percent <= kLowPercent ? kRed : kGreen);
    }
    const std::string text = levelText(r);
    const int tw = textWidth(text, l.scale);
    drawText(c, (c.viewWidth() - tw) / 2, l.textY, text, l.scale, kWhite);
}

}  // namespace charge
}  // namespace thimsy
