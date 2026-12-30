// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoI18n.cpp's calls.

use nano_core::i18n::{self, Language};

crate::ffi! {
    fn nano_ffi_i18n_is_code(code: &[u8]) -> bool {
        i18n::is_code(code)
    }
    fn nano_ffi_i18n_read_file(path: &[u8]) -> Option<Vec<u8>> {
        i18n::read_file(path)
    }
    fn nano_ffi_i18n_read(code: &[u8]) -> Language {
        Language::read(code)
    }
    fn nano_ffi_i18n_parse(code: &[u8], text: &[u8]) -> Language {
        Language::parse(code, text)
    }
    fn nano_ffi_i18n_format_safe(english: &[u8], own: &[u8]) -> bool {
        i18n::is_safe_format(english, own)
    }
}
