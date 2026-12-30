// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoTextWrap.cpp's calls.

use nano_core::text_wrap::{self, Measure};

use crate::bridge::Host;

/// Asks the C++ side, which has the width of a line.
struct Asked(Host);

impl Measure for Asked {
    fn fitting(&mut self, text: &[u8], parts: &[(usize, usize)]) -> usize {
        self.0.ask(0, (text, parts))
    }
}

crate::ffi! {
    fn nano_ffi_wrap_text(host; text: &[u8]) -> Vec<Vec<u8>> {
        text_wrap::wrap(text, &mut Asked(host))
    }
    fn nano_ffi_wrap_cut(host; line: &[u8]) -> Vec<u8> {
        text_wrap::cut(line, &mut Asked(host))
    }
    fn nano_ffi_wrap_classes(page: u32) -> Vec<u8> {
        text_wrap::class_page(page)
    }
}
