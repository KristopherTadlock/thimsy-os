// Copyright (C) 2003 ANEVIA
// Copyright (C) 2003-2009 VLC authors and VideoLAN
// Copyright (C) 2026 The Thimsy OS Project
// Authors: Gildas Bazin, Damien Lucas, Laurent Aimar, Jean-Paul Saman, Derk-Jan Hartman, Simon Hailes
// SPDX-License-Identifier: LGPL-2.1-or-later

//! The decoder: segments in, the page's picture after each PES out. Translated in part from VLC's
//! modules/codec/dvbsub.c.

use std::sync::atomic::{AtomicBool, Ordering};

use super::{Region, Rgba};

/// What a file may ask for. A region is a part of the picture (up to 3840x2160), and those of a page do not overlap; the
/// subtitles of a long film take some tens of megabytes at most.
const LARGEST_SIDE: usize = 4096;
/// All regions together.
const MOST_PIXELS: usize = 3840 * 2160;
const MOST_TIMELINE_BYTES: usize = 64 << 20;

/// Bits, most significant first. Past the end they are zeros.
#[derive(Clone)]
struct Bits<'a> {
    bytes: &'a [u8],
    at: usize,
}

impl<'a> Bits<'a> {
    fn new(bytes: &'a [u8]) -> Self {
        Self { bytes, at: 0 }
    }

    /// The whole bytes that were not read yet.
    fn rest(&self) -> &'a [u8] {
        self.bytes.get(self.at.div_ceil(8)..).unwrap_or_default()
    }

    fn left(&self) -> usize {
        self.rest().len()
    }

    fn is_over(&self) -> bool {
        self.at / 8 >= self.bytes.len()
    }

    /// Up to 25 bits.
    fn read(&mut self, count: usize) -> usize {
        let byte = |i: usize| u32::from(self.bytes.get(self.at / 8 + i).copied().unwrap_or(0));
        let four = byte(0) << 24 | byte(1) << 16 | byte(2) << 8 | byte(3);
        let value = four << (self.at % 8) >> (32 - count);
        self.at += count;
        value as usize
    }

    fn flag(&mut self) -> bool {
        self.read(1) != 0
    }

    fn skip(&mut self, count: usize) {
        self.at += count;
    }

    fn skip_bytes(&mut self, count: usize) {
        self.at += count * 8;
    }

    /// On to the next whole byte.
    fn align(&mut self) {
        self.at = self.at.next_multiple_of(8);
    }
}

#[derive(Clone)]
struct Clut {
    id: usize,
    version: usize,
    four: [Rgba; 4],
    sixteen: [Rgba; 16],
    all: Box<[Rgba; 256]>,
}

struct Object {
    id: usize,
    x: usize,
    y: usize,
}

/// How many bits a pixel of a region has. The numbers that are none of the three count as eight.
#[derive(Clone, Copy, PartialEq)]
enum Depth {
    Two,
    Four,
    Eight,
}

/// A region as the stream builds it: palette indexes.
struct Canvas {
    id: usize,
    version: Option<usize>,
    width: usize,
    height: usize,
    depth: Depth,
    clut: usize,
    pixels: Vec<u8>,
    objects: Vec<Object>,
}

struct Placed {
    region: usize,
    x: i32,
    y: i32,
}

struct Page {
    version: usize,
    /// In seconds; 0: none.
    timeout: usize,
    regions: Vec<Placed>,
}

/// The canvas that the regions are placed on, and the window in it.
struct Display {
    version: Option<usize>,
    width: i32,
    height: i32,
    x: i32,
    y: i32,
}

/// The page as it was after one PES. Without regions it clears the screen.
pub struct DisplaySet {
    pub time: f64,
    /// When it goes even if no other set comes; None without a time-out.
    pub until: Option<f64>,
    pub regions: Vec<Region>,
}

