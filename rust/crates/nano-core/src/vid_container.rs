// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The bounds of the video library's own MP4 and Matroska reading (nano/NanoVidContainer.h: chapters and embedded
//! subtitles). The files come from cards, shares and downloads, and a damaged or made-up one must end the reading early,
//! never hold the player's open worker or fill the memory.

use std::os::fd::RawFd;

use nano_sys::fd;

use crate::scan;

/// Of one MP4 sample table.
const MOST_ENTRIES: u64 = 100_000;
/// What of one cue is shown: it is wrapped on each frame.
const MOST_CUE_TEXT: usize = 4096;

/// Fills `to` from `at` on. False when that is not all there.
pub fn read_at(file: RawFd, at: i64, to: &mut [u8]) -> bool {
    let mut done = 0;
    while done < to.len() {
        match fd::read_at(file, &mut to[done..], at.wrapping_add(done as i64)) {
            Ok(got @ 1..) => done += got,
            _ => return false,
        }
    }
    true
}

/// An MP4 box.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Mp4Box {
    pub kind: [u8; 4],
    /// Of its header.
    pub head: i64,
    /// Of all of it.
    pub size: i64,
}

/// The box at `at`, within `end`. None at the end of the boxes or at one that does not fit (a 64-bit size may be
/// anything, so it is compared unsigned).
pub fn box_at(file: RawFd, at: i64, end: i64) -> Option<Mp4Box> {
    let room = u64::try_from(end.checked_sub(at)?).ok()?;
    let mut head = [0; 8];
    if room < 8 || !read_at(file, at, &mut head) {
        return None;
    }
    let [a, b, c, d, kind @ ..] = head;
    let (size, head) = match u32::from_be_bytes([a, b, c, d]) {
        // Up to the end.
        0 => (room, 8),
        1 => {
            let mut long = [0; 8];
            if !read_at(file, at + 8, &mut long) {
                return None;
            }
            (u64::from_be_bytes(long), 16)
        }
        size => (size.into(), 8),
    };
    if size < head || size > room {
        return None;
    }
    Some(Mp4Box {
        kind,
        head: head as i64,
        size: size as i64,
    })
}

/// The payloads (place and length) of the boxes of this kind in a row from `start` on.
pub fn boxes(file: RawFd, start: i64, end: i64, kind: &[u8]) -> impl Iterator<Item = (i64, i64)> {
    let mut at = start;
    std::iter::from_fn(move || {
        loop {
            let one = box_at(file, at, end)?;
            let from = at;
            at += one.size;
            if one.kind == kind {
                return Some((from + one.head, one.size - one.head));
            }
        }
    })
}

/// How many of a table's `count` entries to read: those its box holds after `head` bytes, capped.
pub fn table_entries(count: u32, box_length: i64, head: i64, entry_size: i64) -> u32 {
    if box_length <= head || entry_size <= 0 {
        return 0;
    }
    let held = box_length.abs_diff(head) / entry_size.unsigned_abs();
    held.min(count.into()).min(MOST_ENTRIES) as u32
}

/// stsc: from chunk `first` (1-based) on.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ChunkRun {
    pub first: u32,
    pub samples: u32,
}
crate::wire_struct!(ChunkRun { first, samples });

/// Each sample's place in the file, from the chunks' places, the samples per chunk and the sizes; -1 for a sample that is
/// not wholly inside the file. One pass over all three.
pub fn sample_offsets(
    chunks: &[u64],
    runs: &[ChunkRun],
    sizes: &[u32],
    file_size: i64,
) -> Vec<i64> {
    let mut out = Vec::new();
    if runs.is_empty() || file_size <= 0 {
        return out;
    }
    let mut run = 0;
    let mut sizes = sizes.iter().peekable();
    for (i, &chunk) in chunks.iter().enumerate() {
        if sizes.peek().is_none() {
            break;
        }
        while runs
            .get(run + 1)
            .is_some_and(|next| u64::from(next.first) <= i as u64 + 1)
        {
            run += 1;
        }
        // None from the first sample on that is not inside: then the rest of the chunk is not either.
        let mut at = i64::try_from(chunk).ok();
        for &size in sizes.by_ref().take(runs[run].samples as usize) {
            let end = at
                .and_then(|at| at.checked_add(size.into()))
                .filter(|&end| end <= file_size);
            out.push(at.filter(|_| end.is_some()).unwrap_or(-1));
            at = end;
        }
    }
    out
}

/// A Matroska time in nanoseconds: (cluster + block) ticks of `scale`; -1 when it does not fit.
pub fn ticks_to_ns(cluster: i64, block: i64, scale: i64) -> i64 {
    let ns = cluster
        .checked_add(block)
        .and_then(|ticks| ticks.checked_mul(scale));
    ns.filter(|&ns| ns >= 0).unwrap_or(-1)
}

/// The text that is shown of a cue.
pub fn cut_cue_text(text: &[u8]) -> &[u8] {
    scan::cut(text, MOST_CUE_TEXT)
}

/// "inf" and "nan" are not numbers here: Nano is built with -ffast-math, where comparing a NaN says nothing.
pub fn starts_number(text: &[u8]) -> bool {
    let text = scan::trim_start(text, b" \t");
    let text = text
        .strip_prefix(b"-")
        .or(text.strip_prefix(b"+"))
        .unwrap_or(text);
    text.first()
        .is_some_and(|c| *c == b'.' || c.is_ascii_digit())
}

/// A number of a subtitle style, held within [low, high].
pub fn style_int(text: &[u8], low: i32, high: i32) -> i32 {
    let number = scan::whole_number(text).0;
    number.max(low.into()).min(high.into()) as i32
}

pub fn style_float(text: &[u8], low: f32, high: f32) -> f32 {
    let number = if starts_number(text) {
        scan::number(text)
    } else {
        0.0
    };
    number.max(low.into()).min(high.into()) as f32
}

#[cfg(test)]
mod tests;
