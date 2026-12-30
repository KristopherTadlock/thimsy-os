// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! System Update from an update file on storage media (linux/docs/update.md): what thimsy-update (main.rs) does on the
//! running device and what the start system (crates/thimsy-start) does between two starts, with all that both need of the
//! card, the update file and the games drive.

#![deny(unsafe_code)]

pub mod block_map;
mod bytes;
pub mod card;
pub mod disk;
pub mod folder;
pub mod gpt;
pub mod hash;
#[allow(unsafe_code)]
mod kernel;
pub mod power;
pub mod programs;
pub mod record;
pub mod starter;
#[cfg(test)]
mod tests;
pub mod text;
pub mod update_file;
pub mod updater;