impl DisplaySet {
    /// What it takes of the timeline's memory: its numbers and its pictures.
    fn bytes(&self) -> usize {
        const SET: usize = 40;
        const REGION: usize = 88;
        let regions = self.regions.iter();
        SET + regions
            .map(|r| REGION + r.palette.len() * 4 + r.runs.len())
            .sum::<usize>()
    }
}

/// Segment types (EN 300 743 table 2). Others say nothing here: the end of a set, stuffing, colours of 10 bits.
mod segment {
    pub const PAGE: usize = 0x10;
    pub const REGION: usize = 0x11;
    pub const CLUT: usize = 0x12;
    pub const OBJECT: usize = 0x13;
    pub const DISPLAY: usize = 0x14;
}

/// The page composition state (7.2.1 table 3) that begins a new epoch.
const STATE_CHANGE: usize = 2;

/// One for each stream; it gets PES payloads with their times.
pub struct Decoder<'a> {
    /// The track's own page number and the one it may share, or below 0 for all.
    pages: [i32; 2],
    stop: &'a AtomicBool,
    sets: Vec<DisplaySet>,
    /// Bytes of the sets so far.
    held: usize,
    page: Option<Page>,
    display: Display,
    default_clut: Clut,
    canvases: Vec<Canvas>,
    cluts: Vec<Clut>,
}

impl<'a> Decoder<'a> {
    pub fn new(pages: [i32; 2], stop: &'a AtomicBool) -> Self {
        Self {
            pages,
            stop,
            sets: Vec::new(),
            held: 0,
            page: None,
            display: Display {
                version: None,
                width: 720,
                height: 576,
                x: 0,
                y: 0,
            },
            default_clut: default_clut(),
            canvases: Vec::new(),
            cluts: Vec::new(),
        }
    }

    /// Nothing more is wanted: cancelled, or the timeline has all the memory it may have.
    pub fn is_done(&self) -> bool {
        self.held > MOST_TIMELINE_BYTES || self.stop.load(Ordering::Relaxed)
    }

    #[cfg(test)]
    pub fn pixels(&self) -> usize {
        self.canvases.iter().map(|c| c.pixels.len()).sum()
    }

    pub fn into_sets(self) -> Vec<DisplaySet> {
        self.sets
    }

    /// One PES payload, from its data_identifier on. The page as it is after it goes to the sets.
    pub fn decode(&mut self, payload: &[u8], time: f64) {
        // data_identifier, subtitle_stream_id
        let Some(mut rest) = payload.strip_prefix(&[0x20, 0x00]) else {
            return;
        };
        let mut news = false;
        while !self.is_done() {
            // One that is cut off ends it: the rest of the PES is not there.
            let Some((&[0x0f, kind, page_high, page_low, size_high, size_low], behind)) =
                rest.split_first_chunk()
            else {
                break;
            };
            let size = u16::from_be_bytes([size_high, size_low]);
            let Some((segment, behind)) = behind.split_at_checked(size.into()) else {
                break;
            };
            rest = behind;
            let page = u16::from_be_bytes([page_high, page_low]);
            news |= self.segment(kind.into(), page.into(), segment);
        }
        // Not only a new page version counts: regions, colours and objects can change under the same one.
        if news && let Some(page) = &self.page {
            let until = (page.timeout > 0).then_some(time + page.timeout as f64);
            let regions = self.render(page);
            self.add(DisplaySet {
                time,
                until,
                regions,
            });
        }
    }

    fn add(&mut self, set: DisplaySet) {
        // One set in several PES: the later has all of it.
        if let Some(last) = self.sets.pop_if(|last| last.time == set.time) {
            self.held = self.held.saturating_sub(last.bytes());
        }
        if let Some(last) = self.sets.last_mut()
            && last.time <= set.time
            && last.until.is_none_or(|until| set.time <= until)
            && last.regions == set.regions
        {
            // Sent again for those who tuned in later.
            last.until = last.until.zip(set.until).map(|(a, b)| a.max(b));
            return;
        }
        self.held += set.bytes();
        self.sets.push(set);
    }

