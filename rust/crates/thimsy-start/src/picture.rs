// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project

//! What is on the start system's screen (linux/docs/update.md, "The start system"): the boot screen's picture with its
//! texts (nano/bootscreen/NanoBootStatus.h, kStartTexts), a bar with the percent, and a file's name. There is no font, only
//! the pack that nano-bootpack --start drew on the build machine for one screen size (nano/platform/linux/splash/
//! NanoBootPack.h has the file's layout, and the reader that Nano and thimsy-splash use). The two draw the same pixels.

/// The hint's key, in kStartTexts.
const HINT: &str = "hint";
/// kStartRows and kStartCharsRow: the rows of text under the logo, and the one that the characters were drawn in.
const ROWS: i32 = 4;
const CHARS_ROW: i32 = 1;

type Colour = [u8; 3];

/// NanoBootArt's, for a pack that is not there.
const BACKGROUND: Colour = [0x1a, 0x1a, 0x2e];
const TRACK: Colour = [0x3a, 0x3a, 0x55];
const BAR: Colour = [0xff; 3];

const HEADER: usize = 28;
const ENTRY: usize = 44;
const NAME: usize = 16;

/// A rectangle of the picture's pixels.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
struct Area {
    x: i32,
    y: i32,
    w: i32,
    h: i32,
}

impl Area {
    fn pixels(self) -> impl Iterator<Item = (i32, i32)> {
        (self.y..self.y + self.h).flat_map(move |y| (self.x..self.x + self.w).map(move |x| (x, y)))
    }

    fn is_empty(self) -> bool {
        self.w <= 0 || self.h <= 0
    }

    fn moved(self, dx: i32, dy: i32) -> Self {
        Self {
            x: self.x + dx,
            y: self.y + dy,
            ..self
        }
    }
}

/// One status line in one language, white: how much of each pixel it covers.
struct Strip {
    key: Vec<u8>,
    language: Vec<u8>,
    area: Area,
    at: usize,
}

pub struct Pack {
    data: Vec<u8>,
    width: i32,
    height: i32,
    background: Colour,
    /// The picture's part that is not the background, and where its pixels are.
    base: Area,
    base_at: usize,
    strips: Vec<Strip>,
}

fn u16_at(data: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([data[at], data[at + 1]])
}

fn u32_at(data: &[u8], at: usize) -> usize {
    usize::from(u16_at(data, at)) | usize::from(u16_at(data, at + 2)) << 16
}

fn name_at(data: &[u8], at: usize) -> Vec<u8> {
    let name = data[at..at + NAME].split(|c| *c == 0).next();
    name.unwrap_or_default().to_vec()
}

fn area_at(data: &[u8], at: usize) -> Area {
    let [x, y, w, h] = [0, 2, 4, 6].map(|i| u16_at(data, at + i).into());
    Area { x, y, w, h }
}

impl Pack {
    pub const MOST_BYTES: usize = 16 << 20;

    /// None when these are not the bytes of a whole, sound pack.
    pub fn parse(data: Vec<u8>) -> Option<Self> {
        if !(HEADER..=Self::MOST_BYTES).contains(&data.len())
            || !data.starts_with(b"THBP")
            || u16_at(&data, 4) != 1
        {
            return None;
        }
        let count = usize::from(u16_at(&data, 6));
        let [width, height] = [8, 10].map(|at| i32::from(u16_at(&data, at)));
        let body = HEADER + count * ENTRY;
        if width == 0 || height == 0 || body > data.len() {
            return None;
        }
        let inside = |area: Area| area.x + area.w <= width && area.y + area.h <= height;
        let holds = |at: usize, area: Area, bytes_per_pixel: usize| {
            let bytes = area.w as usize * area.h as usize * bytes_per_pixel;
            at >= body && at + bytes <= data.len()
        };
        let (base, base_at) = (area_at(&data, 16), u32_at(&data, 24));
        if !inside(base) || !(base.is_empty() || holds(base_at, base, 3)) {
            return None;
        }
        let strips = (0..count).map(|n| {
            let entry = HEADER + n * ENTRY;
            let strip = Strip {
                key: name_at(&data, entry),
                language: name_at(&data, entry + NAME),
                area: area_at(&data, entry + 2 * NAME),
                at: u32_at(&data, entry + 2 * NAME + 8),
            };
            let good = !strip.key.is_empty() && !strip.area.is_empty() && inside(strip.area);
            (good && holds(strip.at, strip.area, 1)).then_some(strip)
        });
        Some(Self {
            strips: strips.collect::<Option<_>>()?,
            background: [data[12], data[13], data[14]],
            width,
            height,
            base,
            base_at,
            data,
        })
    }

