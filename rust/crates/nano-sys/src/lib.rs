// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The calls of C libraries that Nano's Rust makes, each behind a function that is safe to call, so that nano-core has
//! no unsafe code. They are declared here by hand and not taken from outside crates (rust/README.md); rust/abi.sh holds
//! the numbers and the structs to the headers.
//!
//! What Rust's standard library has is not here: files, `read_dir`, `FileExt::read_at`, `set_permissions` on an open
//! file (fchmod), `File::set_times`, `File::lock` (flock), `std::os::unix::fs::fchown`.
//!
//! For 64-bit Linux and 64-bit Android. The two C libraries agree on every struct here.
//!
//! A library that only some of Nano's programs have (zlib, libcrypto) is called from its own module: a program without it links
//! all the same, as long as nothing it calls gets there (nano/NanoFfi.h, --gc-sections).

#[cfg(not(all(
    any(target_os = "linux", target_os = "android"),
    any(target_arch = "aarch64", target_arch = "x86_64")
)))]
compile_error!("nano-sys: its C declarations are for Linux and Android on 64-bit Arm and x86");

/// Where C has a member, for the compiler here and, through rust/abi.sh, for C's.
macro_rules! same_in_c {
    ($rust:ident, $c:ident, $member:ident, $place:expr) => {
        const _: () = assert!(std::mem::offset_of!($rust, $member) == $place);
    };
}

pub mod digest;
pub mod dir;
pub mod errno;
pub mod fd;
pub mod label;
pub mod space;
pub mod user;
pub mod zlib;
