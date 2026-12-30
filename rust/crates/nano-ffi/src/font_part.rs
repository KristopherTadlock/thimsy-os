// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoFontStore.h's calls, for a block of the pack.

use nano_core::font_index::Range;
use nano_core::font_part;

crate::ffi! {
    fn nano_ffi_font_part_ranges(part: &[u8]) -> Option<u32> {
        font_part::ranges_in(part)
    }
    fn nano_ffi_font_part_head(ranges: Vec<Range>) -> Option<(Vec<u8>, u64)> {
        font_part::head_for(&ranges)
    }
}
