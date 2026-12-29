// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The update file (linux/docs/update.md, "The update file"): a POSIX ustar archive,
//! thimsy-linux-<version>-<device>.update.tar, written by linux/src/thimsy-update/tools/mkupdate.py from the release
//! build (board/<family>/post-image.d/50-update-file.sh). Its members, in this order:
//!
//! ```text
//! manifest     key=value lines (below), UTF-8, '#' comments
//! uboot.itb    optional: the U-Boot the uboot entry holds
//! boot.img     the boot entry's contents (fit.py's header and FIT)
//! root.erofs   the root entry's EROFS
//! ```
//!
//! The manifest:
//!
//! ```text
//! format=1
//! device=<device id>          ro.thimsy.device.id of the units it installs on
//! family=<family>             ro.thimsy.family
//! version=<version>           ro.thimsy.version it installs
//! release=<release name>      optional ("test 48")
//! commit=<7 hex>              optional
//! signature=none              the slot the security audit fills; any other value is refused until the updater knows
//!                             that scheme
//! image.<name>.file=<member>  for name in uboot, boot, root (uboot optional)
//! image.<name>.size=<bytes>
//! image.<name>.sha256=<64 hex>
//! ```
//!
//! Unknown keys are ignored, so a later format can add some. Nothing is unpacked: the updater streams each image from
//! the archive straight into its spare half, hashing it on the way.

use std::collections::BTreeMap;
use std::fs::File;
use std::io;
use std::os::unix::fs::FileExt;

use thimsy_base::{path, show, sys, until_nul};

use crate::hash;
use crate::updater::Failed;

const BLOCK: usize = 512;
const MAX_MANIFEST: u64 = 64 << 10;

/// A member of the archive: where its data starts in the file, and its size.
#[derive(Debug)]
struct Member {
    name: Vec<u8>,
    offset: u64,
    size: u64,
}

/// The three regions of the card that an update replaces, in the card's order.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Region {
    Uboot,
    Boot,
    Root,
}

impl Region {
    pub const ALL: [Self; 3] = [Self::Uboot, Self::Boot, Self::Root];

    /// Its GPT entry's name, and the manifest's.
    pub fn name(self) -> &'static str {
        ["uboot", "boot", "root"][self as usize]
    }
}

#[derive(Clone, Debug)]
pub struct Image {
    pub region: Region,
    /// Its archive member.
    pub member: Vec<u8>,
    pub size: u64,
    pub sha256: Vec<u8>,
    /// In the update file, from the archive.
    pub offset: u64,
}

#[derive(Clone, Debug)]
pub struct Manifest {
    pub device: Vec<u8>,
    pub family: Vec<u8>,
    pub version: Vec<u8>,
    #[cfg(test)]
    pub release: Vec<u8>,
    #[cfg(test)]
    pub commit: Vec<u8>,
    pub signature: Vec<u8>,
    /// In the card's order, those that are there.
    pub images: Vec<Image>,
}

fn format(why: impl std::fmt::Display) -> Failed {
    Failed::new("format", format!("format: {why}"))
}

fn damaged(why: impl std::fmt::Display) -> Failed {
    Failed::new("damaged", format!("damaged: {why}"))
}

fn no_file(why: impl std::fmt::Display) -> Failed {
    Failed::new("nofile", format!("nofile: {why}"))
}

/// An octal field (NUL or space terminated, leading spaces allowed). None when malformed.
fn octal(field: &[u8]) -> Option<u64> {
    let field = &field[field.iter().take_while(|c| **c == b' ').count()..];
    let digits = field
        .iter()
        .take_while(|c| matches!(c, b'0'..=b'7'))
        .count();
    if digits == 0 || !matches!(field.get(digits), None | Some(0 | b' ')) {
        return None;
    }
    field[..digits]
        .iter()
        .try_fold(0u64, |v, c| Some(v.checked_mul(8)? | u64::from(c - b'0')))
}

/// The archive's members: ustar headers with their checksums, regular files only, up to the end-of-archive block.
fn read_tar(file: &File, file_size: u64) -> Result<Vec<Member>, Failed> {
    let mut members: Vec<Member> = vec![];
    let mut at = 0;
    loop {
        if at + BLOCK as u64 > file_size {
            return Err(damaged("the archive ends without its end block"));
        }
        let mut h = [0; BLOCK];
        file.read_exact_at(&mut h, at)
            .map_err(|_| damaged("cannot read the archive"))?;
        if h == [0; BLOCK] {
            return if members.is_empty() {
                Err(damaged("an empty archive"))
            } else {
                Ok(members)
            };
        }
        // The checksum counts its own field as spaces.
        let sum = |bytes: &[u8]| bytes.iter().map(|b| u64::from(*b)).sum::<u64>();
        let sum = sum(&h[..148]) + 8 * u64::from(b' ') + sum(&h[156..]);
        if octal(&h[148..156]) != Some(sum) {
            return Err(damaged("a header fails its checksum"));
        }
        if h[257..262] != *b"ustar" {
            return Err(format("not a ustar archive"));
        }
        let size = octal(&h[124..136]).ok_or_else(|| damaged("a member's size"))?;
        let mut name = until_nul(&h[..100]).to_vec();
        let prefix = until_nul(&h[345..500]);
        if !prefix.is_empty() {
            name = [prefix, b"/", &name].concat();
        }
        if !matches!(h[156], b'0' | 0) {
            return Err(format(format_args!(
                "member {} is not a plain file",
                show(&name)
            )));
        }
        let offset = at + BLOCK as u64;
        if size > file_size - offset {
            return Err(damaged("the archive is cut short"));
        }
        if members.iter().any(|m| m.name == name) {
            return Err(format(format_args!(
                "member {} is there twice",
                show(&name)
            )));
        }
        at = offset + size.next_multiple_of(BLOCK as u64);
        members.push(Member { name, offset, size });
    }
}

