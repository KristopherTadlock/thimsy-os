// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Compressed memory with a file on the games drive behind it (DECISIONS.md CU-MEMORY; linux/docs/session.md
//! "Compressed memory and the swap file"). The program thimsy-swap (main.rs) is the only one that changes the kernel's
//! devices for it: [`stack`] is its work, [`sys`] what it asks of the system and `kernel` the real one.
//! thimsy-session's Swap module, which starts it, uses [`cover`] and [`report`], and its programs from the games drive
//! [`device_mapper`].

#![deny(unsafe_code)]

#[allow(unsafe_code)]
mod calls;
pub mod cover;
pub mod device_mapper;
pub mod kernel;
pub mod report;
pub mod stack;
pub mod sys;
#[cfg(test)]
mod tests;

/// The program in the image.
pub const TOOL: &str = "/usr/libexec/thimsy/swap";
/// Its folder, root's alone: the lock, its note, and [`RESULT`].
pub const RUN_DIR: &str = "/run/thimsy-swap";
/// The last run's line ([`report::Report`]).
pub const RESULT: &str = "/run/thimsy-swap/result";

/// White space, as C's isspace has it.
fn is_space(c: &u8) -> bool {
    matches!(c, b' ' | b'\t'..=b'\r')
}

/// The words of a text.
fn words(text: &[u8]) -> impl Iterator<Item = &[u8]> {
    text.split(is_space).filter(|word| !word.is_empty())
}
