// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The charge screen's picture (core/picture.rs) in a buffer in memory: the panel's rotation turned back so the picture
//! reads upright, the layout inside the picture, the text, the fill.

use crate::core::charge::Reading;
use crate::core::picture::{
    BLACK, Canvas, GREEN, Layout, RED, WHITE, draw_charge_screen, draw_text, glyph, level_text,
    text_width,
};

const PANEL_FIXTURE: &str = concat!(
    env!("CARGO_MANIFEST_DIR"),
    "/../../../linux/src/libthimsy-plane/tests/fixtures/panel_rotation.txt"
);

struct Buffer {
    width: i32,
    height: i32,
    stride: i32,
    pixels: Vec<u32>,
}

impl Buffer {
    fn new(width: i32, height: i32, stride: i32) -> Self {
        Self {
            width,
            height,
            stride,
            pixels: vec![0x1234_5678; (stride * height) as usize],
        }
    }

    fn canvas(&mut self, rotation: i32) -> Canvas<'_> {
        let (width, height, stride) = (self.width, self.height, self.stride);
        Canvas::new(&mut self.pixels, width, height, stride, rotation)
    }

    fn at(&self, x: i32, y: i32) -> u32 {
        self.pixels[(y * self.stride + x) as usize]
    }
}

fn level(percent: u8) -> Reading {
    Reading {
        battery_found: true,
        percent: Some(percent),
        status: b"Charging".to_vec(),
        online: true,
    }
}

#[test]
fn rotation_turns_the_picture_back_onto_the_buffer() {
    // The RG ARC-D: a 480x640 panel, rotation 90; the buffer is the 640x480 picture turned clockwise.
    let mut b = Buffer::new(480, 640, 480);
    let c = b.canvas(90);
    assert_eq!(c.view_width(), 640);
    assert_eq!(c.view_height(), 480);
    // The picture's top-left is the buffer's top-right (the panel's native right edge is the top).
    assert_eq!(c.to_buffer(0, 0), Some((479, 0)));
    assert_eq!(c.to_buffer(639, 0), Some((479, 639)));
    assert_eq!(c.to_buffer(0, 479), Some((0, 0)));
    assert_eq!(c.to_buffer(640, 0), None);
    assert_eq!(c.to_buffer(0, -1), None);

    let c180 = b.canvas(180);
    assert_eq!(c180.to_buffer(0, 0), Some((479, 639)));
    let c270 = b.canvas(270);
    assert_eq!(c270.view_width(), 640);
    assert_eq!(c270.to_buffer(0, 0), Some((0, 639)));
    assert_eq!(c270.to_buffer(639, 479), Some((479, 0)));
    // Any other value is no rotation.
    let c45 = b.canvas(45);
    assert_eq!(c45.rotation(), 0);
    assert_eq!(c45.view_width(), 480);
}

/// The anchor libthimsy-plane's tests share (tests/fixtures/panel_rotation.txt, docs/linux/global-shaders.md 4.2): each
/// "panel <name> <w> <h> <device-tree rotation> -> <env> <x> <y>" line says where the picture's top-left corner lands
/// in the panel buffer; device.json's panel.rotation is the device tree's value. <x> <y> is a corner point, so w or h
/// there is the last pixel's far edge.
#[test]
fn the_picture_corner_is_where_planes_fixture_says() {
    let fixture = std::fs::read_to_string(PANEL_FIXTURE).expect(PANEL_FIXTURE);
    let mut panels = 0;
    for line in fixture.lines() {
        let fields: Vec<_> = line.split_whitespace().collect();
        let ["panel", name, w, h, rotation, "->", _env, cx, cy, ..] = fields[..] else {
            continue;
        };
        let [w, h, rotation, cx, cy] = [w, h, rotation, cx, cy].map(|n| n.parse::<i32>().unwrap());
        panels += 1;
        let mut b = Buffer::new(w, h, w);
        let c = b.canvas(rotation);
        let (x, y) = c.to_buffer(0, 0).expect(name);
        assert_eq!(x, if cx == w { w - 1 } else { cx }, "{name}");
        assert_eq!(y, if cy == h { h - 1 } else { cy }, "{name}");
    }
    assert!(panels >= 2);
}

#[test]
fn every_picture_corner_lands_on_the_buffer_once() {
    for rotation in [0, 90, 180, 270] {
        let mut b = Buffer::new(6, 4, 8);
        let mut c = b.canvas(rotation);
        c.clear(0);
        for v in 0..c.view_height() {
            for u in 0..c.view_width() {
                c.put(u, v, 1 + (v * c.view_width() + u) as u32);
            }
        }
        let mut seen = [0; 24];
        for y in 0..4 {
            for x in 0..6 {
                let p = b.at(x, y);
                assert!(p >= 1, "{rotation}");
                assert!(p <= 24, "{rotation}");
                seen[p as usize - 1] += 1;
            }
        }
        for s in seen {
            assert_eq!(s, 1, "{rotation}");
        }
        // The stride's padding is left alone.
        assert_eq!(b.at(6, 0), 0x1234_5678);
    }
}