    /// The line in this language, or else in English.
    fn find(&self, key: &str, language: &str) -> Option<&Strip> {
        let lines = || self.strips.iter().filter(|line| line.key == key.as_bytes());
        lines()
            .find(|line| line.language == language.as_bytes())
            .or_else(|| lines().rfind(|line| line.language == b"en"))
    }

    fn character(&self, c: char) -> Option<&Strip> {
        self.find(&format!("c{c}"), "en")
    }

    /// From one row's baseline to the next (startRowHeight).
    fn row_height(&self) -> i32 {
        (self.width.min(self.height) as f32 * 0.036 * 1.4 + 0.5) as i32
    }
}

/// The screen's pixels as the panel scans them, 0xXXRRGGBB in memory order B, G, R, X.
pub struct Frame {
    pixels: Vec<u8>,
    width: i32,
    height: i32,
    /// The picture is turned clockwise by it: 0, 90, 180 or 270, as linux/src/libthimsy-plane's panel_rotation.txt has it.
    turn: i32,
}

impl Frame {
    /// Any other `turn` counts as 0.
    pub fn new(width: i32, height: i32, turn: i32) -> Self {
        Self {
            pixels: vec![0; width as usize * height as usize * 4],
            width,
            height,
            turn: if matches!(turn, 90 | 180 | 270) {
                turn
            } else {
                0
            },
        }
    }

    pub fn rows(&self) -> impl Iterator<Item = &[u8]> {
        self.pixels.chunks_exact(self.width as usize * 4)
    }

    /// The width and height that a picture for this screen has.
    pub fn picture_size(&self) -> (i32, i32) {
        if self.turn % 180 == 0 {
            (self.width, self.height)
        } else {
            (self.height, self.width)
        }
    }

    /// The pixel of the pack's picture, which stands in the middle of the screen. None outside the screen.
    fn at(&mut self, pack: &Pack, (x, y): (i32, i32)) -> Option<&mut [u8]> {
        let (width, height) = self.picture_size();
        // The halves of a pack that is larger than the screen are cut towards zero.
        let (x, y) = (x + (width - pack.width) / 2, y + (height - pack.height) / 2);
        if !(0..width).contains(&x) || !(0..height).contains(&y) {
            return None;
        }
        let (x, y) = match self.turn {
            90 => (self.width - 1 - y, x),
            180 => (self.width - 1 - x, self.height - 1 - y),
            270 => (y, self.height - 1 - x),
            _ => (x, y),
        };
        let at = (y as usize * self.width as usize + x as usize) * 4;
        Some(&mut self.pixels[at..at + 4])
    }

    fn fill(&mut self, pack: &Pack, area: Area, [r, g, b]: Colour) {
        for place in area.pixels() {
            if let Some(pixel) = self.at(pack, place) {
                pixel.copy_from_slice(&[b, g, r, 0xff]);
            }
        }
    }

    /// White over what is there, at the line's own place moved by dx and dy.
    fn overlay(&mut self, pack: &Pack, strip: &Strip, dx: i32, dy: i32) {
        let cover = &pack.data[strip.at..];
        for (place, cover) in strip.area.moved(dx, dy).pixels().zip(cover) {
            let cover = u32::from(*cover);
            if cover == 0 {
                continue;
            }
            if let Some(pixel) = self.at(pack, place) {
                for part in &mut pixel[..3] {
                    *part = ((255 * cover + u32::from(*part) * (255 - cover) + 127) / 255) as u8;
                }
            }
        }
    }

    /// A text in the bar's row, moved down by dy.
    fn write(&mut self, pack: &Pack, text: &str, x: i32, dy: i32) {
        for (strip, at) in run(pack, text).0 {
            self.overlay(pack, strip, x + at - strip.area.x, dy);
        }
    }

