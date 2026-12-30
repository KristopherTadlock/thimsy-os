// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the stage reads and writes of the kernel's: the game's cgroup, and what /proc and /sys tell.

pub mod cgroup;
pub mod proc;

#[cfg(test)]
mod tests;
