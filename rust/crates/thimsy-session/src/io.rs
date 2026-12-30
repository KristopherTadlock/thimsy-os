// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the session reads and writes of the kernel's, and the programs it starts. Every call into C that this program
//! alone makes is in [`sys`]; the rest has no unsafe code but the two forks in [`proc`].

#[allow(unsafe_code)]
pub mod sys;
pub mod sysfs;

#[cfg(test)]
mod tests;
