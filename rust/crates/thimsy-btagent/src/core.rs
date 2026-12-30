// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the agent decides, without a bus, a store or a clock of its own.

pub mod agent;
pub mod media;
pub mod protocol;

#[cfg(test)]
pub mod tests;

/// Milliseconds of the monotonic clock.
pub type Ms = i64;

/// The store, the clock and the log.
pub trait World {
    /// Empty for a key without a value.
    fn get(&self, key: &str) -> Vec<u8>;
    fn set(&self, key: &str, value: &[u8]);
    fn now(&self) -> Ms;
    fn log(&self, line: &str);
}
