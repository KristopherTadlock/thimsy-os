// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoLocaleCode.h's calls.

use nano_core::locale_code;

crate::ffi! {
    fn nano_ffi_locale_subtags(locale: &[u8]) -> Vec<Vec<u8>> {
        locale_code::subtags(locale)
    }
    fn nano_ffi_locale_region(locale: &[u8]) -> Vec<u8> {
        locale_code::region_of(locale)
    }
    fn nano_ffi_locale_code(locale: &[u8]) -> Vec<u8> {
        locale_code::code_for(locale)
    }
    fn nano_ffi_locale_names_choice(stored: &[u8], code: &[u8]) -> bool {
        locale_code::names_choice(stored, code)
    }
    fn nano_ffi_locale_list(list: &[u8], picked: &[u8]) -> Vec<u8> {
        locale_code::list_for(list, picked)
    }
    fn nano_ffi_locale_theme(locale: &[u8]) -> Vec<u8> {
        locale_code::theme_locale(locale)
    }
}
