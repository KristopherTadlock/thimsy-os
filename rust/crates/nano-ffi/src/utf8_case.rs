// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoUtf8Case.cpp's calls.

use nano_core::utf8_case::{self, Case};

crate::ffi! {
    fn nano_ffi_case_upper(c: u32) -> u32 {
        utf8_case::to_upper(c)
    }
    fn nano_ffi_case_lower(c: u32) -> u32 {
        utf8_case::to_lower(c)
    }
    fn nano_ffi_case_convert(text: &[u8], case: Case) -> Vec<u8> {
        utf8_case::convert(text, case)
    }
}
