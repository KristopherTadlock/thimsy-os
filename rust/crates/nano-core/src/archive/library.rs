// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What the C++ libraries give of an archive, and what that means.

use super::{Entry, Fault, Format};
use crate::wire::{Get, In};

/// The C++ side with one archive's file (nano/NanoArchive.cpp).
pub trait Library {
    /// Opens the archive and tells `each` of its entries in order, until that answers false.
    fn list(&self, each: &mut dyn FnMut(Listed) -> bool) -> Result<Opened, Fault>;
    /// Decodes an entry and gives `take` its bytes, until that answers false. Whatever it answers then does not count.
    fn read(&self, wanted: &Wanted, take: &mut dyn FnMut(&[u8]) -> bool) -> Result<(), Fault>;
    /// The device's memory, -1 when not known.
    fn total_kb(&self) -> i64;
}

pub enum Opened {
    /// An entry goes through as it is decoded.
    Streamed,
    /// 7z decodes a whole block in memory first. What was free when the archive was open, -1 when not known.
    Solid { free_kb: i64 },
}

pub struct Wanted<'a> {
    /// Its place in the list.
    pub number: usize,
    pub size: u64,
    /// For the log.
    pub name: &'a [u8],
    /// What the decoder may use in all.
    pub memory: u64,
}

/// An entry as its library has it, in the format's own terms.
pub enum Listed<'a> {
    Zip {
        name: &'a [u8],
        size: u64,
        /// The program's system is in the high byte.
        made_by: u32,
        unix_mode: u32,
        flags: u32,
        method: u32,
        crc: u32,
    },
    SevenZip {
        /// UTF-16, up to a zero.
        name: &'a [u8],
        size: u64,
        is_dir: bool,
        attributes: Option<u32>,
        block: Option<SolidBlock>,
    },
    Rar {
        name: &'a [u8],
        size: u64,
        is_dir: bool,
        is_link: bool,
        encrypted: bool,
        unsupported: bool,
    },
}

pub struct SolidBlock {
    pub number: u32,
    pub size: u64,
    /// The methods it is packed with; None when they could not be read.
    pub methods: Option<Vec<u64>>,
}
crate::wire_struct!(SolidBlock {
    number,
    size,
    methods
});

/// Its format, then the fields as they stand above.
impl<'a> Get<'a> for Listed<'a> {
    fn get(from: &mut In<'a>) -> Self {
        match from.get::<Format>() {
            Format::Zip => Self::Zip {
                name: from.get(),
                size: from.get(),
                made_by: from.get(),
                unix_mode: from.get(),
                flags: from.get(),
                method: from.get(),
                crc: from.get(),
            },
            Format::SevenZip => Self::SevenZip {
                name: from.get(),
                size: from.get(),
                is_dir: from.get(),
                attributes: from.get(),
                block: from.get(),
            },
            Format::Rar => Self::Rar {
                name: from.get(),
                size: from.get(),
                is_dir: from.get(),
                is_link: from.get(),
                encrypted: from.get(),
                unsupported: from.get(),
            },
            Format::None => panic!("wire: an entry of no format"),
        }
    }
}

const S_IFMT: u32 = 0o170000;
const S_IFLNK: u32 = 0o120000;
const S_IFDIR: u32 = 0o040000;

const ZIP_UNIX: u32 = 3;
const ZIP_ENCRYPTED: u32 = 1;
const ZIP_STORED: u32 = 0;
const ZIP_DEFLATED: u32 = 8;

const SEVEN_ZIP_AES: u64 = 0x06F1_0701;
/// Those that the SDK's decoder (7zDec.c) knows: Copy, Delta, LZMA2, LZMA, BCJ, BCJ2, PPC, IA64, ARM, ARMT and SPARC. A
/// block that it still turns down is met when it is decoded.
const SEVEN_ZIP_KNOWN: [u64; 11] = [
    0x0, 0x3, 0x21, 0x3_0101, 0x303_0103, 0x303_011B, 0x303_0205, 0x303_0401, 0x303_0501,
    0x303_0701, 0x303_0805,
];
/// The file is a link of Windows' (a reparse point).
const WINDOWS_LINK: u32 = 0x400;
/// The high half of the attributes is a Unix st_mode.
const HAS_UNIX_MODE: u32 = 0x8000;

impl Listed<'_> {
    pub(super) fn into_entry(self) -> Entry {
        match self {
            Self::Zip {
                name,
                size,
                made_by,
                unix_mode,
                flags,
                method,
                crc,
            } => {
                let kind = (made_by >> 8 == ZIP_UNIX).then_some(unix_mode & S_IFMT);
                Entry {
                    name: name.to_vec(),
                    size,
                    is_dir: matches!(name.last(), Some(b'/' | b'\\')) || kind == Some(S_IFDIR),
                    is_link: kind == Some(S_IFLNK),
                    encrypted: flags & ZIP_ENCRYPTED != 0,
                    unsupported: method != ZIP_STORED && method != ZIP_DEFLATED,
                    crc: Some(crc),
                    block: None,
                }
            }
            Self::SevenZip {
                name,
                size,
                is_dir,
                attributes,
                block,
            } => {
                let attributes = attributes.unwrap_or(0);
                // The first of its methods that says something.
                let methods = block.as_ref().map(|b| b.methods.as_deref());
                let odd = match methods {
                    None => None,
                    Some(None) => Some(false),
                    Some(Some(methods)) => methods
                        .iter()
                        .find(|m| !SEVEN_ZIP_KNOWN.contains(m))
                        .map(|&m| m == SEVEN_ZIP_AES),
                };
                Entry {
                    name: utf16_text(name),
                    size: if is_dir { 0 } else { size },
                    is_dir,
                    is_link: attributes & WINDOWS_LINK != 0
                        || (attributes & HAS_UNIX_MODE != 0
                            && (attributes >> 16) & S_IFMT == S_IFLNK),
                    encrypted: !is_dir && odd == Some(true),
                    unsupported: !is_dir && odd == Some(false),
                    crc: None,
                    block: block.map(|b| (b.number, b.size)),
                }
            }
            Self::Rar {
                name,
                size,
                is_dir,
                is_link,
                encrypted,
                unsupported,
            } => Entry {
                name: name.to_vec(),
                size,
                is_dir,
                is_link,
                encrypted,
                unsupported,
                crc: None,
                block: None,
            },
        }
    }
}

/// Up to the first zero. Half a pair becomes U+FFFD.
fn utf16_text(bytes: &[u8]) -> Vec<u8> {
    let units = bytes
        .as_chunks()
        .0
        .iter()
        .map(|&unit| u16::from_le_bytes(unit))
        .take_while(|&unit| unit != 0);
    let text: String = char::decode_utf16(units)
        .map(|c| c.unwrap_or(char::REPLACEMENT_CHARACTER))
        .collect();
    text.into_bytes()
}
