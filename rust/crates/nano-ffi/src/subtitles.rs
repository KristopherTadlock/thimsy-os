// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The calls of the captions and subtitles that a film's file has in it: nano/NanoCea608.h, nano/NanoDvbSub.h,
//! nano/NanoMkvText.h.

use std::collections::VecDeque;

use nano_core::cea608::{Cue, Decoder};
use nano_core::dvb_sub::{self, Region, Track, Zero};
use nano_core::mkv_text::{self, Kind, Packing};

/// A region's times, its place and size, its canvas's size, its colours one after another, and its runs.
type RegionParts = (
    (f64, f64),
    (i32, i32, i32, i32),
    (i32, i32),
    Vec<u8>,
    Vec<u8>,
);

fn parts(region: Region) -> RegionParts {
    (
        (region.start, region.end),
        (region.x, region.y, region.width, region.height),
        (region.canvas_width, region.canvas_height),
        region.palette.into_flattened(),
        region.runs,
    )
}

crate::ffi! {
    new nano_ffi_cea608_new(channel: i32) -> Decoder { Decoder::new(channel) }
    drop nano_ffi_cea608_free(Decoder);
    /// Whether the cues changed, whether there was any data, and any caption; and the number of cues.
    on nano_ffi_cea608_feed(decoder: Decoder; data: &[u8], time: f64) -> (bool, bool, bool, usize) {
        let changed = decoder.feed(data, time);
        (changed, decoder.saw_data(), decoder.has_captions(), decoder.cues().len())
    }
    on nano_ffi_cea608_cues(decoder: Decoder;) -> Vec<Cue> { decoder.cues().to_vec() }

    fn nano_ffi_dvb_probe(path: &[u8]) -> Vec<Track> { dvb_sub::probe(path) }
    /// The regions, to be taken away in pieces: a long film has tens of megabytes of them, and they are there twice only
    /// as far as they are on their way.
    new nano_ffi_dvb_new(host; path: &[u8], track: Track, zero: Zero) -> VecDeque<Region> {
        dvb_sub::read(path, track, zero, host.stop_flag()).into()
    }
    drop nano_ffi_dvb_free(VecDeque<Region>);
    on nano_ffi_dvb_take(regions: VecDeque<Region>;) -> Vec<RegionParts> {
        const PIECE: usize = 256 * 1024;
        let mut bytes = 0;
        let mut some = Vec::new();
        while bytes < PIECE && let Some(region) = regions.pop_front() {
            bytes += region.runs.len();
            some.push(parts(region));
        }
        some
    }
    /// The buffer has four bytes for each pixel.
    fill nano_ffi_dvb_paint(to; palette: &[u8], runs: &[u8]) -> i64 {
        dvb_sub::paint(palette.as_chunks().0, runs, to);
        0
    }

    fn nano_ffi_mkv_kind(codec: &[u8]) -> Kind { mkv_text::kind_of(codec) }
    fn nano_ffi_mkv_packing(encodings: &[u8]) -> Packing { mkv_text::packing_of(encodings) }
    /// Whether the block could be unpacked, and what it is now.
    fn nano_ffi_mkv_unpack(packing: Packing, block: &[u8], most: usize) -> (bool, Vec<u8>) {
        let result = mkv_text::unpack(&packing, block, most);
        (result.is_ok(), result.unwrap_or_else(|block| block))
    }
    fn nano_ffi_mkv_cue(codec: &[u8], block: &[u8]) -> Vec<u8> { mkv_text::cue_of(codec, block).to_vec() }
    fn nano_ffi_mkv_vtt_text(text: &[u8]) -> Vec<u8> { mkv_text::vtt_text(text) }
}