    /// The background, and the pack's picture without any line.
    fn paint(&mut self, pack: Option<&Pack>) {
        let [r, g, b] = pack.map_or(BACKGROUND, |pack| pack.background);
        for pixel in self.pixels.chunks_exact_mut(4) {
            pixel.copy_from_slice(&[b, g, r, 0xff]);
        }
        let Some(pack) = pack else { return };
        let colours = pack.data[pack.base_at.min(pack.data.len())..].chunks_exact(3);
        for (place, rgb) in pack.base.pixels().zip(colours) {
            if let Some(pixel) = self.at(pack, place) {
                pixel.copy_from_slice(&[rgb[2], rgb[1], rgb[0], 0xff]);
            }
        }
    }
}

/// How the characters of a text stand: each one's picture and its x, and the width of them all. A space, and what the pack
/// has no picture of, is a gap.
fn run<'a>(pack: &'a Pack, text: &str) -> (Vec<(&'a Strip, i32)>, i32) {
    let gap = (pack.row_height() / 14).max(1);
    let mut x = 0;
    let mut out = vec![];
    for c in text.chars() {
        if let Some(strip) = pack.character(c) {
            out.push((strip, x));
            x += strip.area.w + gap;
        } else {
            x += 4 * gap;
        }
    }
    (out, x)
}

/// What the screen shows.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct View {
    /// A key of kStartTexts.
    pub text: &'static str,
    /// 0 to 100, with the bar and the hint.
    pub percent: Option<u32>,
    /// The name of a file to copy.
    pub file: String,
}

/// The whole screen. `language` is a translation file's code (locale.rs).
pub fn paint(pack: Option<&Pack>, frame: &mut Frame, language: &str, view: &View) {
    frame.paint(pack);
    let Some(pack) = pack else { return };
    let hint = view.percent.map(|_| HINT);
    for key in [Some(view.text), hint].into_iter().flatten() {
        if let Some(strip) = pack.find(key, language) {
            frame.overlay(pack, strip, 0, 0);
        }
    }
    let row = pack.row_height();
    if let Some(percent) = view.percent {
        let percent = percent.min(100) as i32;
        // The bar is as high as a digit's middle third and level with it.
        let digit = pack.character('0').map(|strip| strip.area);
        let digit = digit.unwrap_or_default();
        let (w, h) = (pack.width.min(pack.height) / 2, (digit.h / 3).max(2));
        let bar = Area {
            x: (pack.width - w) / 2,
            y: digit.y + (digit.h - h) / 2,
            w,
            h,
        };
        frame.write(pack, &format!("{percent} %"), bar.x + w + row / 2, 0);
        frame.fill(pack, bar, TRACK);
        let done = w * percent / 100;
        frame.fill(pack, Area { w: done, ..bar }, BAR);
    }
    let x = (pack.width - run(pack, &view.file).1) / 2;
    frame.write(pack, &view.file, x, (ROWS - 1 - CHARS_ROW) * row);
}

#[cfg(test)]
mod tests {
    use super::*;

    const BG: u32 = 0xff1a_1a2e;
    const WHITE: u32 = 0xffff_ffff;
    const RED: u32 = 0xffff_0000;
    const TRACK_PIXEL: u32 = 0xff3a_3a55;
    const TURNS: [i32; 4] = [0, 90, 180, 270];

    fn area(x: i32, y: i32, w: i32, h: i32) -> Area {
        Area { x, y, w, h }
    }

    /// The layout of NanoBootPack.h. The base's pixels are all red.
    fn bytes(size: (i32, i32), base: Area, lines: &[(&str, &str, Area, u8)]) -> Vec<u8> {
        let mut head = b"THBP".to_vec();
        let mut body = [0xff, 0, 0].repeat((base.w * base.h) as usize);
        let start = HEADER + lines.len() * ENTRY;
        let put = |out: &mut Vec<u8>, numbers: &[i32]| {
            out.extend(numbers.iter().flat_map(|n| (*n as u16).to_le_bytes()));
        };
        put(&mut head, &[1, lines.len() as i32, size.0, size.1]);
        head.extend([0x1a, 0x1a, 0x2e, 0]);
        put(&mut head, &[base.x, base.y, base.w, base.h]);
        head.extend((start as u32).to_le_bytes());
        for (key, language, area, cover) in lines {
            for name in [key, language] {
                let mut padded = name.as_bytes().to_vec();
                padded.resize(NAME, 0);
                head.extend(padded);
            }
            put(&mut head, &[area.x, area.y, area.w, area.h]);
            head.extend(((start + body.len()) as u32).to_le_bytes());
            body.extend(vec![*cover; (area.w * area.h) as usize]);
        }
        [head, body].concat()
    }