    /// Whether the segment says something of the page's picture.
    fn segment(&mut self, kind: usize, page: i32, bytes: &[u8]) -> bool {
        let [own, shared] = self.pages;
        // Another language, unless it is the page they share: objects and colours. stream::program_of sees to it that this
        // is no language's own. Which regions show, and where, is never said there.
        if own >= 0 && page != own && (page != shared || kind == segment::PAGE) {
            return false;
        }
        let bits = Bits::new(bytes);
        match kind {
            segment::PAGE => self.page_composition(bits),
            segment::REGION => self.region_composition(bits),
            segment::CLUT => self.clut_definition(bits),
            segment::OBJECT => self.object_data(bytes),
            segment::DISPLAY => {
                self.display_definition(bits);
                false
            }
            _ => false,
        }
    }

    // Each of these reads one segment; false when it is too short to be one.

    fn page_composition(&mut self, mut bits: Bits) -> bool {
        if bits.left() < 2 {
            return false;
        }
        let timeout = bits.read(8);
        let version = bits.read(4);
        let state = bits.read(2);
        bits.skip(2); // reserved
        if state == STATE_CHANGE {
            // The end of an epoch.
            self.cluts.clear();
            self.canvases.clear();
            self.page = None;
        }
        if self
            .page
            .as_ref()
            .is_some_and(|page| page.version == version)
        {
            return true; // the same page again
        }
        let mut regions: Vec<Placed> = Vec::new();
        while bits.left() >= 6 {
            let region = bits.read(8);
            bits.skip(8); // reserved
            let (x, y) = (bits.read(16) as i32, bits.read(16) as i32);
            if regions.iter().all(|other| other.region != region) {
                regions.push(Placed { region, x, y });
            }
        }
        self.page = Some(Page {
            version,
            timeout,
            regions,
        });
        true
    }

    fn region_composition(&mut self, mut bits: Bits) -> bool {
        if bits.left() < 10 {
            return false;
        }
        let id = bits.read(8);
        let version = bits.read(4);
        let place = self.canvases.iter().position(|c| c.id == id);
        if place.is_some_and(|i| self.canvases[i].version == Some(version)) {
            return true;
        }
        let mut fill = bits.flag();
        bits.skip(3); // reserved
        let (mut width, mut height) = (bits.read(16), bits.read(16));
        bits.skip(3); // the level of compatibility
        let depth = match bits.read(3) {
            1 => Depth::Two,
            2 => Depth::Four,
            _ => Depth::Eight,
        };
        bits.skip(2); // reserved
        let clut = bits.read(8);
        let background = [bits.read(8), bits.read(4), bits.read(2)];
        bits.skip(2); // reserved

        // One that no screen could show is left out.
        let others = self
            .canvases
            .iter()
            .filter(|c| c.id != id)
            .map(|c| c.pixels.len());
        if width > LARGEST_SIDE
            || height > LARGEST_SIDE
            || others.sum::<usize>() + width * height > MOST_PIXELS
        {
            (width, height) = (0, 0);
        }
        let place = place.unwrap_or_else(|| {
            self.canvases.push(Canvas {
                id,
                version: None,
                width: 0,
                height: 0,
                depth,
                clut,
                pixels: Vec::new(),
                objects: Vec::new(),
            });
            self.canvases.len() - 1
        });
        let canvas = &mut self.canvases[place];
        if (canvas.width, canvas.height) != (width, height) {
            canvas.pixels = vec![0; width * height];
            fill = true;
        }
        if fill {
            let [eight, four, two] = background;
            canvas.pixels.fill(match depth {
                Depth::Two => two,
                Depth::Four => four,
                Depth::Eight => eight,
            } as u8);
        }
        canvas.version = Some(version);
        canvas.width = width;
        canvas.height = height;
        canvas.depth = depth;
        canvas.clut = clut;
        canvas.objects.clear();
        // 6 or 8 bytes each.
        while bits.left() >= 6 {
            let id = bits.read(16);
            let kind = bits.read(2);
            bits.skip(2); // provider
            let x = bits.read(12);
            bits.skip(4); // reserved
            let y = bits.read(12);
            if matches!(kind, 1 | 2) {
                bits.skip(16); // characters: the pixel codes of the letters and what is behind them
            }
            canvas.objects.push(Object { id, x, y });
        }
        true
    }

