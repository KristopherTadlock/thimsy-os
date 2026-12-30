// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoJson.cpp's calls.

use nano_core::json;
use nano_core::json::Value;

crate::ffi! {
    /// What was read, and whether that is the whole document.
    fn nano_ffi_json_parse(text: &[u8], max_values: usize) -> (Value, bool) {
        json::parse_start(text, max_values)
    }
    fn nano_ffi_json_serialize(value: Value, pretty: bool) -> Vec<u8> {
        json::serialize(&value, pretty)
    }
    fn nano_ffi_json_utf8_text(text: &[u8]) -> Vec<u8> {
        json::utf8_text(text)
    }
}
