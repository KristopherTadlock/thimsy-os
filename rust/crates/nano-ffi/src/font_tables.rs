// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoFontStream.cpp's calls. The C++ side reads the file: question 0, so many bytes from a place.

use nano_core::font_index::Range;
use nano_core::font_tables::{self, Layout};

crate::ffi! {
    fn nano_ffi_font_layout(host; size: i64) -> Option<Layout> {
        font_tables::layout(size, &mut |off, count| host.ask(0, (off, count)))
    }
    fn nano_ffi_font_keep_ranges(host; size: i64, face: i32) -> Vec<Range> {
        font_tables::keep_ranges(size, face, &mut |off, count| host.ask(0, (off, count)))
    }
}
