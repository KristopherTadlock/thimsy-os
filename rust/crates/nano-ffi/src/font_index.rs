// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoFontIndex.cpp's calls.

use nano_core::font_index::{self, Index, NewFont, NewPart, Range};

crate::ffi! {
    /// What the file says, or what is wrong with it.
    fn nano_ffi_font_index_parse(file: &[u8]) -> (Index, &'static str) {
        font_index::parse(file).map_or_else(|why| (Index::default(), why), |index| (index, ""))
    }
    fn nano_ffi_font_index_make(fonts: Vec<NewFont>, parts: Vec<NewPart>) -> Vec<u8> {
        font_index::bytes(&fonts, &parts)
    }
    /// The runs as they lie in the file.
    fn nano_ffi_font_index_runs(chars: Vec<(u32, i32)>) -> Vec<u8> {
        font_index::runs_of(&chars)
    }
    fn nano_ffi_font_joined(ranges: Vec<Range>, gap: u32) -> Vec<Range> {
        font_index::joined(ranges, gap)
    }
    fn nano_ffi_font_crc32(data: &[u8], crc: u32) -> u32 {
        font_index::crc32(data, crc)
    }
}