    fn clut_definition(&mut self, mut bits: Bits) -> bool {
        if bits.left() < 2 {
            return false;
        }
        let id = bits.read(8);
        let version = bits.read(4);
        let place = self.cluts.iter().position(|c| c.id == id);
        if place.is_some_and(|i| self.cluts[i].version == version) {
            return true;
        }
        // A new version begins with the default colours.
        let mut clut = Clut {
            id,
            version,
            ..self.default_clut.clone()
        };
        bits.skip(4); // reserved
        while bits.left() >= 4 {
            let entry = bits.read(8);
            let kinds = bits.read(3);
            bits.skip(4);
            let full = bits.flag();
            if full && bits.left() < 4 {
                break;
            }
            let [y, cr, cb, t] = if full {
                [bits.read(8), bits.read(8), bits.read(8), bits.read(8)]
            } else {
                [
                    bits.read(6) << 2,
                    bits.read(4) << 4,
                    bits.read(4) << 4,
                    bits.read(2) << 6,
                ]
            };
            let colour = colour_of(y, cr, cb, t);
            if kinds & 4 != 0 && entry < 4 {
                clut.four[entry] = colour;
            }
            if kinds & 2 != 0 && entry < 16 {
                clut.sixteen[entry] = colour;
            }
            if kinds & 1 != 0 {
                clut.all[entry] = colour;
            }
        }
        match place {
            Some(i) => self.cluts[i] = clut,
            None => self.cluts.push(clut),
        }
        true
    }

    /// The canvas holds until another one is defined: it need not come with every set.
    fn display_definition(&mut self, mut bits: Bits) {
        if bits.left() < 5 {
            return;
        }
        let version = Some(bits.read(4));
        if self.display.version == version {
            return;
        }
        let windowed = bits.flag();
        if windowed && bits.left() < 12 {
            return;
        }
        bits.skip(3); // reserved
        let (width, height) = (bits.read(16) as i32 + 1, bits.read(16) as i32 + 1);
        let (mut x, mut y) = (0, 0);
        if windowed {
            x = bits.read(16) as i32;
            bits.skip(16); // its right edge
            y = bits.read(16) as i32;
        }
        self.display = Display {
            version,
            width,
            height,
            x,
            y,
        };
    }

    fn object_data(&mut self, bytes: &[u8]) -> bool {
        let Some((
            &[
                id_high,
                id_low,
                flags,
                top_high,
                top_low,
                bottom_high,
                bottom_low,
            ],
            fields,
        )) = bytes.split_first_chunk()
        else {
            return false;
        };
        // Characters (method 1) are not produced by typical encoders and are not drawn here.
        if flags >> 2 & 3 != 0 {
            return false;
        }
        let id = usize::from(u16::from_be_bytes([id_high, id_low]));
        let top = usize::from(u16::from_be_bytes([top_high, top_low]));
        let bottom = usize::from(u16::from_be_bytes([bottom_high, bottom_low]));
        let Some((top, bottom)) = fields.get(..top + bottom).map(|both| both.split_at(top)) else {
            return false;
        };
        // Without rows of its own the lower field has the upper one's.
        let bottom = if bottom.is_empty() { top } else { bottom };
        let (held, stop) = (self.held, self.stop);
        let done = || held > MOST_TIMELINE_BYTES || stop.load(Ordering::Relaxed);
        let mut used = false;
        for canvas in &mut self.canvases {
            for i in 0..canvas.objects.len() {
                let Object { id: this, x, y } = canvas.objects[i];
                if this != id {
                    continue;
                }
                if done() {
                    return used;
                }
                used = true;
                canvas.draw(x, y, top);
                canvas.draw(x, y + 1, bottom);
            }
        }
        used
    }

