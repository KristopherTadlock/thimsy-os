// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The icon and the title that every Nintendo DS game carries in its banner, and small records of them, so that a ROM is
//! read once (nano/NanoNdsBanner.h).

use std::fs::{DirBuilder, File, Metadata};
use std::io::Read;
use std::os::unix::fs::{DirBuilderExt, MetadataExt};

use crate::files::{self, Sync};
use crate::wire_struct;

mod book;
mod rom;

pub use book::{Book, Icon, News};
use rom::{HEADER, Rom};

/// Version 1 of the banner: the icon and six titles.
const BANNER: usize = 0x840;
/// A ROM is at most 512 MB.
const MAX_BANNER_AT: u32 = 512 << 20;
/// 32 x 32 pixels, RGBA.
const ICON_BYTES: usize = 32 * 32 * 4;
/// Of a record; those that are read here have 120 at most.
const MAX_RECORD_TITLE: usize = 256;
const MAX_TITLE: usize = 120;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Banner {
    pub title: Vec<u8>,
    /// Empty: there is none.
    pub rgba: Vec<u8>,
}
wire_struct!(Banner { title, rgba });

/// Why there is no banner.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum No {
    /// The file could not be read, which says nothing about the game.
    Unread,
    /// It is no game, or a damaged one.
    Game,
}

/// Whom the log's lines go to.
pub trait Log {
    fn warning(&self, line: &[u8]);
    fn debug(&self, line: &[u8]);
}

/// The checksum of the header and the banner: CRC-16 with the reversed polynomial 0x8005, from 0xFFFF.
fn crc16(data: &[u8]) -> u16 {
    data.iter().fold(0xFFFF, |crc, &byte| {
        (0..8).fold(crc ^ u16::from(byte), |crc, _| {
            if crc & 1 == 1 {
                (crc >> 1) ^ 0xA001
            } else {
                crc >> 1
            }
        })
    })
}

/// The number at a place that is known to be inside.
fn u16_at(data: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([data[at], data[at + 1]])
}
fn u32_at(data: &[u8], at: usize) -> u32 {
    u32::from(u16_at(data, at)) | u32::from(u16_at(data, at + 2)) << 16
}

/// Reads the banner of a .nds, or of the first .nds in a .zip.
pub fn read(path: &[u8], log: &impl Log) -> Result<Banner, No> {
    let refused = |why: &str| {
        log.warning(&[b"ndsbanner: ", path, b": ", why.as_bytes()].concat());
    };
    let mut rom = Rom::open(path, refused)?;
    if rom.size() < (HEADER + BANNER) as u64 {
        return Err(No::Game);
    }
    let header: [u8; HEADER] = rom.read(0).inspect_err(|_| refused("header read failed"))?;
    // Its own checksum and the fixed one of the logo: both hold for a genuine, whole image.
    if u16_at(&header, 0x15E) != crc16(&header[..0x15E]) || u16_at(&header, 0x15C) != 0xCF56 {
        refused("header checksum mismatch");
        return Err(No::Game);
    }
    let at = u32_at(&header, 0x68);
    if !(HEADER as u32..=MAX_BANNER_AT).contains(&at) || u64::from(at) + BANNER as u64 > rom.size()
    {
        refused(&format!("bad banner offset 0x{at:x}"));
        return Err(No::Game);
    }
    let banner: [u8; BANNER] = rom
        .read(at.into())
        .inspect_err(|_| refused(&format!("banner read failed (offset 0x{at:x})")))?;
    if !(1..=3).contains(&banner[0]) {
        return Err(No::Game);
    }
    // The first checksum, which every version has.
    if u16_at(&banner, 2) != crc16(&banner[0x20..]) {
        refused("banner checksum mismatch");
        return Err(No::Game);
    }
    Ok(Banner {
        title: title(&banner),
        rgba: icon(&banner),
    })
}

