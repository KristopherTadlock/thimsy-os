// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The disk's GPT, as "sfdisk --dump" writes it:
//!
//! ```text
//! label: gpt
//! label-id: 5EED0000-...
//! last-lba: 31116254
//! sector-size: 512
//!
//! /dev/mmcblk1p4 : start=  1114112, size=  524288, type=933AC7E1-..., uuid=..., name="data", attrs="GUID:63"
//! ```

use thimsy_base::number;

/// More sectors than any disk has. Below it, no sum or product of the numbers here overflows.
const MOST_SECTORS: i64 = 1 << 42;
pub const MIB: i64 = 1 << 20;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Entry {
    pub number: u32,
    pub start: i64,
    /// The sector after its last
    pub end: i64,
    /// The type's and its own GUID, in lower case
    pub kind: String,
    pub guid: String,
    /// As sfdisk has it: a quote in it is written \x22
    pub name: Vec<u8>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Table {
    /// The disk's GUID, in lower case
    pub guid: String,
    /// The last sector an entry may use
    pub last: i64,
    /// Bytes in a sector
    pub sector: i64,
    pub entries: Vec<Entry>,
}

/// A number of sectors or bytes that a disk can have.
pub fn sectors(text: &[u8]) -> Option<i64> {
    number::exact(text).filter(|n| (0..MOST_SECTORS).contains(n) && text[0].is_ascii_digit())
}

fn guid(text: &[u8]) -> String {
    String::from_utf8_lossy(text).to_ascii_lowercase()
}

fn split<'a>(text: &'a [u8], at: &[u8]) -> Option<(&'a [u8], &'a [u8])> {
    let place = text.windows(at.len()).position(|part| part == at)?;
    Some((&text[..place], &text[place + at.len()..]))
}

impl Entry {
    /// None for a line that cannot be read. Its entry could be anything, so the table as a whole counts as unreadable.
    fn parse(node: &[u8], fields: &[u8]) -> Option<Self> {
        let digits = node.iter().rev().take_while(|c| c.is_ascii_digit()).count();
        let number = number::exact(&node[node.len() - digits..])?;
        // The name is all that is between its quotes, commas too, and is taken out before the rest is split: an entry
        // named "games,old" is the user's, not "games" to be formatted.
        let (fields, name) = match split(fields, b", name=\"") {
            Some((before, rest)) => (before, split(rest, b"\"")?.0),
            None => (fields, &[][..]),
        };
        let field = |key: &[u8]| {
            let value =
                |field: &'_ [u8]| Some(field.trim_ascii().strip_prefix(key)?.trim_ascii().to_vec());
            fields.split(|c| *c == b',').rev().find_map(value)
        };
        let (start, size) = (sectors(&field(b"start=")?)?, sectors(&field(b"size=")?)?);
        Some(Self {
            number: number.try_into().ok()?,
            start,
            end: start + size,
            kind: guid(&field(b"type=")?),
            guid: guid(&field(b"uuid=").unwrap_or_default()),
            name: name.to_vec(),
        })
    }
}

impl Table {
    /// None when this is no GPT, or not all of it can be read.
    pub fn parse(dump: &[u8]) -> Option<Self> {
        let mut label = None;
        let mut table = Self {
            guid: String::new(),
            last: 0,
            sector: 512,
            entries: Vec::new(),
        };
        for line in dump.split(|c| *c == b'\n') {
            if let Some(value) = line.strip_prefix(b"label: ") {
                label = Some(value);
            } else if let Some(value) = line.strip_prefix(b"label-id: ") {
                table.guid = guid(value);
            } else if let Some(value) = line.strip_prefix(b"last-lba: ") {
                table.last = sectors(value)?;
            } else if let Some(value) = line.strip_prefix(b"sector-size: ") {
                let whole = |n: &i64| (512..=MIB).contains(n) && n & (n - 1) == 0;
                table.sector = sectors(value).filter(whole)?;
            } else if let Some((node, fields)) = split(line, b" : ") {
                table.entries.push(Entry::parse(node, fields)?);
            }
        }
        (label == Some(b"gpt") && table.last > 0).then_some(table)
    }

    pub fn entry(&self, number: u32) -> Option<&Entry> {
        self.entries.iter().find(|entry| entry.number == number)
    }

    /// The sector after the last entry's.
    pub fn used(&self) -> i64 {
        self.entries.iter().map(|e| e.end).max().unwrap_or(0)
    }

    /// Sectors in a MiB.
    pub fn mib(&self) -> i64 {
        MIB / self.sector
    }
}

/// Whether a GUID (lower case) has this version, and the variant that all versions share.
fn has_version(guid: &str, version: u8) -> bool {
    let b = guid.as_bytes();
    b.len() == 36
        && b.iter().enumerate().all(|(at, c)| match at {
            8 | 13 | 18 | 23 => *c == b'-',
            _ => c.is_ascii_hexdigit(),
        })
        && b[14] == version
        && matches!(b[19], b'8' | b'9' | b'a' | b'b')
}

/// A name-based (version 5) GUID, as the image's are (OA-9); the kernel's, sfdisk's and the installer's are random.
pub fn is_pinned(guid: &str) -> bool {
    has_version(guid, b'5')
}

pub fn is_random(guid: &str) -> bool {
    has_version(guid, b'4')
}