fn trim(text: &[u8]) -> &[u8] {
    let blank = |c: &u8| matches!(c, b' ' | b'\t' | b'\r');
    let start = text.iter().take_while(|c| blank(c)).count();
    let end = text[start..].iter().rev().take_while(|c| blank(c)).count();
    &text[start..text.len() - end]
}

/// Decimal digits alone, 19 at most.
fn parse_size(text: &[u8]) -> Option<u64> {
    let digits = (1..=19).contains(&text.len()) && text.iter().all(u8::is_ascii_digit);
    digits.then(|| text.iter().fold(0, |v, c| v * 10 + u64::from(c - b'0')))
}

impl Manifest {
    /// Checks the format, the required keys and every image's fields. The images' offsets are not known yet.
    pub fn parse(text: &[u8]) -> Result<Self, Failed> {
        let mut values = BTreeMap::new();
        for line in text.split(|c| *c == b'\n').map(trim) {
            if line.is_empty() || line[0] == b'#' {
                continue;
            }
            let Some(eq) = line.iter().position(|c| *c == b'=').filter(|eq| *eq > 0) else {
                return Err(format("a manifest line without key=value"));
            };
            let key = trim(&line[..eq]);
            if values.insert(key, trim(&line[eq + 1..])).is_some() {
                return Err(format(format_args!("manifest key {} twice", show(key))));
            }
        }
        let given = |key: &str| values.get(key.as_bytes()).copied();
        let value = |key: &str| given(key).unwrap_or_default().to_vec();
        if value("format") != b"1" {
            return Err(format(format_args!(
                "manifest format {} is not 1",
                show(&value("format"))
            )));
        }
        let mut manifest = Self {
            device: value("device"),
            family: value("family"),
            version: value("version"),
            #[cfg(test)]
            release: value("release"),
            #[cfg(test)]
            commit: value("commit"),
            signature: given("signature").unwrap_or(b"none").to_vec(),
            images: vec![],
        };
        if manifest.device.is_empty() || manifest.family.is_empty() || manifest.version.is_empty() {
            return Err(format("the manifest names no device, family or version"));
        }
        for region in Region::ALL {
            let name = region.name();
            let [member, size, sha256] =
                ["file", "size", "sha256"].map(|what| given(&format!("image.{name}.{what}")));
            if member.is_none() && size.is_none() && sha256.is_none() {
                if region == Region::Uboot {
                    continue;
                }
                return Err(format(format_args!("the manifest has no {name} image")));
            }
            let image = Image {
                region,
                member: member.unwrap_or_default().to_vec(),
                size: size.and_then(parse_size).unwrap_or(0),
                sha256: sha256.unwrap_or_default().to_vec(),
                offset: 0,
            };
            if image.member.is_empty() || image.size == 0 || !hash::is_sha256_hex(&image.sha256) {
                return Err(format(format_args!(
                    "the {name} image's file, size or sha256"
                )));
            }
            manifest.images.push(image);
        }
        Ok(manifest)
    }

    /// The whole file: the member list, the manifest (the first member), and each image's member found with its size
    /// equal to the manifest's.
    pub fn open(name: &[u8]) -> Result<Self, Failed> {
        let why = |e: io::Error| no_file(sys::strerror(sys::code(&e)));
        let file = File::open(path(name)).map_err(why)?;
        let size = match file.metadata() {
            Ok(about) if about.is_file() => about.len(),
            _ => return Err(no_file("not a plain file")),
        };
        let members = read_tar(&file, size)?;
        let first = &members[0];
        if first.name != b"manifest" {
            return Err(format("the first member is not the manifest"));
        }
        if first.size > MAX_MANIFEST {
            return Err(format("the manifest is too large"));
        }
        let mut text = vec![0; first.size as usize];
        file.read_exact_at(&mut text, first.offset)
            .map_err(|_| damaged("cannot read the manifest"))?;
        let mut manifest = Self::parse(&text)?;
        for image in &mut manifest.images {
            let shown = show(&image.member);
            let Some(member) = members.iter().find(|m| m.name == image.member) else {
                return Err(damaged(format_args!("no member {shown}")));
            };
            if member.size != image.size {
                return Err(damaged(format_args!("{shown} is not the manifest's size")));
            }
            image.offset = member.offset;
        }
        Ok(manifest)
    }

    pub fn image(&self, region: Region) -> Option<&Image> {
        self.images.iter().find(|i| i.region == region)
    }
}
