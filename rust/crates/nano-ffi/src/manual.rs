// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoManual.cpp's calls.

use nano_core::archive::{Format, Shown};
use nano_core::manual::{self, Kind};

crate::ffi! {
    fn nano_ffi_manual_kind_of(path: &[u8]) -> Kind { manual::kind_of(path) }
    fn nano_ffi_manual_comic_format(path: &[u8], content: Format) -> Format { manual::comic_format_with(path, content) }
    fn nano_ffi_manual_is_page_name(path: &[u8]) -> bool { manual::is_page_name(path) }
    fn nano_ffi_manual_natural_less(a: &[u8], b: &[u8]) -> bool { manual::natural_order(a, b).is_lt() }
    fn nano_ffi_manual_comic_pages(entries: Vec<Shown>) -> Vec<Vec<u8>> { manual::comic_pages(entries) }
    fn nano_ffi_manual_page_decodable(width: i32, height: i32) -> bool { manual::page_decodable(width, height) }
    fn nano_ffi_manual_page_size(page: (i32, i32), zoom: i32, in_box: (i32, i32)) -> (i32, i32) {
        manual::page_size(page, zoom, in_box)
    }
}