    /// The page as regions of their own; one of which nothing can be seen is left out.
    fn render(&self, page: &Page) -> Vec<Region> {
        let region = |placed: &Placed| {
            let canvas = self.canvases.iter().find(|c| c.id == placed.region)?;
            if canvas.pixels.is_empty() {
                return None;
            }
            // Without the CLUT that is asked for, the default one of the standard.
            let clut = self
                .cluts
                .iter()
                .find(|c| c.id == canvas.clut)
                .unwrap_or(&self.default_clut);
            let palette: &[Rgba] = match canvas.depth {
                Depth::Two => &clut.four,
                Depth::Four => &clut.sixteen,
                Depth::Eight => &*clut.all,
            };
            Some(Region {
                x: self.display.x + placed.x,
                y: self.display.y + placed.y,
                width: canvas.width as i32,
                height: canvas.height as i32,
                canvas_width: self.display.width,
                canvas_height: self.display.height,
                runs: pack(&canvas.pixels, palette)?,
                palette: palette.to_vec(),
                ..Region::default()
            })
        };
        page.regions.iter().filter_map(region).collect()
    }
}

/// The pixels as runs of colours. None when none of them can be seen.
fn pack(pixels: &[u8], palette: &[Rgba]) -> Option<Vec<u8>> {
    let small = palette.len() <= 16;
    let longest = if small { 16 } else { 256 };
    let mut visible = false;
    let mut runs = Vec::new();
    for same in pixels.chunk_by(|a, b| a == b) {
        let colour = if usize::from(same[0]) < palette.len() {
            same[0]
        } else {
            0
        };
        visible |= palette[usize::from(colour)][3] != 0;
        for run in same.chunks(longest) {
            let length = (run.len() - 1) as u8;
            if small {
                runs.push(length << 4 | colour);
            } else {
                runs.extend_from_slice(&[length, colour]);
            }
        }
    }
    runs.shrink_to_fit();
    visible.then_some(runs)
}

/// What a run of pixels is in one of the three codings.
enum Run {
    Pixels(usize, usize),
    /// A code that stands for nothing.
    Nothing,
    End,
}

impl Canvas {
    /// One field of an object, every second row from `y` on.
    fn draw(&mut self, x: usize, y: usize, field: &[u8]) {
        if x >= self.width {
            return;
        }
        let mut rows = self.pixels.chunks_exact_mut(self.width).skip(y).step_by(2);
        let Some(mut row) = rows.next() else {
            return;
        };
        let mut bits = Bits::new(field);
        let mut at = 0;
        while !bits.is_over() {
            match bits.read(8) {
                0x10 => pixels(&mut bits, &mut row[x..], &mut at, run_of_two),
                0x11 => pixels(&mut bits, &mut row[x..], &mut at, run_of_four),
                0x12 => pixels(&mut bits, &mut row[x..], &mut at, run_of_eight),
                // Tables that map a colour of few bits to one of more: the numbers are taken as they are.
                0x20 => bits.skip_bytes(2),
                0x21 => bits.skip_bytes(4),
                0x22 => bits.skip_bytes(16),
                // The end of the line.
                0xf0 => {
                    let Some(next) = rows.next() else {
                        return;
                    };
                    (row, at) = (next, 0);
                }
                _ => {}
            }
        }
    }
}

/// One string of pixel codes into a row from `at` on. A run that does not fit ends it.
fn pixels(bits: &mut Bits, row: &mut [u8], at: &mut usize, run: fn(&mut Bits) -> Run) {
    while !bits.is_over() {
        match run(bits) {
            Run::End => break,
            Run::Nothing => {}
            Run::Pixels(count, colour) => {
                let Some(to) = row.get_mut(*at..*at + count) else {
                    break;
                };
                to.fill(colour as u8);
                *at += count;
            }
        }
    }
    bits.align();
}