    /// An 8 x 6 picture: red at (2, 1) and (3, 1), and lines at y 4: "a" white at x 1 and 2 (German: x 5), "b" half covered
    /// at x 6.
    fn small() -> Vec<u8> {
        bytes(
            (8, 6),
            area(2, 1, 2, 1),
            &[
                ("a", "en", area(1, 4, 2, 1), 255),
                ("a", "de", area(5, 4, 1, 1), 255),
                ("b", "en", area(6, 4, 1, 1), 128),
            ],
        )
    }

    /// A 100 x 80 picture with "check" and the hint as short lines, and each character two pixels wide and six high.
    fn start_pack() -> Pack {
        let characters = "0123456789%abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-_+";
        let keys: Vec<String> = characters.chars().map(|c| format!("c{c}")).collect();
        let mut lines = vec![
            ("check", "en", area(40, 34, 3, 1), 255),
            ("check", "de", area(50, 34, 1, 1), 255),
            (HINT, "en", area(40, 50, 1, 1), 255),
        ];
        lines.extend(
            keys.iter()
                .map(|key| (&key[..], "en", area(10, 40, 2, 6), 255)),
        );
        Pack::parse(bytes((100, 80), Area::default(), &lines)).unwrap()
    }

    fn view(percent: Option<u32>, file: &str) -> View {
        View {
            text: "check",
            percent,
            file: file.into(),
        }
    }

    impl Frame {
        /// As the panel scans it.
        fn scanned(&self, x: i32, y: i32) -> u32 {
            let at = ((y * self.width + x) * 4) as usize;
            u32::from_le_bytes(self.pixels[at..at + 4].try_into().unwrap())
        }

        /// The picture's pixel (u, v) where panel_rotation.txt's convention puts it: turned clockwise.
        fn picture(&self, u: i32, v: i32) -> u32 {
            let (w, h) = (self.width, self.height);
            match self.turn {
                90 => self.scanned(w - 1 - v, u),
                180 => self.scanned(w - 1 - u, h - 1 - v),
                270 => self.scanned(v, h - 1 - u),
                _ => self.scanned(u, v),
            }
        }

        fn count(&self, colour: u32) -> usize {
            let pixels = self.pixels.chunks(4);
            pixels
                .filter(|pixel| **pixel == colour.to_le_bytes())
                .count()
        }
    }

    /// A screen that the picture fills in this turn.
    fn screen(w: i32, h: i32, turn: i32) -> Frame {
        let (w, h) = if turn % 180 == 0 { (w, h) } else { (h, w) };
        Frame::new(w, h, turn)
    }

    fn started(turn: i32, language: &str, view: &View) -> Frame {
        let mut frame = screen(100, 80, turn);
        paint(Some(&start_pack()), &mut frame, language, view);
        frame
    }

    #[test]
    fn the_picture_in_every_turn() {
        let pack = Pack::parse(small()).unwrap();
        let show = |text, language: &str, frame: &mut Frame| {
            let view = View {
                text,
                ..View::default()
            };
            paint(Some(&pack), frame, language, &view);
        };
        for turn in TURNS {
            let mut frame = screen(8, 6, turn);
            show("a", "en", &mut frame);
            for (x, y) in area(0, 0, 8, 6).pixels() {
                let want = match (x, y) {
                    (2 | 3, 1) => RED,
                    (1 | 2, 4) => WHITE,
                    _ => BG,
                };
                assert_eq!(frame.picture(x, y), want, "{turn}: {x}, {y}");
            }
            // The language's own line, and the English one for a language without.
            show("a", "de", &mut frame);
            assert_eq!((frame.picture(5, 4), frame.picture(1, 4)), (WHITE, BG));
            show("a", "fr", &mut frame);
            assert_eq!((frame.picture(5, 4), frame.picture(1, 4)), (BG, WHITE));
            // Half covered, and a line that is not there.
            show("b", "en", &mut frame);
            assert_eq!(frame.picture(6, 4), 0xff8d_8d97);
            show("none", "en", &mut frame);
            assert_eq!(frame.count(WHITE), 0);
            assert_eq!(frame.count(RED), 2);
        }
        // Another number is no turn.
        assert_eq!(Frame::new(8, 6, 45).turn, 0);
    }

