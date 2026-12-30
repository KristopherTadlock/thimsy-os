// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The boot card as an update sees it (docs/linux/IMPLEMENTATION.md E.6): the boot entry (2) in one of two equal halves,
//! the system entry (3) once, the settings right behind it; and the work both programs do on it: hashing, copying a boot
//! half, writing the system.
//!
//! A boot half: at 0 the header boot.cmd reads ("THIMSFIT", the FIT's length in sectors at +8, the FIT's first sector in
//! the half at +12, the start system's length in bytes at +16); from byte 1024 up to 4 MiB the start system, an EROFS whose
//! superblock is there; from 4 MiB the FIT with the kernel (linux/tools/fit.py).

use crate::block_map::SystemReader;
use crate::bytes::get32;
use crate::disk::Disk;
use crate::gpt::{Entry, Gpt, Guid};
use crate::hash::Sha256;

const UBOOT_ENTRY: usize = 1;
pub const BOOT_ENTRY: usize = 2;
const ROOT_ENTRY: usize = 3;
const DATA_ENTRY: usize = 4;
const INFO_ENTRY: usize = 5;
pub const GAMES_ENTRY: usize = 6;
pub const BOOT_NEXT_ENTRY: usize = 8;
pub const BOOT_NEXT_NAME: &str = "boot_next";
pub const LAYOUT_BASE: u64 = 8 << 20;

pub const CHUNK: usize = 1 << 20;
const FIRST_BYTES: usize = 64 << 10;
const FLUSH_BYTES: usize = 8 << 20;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Shape {
    /// LBA of the half the boot entry names.
    pub running_half: u64,
    pub other_half: u64,
    pub half_sectors: u64,
    pub root: u64,
    pub root_sectors: u64,
    pub sector_size: u32,
}

impl Shape {
    /// An error when the table is not this layout's: uboot at 8 MiB with an equal spare, boot in one half of the pair
    /// behind it, root behind that pair, and data right behind root (a card with a second copy of the system has that copy
    /// there, and is refused).
    pub fn read(gpt: &Gpt) -> Result<Self, String> {
        if gpt.count() < BOOT_NEXT_ENTRY {
            return Err("the table has too few entries".into());
        }
        for (n, name) in (1..).zip(["uboot", "boot", "root", "data"]) {
            let entry = gpt.entry(n);
            if !entry.used() || entry.name != name || entry.sectors() == 0 {
                return Err(format!("entry {n} is not {name}"));
            }
        }
        let sector_size = gpt.sector_size();
        let base = LAYOUT_BASE / u64::from(sector_size);
        let (uboot, boot) = (gpt.entry(UBOOT_ENTRY), gpt.entry(BOOT_ENTRY));
        let root = gpt.entry(ROOT_ENTRY);
        // Two equal parts from a sector on: the second one's start, and the end. No table of a card is refused for a sum
        // that a u64 does not hold.
        let pair = |from: u64, sectors: u64| {
            let second = from.checked_add(sectors)?;
            Some((second, second.checked_add(sectors)?))
        };
        let past = || "an entry that ends past any disk".to_owned();
        let (_, first) = pair(base, uboot.sectors()).ok_or_else(past)?;
        let half_sectors = boot.sectors();
        let (second, behind) = pair(first, half_sectors).ok_or_else(past)?;
        if uboot.first != base {
            return Err("uboot is not at 8 MiB".into());
        }
        let other_half = match boot.first {
            half if half == first => second,
            half if half == second => first,
            _ => return Err("boot is in neither half of its pair".into()),
        };
        if root.first != behind {
            return Err("root is not right behind boot's pair".into());
        }
        let root_end = root.first.checked_add(root.sectors()).ok_or_else(past)?;
        if gpt.entry(DATA_ENTRY).first != root_end {
            return Err("data is not right behind root".into());
        }
        let next = boot_next(gpt);
        for n in DATA_ENTRY + 1..=gpt.count() {
            let entry = gpt.entry(n);
            let expected = n == BOOT_NEXT_ENTRY && next.is_some();
            if entry.used() && !expected && entry.first < root_end {
                return Err(format!("entry {n} lies in the system's part"));
            }
        }
        let in_place = |e: &Entry| e.first == other_half && e.sectors() == half_sectors;
        if gpt.entry(BOOT_NEXT_ENTRY).used() && !next.is_some_and(in_place) {
            return Err("entry 8 is not the other boot half".into());
        }
        Ok(Self {
            running_half: boot.first,
            other_half,
            half_sectors,
            root: root.first,
            root_sectors: root.sectors(),
            sector_size,
        })
    }

