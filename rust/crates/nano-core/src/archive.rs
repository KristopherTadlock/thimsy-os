// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Archives: what is in one, its files on a drive or in memory, and a zip of a folder (nano/NanoArchive.h, which says what
//! each part promises).
//!
//! An archive is somebody else's file. The libraries that know the formats are C++ ([`Library`]: libziparchive, the LZMA
//! SDK, libarchive), and all they do is list the entries and decode one. What an entry's name and kind mean, how much is
//! taken of it, where it goes and what is taken back is decided here.

use std::collections::BTreeSet;
use std::io::Read;

use nano_sys::dir::{self, O_NONBLOCK, O_RDONLY};

use crate::wire::{Get, In, Out, Put};

mod compress;
mod extract;
mod folders;
mod library;
pub mod memory;
mod names;
pub mod zip_check;

pub use compress::{Compressed, Packer, compress};
pub use extract::{Extracted, extract};
pub use library::{Library, Listed, Opened, Wanted};
use names::{Name, clean};

/// What an archive's list may hold, so that a small file made to declare a huge one cannot use up a 1 GB device's memory:
/// entries, and all their names together.
const MAX_ENTRIES: usize = 262_144;
const MAX_NAME_BYTES: usize = 32 << 20;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Format {
    None,
    Zip,
    SevenZip,
    Rar,
}
crate::wire_enum!(Format { None = 0, Zip = 1, SevenZip = 2, Rar = 3 });

/// Whether a name is more than this ending (".zip"), in any case.
pub fn has_extension(name: &[u8], extension: &str) -> bool {
    name.len() > extension.len()
        && name[name.len() - extension.len()..].eq_ignore_ascii_case(extension.as_bytes())
}

impl Format {
    pub fn of_name(name: &[u8]) -> Self {
        let known = [
            (".zip", Self::Zip),
            (".7z", Self::SevenZip),
            (".rar", Self::Rar),
        ];
        let found = known.iter().find(|known| has_extension(name, known.0));
        found.map_or(Self::None, |known| known.1)
    }

    /// By the bytes that a file begins with.
    pub fn of_start(start: &[u8]) -> Self {
        match start {
            // The second is a zip without files.
            [b'P', b'K', 3, 4, ..] | [b'P', b'K', 5, 6, ..] => Self::Zip,
            [b'7', b'z', 0xBC, 0xAF, 0x27, 0x1C, ..] => Self::SevenZip,
            [b'R', b'a', b'r', b'!', 0x1A, 7, ..] => Self::Rar,
            _ => Self::None,
        }
    }

    /// The same of a file. None for one that is not regular or can't be read.
    pub fn of_file(path: &[u8]) -> Self {
        // Without waiting: a FIFO of that name must not hang the menu's look for media.
        let Ok(file) = dir::open(path, O_RDONLY | O_NONBLOCK, 0).map(std::fs::File::from) else {
            return Self::None;
        };
        if !file.metadata().is_ok_and(|m| m.is_file()) {
            return Self::None;
        }
        let mut start = Vec::with_capacity(8);
        // After an error what was read counts.
        let _ = file.take(8).read_to_end(&mut start);
        Self::of_start(&start)
    }
}

/// Why something was not done (nanoarc::Err, without its None). In the order of their numbers there, from 1.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Fault {
    Open,
    Corrupt,
    NameEncoding,
    Unsupported,
    Rar,
    Encrypted,
    Method,
    BlockTooBig,
    NoMemory,
    NoSpaceCheck,
    NoSpace,
    Write,
    Read,
    NoFreeName,
    TooBig,
    BadName,
    TmpfsDest,
    Link,
    Cancelled,
    Nothing,
}

impl Fault {
    const ALL: [Self; 20] = [
        Self::Open,
        Self::Corrupt,
        Self::NameEncoding,
        Self::Unsupported,
        Self::Rar,
        Self::Encrypted,
        Self::Method,
        Self::BlockTooBig,
        Self::NoMemory,
        Self::NoSpaceCheck,
        Self::NoSpace,
        Self::Write,
        Self::Read,
        Self::NoFreeName,
        Self::TooBig,
        Self::BadName,
        Self::TmpfsDest,
        Self::Link,
        Self::Cancelled,
        Self::Nothing,
    ];

    /// Of a write that failed with this error number.
    fn of_write(number: i32) -> Self {
        if number == nano_sys::errno::ENOSPC {
            Self::NoSpace
        } else {
            Self::Write
        }
    }
}

/// How something ended, as C++'s one Err: 0 where all went well.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Ended(pub Result<(), Fault>);

impl Put for Ended {
    fn put(&self, out: &mut Out) {
        self.0
            .map_or_else(|fault| fault as i32 + 1, |()| 0)
            .put(out);
    }
}

impl Get<'_> for Ended {
    fn get(from: &mut In) -> Self {
        let number: usize = from.get();
        Self(match number.checked_sub(1) {
            None => Ok(()),
            Some(at) => Err(*Fault::ALL.get(at).expect("wire: this is no nanoarc::Err")),
        })
    }
}

/// Whoever waits for something long: how far it is, and whether to give up.
pub trait Watch {
    fn stopped(&self) -> bool;
    /// So many bytes there are in all.
    fn total(&self, bytes: u64);
    /// So many more are done.
    fn moved(&self, bytes: u64);
    /// An extraction needs so many bytes on a drive that has `free`: for the log.
    fn room(&self, need: u64, free: u64);

    /// [`Watch::moved`], and Cancelled where it is to stop.
    fn step(&self, bytes: usize) -> Result<(), Fault> {
        self.moved(bytes as u64);
        self.go_on()
    }

