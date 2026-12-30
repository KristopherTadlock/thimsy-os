// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-session: it starts and supervises Nano, and owns drives and volumes, the power, volume and lid keys, sleep,
//! the quit hotkey, the deferred services and Nano's requests (linux/docs/session.md).
//!
//!   core      what is decided, without a clock, a file or a process of its own
//!   io        what is read and written of the kernel's, and the programs it starts
//!   modules   the session's features, each a file, which join it through core/module.rs
//!   session   the program: its start and its loop, which feeds the cores and does what they answer
//!
//! Text from files, the kernel, the store and requests is bytes; what this program words itself is text.

#![deny(unsafe_code)]

pub mod core;
pub mod io;
pub mod modules;
pub mod session;
#[cfg(test)]
pub mod testing;
