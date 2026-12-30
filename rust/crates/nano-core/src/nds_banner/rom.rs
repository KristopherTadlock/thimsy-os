// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The bytes of a ROM: a file of its own, or one in a zip, stored or deflated.

use std::fs::File;
use std::os::unix::fs::FileExt;

use nano_sys::errno;
use nano_sys::zlib::{Format, Inflate, State};

use super::{BANNER, No, u16_at, u32_at};

pub const HEADER: usize = 0x200;
/// A deflated ROM is inflated up to here at most.
const MAX_INFLATE: u64 = 24 << 20;
/// What is read and what is thrown away at once.
const INPUT: usize = 64 * 1024;
const DISCARD: usize = 16 * 1024;

/// The end of a zip, where its end record is looked for.
const TAIL: u64 = 66 * 1024;
const END: usize = 22;
const LIST_RECORD: usize = 46;
const LOCAL_RECORD: usize = 30;
const MAX_LIST: usize = 1 << 20;

fn ends_with(path: &[u8], ending: &str) -> bool {
    let start = path.len().checked_sub(ending.len());
    start.is_some_and(|start| path[start..].eq_ignore_ascii_case(ending.as_bytes()))
}

pub struct Rom {
    file: File,
    /// Where it begins in the file, and its size, inflated.
    start: u64,
    size: u64,
    deflated: Option<Deflated>,
}

/// A deflated one is read from its start on, never back.
struct Deflated {
    size: u64,
    inflate: Inflate,
    input: Vec<u8>,
    /// How much of `input` is used, of the deflated bytes is read, and of the ROM is made.
    used: usize,
    read: u64,
    made: u64,
}

/// Fills `to` from the file. No::Game where the file ends before.
fn read_at(file: &File, to: &mut [u8], at: u64) -> Result<(), No> {
    file.read_exact_at(to, at)
        .map_err(|e| match e.raw_os_error() {
            Some(_) => No::Unread,
            None => No::Game,
        })
}

impl Rom {
    /// `refused` gets the reason that the log should have.
    pub fn open(path: &[u8], refused: impl Fn(&str)) -> Result<Self, No> {
        let file = File::open(crate::path(path)).map_err(|e| {
            refused(&format!("open failed ({})", errno::number(&e)));
            No::Unread
        })?;
        let meta = file.metadata().map_err(|_| No::Unread)?;
        if !meta.is_file() {
            return Err(No::Game);
        }
        if ends_with(path, ".zip") {
            Self::in_zip(file, meta.len()).inspect_err(|_| refused("no usable .nds zip entry"))
        } else if ends_with(path, ".nds") {
            Ok(Self {
                file,
                start: 0,
                size: meta.len(),
                deflated: None,
            })
        } else {
            Err(No::Game)
        }
    }

    pub fn size(&self) -> u64 {
        self.size
    }

    /// Finds the first .nds through the zip's own list, whose sizes are the reliable ones: in front of a file that was
    /// written as a stream they can be zero.
    fn in_zip(file: File, file_size: u64) -> Result<Self, No> {
        let list = zip_list(&file, file_size)?;
        let mut rest = &list.bytes[..];
        for _ in 0..list.entries {
            let Some((record, after)) = rest.split_at_checked(LIST_RECORD) else {
                break;
            };
            if !record.starts_with(b"PK\x01\x02") {
                return Err(No::Game);
            }
            let sizes = [28, 30, 32].map(|at| usize::from(u16_at(record, at)));
            let name = after.get(..sizes[0]).ok_or(No::Game)?;
            rest = after.get(sizes.iter().sum()..).unwrap_or(&[]);
            if ends_with(name, ".nds") {
                return Self::zipped(file, file_size, record);
            }
        }
        Err(No::Game)
    }

