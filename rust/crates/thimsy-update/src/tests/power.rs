// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A power cut for a test: the updater's writes to the card, up to one that is torn and none after it.

use std::cell::Cell;
use std::fs::File;
use std::os::unix::fs::FileExt;

thread_local! {
    /// The writes that still reach the card whole, and how much of the next one does, in eighths. None: no cut comes.
    static LEFT: Cell<Option<(u32, usize)>> = const { Cell::new(None) };
    static OFF: Cell<bool> = const { Cell::new(false) };
}

/// Runs `step` with the power cut at its write number `whole`, from 0. True when it came that far.
pub fn cut(whole: u32, eighths: usize, step: impl FnOnce()) -> bool {
    LEFT.set(Some((whole, eighths)));
    step();
    LEFT.set(None);
    OFF.replace(false)
}

/// Called before each write to a card.
pub fn write(card: &File, offset: u64, data: &[u8]) -> Result<(), String> {
    if OFF.get() {
        return Err("the power is off".into());
    }
    match LEFT.get() {
        None => Ok(()),
        Some((0, eighths)) => {
            card.write_all_at(&data[..data.len() * eighths / 8], offset)
                .unwrap();
            OFF.set(true);
            Err("the power went off".into())
        }
        Some((whole, eighths)) => {
            LEFT.set(Some((whole - 1, eighths)));
            Ok(())
        }
    }
}
