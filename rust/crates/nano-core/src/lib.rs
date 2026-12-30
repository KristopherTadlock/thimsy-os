// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Nano's shared logic, for Android and Linux: one module here for each of nano/'s that is Rust. Nano's C++ calls it
//! through the header the module always had (crates/nano-ffi, nano/NanoFfi.h).
//!
//! Text from files, the network and the settings is bytes, as it was in C++: a file's name need not be UTF-8.

#![forbid(unsafe_code)]

use std::ffi::OsStr;
use std::os::unix::ffi::OsStrExt;
use std::path::Path;

pub mod app_files;
pub mod archive;
pub mod avi_file;
pub mod bidi;
pub mod bios_util;
pub mod bytes;
pub mod cea608;
pub mod digest;
pub mod dvb_sub;
pub mod esde_art;
pub mod esde_files;
pub mod esde_platforms;
pub mod esde_system;
pub mod esde_theme;
pub mod esde_theme_download;
pub mod files;
pub mod font_index;
pub mod font_part;
pub mod font_queue;
pub mod font_tables;
pub mod hls;
pub mod http_address;
pub mod i18n;
pub mod json;
pub mod library_file;
pub mod library_read;
pub mod locale_code;
pub mod m3u;
pub mod m3u_file;
pub mod manual;
pub mod media_fetch;
pub mod mkv_text;
pub mod nds_banner;
pub mod number;
pub mod owned_files;
mod scan;
pub mod sha256;
pub mod shared_prefs;
pub mod stream_list;
#[cfg(test)]
mod testing;
pub mod text_wrap;
pub mod ts_read;
pub mod utf8;
pub mod utf8_case;
pub mod vid_container;
pub mod wire;
pub mod xml;

/// A path's bytes as the standard library takes them.
pub fn path(bytes: &[u8]) -> &Path {
    Path::new(OsStr::from_bytes(bytes))
}
