// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What thimsy-swap asks of the system, one call each, so that the tests can stand in for the kernel and stop the
//! program after any of them. `kernel` is the real one.

pub use crate::calls::{EMEDIUMTYPE, ENXIO};

/// A result whose error is C's number.
pub type Outcome<T = ()> = Result<T, i32>;

/// One line of a device-mapper table, in sectors of 512 bytes.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DmTarget {
    pub start: u64,
    pub length: u64,
    pub kind: String,
    pub params: String,
}

#[derive(Clone, Debug, Default)]
pub struct DmInfo {
    pub major: u32,
    pub minor: u32,
    /// the live one
    pub table: Vec<DmTarget>,
    /// Another waits to take its place.
    pub loaded: bool,
}

/// Bytes on the drive.
#[derive(Clone, Copy, Debug)]
pub struct Space {
    pub total: i64,
    pub free: i64,
}

pub trait SwapSys {
    // ---- /proc and /sys files ----
    fn read(&mut self, path: &str) -> Outcome<Vec<u8>>;
    fn write(&mut self, path: &str, text: &str) -> Outcome;

    // ---- Device mapper ----
    fn dm_create(&mut self, name: &str) -> Outcome;
    fn dm_load(&mut self, name: &str, table: &[DmTarget]) -> Outcome;
    /// Takes the waiting table into use: the device pauses, changes and goes on inside this one call.
    fn dm_switch(&mut self, name: &str) -> Outcome;
    /// Drops the waiting table.
    fn dm_clear(&mut self, name: &str) -> Outcome;
    fn dm_remove(&mut self, name: &str) -> Outcome;
    /// ENXIO: there is none.
    fn dm_info(&mut self, name: &str) -> Outcome<DmInfo>;

    // ---- The key ----
    /// Random bytes into a "logon" key of this process, which goes with the process.
    fn make_key(&mut self, description: &str, bytes: usize) -> Outcome;
    fn drop_key(&mut self);

    // ---- The games drive ----
    /// Everything below is on the drive itself, past the cover. EMEDIUMTYPE: not exFAT.
    fn open_drive(&mut self, path: &[u8]) -> Outcome;
    fn space(&mut self) -> Outcome<Space>;
    /// Also hides it; something else under the name goes.
    fn make_folder(&mut self) -> Outcome;
    /// ENOTEMPTY: there is more in it.
    fn remove_folder(&mut self) -> Outcome;
    /// Empty and hidden. EEXIST: there is one.
    fn make_file(&mut self) -> Outcome;
    fn open_file(&mut self) -> Outcome;
    /// The file is at least so large, its room taken, on the card.
    fn reserve(&mut self, bytes: i64) -> Outcome;
    /// On the card as well.
    fn cut(&mut self, bytes: i64) -> Outcome;
    /// ENOENT: there is none.
    fn file_size(&mut self) -> Outcome<i64>;
    fn remove_file(&mut self) -> Outcome;
    /// The empty folder over it, for the main system.
    fn cover(&mut self, drive: &[u8]) -> Outcome;
    /// Fine as well when there is none.
    fn uncover(&mut self, drive: &[u8]) -> Outcome;
    /// Whether nothing but this program can reach the folder; the error says who can.
    fn covered(&mut self) -> Result<(), Vec<u8>>;

    // ---- The loop device ----
    /// On the open file; its number. It goes by itself once nothing holds it.
    fn loop_attach(&mut self) -> Outcome<u32>;
    /// Takes the file's size.
    fn loop_fit(&mut self, minor: u32) -> Outcome;
    /// This program's own hold.
    fn loop_let_go(&mut self);
    fn loop_bound(&mut self, minor: u32) -> bool;

    // ---- The swap area ----
    fn swap_header(&mut self, bytes: i64) -> Outcome;
    fn swap_on(&mut self) -> Outcome;
    fn swap_off(&mut self) -> Outcome;
    /// The header's page is free again.
    fn drop_header(&mut self) -> Outcome;

    // ---- This program's note, which outlives it (root's folder in /run) ----
    fn read_note(&mut self) -> Outcome<Vec<u8>>;
    fn write_note(&mut self, text: &[u8]) -> Outcome;

    fn now_ms(&mut self) -> i64;
    fn sleep_ms(&mut self, ms: i64);
    /// A signal asked it to end.
    fn stopped(&mut self) -> bool;
}
