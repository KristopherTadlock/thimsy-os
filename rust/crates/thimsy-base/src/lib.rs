// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the Linux image's programs share: the config store ([`config`]), crash-safe files
//! ([`atomic_file`]), the store's watcher ([`watch`]), the kernel's uevents ([`uevent`]), a small JSON
//! ([`json`]) and the DRM calls ([`kms`]). The C++ programs use the same code through libthimsy's headers
//! (libthimsy/include/thimsy, crates/thimsy-ffi).
//!
//! Text from files, the kernel and the store is bytes here, as it was in C++: a name on an ext4 card or a
//! network share need not be UTF-8.
//!
//! Every call into C is in [`sys`], [`process`], [`poll`] and [`socket`]; the rest has no unsafe code.

#![deny(unsafe_code)]

pub mod atomic_file;
pub mod boot_marks;
pub mod config;
pub mod json;
pub mod kms;
pub mod number;
pub mod padd;
#[allow(unsafe_code)]
pub mod poll;
#[allow(unsafe_code)]
pub mod process;
pub mod session_weight;
#[allow(unsafe_code)]
pub mod socket;
#[allow(unsafe_code)]
pub mod sys;
pub mod uevent;
pub mod users;
pub mod watch;

/// Bytes as text for a message, up to a NUL, as C prints them; what is no UTF-8 becomes U+FFFD.
pub fn show(bytes: &[u8]) -> std::borrow::Cow<'_, str> {
    String::from_utf8_lossy(until_nul(bytes))
}

/// What C takes for the whole of a text: the bytes before the first NUL.
pub fn until_nul(bytes: &[u8]) -> &[u8] {
    bytes.split(|c| *c == 0).next().unwrap_or_default()
}

/// A path of bytes.
pub fn path(bytes: &[u8]) -> &std::path::Path {
    std::path::Path::new(<std::ffi::OsStr as std::os::unix::ffi::OsStrExt>::from_bytes(bytes))
}
