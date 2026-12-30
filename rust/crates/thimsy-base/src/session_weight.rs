// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! How much processor time a session gets against the other sessions: thimsy/session_weight.h, which has the
//! reasons, for the programs in Rust.

use std::io::Write;

pub const LEAST_SESSION_NICE: i32 = 19;

/// Writes `nice` into the autogroup file of the session of the process `pid` ("self" or a number), with
/// `root` before /proc (the tests'). False when there is no such file, and when the kernel refused.
pub fn set_session_nice(root: &[u8], pid: &str, nice: i32) -> bool {
    let mut path = root.to_vec();
    path.extend_from_slice(format!("/proc/{pid}/autogroup").as_bytes());
    let text = nice.to_string();
    std::fs::OpenOptions::new()
        .write(true)
        .open(crate::path(&path))
        .and_then(|mut f| f.write(text.as_bytes()))
        .is_ok_and(|n| n == text.len())
}
