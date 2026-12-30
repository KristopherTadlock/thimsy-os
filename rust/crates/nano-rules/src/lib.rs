// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! Rules that Nano follows and that the Linux image's Rust programs follow too: thimsy-session and thimsy-swap. Nano's
//! copy is in C++, in the headers of nano/ that each module names; both must say the same, or one side asks for what
//! the other refuses. tests/headers.rs calls both with the same inputs and fails when one of them changes alone.
//!
//! Only what a program in Rust needs is here. No system calls and no clock: what is asked is what is given. Text from
//! files, the kernel and the store is bytes.

#![forbid(unsafe_code)]

pub mod auto_state;
pub mod keep_rule;
pub mod launch_guard;
pub mod low_mem;
pub mod proxy_key;
pub mod shade_compile;
pub mod swap_plan;
pub mod write_buffer_cap;

/// `text` without the bytes at both ends that are among `these`.
fn trimmed<'a>(text: &'a [u8], these: &[u8]) -> &'a [u8] {
    let Some(from) = text.iter().position(|c| !these.contains(c)) else {
        return &[];
    };
    let to = text
        .iter()
        .rposition(|c| !these.contains(c))
        .unwrap_or(from);
    &text[from..=to]
}
