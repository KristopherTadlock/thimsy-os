// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The init scripts' programs in Rust, and what they share: the part of /usr/share/thimsy/init/lib.sh that such a
//! program needs. The scripts themselves (rcS, S*, D*) still source lib.sh, so its rules are here a second time.
//! `src/tests/shell.rs` runs both on the same files, and tests/unit/test_rust.py holds the names and texts together
//! (DECISIONS RUST-16).
//!
//! The test seams are the scripts' (linux/docs/init.md): THIMSY_ROOT is a prefix for every path, THIMSY_TOOLDIR a
//! folder whose executables replace the named tools. A device sets neither. The tunables of /etc/thimsy/init.conf are
//! shell: a script that sources lib.sh hands on those that its program needs, in the environment.

#![forbid(unsafe_code)]

pub mod disk;
pub mod first_boot;
pub mod root;
pub mod ssh_gate;
pub mod ssh_passwd;
#[cfg(test)]
mod tests;
pub mod values;

pub use root::Root;
