// Copyright (C) 2003 ANEVIA
// Copyright (C) 2003-2009 VLC authors and VideoLAN
// Copyright (C) 2026 The Thimsy OS Project
// Authors: Gildas Bazin, Damien Lucas, Laurent Aimar, Jean-Paul Saman, Derk-Jan Hartman, Simon Hailes
// SPDX-License-Identifier: LGPL-2.1-or-later

//! DVB subtitles (ETSI EN 300 743) of a transport stream (nano/NanoDvbSub.h): the file is read in pieces, the subtitle
//! PES are put together, and what they say becomes a timeline of pictures, each kept as runs of palette colours.
//!
//! The bitstream (segments, the run lengths of 2, 4 and 8 bits, the two fields) is read as VLC's
//! modules/codec/dvbsub.c does, from which this is translated in part; it comes without any warranty. The default
//! colours, the page's time-out and the canvas that holds between sets follow the standard instead.

mod page;
mod stream;

use std::fs::File;
use std::sync::atomic::{AtomicBool, Ordering};

use page::{Decoder, DisplaySet};
use stream::{Assembler, Program};

pub use stream::Track;

/// A colour with straight alpha.
pub type Rgba = [u8; 4];

/// One decoded region: a picture of `width` x `height` at (`x`, `y`) of a canvas, visible for [start, end) in seconds.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Region {
    pub start: f64,
    pub end: f64,
    pub x: i32,
    pub y: i32,
    pub width: i32,
    pub height: i32,
    pub canvas_width: i32,
    pub canvas_height: i32,
    /// 4, 16 or 256 colours.
    pub palette: Vec<Rgba>,
    /// Up to 16 colours: (length - 1) << 4 | colour; else two bytes: length - 1, colour.
    pub runs: Vec<u8>,
}

/// What the player's position 0 is. A broadcast's clock starts anywhere, and each player takes its own zero off.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Zero {
    /// The first picture's time: NanoTsDemux.
    FirstVideo,
    /// The earliest first time of picture and sound: the system's extractor.
    EarliestStream,
}
crate::wire_enum!(Zero { FirstVideo = 0, EarliestStream = 1 });

/// How long the last picture shows when nothing ends it.
const LAST_SECONDS: f64 = 8.0;

/// The subtitles of the program the player shows, in the recording's order. Reads only the head.
pub fn probe(path: &[u8]) -> Vec<Track> {
    let never = AtomicBool::new(false);
    let program = File::open(crate::path(path)).map(|file| stream::find_program(&file, &never));
    program.map(|p| p.subtitles).unwrap_or_default()
}

/// One track of the whole file, sorted by its start: `track` as [`probe`] gave it, or without a PID the file's first.
/// Empty when it has no subtitles, or once `stop` is set.
pub fn read(path: &[u8], track: Track, zero: Zero, stop: &AtomicBool) -> Vec<Region> {
    let Ok(file) = File::open(crate::path(path)) else {
        return Vec::new();
    };
    let program = stream::find_program(&file, stop);
    let track = match program.subtitles.first() {
        Some(first) if track.pid < 0 => first.clone(),
        _ => track,
    };
    if track.pid < 0 {
        return Vec::new();
    }
    let sets = display_sets(&file, &program, &track, zero, stop);
    if stop.load(Ordering::Relaxed) {
        Vec::new()
    } else {
        timeline(sets)
    }
}

fn display_sets(
    file: &File,
    program: &Program,
    track: &Track,
    zero: Zero,
    stop: &AtomicBool,
) -> Vec<DisplaySet> {
    let zero = stream::find_zero(file, program, zero, stop);
    // Each PES is decoded as it is complete, so only the timeline stays in memory.
    let mut decoder = Decoder::new([track.page, track.shared_page], stop);
    let mut last = None;
    let mut decode = |pes: &[u8], decoder: &mut Decoder| {
        let Some((pts, payload)) = stream::pes_payload(pes) else {
            return;
        };
        if let Some(pts) = pts {
            last =
                Some(stream::seconds(zero.map_or(pts, |zero| {
                    crate::ts_read::packet::pts_diff(pts, zero)
                })));
        }
        // One without a time goes with the last.
        if let Some(time) = last {
            decoder.decode(payload, time);
        }
    };
    let mut assembler = Assembler::default();
    stream::each_packet(file, None, stop, |packet| {
        if packet.pid != track.pid {
            return true;
        }
        for pes in assembler.feed(packet).into_iter().flatten() {
            decode(&pes, &mut decoder);
        }
        !decoder.is_done()
    });
    if !stop.load(Ordering::Relaxed)
        && let Some(pes) = assembler.finish()
    {
        decode(&pes, &mut decoder);
    }
    decoder.into_sets()
}

/// A display set shows until its time is out or the next one comes, which may be empty (it clears the screen).
fn timeline(mut sets: Vec<DisplaySet>) -> Vec<Region> {
    sets.sort_by(|a, b| a.time.total_cmp(&b.time));
    let starts: Vec<f64> = sets.iter().map(|set| set.time).collect();
    let mut out = Vec::new();
    for (i, set) in sets.into_iter().enumerate() {
        let start = set.time;
        let end = match (starts.get(i + 1), set.until) {
            (Some(&next), until) => until.map_or(next, |until| until.min(next)),
            (None, until) => until.unwrap_or(start + LAST_SECONDS),
        };
        if end > start {
            out.extend(set.regions.into_iter().map(|region| Region {
                start,
                end,
                ..region
            }));
        }
    }
    out
}

/// The picture as RGBA, row by row from the top, into a buffer of `width * height * 4` bytes. A pixel without a run, or
/// with a colour that is not there, is transparent, and so is what follows it.
pub fn paint(palette: &[Rgba], runs: &[u8], to: &mut [u8]) {
    let small = palette.len() <= 16;
    let mut left = to.as_chunks_mut::<4>().0;
    let mut runs = runs;
    loop {
        let (length, colour) = match *runs {
            [run, ref rest @ ..] if small => {
                runs = rest;
                (usize::from(run >> 4) + 1, run & 0x0f)
            }
            [length, colour, ref rest @ ..] if !small => {
                runs = rest;
                (usize::from(length) + 1, colour)
            }
            _ => break,
        };
        let Some(colour) = palette.get(usize::from(colour)) else {
            break;
        };
        let (now, rest) = left.split_at_mut(length.min(left.len()));
        now.fill(*colour);
        left = rest;
    }
    left.as_flattened_mut().fill(0);
}

#[cfg(test)]
mod tests;
