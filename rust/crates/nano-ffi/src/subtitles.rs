// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoDvbSub.h's calls.

use std::collections::VecDeque;

use nano_core::dvb_sub::{self, Region, Track, Zero};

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
}