    /// The file of this record of the list.
    fn zipped(file: File, file_size: u64, record: &[u8]) -> Result<Self, No> {
        let method = u16_at(record, 10);
        let (packed, size) = (u32_at(record, 20), u32_at(record, 24));
        // Zip64 is not read.
        if packed == u32::MAX || size == u32::MAX || !matches!(method, 0 | 8) {
            return Err(No::Game);
        }
        let at = u64::from(u32_at(record, 42));
        let mut local = [0; LOCAL_RECORD];
        if at + LOCAL_RECORD as u64 > file_size {
            return Err(No::Game);
        }
        read_at(&file, &mut local, at)?;
        if !local.starts_with(b"PK\x03\x04") {
            return Err(No::Game);
        }
        let names = u64::from(u16_at(&local, 26)) + u64::from(u16_at(&local, 28));
        let start = at + LOCAL_RECORD as u64 + names;
        if start + u64::from(packed) > file_size || (size as usize) < HEADER + BANNER {
            return Err(No::Game);
        }
        let deflated = match method {
            0 => None,
            _ => Some(Deflated {
                size: packed.into(),
                inflate: Inflate::new(Format::Raw).ok_or(No::Game)?,
                input: Vec::new(),
                used: 0,
                read: 0,
                made: 0,
            }),
        };
        Ok(Self {
            file,
            start,
            size: size.into(),
            deflated,
        })
    }

    /// The `N` bytes at `at`; from a deflated ROM none that lie before what was read already.
    pub fn read<const N: usize>(&mut self, at: u64) -> Result<[u8; N], No> {
        let mut to = [0; N];
        let end = at + N as u64;
        if end > self.size {
            return Err(No::Game);
        }
        match &mut self.deflated {
            None => read_at(&self.file, &mut to, self.start + at)?,
            // Too deep in it is not worth the time.
            Some(deflated) if at < deflated.made || end > MAX_INFLATE => return Err(No::Game),
            Some(deflated) => deflated.read(&self.file, self.start, at, &mut to)?,
        }
        Ok(to)
    }
}

impl Deflated {
    fn read(&mut self, file: &File, start: u64, at: u64, to: &mut [u8]) -> Result<(), No> {
        let end = at + to.len() as u64;
        let mut discard = [0; DISCARD];
        while self.made < end {
            if self.used == self.input.len() {
                let left = self.size - self.read;
                if left == 0 {
                    return Err(No::Game);
                }
                self.input.resize(left.min(INPUT as u64) as usize, 0);
                self.used = 0;
                let from = start + self.read;
                self.read += self.input.len() as u64;
                read_at(file, &mut self.input, from)?;
            }
            // What lies before the wanted bytes is thrown away.
            let output = match at.checked_sub(self.made) {
                Some(before @ 1..) => &mut discard[..before.min(DISCARD as u64) as usize],
                _ => &mut to[(self.made - at) as usize..],
            };
            let step = self.inflate.step(&self.input[self.used..], output);
            self.used += step.used;
            self.made += step.made as u64;
            match step.state {
                State::More => {}
                State::End if self.made >= end => {}
                State::End | State::Bad => return Err(No::Game),
            }
        }
        Ok(())
    }
}

/// A zip's list, and how many entries it says it has.
struct List {
    entries: u16,
    bytes: Vec<u8>,
}

fn zip_list(file: &File, file_size: u64) -> Result<List, No> {
    let mut tail = vec![0; file_size.min(TAIL) as usize];
    if tail.len() < END {
        return Err(No::Game);
    }
    let tail_at = file_size - tail.len() as u64;
    read_at(file, &mut tail, tail_at)?;
    let end = tail
        .windows(END)
        .rfind(|record| record.starts_with(b"PK\x05\x06"))
        .ok_or(No::Game)?;
    let entries = u16_at(end, 10);
    let (size, at) = (u32_at(end, 12), u32_at(end, 16));
    if !(1..=64).contains(&entries)
        || !(LIST_RECORD..=MAX_LIST).contains(&(size as usize))
        || u64::from(at) + u64::from(size) > file_size
    {
        return Err(No::Game);
    }
    let mut bytes = vec![0; size as usize];
    read_at(file, &mut bytes, at.into())?;
    Ok(List { entries, bytes })
}
