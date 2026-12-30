// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The C interface between Nano's C++ and its Rust: nano/NanoFfi.h declares what is here.
//!
//! All of Nano's Rust goes into this one static library. Two in one program do not link: each brings its
//! own copy of the standard library's symbols.
//!
//! The code is in nano-core, without any `unsafe`. Here is a file for each module with its functions for C++, all of one
//! form ([`bridge`]).

pub mod app_files;
pub mod archive;
pub mod avi_file;
pub mod bidi;
pub mod bios_util;
pub mod bridge;
pub mod digest;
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
pub mod i18n;
pub mod json;
pub mod library;
pub mod locale_code;
pub mod manual;
pub mod media_fetch;
pub mod nds_banner;
pub mod owned_files;
pub mod playlists;
pub mod subtitles;
pub mod text_wrap;
pub mod ts_read;
pub mod utf8_case;
pub mod vid_container;

use std::ffi::c_char;

/// What Nano logs at its start, so that a device's log says which Rust it runs.
fn version() -> String {
    format!(
        "nano-ffi {}, rustc {}",
        env!("CARGO_PKG_VERSION"),
        env!("CARGO_PKG_RUST_VERSION")
    )
}

/// Copies as much of `text` as fits into `out`, always with a closing NUL, and returns the length of the
/// whole text, as snprintf does. Nothing is written to an empty `out`.
fn copy_out(text: &str, out: &mut [u8]) -> usize {
    if let Some(room) = out.len().checked_sub(1) {
        let n = text.len().min(room);
        out[..n].copy_from_slice(&text.as_bytes()[..n]);
        out[n] = 0;
    }
    text.len()
}

/// `size_t nano_ffi_version(char* out, size_t size)`
///
/// # Safety
///
/// `out` is null, or `size` bytes there may be written, by nobody else during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nano_ffi_version(out: *mut c_char, size: usize) -> usize {
    let text = version();
    if out.is_null() {
        return text.len();
    }
    // The bytes may be uninitialised, which a slice's must not be.
    // SAFETY: the caller gives `size` writable bytes at `out`.
    unsafe { out.write_bytes(0, size) };
    // SAFETY: as above, and they are initialised now; c_char and u8 have the same size and alignment.
    copy_out(&text, unsafe {
        std::slice::from_raw_parts_mut(out.cast::<u8>(), size)
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_version_names_the_library_and_the_compiler() {
        assert_eq!(version(), "nano-ffi 0.1.0, rustc 1.97.1");
    }

    #[test]
    fn a_long_enough_buffer_gets_the_text_and_a_nul() {
        let mut out = [0xffu8; 8];
        assert_eq!(copy_out("nano", &mut out), 4);
        assert_eq!(&out, b"nano\0\xff\xff\xff");
    }

    #[test]
    fn a_short_buffer_gets_what_fits_and_the_length_it_would_need() {
        let mut out = [0xffu8; 3];
        assert_eq!(copy_out("nano", &mut out), 4);
        assert_eq!(&out, b"na\0");
        let mut one = [0xffu8; 1];
        assert_eq!(copy_out("nano", &mut one), 4);
        assert_eq!(&one, b"\0");
        assert_eq!(copy_out("nano", &mut []), 4);
    }

    #[test]
    fn the_c_function_takes_no_buffer() {
        // SAFETY: a null `out` is allowed.
        let length = unsafe { nano_ffi_version(std::ptr::null_mut(), 9) };
        assert_eq!(length, version().len());
    }
}
