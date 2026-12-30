// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoBidi.cpp's calls. `rtl_language`: nanoLanguageIsRtl().

use nano_core::bidi;

crate::ffi! {
    fn nano_ffi_bidi_is_rtl(text: &[u8], rtl_language: bool) -> bool {
        bidi::reads_rtl(text, rtl_language)
    }
    fn nano_ffi_bidi_has_rtl(text: &[u8]) -> bool {
        bidi::has_rtl(text)
    }
    fn nano_ffi_bidi_ltr(text: &[u8]) -> Vec<u8> {
        bidi::ltr(text)
    }
    fn nano_ffi_bidi_visual(text: &[u8], rtl_language: bool) -> Vec<u8> {
        bidi::visual(text, rtl_language)
    }
}