    fn go_on(&self) -> Result<(), Fault> {
        if self.stopped() {
            return Err(Fault::Cancelled);
        }
        Ok(())
    }
}

/// An entry as the archive has it, its name not yet looked at.
struct Entry {
    name: Vec<u8>,
    size: u64,
    is_dir: bool,
    is_link: bool,
    encrypted: bool,
    /// By a method that nothing here decodes.
    unsupported: bool,
    /// The checksum, where the library leaves it to its caller.
    crc: Option<u32>,
    /// 7z: which solid block it is in, and how large that is. It is decoded whole into memory.
    block: Option<(u32, u64)>,
}

impl Entry {
    fn block_bytes(&self) -> u64 {
        self.block.map_or(0, |block| block.1)
    }
}

/// An entry with a clean path ("a/b"), for whoever shows the list.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Shown {
    pub path: Vec<u8>,
    pub size: u64,
    pub is_dir: bool,
    pub is_link: bool,
}
crate::wire_struct!(Shown {
    path,
    size,
    is_dir,
    is_link
});

/// An archive that is open.
pub struct Archive<L> {
    library: L,
    format: Format,
    entries: Vec<Entry>,
    /// How large a solid block may be: to extract from it, and to read one entry.
    block_cap: u64,
    read_cap: u64,
    /// Solid blocks that turned out to need what the decoder lacks: not tried again for every file in them.
    refused: BTreeSet<u32>,
}

impl<L: Library> Archive<L> {
    pub fn open(library: L, format: Format) -> Result<Self, Fault> {
        let mut entries = Vec::new();
        let (mut name_bytes, mut full) = (0, false);
        let opened = library.list(&mut |listed| {
            let entry = listed.into_entry();
            name_bytes += entry.name.len();
            full = entries.len() >= MAX_ENTRIES || name_bytes > MAX_NAME_BYTES;
            if !full {
                entries.push(entry);
            }
            !full
        });
        if full {
            return Err(Fault::TooBig);
        }
        let (block_cap, read_cap) = match opened? {
            Opened::Streamed => (u64::MAX, u64::MAX),
            Opened::Solid { free_kb } => (
                memory::solid_block_cap(free_kb),
                memory::read_block_cap(free_kb),
            ),
        };
        Ok(Self {
            library,
            format,
            entries,
            block_cap,
            read_cap,
            refused: BTreeSet::new(),
        })
    }

    /// The entries whose names are safe.
    pub fn list(&self) -> Vec<Shown> {
        let shown = |entry: &Entry| match clean(&entry.name) {
            Name::Path(path) => Some(Shown {
                path,
                size: if entry.is_dir { 0 } else { entry.size },
                is_dir: entry.is_dir,
                is_link: entry.is_link,
            }),
            Name::Nothing | Name::Unsafe => None,
        };
        self.entries.iter().filter_map(shown).collect()
    }

    /// Has the library keep one file for the caller, at most `max_bytes` of it, and from a solid block of at most
    /// `max_block`. Beside how that ended: whether more free memory could help.
    pub fn read_entry(
        &mut self,
        inner: &[u8],
        max_bytes: u64,
        max_block: u64,
    ) -> (Result<(), Fault>, bool) {
        // The first file of that name, as list() has it. A folder of the same name is not it.
        let found = self
            .entries
            .iter()
            .position(|e| !e.is_dir && matches!(clean(&e.name), Name::Path(path) if path == inner));
        let Some(at) = found else {
            return (Err(Fault::Open), false);
        };
        let entry = &self.entries[at];
        let block = entry.block_bytes();
        let refused = if entry.is_link {
            Some(Fault::Link)
        } else if entry.encrypted {
            Some(Fault::Encrypted)
        } else if entry.unsupported {
            Some(Fault::Method)
        } else if entry.size > max_bytes {
            Some(Fault::TooBig)
        } else if block > max_block.min(self.read_cap) {
            Some(Fault::BlockTooBig)
        } else {
            None
        };
        let result = match refused {
            Some(fault) => Err(fault),
            None => self.decode(at, self.read_cap, &mut |_| Ok(())),
        };
        let low_memory = match result {
            Err(Fault::NoMemory) => true,
            Err(Fault::BlockTooBig) => block <= max_block,
            _ => false,
        };
        (result, low_memory)
    }

    /// Gives the entry's bytes to `take` as they are decoded: never more than its size, which a bomb would go past, and
    /// Corrupt when they are fewer. What `take` answers ends it.
    fn decode(
        &mut self,
        at: usize,
        block_cap: u64,
        take: &mut dyn FnMut(&[u8]) -> Result<(), Fault>,
    ) -> Result<(), Fault> {
        let entry = &self.entries[at];
        if self.format == Format::SevenZip {
            // An empty file is in no block, and asking for one would drop the block that the decoder holds.
            if entry.size == 0 {
                return Ok(());
            }
            if entry.block.is_some_and(|b| self.refused.contains(&b.0)) {
                return Err(Fault::Method);
            }
        }
        let mut left = entry.size;
        let mut taken = Ok(());
        let wanted = Wanted {
            number: at,
            size: entry.size,
            name: &entry.name,
            memory: block_cap.saturating_add(memory::BESIDE_BLOCK),
        };
        let decoded = self.library.read(&wanted, &mut |piece| {
            taken = match left.checked_sub(piece.len() as u64) {
                None => Err(Fault::Corrupt),
                Some(less) => {
                    left = less;
                    take(piece)
                }
            };
            taken.is_ok()
        });
        taken?;
        if let (Err(Fault::Method), Some(block)) = (decoded, entry.block) {
            self.refused.insert(block.0);
        }
        decoded?;
        if left != 0 {
            return Err(Fault::Corrupt);
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests;
