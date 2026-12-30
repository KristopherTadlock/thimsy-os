// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The charge screen's picture: a battery outline filled to the level, and the level in digits under it ("57%"; "?"
//! while the battery cannot be read), white on black, in a 5x7 bitmap font scaled up. No font file, no image: drawn
//! into the panel's buffer as it is (XRGB8888), turned by the panel's rotation so it reads upright (device.json
//! panel.rotation, the device tree's value: the panel buffer is the picture turned clockwise by it, as
//! libthimsy-plane's panel_rotation.txt fixture anchors it; DECISIONS.md CU-CHARGE-SCREEN-4).
//!
//! Android's charger shows its own battery images and percentage (the look differs; PARITY.md).

use super::charge::Reading;

pub const BLACK: u32 = 0xff00_0000;
pub const WHITE: u32 = 0xffff_ffff;
pub const GREEN: u32 = 0xff4c_af50;
pub const RED: u32 = 0xffe5_3935;
/// At or under it the fill is red.
const LOW_PERCENT: u8 = 15;

const GLYPH_WIDTH: i32 = 5;
const GLYPH_HEIGHT: i32 = 7;
/// The rows of a character, the top one first; bit 4 is the leftmost column.
pub type Glyph = [u8; GLYPH_HEIGHT as usize];

/// Drawn for Thimsy.
const DIGITS: [Glyph; 10] = [
    [0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E], // 0
    [0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E], // 1
    [0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F], // 2
    [0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E], // 3
    [0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02], // 4
    [0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E], // 5
    [0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E], // 6
    [0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08], // 7
    [0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E], // 8
    [0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C], // 9
];
const PERCENT: Glyph = [0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03];
const QUESTION: Glyph = [0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04];

/// The buffer, and the picture's coordinates (u, v) on it.
pub struct Canvas<'a> {
    pixels: &'a mut [u32],
    width: i32,
    height: i32,
    /// Pixels from one row to the next
    stride: i32,
    rotation: i32,
}

impl<'a> Canvas<'a> {
    /// `rotation`: 0, 90, 180 or 270 (any other is 0).
    pub fn new(pixels: &'a mut [u32], width: i32, height: i32, stride: i32, rotation: i32) -> Self {
        Self {
            pixels,
            width,
            height,
            stride,
            rotation: if matches!(rotation, 90 | 180 | 270) {
                rotation
            } else {
                0
            },
        }
    }

    fn turned(&self) -> bool {
        matches!(self.rotation, 90 | 270)
    }

    /// The picture's width: the buffer's, turned.
    pub fn view_width(&self) -> i32 {
        if self.turned() {
            self.height
        } else {
            self.width
        }
    }

    pub fn view_height(&self) -> i32 {
        if self.turned() {
            self.width
        } else {
            self.height
        }
    }

    #[cfg(test)]
    pub fn rotation(&self) -> i32 {
        self.rotation
    }

    /// The buffer pixel (x, y) of picture pixel (u, v); None outside the picture.
    ///
    /// The panel buffer is the picture turned clockwise by the rotation (the device tree's value, as
    /// libthimsy-plane/tests/fixtures/panel_rotation.txt anchors it on the ARC-D and docs/linux/global-shaders.md 4.2
    /// says): for 90, picture (u, v) is buffer (W - 1 - v, u), with W the buffer's width, so the picture's top-left is
    /// the buffer's top-right.
    pub fn to_buffer(&self, u: i32, v: i32) -> Option<(i32, i32)> {
        if u < 0 || v < 0 || u >= self.view_width() || v >= self.view_height() {
            return None;
        }
        Some(match self.rotation {
            90 => (self.width - 1 - v, u),
            180 => (self.width - 1 - u, self.height - 1 - v),
            270 => (v, self.height - 1 - u),
            _ => (u, v),
        })
    }

    pub fn put(&mut self, u: i32, v: i32, colour: u32) {
        if let Some((x, y)) = self.to_buffer(u, v) {
            self.pixels[y as usize * self.stride as usize + x as usize] = colour;
        }
    }

    /// A rectangle in picture coordinates, clipped.
    pub fn fill(&mut self, area: Rect, colour: u32) {
        let Rect { x, y, w, h } = area;
        for v in y.max(0)..(y + h).min(self.view_height()) {
            for u in x.max(0)..(x + w).min(self.view_width()) {
                self.put(u, v, colour);
            }
        }
    }

