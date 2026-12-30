// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! How a broadcast recording or a live channel (MPEG-TS) is read (nano/NanoTsRead.h, which says what each part is for).
//! NanoTsDemux plays with it; `dvb_sub` shares the packets, the tables' sections and the clock's arithmetic.
//!
//! The bytes come from outside: no length in them is believed before it is checked against what is there.

pub mod clock;
pub mod map;
pub mod marked;
pub mod packet;
pub mod pieces;
pub mod sps;
pub mod tables;

#[cfg(test)]
mod tests;
