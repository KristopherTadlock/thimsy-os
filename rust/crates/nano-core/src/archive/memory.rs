// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! How large a 7z solid block may be, which is unpacked whole into memory: by the memory that is free
//! (nano/NanoArchiveMem.h, which gives the reasons and has the same numbers for C++).

const MIB: u64 = 1 << 20;
/// What the decoder may hold beside the block: the list of files and its own state.
pub const BESIDE_BLOCK: u64 = 64 * MIB;
/// For the others, with a quarter of what is free.
const LEAVE_FREE: u64 = 256 * MIB;
/// However little is free, so that small archives always open.
const LEAST: u64 = 64 * MIB;
const MOST: u64 = 4096 * MIB;

/// -1, not known, counts as little.
fn bytes(free_kb: i64) -> u64 {
    u64::try_from(free_kb).unwrap_or(0).saturating_mul(1024)
}

pub fn solid_block_cap(free_kb: i64) -> u64 {
    let free = bytes(free_kb);
    free.saturating_sub(LEAVE_FREE + free / 4 + BESIDE_BLOCK)
        .clamp(LEAST, MOST)
}

/// For one entry that is shown: its caller has a limit of its own, made for small devices, so half of what is free will do.
pub fn read_block_cap(free_kb: i64) -> u64 {
    (bytes(free_kb) / 2).max(solid_block_cap(free_kb)).min(MOST)
}