#[test]
fn the_battery_and_the_text_fit_the_picture() {
    for (w, h) in [(640, 480), (720, 720), (1280, 720), (320, 240), (480, 640)] {
        let l = Layout::of(w, h);
        assert!(l.body.x >= 0, "{w}x{h}");
        assert!(l.nub.x + l.nub.w <= w, "{w}x{h}");
        assert_eq!(l.nub.x, l.body.x + l.body.w);
        assert_eq!(l.body.w, 2 * l.body.h);
        assert!(l.body.h <= h / 3);
        assert!(l.fill_area.w > 0);
        assert!(l.fill_area.x > l.body.x);
        assert!(l.fill_area.x + l.fill_area.w < l.body.x + l.body.w);
        assert!(l.text_y > l.body.y + l.body.h);
        assert!(l.text_y + 7 * l.scale <= h, "{w}x{h}");
        assert!(l.scale >= 1);
        // "100%" fits across.
        assert!(text_width("100%", l.scale) <= w);
    }
}

#[test]
fn levels_and_the_question_mark() {
    assert_eq!(level_text(&level(57)), "57%");
    assert_eq!(level_text(&level(100)), "100%");
    assert_eq!(level_text(&level(0)), "0%");
    let unknown = Reading::default();
    assert_eq!(level_text(&unknown), "?");
    let mut no_level = level(50);
    no_level.percent = None;
    assert_eq!(level_text(&no_level), "?");
    assert_eq!(text_width("", 3), 0);
    assert_eq!(text_width("5", 1), 5);
    assert_eq!(text_width("57%", 2), 34); // 3 glyphs of 5, 2 gaps of 1, at 2x
    assert!(glyph(b'0').is_some());
    assert!(glyph(b'%').is_some());
    assert!(glyph(b'?').is_some());
    assert!(glyph(b'A').is_none());
}

#[test]
fn a_glyph_is_drawn_at_its_scale() {
    let mut b = Buffer::new(20, 20, 20);
    let mut c = b.canvas(0);
    c.clear(BLACK);
    draw_text(&mut c, 2, 3, "1", 2, WHITE);
    // '1' row 0 is 0x04: the middle column only, 2x2 at (2 + 2*2, 3).
    assert_eq!(b.at(6, 3), WHITE);
    assert_eq!(b.at(7, 4), WHITE);
    assert_eq!(b.at(4, 3), BLACK);
    assert_eq!(b.at(8, 3), BLACK);
    // Its last row is 0x0E: columns 1 to 3.
    assert_eq!(b.at(4, 3 + 12), WHITE);
    assert_eq!(b.at(9, 3 + 13), WHITE);
    assert_eq!(b.at(2, 3 + 12), BLACK);
}

#[test]
fn the_fill_follows_the_level() {
    let mut b = Buffer::new(640, 480, 640);
    let l = Layout::of(640, 480);
    let bar = l.fill_area;
    let mid_y = bar.y + bar.h / 2;
    draw_charge_screen(&mut b.canvas(0), &level(50));
    // The outline's left edge is white, the fill green to half the bar, black after it.
    assert_eq!(b.at(l.body.x, mid_y), WHITE);
    assert_eq!(b.at(bar.x, mid_y), GREEN);
    assert_eq!(b.at(bar.x + bar.w / 2 - 1, mid_y), GREEN);
    assert_eq!(b.at(bar.x + bar.w / 2 + 1, mid_y), BLACK);
    assert_eq!(b.at(l.nub.x, l.nub.y), WHITE);
    assert_eq!(b.at(0, 0), BLACK);

    draw_charge_screen(&mut b.canvas(0), &level(10));
    assert_eq!(b.at(bar.x, mid_y), RED);
    draw_charge_screen(&mut b.canvas(0), &level(100));
    assert_eq!(b.at(bar.x + bar.w - 1, mid_y), GREEN);
    let unknown = Reading::default();
    draw_charge_screen(&mut b.canvas(0), &unknown);
    assert_eq!(b.at(bar.x, mid_y), BLACK);
}

#[test]
fn turned_it_is_the_same_picture() {
    // Drawn on a 480x640 buffer at 90, each picture pixel equals the unturned 640x480 drawing's.
    let mut flat = Buffer::new(640, 480, 640);
    let mut turned = Buffer::new(480, 640, 480);
    draw_charge_screen(&mut flat.canvas(0), &level(73));
    draw_charge_screen(&mut turned.canvas(90), &level(73));
    for v in (0..480).step_by(7) {
        for u in (0..640).step_by(5) {
            let (x, y) = turned.canvas(90).to_buffer(u, v).unwrap();
            assert_eq!(turned.at(x, y), flat.at(u, v), "{u},{v}");
        }
    }
}