    /// Sectors in bytes. More than any disk has are past every disk's end.
    pub fn bytes(&self, sectors: u64) -> u64 {
        sectors.saturating_mul(self.sector_size.into())
    }

    pub fn root_at(&self) -> u64 {
        self.bytes(self.root)
    }

    pub fn root_bytes(&self) -> u64 {
        self.bytes(self.root_sectors)
    }

    pub fn half_bytes(&self) -> u64 {
        self.bytes(self.half_sectors)
    }
}

/// The boot_next entry: named so and in number 8.
pub fn boot_next(gpt: &Gpt) -> Option<&Entry> {
    if gpt.count() < BOOT_NEXT_ENTRY {
        return None;
    }
    let entry = gpt.entry(BOOT_NEXT_ENTRY);
    (entry.used() && entry.name == BOOT_NEXT_NAME).then_some(entry)
}

pub fn clear_boot_next(gpt: &mut Gpt) {
    if boot_next(gpt).is_some() {
        *gpt.entry_mut(BOOT_NEXT_ENTRY) = Entry::default();
    }
}

/// A version 5 GUID: one the image was built with, the same on every card (D60firstboot's is_pinned).
fn name_based(guid: Guid) -> bool {
    guid.0[7] >> 4 == 5 && guid.0[8] >> 6 == 2
}

/// Whether D60firstboot has nothing left to write into this table: the image's own GUIDs are replaced, the games entry is
/// made and no longer the reserved one that a start formats, and info is retired. Until then the table is that script's
/// alone. It writes with sfdisk beside us and holds no lock we could wait for, so an older table put back over its last
/// step would have the next start format the games drive.
pub fn first_start_done(gpt: &Gpt) -> bool {
    const RESERVED: Guid = Guid::new(0x8da63339_0007_60c0_c436_083ac8230908);
    const BASIC_DATA: Guid = Guid::new(0xebd0a0a2_b9e5_4433_87c0_68b6b72699c7);
    if gpt.count() < GAMES_ENTRY || name_based(gpt.disk_guid()) {
        return false;
    }
    let of_the_image = |n| gpt.entry(n).used() && name_based(gpt.entry(n).unique);
    if (UBOOT_ENTRY..=INFO_ENTRY).any(of_the_image) {
        return false;
    }
    let (info, games) = (gpt.entry(INFO_ENTRY), gpt.entry(GAMES_ENTRY));
    if !games.used() {
        return false;
    }
    if games.name != "games" {
        return true; // the user's own: the script leaves it, and info, alone
    }
    games.kind != RESERVED
        && (games.kind != BASIC_DATA || info.kind != BASIC_DATA || info.name != "info")
}

/// The table as it is now, read again just before it is changed and written back whole: D60firstboot writes it too. An
/// error when an entry the update rests on (1 to 3, 8) is no longer what `gpt` says.
pub fn reread_table(disk: &Disk, gpt: &mut Gpt) -> Result<(), String> {
    let now = Gpt::load(disk)?;
    let ours = [UBOOT_ENTRY, BOOT_ENTRY, ROOT_ENTRY, BOOT_NEXT_ENTRY];
    let same = now.count() == gpt.count()
        && ours.into_iter().all(|n| {
            let (a, b) = (gpt.entry(n), now.entry(n));
            let what = |e: &Entry| (e.kind, e.first, e.last, e.name.clone());
            (!a.used() && !b.used()) || what(a) == what(b)
        });
    if !same {
        return Err("the system's entries changed meanwhile".into());
    }
    *gpt = now;
    Ok(())
}

/// Told the bytes that are done, as the work goes on.
pub type Moved<'a> = &'a dyn Fn(u64);

/// For work that nobody is told of.
pub const QUIET: Moved = &|_| {};

/// What is left of a length, up to a chunk.
pub fn part(buffer: &mut [u8], left: u64) -> &mut [u8] {
    let part = buffer.len().min(left.try_into().unwrap_or(usize::MAX));
    &mut buffer[..part]
}

/// The SHA-256 of `length` bytes from `offset`.
pub fn hash_range(disk: &Disk, offset: u64, length: u64, moved: Moved) -> Result<String, String> {
    let mut sha = Sha256::new();
    let mut buffer = vec![0; CHUNK];
    let mut done = 0;
    while done < length {
        let part = part(&mut buffer, length - done);
        disk.read(offset.saturating_add(done), part)?;
        sha.update(part);
        done += part.len() as u64;
        moved(part.len() as u64);
    }
    Ok(sha.hex())
}