    pub fn clear(&mut self, colour: u32) {
        for y in 0..self.height as usize {
            let row = y * self.stride as usize;
            self.pixels[row..row + self.width as usize].fill(colour);
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Rect {
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
}

/// Where things go on a picture.
#[derive(Clone, Copy, Debug)]
pub struct Layout {
    /// The battery's outer outline
    pub body: Rect,
    /// Its terminal, on the right
    pub nub: Rect,
    /// Inside the outline, with a gap: the level's bar at 100 %
    pub fill_area: Rect,
    /// The outline's thickness
    pub border: i32,
    /// The text's pixel size
    pub scale: i32,
    /// The text's top
    pub text_y: i32,
}

impl Layout {
    /// The battery is 3/8 of the width (and no taller than a third of the height), twice as wide as tall; the text's
    /// glyphs are about an eighth of the height, half a glyph under the battery.
    pub fn of(view_width: i32, view_height: i32) -> Self {
        let mut body_w = view_width * 3 / 8;
        let mut body_h = body_w / 2;
        if body_h > view_height / 3 {
            body_h = view_height / 3;
            body_w = body_h * 2;
        }
        let scale = (view_height / 60).max(1);
        let text_h = GLYPH_HEIGHT * scale;
        let gap = text_h / 2;
        let nub_w = (body_w / 16).max(2);
        let top = ((view_height - (body_h + gap + text_h)) / 2).max(0);
        let left = (view_width - body_w - nub_w) / 2;
        let nub_down = body_h * 3 / 10;
        let border = (body_h / 16).max(2);
        let inset = 2 * border;
        Self {
            body: Rect {
                x: left,
                y: top,
                w: body_w,
                h: body_h,
            },
            nub: Rect {
                x: left + body_w,
                y: top + nub_down,
                w: nub_w,
                h: body_h - 2 * nub_down,
            },
            fill_area: Rect {
                x: left + inset,
                y: top + inset,
                w: (body_w - 2 * inset).max(0),
                h: (body_h - 2 * inset).max(0),
            },
            border,
            scale,
            text_y: top + body_h + gap,
        }
    }
}

/// The text under the battery: "57%", or "?" while the level is unknown.
pub fn level_text(reading: &Reading) -> String {
    reading.level().map_or("?".into(), |n| format!("{n}%"))
}

/// The text's width in picture pixels at a scale (5 for each glyph, 1 between them).
pub fn text_width(text: &str, scale: i32) -> i32 {
    match text.len() as i32 {
        0 => 0,
        glyphs => glyphs * (GLYPH_WIDTH + 1) * scale - scale,
    }
}

/// None for a character that the font lacks.
pub fn glyph(character: u8) -> Option<&'static Glyph> {
    match character {
        b'0'..=b'9' => Some(&DIGITS[usize::from(character - b'0')]),
        b'%' => Some(&PERCENT),
        b'?' => Some(&QUESTION),
        _ => None,
    }
}

/// Draws text at (u, v); a character that the font lacks is left blank.
pub fn draw_text(canvas: &mut Canvas, u: i32, v: i32, text: &str, scale: i32, colour: u32) {
    let lefts = (u..).step_by(((GLYPH_WIDTH + 1) * scale) as usize);
    for (left, character) in lefts.zip(text.bytes()) {
        let Some(glyph) = glyph(character) else {
            continue;
        };
        for (row, bits) in (0..).zip(glyph) {
            for column in 0..GLYPH_WIDTH {
                if bits & (0x10 >> column) != 0 {
                    let dot = Rect {
                        x: left + column * scale,
                        y: v + row * scale,
                        w: scale,
                        h: scale,
                    };
                    canvas.fill(dot, colour);
                }
            }
        }
    }
}

/// The whole screen for a reading.
pub fn draw_charge_screen(canvas: &mut Canvas, reading: &Reading) {
    canvas.clear(BLACK);
    let layout = Layout::of(canvas.view_width(), canvas.view_height());
    let Layout { body, border, .. } = layout;
    // The outline: the outer rectangle in white, its inside black again.
    let inside = Rect {
        x: body.x + border,
        y: body.y + border,
        w: body.w - 2 * border,
        h: body.h - 2 * border,
    };
    canvas.fill(body, WHITE);
    canvas.fill(inside, BLACK);
    canvas.fill(layout.nub, WHITE);
    if let Some(percent) = reading.level().filter(|percent| *percent > 0) {
        let bar = Rect {
            w: (layout.fill_area.w * i32::from(percent) / 100).max(1),
            ..layout.fill_area
        };
        canvas.fill(bar, if percent <= LOW_PERCENT { RED } else { GREEN });
    }
    let text = level_text(reading);
    let left = (canvas.view_width() - text_width(&text, layout.scale)) / 2;
    draw_text(canvas, left, layout.text_y, &text, layout.scale, WHITE);
}
