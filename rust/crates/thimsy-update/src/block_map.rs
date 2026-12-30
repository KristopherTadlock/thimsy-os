// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the new system is made of, in blocks of 4 KiB: runs that say, from its first block to its last, "the next N
//! blocks are the old system's, from block F" or "... are the update's own, from block F" (linux/docs/update.md, "The
//! update file"). A run is 8 bytes: F as a little-endian u32, then N with bit 31 set for the update's own blocks. A whole
//! update is one run of its own blocks.
//!
//! The old system is always read from its copy in system.bak, never from the card's system entry, which is being written
//! over at that moment.

use crate::bytes::get32;
use crate::disk::Disk;

pub const BLOCK: u64 = 4096;
pub const RUN_BYTES: usize = 8;
const OWN: u32 = 1 << 31;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Run {
    /// In the old system or among the update's own blocks.
    pub first: u32,
    pub count: u32,
    pub own: bool,
}

pub type BlockMap = Vec<Run>;

/// Rounded up. No system is longer than a u32 of blocks; a number that says so names no size that is taken.
pub fn blocks_of(bytes: u64) -> u32 {
    bytes.div_ceil(BLOCK) as u32
}

pub fn encode(map: &[Run]) -> Vec<u8> {
    map.iter()
        .flat_map(|run| {
            let own = if run.own { OWN } else { 0 };
            [run.first, run.count | own]
        })
        .flat_map(u32::to_le_bytes)
        .collect()
}

/// An error unless the runs cover exactly `target` blocks and lie inside the old system's `old` and the update's `own`.
pub fn decode(bytes: &[u8], target: u32, old: u32, own: u32) -> Result<BlockMap, &'static str> {
    if bytes.is_empty() || !bytes.len().is_multiple_of(RUN_BYTES) {
        return Err("damaged: the block map's size");
    }
    let mut total = 0;
    let mut map = vec![];
    for run in bytes.chunks_exact(RUN_BYTES) {
        let count = get32(run, 4);
        let run = Run {
            first: get32(run, 0),
            count: count & !OWN,
            own: count & OWN != 0,
        };
        let limit = if run.own { own } else { old };
        let end = u64::from(run.first) + u64::from(run.count);
        if run.count == 0 || end > u64::from(limit) {
            return Err("damaged: a run of the block map lies outside");
        }
        total += u64::from(run.count);
        if total > u64::from(target) {
            return Err("damaged: the block map is too long");
        }
        map.push(run);
    }
    if total != u64::from(target) {
        return Err("damaged: the block map is too short");
    }
    Ok(map)
}

/// Where one block comes from after several updates one behind the other.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Origin {
    /// The update's number, from 0; none: the old system that the first one starts from.
    pub file: Option<usize>,
    pub block: u32,
}

/// The first map starts from the old system, each other one from what the one before it makes.
pub fn merge<'a>(maps: impl IntoIterator<Item = &'a BlockMap>) -> Vec<Origin> {
    let mut have: Vec<Origin> = vec![];
    for (file, map) in maps.into_iter().enumerate() {
        let origin = |run: &Run, block| match (run.own, file) {
            (true, _) => Origin {
                file: Some(file),
                block,
            },
            (false, 0) => Origin { file: None, block },
            (false, _) => have[block as usize],
        };
        have = map
            .iter()
            .flat_map(|run| (run.first..run.first + run.count).map(move |b| (run, b)))
            .map(|(run, block)| origin(run, block))
            .collect();
    }
    have
}

/// Reads the new system as if it were there already: from system.bak and the update's own blocks.
pub struct SystemReader<'a> {
    map: BlockMap,
    /// Each run's first block in the new system.
    starts: Vec<u32>,
    old: Option<&'a Disk>,
    own: &'a Disk,
    own_at: u64,
    size: u64,
}

impl<'a> SystemReader<'a> {
    /// `old` may be missing when no run needs it. `own_at`: where the own blocks start in `own`.
    pub fn new(
        map: BlockMap,
        old: Option<&'a Disk>,
        own: &'a Disk,
        own_at: u64,
        size: u64,
    ) -> Self {
        let starts = map
            .iter()
            .scan(0, |next, run| {
                let start = *next;
                *next += run.count;
                Some(start)
            })
            .collect();
        Self {
            map,
            starts,
            old,
            own,
            own_at,
            size,
        }
    }

    /// A system that lies in `file` whole, from its first byte.
    pub fn whole(file: &'a Disk, size: u64) -> Self {
        let all = Run {
            first: 0,
            count: blocks_of(size),
            own: true,
        };
        Self::new(vec![all], None, file, 0, size)
    }

    pub fn size(&self) -> u64 {
        self.size
    }

    /// `offset` is a multiple of [`BLOCK`].
    pub fn read(&self, mut offset: u64, mut out: &mut [u8]) -> Result<(), String> {
        let left = self.size.checked_sub(offset);
        if !offset.is_multiple_of(BLOCK) || left.is_none_or(|left| out.len() as u64 > left) {
            return Err("a read past the end of the new system".into());
        }
        while !out.is_empty() {
            let block = (offset / BLOCK) as u32;
            let run = self.starts.partition_point(|start| *start <= block) - 1;
            let within = block - self.starts[run];
            let run = self.map[run];
            let there = u64::from(run.count - within) * BLOCK;
            let part = out.len().min(there.try_into().unwrap_or(usize::MAX));
            let (from, at) = match (run.own, self.old) {
                (true, _) => (self.own, self.own_at),
                (false, Some(old)) => (old, 0),
                (false, None) => return Err("the old system is needed and not there".into()),
            };
            let (now, rest) = out.split_at_mut(part);
            from.read(at + u64::from(run.first + within) * BLOCK, now)?;
            out = rest;
            offset += part as u64;
        }
        Ok(())
    }
}