    #[test]
    fn on_a_larger_and_on_a_smaller_screen() {
        let pack = Pack::parse(small()).unwrap();
        let view = View {
            text: "a",
            ..View::default()
        };
        for turn in TURNS {
            let mut large = screen(12, 10, turn);
            paint(Some(&pack), &mut large, "en", &view);
            assert_eq!((large.picture(4, 3), large.picture(3, 6)), (RED, WHITE));
            assert_eq!(large.count(BG), 12 * 10 - 4);
            let mut small = screen(4, 2, turn);
            paint(Some(&pack), &mut small, "en", &view); // the rows 2 and 3, the columns 2 to 5
            assert_eq!(small.count(BG), 8);
        }
    }

    #[test]
    fn packs_that_are_refused() {
        let good = small();
        assert!(Pack::parse(good.clone()).is_some());
        for length in 0..good.len() {
            assert!(Pack::parse(good[..length].to_vec()).is_none(), "{length}");
        }
        for (at, byte) in [
            (0, b'X'),                   // the magic
            (4, 2),                      // another version
            (7, 1),                      // more lines than there is room for
            (8, 0),                      // no width
            (10, 0),                     // no height
            (16, 7),                     // the base beside the picture
            (27, 1),                     // its pixels behind the end
            (24, 0),                     // and in the header
            (HEADER, 0),                 // a line without a name
            (HEADER + 2 * NAME, 7),      // one beside the picture
            (HEADER + 2 * NAME + 4, 0),  // an empty one
            (HEADER + 2 * NAME + 11, 1), // one behind the end
        ] {
            let mut bad = good.clone();
            bad[at] = byte;
            assert!(Pack::parse(bad).is_none(), "{at}");
        }
        let mut large = good;
        large.resize(Pack::MOST_BYTES + 1, 0);
        assert!(Pack::parse(large).is_none());
    }

    #[test]
    fn the_bar_and_the_percent_in_every_turn() {
        for turn in TURNS {
            let b = started(turn, "en", &view(Some(50), ""));
            // Half of the shorter side wide, centred, two high, level with the digits.
            for (x, y, want) in [
                (30, 42, WHITE),
                (49, 43, WHITE),
                (50, 42, TRACK_PIXEL),
                (69, 43, TRACK_PIXEL),
                (70, 42, BG),
                (50, 41, BG),
                (40, 34, WHITE), // the step's name
                (40, 50, WHITE), // "Do not switch off"
            ] {
                assert_eq!(b.picture(x, y), want, "{turn}: {x}, {y}");
            }
            assert_eq!(b.count(WHITE), 3 + 1 + 20 * 2 + 3 * 12); // and "50 %"
        }
    }

    #[test]
    fn from_nothing_to_all() {
        let mut b = started(0, "en", &view(Some(0), ""));
        assert_eq!(b.count(TRACK_PIXEL), 80);
        paint(Some(&start_pack()), &mut b, "en", &view(Some(100), ""));
        assert_eq!(b.count(TRACK_PIXEL), 0);
        assert_eq!(b.scanned(69, 43), WHITE);
        paint(Some(&start_pack()), &mut b, "en", &view(Some(7), "")); // the picture is new each time
        assert_eq!(b.scanned(33, 42), TRACK_PIXEL);
    }

    #[test]
    fn a_text_alone_in_the_language() {
        let b = started(0, "de", &view(None, ""));
        assert_eq!(b.count(WHITE), 1);
        assert_eq!(b.scanned(50, 34), WHITE);
    }

    #[test]
    fn a_files_name_under_the_text() {
        let b = started(0, "en", &view(None, "a-1.tar"));
        assert_eq!(b.count(WHITE), 3 + 7 * 12);
        let row = 40 + (ROWS - 1 - CHARS_ROW) * start_pack().row_height();
        let white: Vec<i32> = (0..100).filter(|x| b.scanned(*x, row) == WHITE).collect();
        let ends = white[0] + white[white.len() - 1];
        assert!((97..=103).contains(&ends), "not in the middle: {white:?}");
        // One that is wider than the screen loses its ends.
        let wide = started(0, "en", &view(None, &"x".repeat(200)));
        assert_eq!(
            (wide.scanned(0, row), wide.scanned(99, row)),
            (WHITE, WHITE)
        );
    }

    #[test]
    fn without_its_picture_it_is_plain() {
        let mut b = screen(100, 80, 0);
        paint(None, &mut b, "en", &view(Some(50), ""));
        assert_eq!(b.count(BG), 100 * 80);
    }
}