/// 16 tiles of 8 x 8, 4 bits a pixel with the low half first, in a palette of 16 colours whose first is transparent.
fn icon(banner: &[u8; BANNER]) -> Vec<u8> {
    let (tiles, palette) = (&banner[0x20..0x220], &banner[0x220..0x240]);
    let mut rgba = Vec::with_capacity(ICON_BYTES);
    for (y, x) in (0..32).flat_map(|y| (0..32).map(move |x| (y, x))) {
        let tile = y / 8 * 4 + x / 8;
        let two = tiles[tile * 32 + y % 8 * 4 + x % 8 / 2];
        let index = usize::from(if x % 2 == 1 { two >> 4 } else { two & 0xF });
        let colour = u16_at(palette, index * 2);
        let part = |shift: u32| ((colour >> shift & 0x1F) * 255 / 31) as u8;
        rgba.extend(match index {
            0 => [0; 4],
            _ => [part(0), part(5), part(10), 255],
        });
    }
    rgba
}

/// The English one, else the first that is not empty.
fn title(banner: &[u8; BANNER]) -> Vec<u8> {
    // Japanese, English, French, German, Italian, Spanish.
    [1, 0, 2, 3, 4, 5]
        .iter()
        .map(|language| title_of(&banner[0x240 + language * 0x100..][..0x100]))
        .find(|title| !title.is_empty())
        .unwrap_or_default()
}

/// "Name\nSubtitle\nPublisher" as "Name Subtitle": the last of several lines is the publisher on every retail cartridge.
fn title_of(utf16: &[u8]) -> Vec<u8> {
    let text = utf8_text(utf16);
    let trimmed = |line: &[u8]| {
        let line: Vec<u8> = line.iter().copied().filter(|&c| c != b'\r').collect();
        let start = line.iter().position(|&c| c > b' ')?;
        let end = line.iter().rposition(|&c| c > b' ')?;
        Some(line[start..=end].to_vec())
    };
    let mut lines: Vec<Vec<u8>> = text.split(|&c| c == b'\n').filter_map(trimmed).collect();
    if lines.len() >= 2 {
        lines.pop();
    }
    let mut title = lines.join(&b' ');
    if title.len() > MAX_TITLE {
        // Never in the middle of a character.
        let end = (0..=MAX_TITLE).rfind(|&at| title[at] & 0xC0 != 0x80);
        title.truncate(end.unwrap_or(0));
    }
    title
}

/// Up to a zero. Half of a pair is left out, but for a first half at the very end, which stays as it is.
fn utf8_text(utf16: &[u8]) -> Vec<u8> {
    let units: Vec<u16> = utf16
        .as_chunks()
        .0
        .iter()
        .map(|&unit| u16::from_le_bytes(unit))
        .take_while(|&unit| unit != 0)
        .collect();
    let mut text = Vec::with_capacity(units.len());
    for c in char::decode_utf16(units.iter().copied()).flatten() {
        text.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes());
    }
    if let Some(&last @ 0xD800..0xDC00) = units.last()
        && units.len() * 2 == utf16.len()
    {
        text.extend_from_slice(&[
            0xE0 | (last >> 12) as u8,
            0x80 | (last >> 6 & 0x3F) as u8,
            0x80 | (last & 0x3F) as u8,
        ]);
    }
    text
}

/// Names the record files and tells icons apart. Another start than FNV's own, by an old slip: a change would leave every
/// record on every device behind.
fn hash(data: &[u8]) -> u64 {
    data.iter().fold(1_469_598_103_934_665_603, |hash, &byte| {
        (hash ^ u64::from(byte)).wrapping_mul(1_099_511_628_211)
    })
}

fn record_path(dir: &[u8], prefix: &str, key: &[u8]) -> Vec<u8> {
    let name = format!("/{prefix}{:016x}.bin", hash(key));
    [dir, name.as_bytes()].concat()
}

/// The file that a result is from, not just its path: a copy that finished after the first look, or a replaced game, has
/// another size or time.
fn ident_of(file: &Metadata) -> u64 {
    file.size() << 20 ^ file.mtime() as u64
}

/// "NDSB", the title's length in 32 bits, the title and the pixels; or "NDSX" for a ROM without a usable banner, so that it
/// is not read at every start. A cut one is none.
fn read_record(path: &[u8]) -> Option<Banner> {
    let file = File::open(crate::path(path)).ok()?;
    let mut record = Vec::new();
    // After an error what was read counts.
    let _ = file
        .take((8 + MAX_RECORD_TITLE + ICON_BYTES) as u64)
        .read_to_end(&mut record);
    if record.starts_with(b"NDSX") {
        return Some(Banner::default());
    }
    let (size, rest) = record.strip_prefix(b"NDSB")?.split_first_chunk()?;
    let size = u32::from_le_bytes(*size) as usize;
    if size > MAX_RECORD_TITLE {
        return None;
    }
    let (title, rest) = rest.split_at_checked(size)?;
    Some(Banner {
        title: title.to_vec(),
        rgba: rest.get(..ICON_BYTES)?.to_vec(),
    })
}

