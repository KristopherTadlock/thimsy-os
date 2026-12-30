// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the charge screen decides and draws, apart from the devices: no clock is read here (every call that depends on
//! time takes `now`), and only supply.rs reads files.

pub mod args;
pub mod charge;
pub mod picture;
pub mod supply;

#[cfg(test)]
mod tests;

/// CLOCK_BOOTTIME in milliseconds, so that a suspend counts
pub type Ms = i64;
/// Later than any time.
pub const NEVER: Ms = Ms::MAX;
