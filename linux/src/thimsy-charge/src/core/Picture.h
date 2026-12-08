// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The charge screen's picture: a battery outline filled to the level, and the level in digits under
// it ("57%"; "?" while the battery cannot be read), white on black, in a 5x7 bitmap font scaled up.
// No font file, no image: drawn into the panel's buffer as it is (XRGB8888), turned by the panel's
// rotation so it reads upright (device.json panel.rotation, the device tree's value: the panel
// buffer is the picture turned clockwise by it, as libthimsy-plane's panel_rotation.txt fixture
// anchors it; DECISIONS.md CU-CHARGE-SCREEN-4).
//
// Android's charger shows its own battery images and percentage (the look differs; PARITY.md).
#pragma once

#include <cstdint>
#include <string>

#include "core/Charge.h"

namespace thimsy {
namespace charge {

constexpr uint32_t kBlack = 0xff000000u;
constexpr uint32_t kWhite = 0xffffffffu;
constexpr uint32_t kGreen = 0xff4caf50u;
constexpr uint32_t kRed = 0xffe53935u;
constexpr int kLowPercent = 15;   // at or under it the fill is red

// The buffer, and the picture's coordinates (u, v) on it.
class Canvas {
 public:
    // pixels: width x height, stride pixels per row; rotation 0, 90, 180 or 270 (else 0).
    Canvas(uint32_t* pixels, int width, int height, int stride, int rotation);

    // The picture's size: the buffer's, turned.
    int viewWidth() const { return turned_ ? height_ : width_; }
    int viewHeight() const { return turned_ ? width_ : height_; }
    int rotation() const { return rotation_; }

    // The buffer pixel for picture pixel (u, v); false outside the picture.
    bool toBuffer(int u, int v, int* x, int* y) const;
    void put(int u, int v, uint32_t colour);
    // A rectangle in picture coordinates, clipped.
    void fill(int u, int v, int w, int h, uint32_t colour);
    void clear(uint32_t colour);

 private:
    uint32_t* px_;
    int width_, height_, stride_, rotation_;
    bool turned_;
};

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
};

// Where things go on a picture of this size.
struct Layout {
    Rect body;      // the battery's outer outline
    Rect nub;       // its terminal, on the right
    Rect fillArea;  // inside the outline, with a gap: the level's bar at 100 %
    int border = 1; // the outline's thickness
    int scale = 1;  // the text's pixel size
    int textY = 0;  // the text's top
};
Layout layoutFor(int viewWidth, int viewHeight);

// The text under the battery: "57%", or "?" while the level is unknown.
std::string levelText(const Reading& r);
// The text's width in picture pixels at a scale (5 per glyph, 1 between them).
int textWidth(const std::string& text, int scale);
// Draws text at (u, v); characters other than 0-9, % and ? are left blank.
void drawText(Canvas& c, int u, int v, const std::string& text, int scale, uint32_t colour);
// The 5x7 glyph rows of a character (bit 4 the leftmost column); null for one the font lacks.
const uint8_t* glyph(char ch);

// The whole screen for a reading.
void drawChargeScreen(Canvas& c, const Reading& r);

}  // namespace charge
}  // namespace thimsy