/// Not synced: after a power cut a record is whole or is read as none.
fn write_record(path: &[u8], banner: &Banner) -> bool {
    let record = if banner.rgba.len() == ICON_BYTES {
        let size = (banner.title.len() as u32).to_le_bytes();
        [b"NDSB", &size[..], &banner.title, &banner.rgba].concat()
    } else {
        b"NDSX".to_vec()
    };
    files::write_file(path, &record, 0o644, Sync::None).is_ok()
}

/// One look at a game's banner.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Job {
    pub rom: Vec<u8>,
    pub known: bool,
    pub ident: u64,
    pub want_icon: bool,
}
wire_struct!(Job {
    rom,
    known,
    ident,
    want_icon
});

/// Where a [`Loaded`] is from.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum From {
    Same,
    File,
    Copy,
    Unread,
}
crate::wire_enum!(From { Same = 0, File = 1, Copy = 2, Unread = 3 });

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Loaded {
    pub from: From,
    pub banner: Banner,
    pub ident: u64,
    pub retry_ms: i64,
}
wire_struct!(Loaded {
    from,
    banner,
    ident,
    retry_ms
});

impl Loaded {
    fn of(from: From, banner: Banner) -> Self {
        Self {
            from,
            banner,
            ident: 0,
            retry_ms: 0,
        }
    }
}

/// Reads a game's banner, or its record in `dir`.
pub fn load(dir: &[u8], job: &Job, log: &impl Log) -> Loaded {
    let file = std::fs::metadata(crate::path(&job.rom)).ok();
    // The file it is known from, or one whose storage is away: what is shown stays.
    let same = file.as_ref().is_none_or(|f| ident_of(f) == job.ident);
    if job.known && !job.want_icon && same {
        return Loaded::of(From::Same, Banner::default());
    }
    // A copy for the path alone: at a start the ROM's storage (a card, the shared view of internal storage) comes up well
    // after Nano, so that the size and the time in the record's key are not known yet.
    let copy_path = record_path(dir, "p_", &job.rom);
    let copy = read_record(&copy_path);
    if let Some(file) = &file
        && let Some(banner) = record_of(dir, job, file, log)
    {
        if file.is_file() && copy.as_ref() != Some(&banner) {
            write_record(&copy_path, &banner);
        }
        return Loaded {
            ident: ident_of(file),
            ..Loaded::of(From::File, banner)
        };
    }
    match copy {
        Some(copy) => Loaded::of(From::Copy, copy),
        None => Loaded {
            // A bad spot on a card is slow to read; storage may be up any moment.
            retry_ms: if file.is_some() { 60_000 } else { 5_000 },
            ..Loaded::of(From::Unread, Banner::default())
        },
    }
}

/// What this very file has, from its record or from the ROM, whose record is then made. None: it could not be read.
fn record_of(dir: &[u8], job: &Job, file: &Metadata, log: &impl Log) -> Option<Banner> {
    let key = format!("|{}|{}", file.size(), file.mtime());
    let path = record_path(dir, "", &[&job.rom, key.as_bytes()].concat());
    if let Some(banner) = read_record(&path) {
        return Some(banner);
    }
    if !file.is_file() {
        return Some(Banner::default());
    }
    let result = read(&job.rom, log);
    if result == Err(No::Unread) {
        return None;
    }
    let good = result.is_ok();
    let banner = result.unwrap_or_default();
    let above = dir.iter().rposition(|&c| c == b'/').unwrap_or(dir.len());
    for folder in [&dir[..above], dir] {
        let _ = DirBuilder::new().mode(0o755).create(crate::path(folder));
    }
    let kept = write_record(&path, &banner);
    let parts: [&[u8]; 6] = [
        b"ndsbanner: ",
        &job.rom,
        if good {
            b" -> ok title='"
        } else {
            b" -> rejected title='"
        },
        &banner.title,
        b"'",
        if kept { b"" } else { b" (no record written)" },
    ];
    log.debug(&parts.concat());
    Some(banner)
}

#[cfg(test)]
mod tests;