/// The bytes a boot half's image has, by its header. None when there is no such header.
pub fn boot_image_bytes(card: &Disk, shape: &Shape, half: u64) -> Option<u64> {
    let mut header = [0; 512];
    card.read(shape.bytes(half), &mut header).ok()?;
    let bytes = (u64::from(get32(&header, 12)) + u64::from(get32(&header, 8))) * 512;
    (header[..8] == *b"THIMSFIT" && bytes <= shape.half_bytes()).then_some(bytes)
}

/// Copies `size` bytes from `from` in `source` to the card at `to`, flushes and reads them back. An error unless what the
/// card then has is `want`.
pub fn copy_to_card(
    card: &Disk,
    to: u64,
    (source, from): (&Disk, u64),
    size: u64,
    want: &str,
    moved: Moved,
) -> Result<(), String> {
    let mut buffer = vec![0; CHUNK];
    let mut done = 0;
    while done < size {
        let part = part(&mut buffer, size - done);
        source.read(from.saturating_add(done), part)?;
        card.write(to.saturating_add(done), part)?;
        done += part.len() as u64;
        moved(part.len() as u64);
    }
    card.flush()?;
    if hash_range(card, to, size, moved)? != want {
        return Err("the boot half reads back different".into());
    }
    Ok(())
}

/// Why a system was not written.
#[derive(Debug)]
pub enum NotWritten {
    /// What the source gave is not the system that is wanted. The first 64 KiB on the card then stay clear.
    Source(String),
    Card(String),
}

/// Writes the system: its first 64 KiB are cleared first and written last, so a system that is not whole has no superblock
/// and is never taken for one. Everything is flushed every 8 MiB and read back at the end; a piece that reads back
/// different is written again, three times at most.
pub fn write_system(
    card: &Disk,
    at: u64,
    source: &SystemReader,
    want: &str,
    writing: Moved,
    reading: Moved,
) -> Result<(), NotWritten> {
    use NotWritten::{Card, Source};
    let size = source.size();
    let mut first = vec![0; FIRST_BYTES];
    let first = part(&mut first, size);
    source.read(0, first).map_err(Source)?;
    card.write(at, &vec![0; first.len()])
        .and_then(|()| card.flush())
        .map_err(Card)?;
    let mut sha = Sha256::new();
    sha.update(first);
    let mut buffer = vec![0; CHUNK];
    let mut unflushed = 0;
    let mut offset = first.len() as u64;
    while offset < size {
        // Up to the next whole chunk, so that every later one starts at a multiple of CHUNK.
        let to_whole = CHUNK - (offset % CHUNK as u64) as usize;
        let part = part(&mut buffer[..to_whole], size - offset);
        source.read(offset, part).map_err(Source)?;
        sha.update(part);
        card.write(at + offset, part).map_err(Card)?;
        offset += part.len() as u64;
        unflushed += part.len();
        if unflushed >= FLUSH_BYTES {
            card.flush().map_err(Card)?;
            unflushed = 0;
        }
        writing(part.len() as u64);
    }
    card.flush().map_err(Card)?;
    if sha.hex() != want {
        return Err(Source("the new system is not what was prepared".into()));
    }
    card.write(at, first)
        .and_then(|()| card.flush())
        .map_err(Card)?;
    for pass in 0.. {
        let told = if pass == 0 { reading } else { QUIET };
        if hash_range(card, at, size, told).is_ok_and(|back| back == want) {
            return Ok(());
        }
        if pass == 3 {
            break;
        }
        write_differences(card, at, source, writing)?;
    }
    Err(Card("the card does not read back what was written".into()))
}

/// What differs from the source, and only that, is written again.
fn write_differences(
    card: &Disk,
    at: u64,
    source: &SystemReader,
    writing: Moved,
) -> Result<(), NotWritten> {
    let (mut buffer, mut have) = (vec![0; CHUNK], vec![0; FIRST_BYTES]);
    let mut offset = 0;
    while offset < source.size() {
        let whole = part(&mut buffer, source.size() - offset);
        source.read(offset, whole).map_err(NotWritten::Source)?;
        for (piece, start) in whole.chunks(FIRST_BYTES).zip((0..).step_by(FIRST_BYTES)) {
            let place = at + offset + start;
            let have = &mut have[..piece.len()];
            if card.read(place, have).is_err() || have != piece {
                card.write(place, piece).map_err(NotWritten::Card)?;
            }
        }
        offset += whole.len() as u64;
        writing(0);
    }
    card.flush().map_err(NotWritten::Card)
}