fn run_of_two(bits: &mut Bits) -> Run {
    let colour = bits.read(2);
    if colour != 0 {
        return Run::Pixels(1, colour);
    }
    if bits.flag() {
        return Run::Pixels(3 + bits.read(3), bits.read(2));
    }
    if bits.flag() {
        return Run::Pixels(1, 0);
    }
    match bits.read(2) {
        0 => Run::End,
        1 => Run::Pixels(2, 0),
        2 => Run::Pixels(12 + bits.read(4), bits.read(2)),
        _ => Run::Pixels(29 + bits.read(8), bits.read(2)),
    }
}

fn run_of_four(bits: &mut Bits) -> Run {
    let colour = bits.read(4);
    if colour != 0 {
        return Run::Pixels(1, colour);
    }
    if !bits.flag() {
        return match bits.read(3) {
            0 => Run::End,
            count => Run::Pixels(2 + count, 0),
        };
    }
    if !bits.flag() {
        return Run::Pixels(4 + bits.read(2), bits.read(4));
    }
    match bits.read(2) {
        0 => Run::Pixels(1, 0),
        1 => Run::Pixels(2, 0),
        2 => Run::Pixels(9 + bits.read(4), bits.read(4)),
        _ => Run::Pixels(25 + bits.read(8), bits.read(4)),
    }
}

fn run_of_eight(bits: &mut Bits) -> Run {
    let colour = bits.read(8);
    if colour != 0 {
        return Run::Pixels(1, colour);
    }
    let coloured = bits.flag();
    match (bits.read(7), coloured) {
        (0, false) => Run::End,
        (count, false) => Run::Pixels(count, 0),
        (count, true) => match (count, bits.read(8)) {
            (0, _) => Run::Nothing,
            (count, colour) => Run::Pixels(count, colour),
        },
    }
}

/// The CLUTs of section 10, given there as RGB. Colour 0 is transparent in each.
fn default_clut() -> Clut {
    let on = |i: usize, bit: usize, value: u8| if i & bit != 0 { value } else { 0 };
    let four = [
        [0; 4],
        [255, 255, 255, 255],
        [0, 0, 0, 255],
        [127, 127, 127, 255],
    ];
    let sixteen = std::array::from_fn(|i| match i {
        0 => [0; 4],
        i => {
            let value = if i < 8 { 255 } else { 127 };
            [on(i, 1, value), on(i, 2, value), on(i, 4, value), 255]
        }
    });
    let all = std::array::from_fn(|i| match i {
        0 => [0; 4],
        i @ 1..8 => [on(i, 1, 255), on(i, 2, 255), on(i, 4, 255), 63],
        i => {
            let (upper, eighth) = (i & 0x80 != 0, i & 0x08 != 0);
            let base = if upper && !eighth { 127 } else { 0 };
            let (low, high) = if upper { (43, 85) } else { (85, 170) };
            let part = |bit: usize| base + on(i, bit, low) + on(i, bit << 4, high);
            [
                part(1),
                part(2),
                part(4),
                if !upper && eighth { 127 } else { 255 },
            ]
        }
    });
    Clut {
        id: 0,
        version: usize::MAX,
        four,
        sixteen,
        all: Box::new(all),
    }
}

/// BT.601 video levels as RGB with straight alpha.
fn colour_of(y: usize, cr: usize, cb: usize, transparency: usize) -> Rgba {
    if y == 0 {
        return [0; 4]; // wholly transparent
    }
    let part = |value: f64| value.clamp(0.0, 255.0).round() as u8;
    // Black is 16, white 235.
    let light = 1.164383 * (y as f64 - 16.0);
    let (cr, cb) = (cr as f64 - 128.0, cb as f64 - 128.0);
    [
        part(light + 1.596027 * cr),
        part(light - 0.391762 * cb - 0.812968 * cr),
        part(light + 2.017232 * cb),
        255 - transparency as u8,
    ]
}
