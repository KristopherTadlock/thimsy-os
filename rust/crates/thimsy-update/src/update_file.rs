// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The update file, format 2 (linux/docs/update.md, "The update file"): a POSIX ustar archive written by
//! linux/src/thimsy-update/tools/mkupdate.py. One of two kinds:
//!
//! ```text
//! thimsy-linux-<from>-to-<to>-<device>.update.tar    a step: the blocks that changed since <from>
//! thimsy-linux-<version>-full-<device>.update.tar    whole: every block, from any version
//! ```
//!
//! Its members, in this order:
//!
//! ```text
//! manifest        key=value lines (below), UTF-8, '#' comments
//! programs.json   the new system's list of its programs on the games drive, as it is in that system; not there when it
//!                 has none (linux/docs/programs.md)
//! root.map        what the new system is made of (block_map.rs)
//! boot.img        the boot half: the start system and the kernel (linux/tools/fit.py). A step whose boot half did not
//!                 change leaves it out: the running one is copied
//! root.blocks     the update's own blocks of the system, 4 KiB each
//! programs/<folder>/<file>   the programs' files: all of them, or in a step those the old release did not have
//! ```
//!
//! The manifest:
//!
//! ```text
//! format=2
//! kind=step | whole
//! layout=<name>               the card layout it is for (/usr/share/thimsy/card-layout)
//! device=, family=, version=  as ro.thimsy.*; release= and commit= optional
//! needs=<words>               what the updater must know to install it; "programs" is the one word known here, any other
//!                             is refused
//! programs.size=, programs.sha256=    of programs.json
//! loader=<number>             the lowest U-Boot (thimsy.loader=N) it runs with; optional
//! signature=none              the slot the security audit fills; any other value is refused
//! from.version=, from.root.size=, from.root.sha256=     a step's: the system it starts from
//! root.size=, root.sha256=    the new system
//! root.map.sha256=, root.blocks.sha256=
//! boot.size=, boot.sha256=    the new boot half's image, whether boot.img is there or not
//! ```
//!
//! Other keys are ignored. Format 1 (two whole images, for cards with two systems) is refused.

use std::collections::BTreeMap;

use thimsy_base::{path, show, until_nul};

use crate::block_map::{self, BLOCK, BlockMap, blocks_of};
use crate::disk::Disk;
use crate::hash::{is_sha256_hex, sha256_hex};
use crate::programs::MAX_LIST;
use crate::record::Sum;
use crate::text::words;

const TAR_BLOCK: usize = 512;
const MAX_MANIFEST: u64 = 64 << 10;
const MAX_MAP: u64 = 4 << 20;
/// The largest system, in bytes.
const MOST_BYTES: u64 = 1 << 40;
pub const SUFFIX: &[u8] = b".update.tar";

/// A step that failed.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Failed {
    /// Short; linux/docs/update.md lists them, and Nano's Linux Updater turns each into a sentence: nofile, format, needs,
    /// signature, damaged, device, family, layout, loader, start:<version>, nodisk, emmc, busy, reset, battery, nodrive,
    /// space:<MB needed>:<MB missing>, nobackup, version, io, readback.
    pub reason: Vec<u8>,
    /// For the log.
    pub detail: String,
}

impl Failed {
    pub fn new(reason: impl Into<Vec<u8>>, detail: impl Into<String>) -> Self {
        Self {
            reason: reason.into(),
            detail: detail.into(),
        }
    }

    /// The reason stands in front of the detail too.
    fn both(reason: &str, why: impl std::fmt::Display) -> Self {
        Self::new(reason, format!("{reason}: {why}"))
    }
}

fn format(why: impl std::fmt::Display) -> Failed {
    Failed::both("format", why)
}

fn damaged(why: impl std::fmt::Display) -> Failed {
    Failed::both("damaged", why)
}

/// A member of the archive: where its data starts in the file, and its size.
#[derive(Clone, Debug)]
pub struct Member {
    pub name: Vec<u8>,
    pub offset: u64,
    pub size: u64,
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
fn read_tar(file: &Disk) -> Result<Vec<Member>, Failed> {
    let mut members: Vec<Member> = vec![];
    let mut at = 0;
    loop {
        if at + TAR_BLOCK as u64 > file.size() {
            return Err(damaged("the archive ends without its end block"));
        }
        let mut h = [0; TAR_BLOCK];
        file.read(at, &mut h)
            .map_err(|_| damaged("cannot read the archive"))?;
        if h == [0; TAR_BLOCK] {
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
        let shown = show(&name);
        if !matches!(h[156], b'0' | 0) {
            return Err(format(format_args!("member {shown} is not a plain file")));
        }
        let offset = at + TAR_BLOCK as u64;
        if size > file.size() - offset {
            return Err(damaged("the archive is cut short"));
        }
        if members.iter().any(|m| m.name == name) {
            return Err(format(format_args!("member {shown} is there twice")));
        }
        at = offset + size.next_multiple_of(TAR_BLOCK as u64);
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

/// What a step starts from.
#[derive(Clone, Debug)]
pub struct From {
    pub version: Vec<u8>,
    pub root: Sum,
}

#[derive(Clone, Debug)]
pub struct Manifest {
    /// None for a whole update.
    pub from: Option<From>,
    pub layout: Vec<u8>,
    pub device: Vec<u8>,
    pub family: Vec<u8>,
    pub version: Vec<u8>,
    pub signature: Vec<u8>,
    pub loader: u32,
    pub root: Sum,
    pub boot: Sum,
    map_sha: String,
    pub blocks_sha: String,
    /// The new system's list of programs. None when it has none.
    programs: Option<Sum>,
}

impl Manifest {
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
        let value = |key: &str| given(key).unwrap_or_default();
        match value("format") {
            b"2" => {}
            b"1" => {
                let why = "an update for cards with two copies of the system";
                return Err(Failed::both("layout", why));
            }
            other => {
                let why = format_args!("manifest format {} is not 2", show(other));
                return Err(format(why));
            }
        }
        let mut needs = words(value("needs"));
        if let Some(word) = needs.find(|word| *word != b"programs") {
            let why = "which this updater does not know";
            let why = format_args!("the update needs {}, {why}", show(word));
            return Err(Failed::both("needs", why));
        }
        let whole = match value("kind") {
            b"whole" => true,
            b"step" => false,
            _ => return Err(format("a kind that is neither step nor whole")),
        };
        let [layout, device, family, version] =
            ["layout", "device", "family", "version"].map(|key| value(key).to_vec());
        if [&layout, &device, &family, &version]
            .iter()
            .any(|v| v.is_empty())
        {
            return Err(format(
                "the manifest names no layout, device, family or version",
            ));
        }
        let loader = match given("loader") {
            None => 0,
            Some(number) => parse_size(number)
                .and_then(|n| u16::try_from(n).ok())
                .ok_or_else(|| format("the loader's number"))?,
        };
        let sha = |key: &str| {
            let sha = value(key);
            is_sha256_hex(sha).then(|| show(sha).into_owned())
        };
        let sum = |name: &str| {
            let size = parse_size(value(&format!("{name}.size"))).filter(|size| *size > 0);
            match (size, sha(&format!("{name}.sha256"))) {
                (Some(size), Some(sha)) => Ok(Sum { size, sha }),
                _ => Err(format(format_args!("{name}'s size or sha256"))),
            }
        };
        let (root, boot) = (sum("root")?, sum("boot")?);
        let (Some(map_sha), Some(blocks_sha)) = (sha("root.map.sha256"), sha("root.blocks.sha256"))
        else {
            return Err(format("the block map's or the blocks' sha256"));
        };
        let from = if whole {
            None
        } else {
            let version = value("from.version").to_vec();
            if version.is_empty() {
                return Err(format("a step that names no version it starts from"));
            }
            Some(From {
                version,
                root: sum("from.root")?,
            })
        };
        let programs = match words(value("needs")).next() {
            Some(_) => Some(sum("programs")?),
            None => None,
        };
        if programs.as_ref().is_some_and(|list| list.size > MAX_LIST) {
            return Err(format("the programs' list is too large"));
        }
        let blocks = |sum: &Sum| sum.size.is_multiple_of(BLOCK) && sum.size <= MOST_BYTES;
        if !blocks(&root) || !from.as_ref().is_none_or(|from| blocks(&from.root)) {
            return Err(format("a system that is no whole number of blocks"));
        }
        Ok(Self {
            from,
            layout,
            device,
            family,
            version,
            signature: given("signature").unwrap_or(b"none").to_vec(),
            loader: loader.into(),
            root,
            boot,
            map_sha,
            blocks_sha,
            programs,
        })
    }

    pub fn is_whole(&self) -> bool {
        self.from.is_none()
    }
}

/// An update file whose shape is good: the member list, the manifest, the block map and every size. The blocks and
/// boot.img are not read yet.
pub struct UpdateFile {
    pub path: Vec<u8>,
    pub manifest: Manifest,
    pub file: Disk,
    pub map: BlockMap,
    pub blocks_at: u64,
    pub blocks_size: u64,
    /// Where boot.img starts, when it is there.
    pub boot_at: Option<u64>,
    /// programs.json; empty when there is none.
    pub program_list: Vec<u8>,
    /// Named as below Linux/opt, <folder>/<file>.
    programs: Vec<Member>,
}

impl UpdateFile {
    pub fn open(path: &[u8]) -> Result<Self, Failed> {
        let file = Disk::open(path, false).map_err(|why| Failed::both("nofile", why))?;
        let members = read_tar(&file)?;
        let whole = |member: &Member| {
            let mut bytes = vec![0; member.size as usize];
            file.read(member.offset, &mut bytes).ok().map(|()| bytes)
        };
        let first = &members[0];
        if first.name != b"manifest" {
            return Err(format("the first member is not the manifest"));
        }
        if first.size > MAX_MANIFEST {
            return Err(format("the manifest is too large"));
        }
        let text = whole(first).ok_or_else(|| damaged("cannot read the manifest"))?;
        let manifest = Manifest::parse(&text)?;
        let member = |name: &str| members.iter().find(|m| m.name == name.as_bytes());
        let boot = member("boot.img");
        if boot.is_some_and(|boot| boot.size != manifest.boot.size) {
            return Err(damaged("boot.img is not the manifest's size"));
        }
        let (Some(map), Some(blocks)) = (member("root.map"), member("root.blocks")) else {
            return Err(damaged("a member is missing"));
        };
        if manifest.is_whole() && boot.is_none() {
            return Err(damaged("a member is missing"));
        }
        if map.size > MAX_MAP
            || !blocks.size.is_multiple_of(BLOCK)
            || blocks.size > manifest.root.size
        {
            return Err(damaged("a member's size"));
        }
        let map = whole(map)
            .filter(|map| sha256_hex(map) == manifest.map_sha)
            .ok_or_else(|| damaged("the block map does not match its SHA-256"))?;
        let program_list = match &manifest.programs {
            None => vec![],
            Some(sum) => member("programs.json")
                .filter(|list| list.size == sum.size)
                .and_then(whole)
                .filter(|list| sha256_hex(list) == sum.sha)
                .ok_or_else(|| damaged("the programs' list does not match its SHA-256"))?,
        };
        let old = manifest.from.as_ref().map_or(0, |from| from.root.size);
        let map = block_map::decode(
            &map,
            blocks_of(manifest.root.size),
            blocks_of(old),
            blocks_of(blocks.size),
        )
        .map_err(|why| Failed::new("damaged", why))?;
        let programs = members.iter().filter_map(|m| {
            Some(Member {
                name: m.name.strip_prefix(b"programs/")?.to_vec(),
                ..*m
            })
        });
        Ok(Self {
            path: path.to_vec(),
            map,
            blocks_at: blocks.offset,
            blocks_size: blocks.size,
            boot_at: boot.map(|boot| boot.offset),
            program_list,
            programs: programs.collect(),
            manifest,
            file,
        })
    }

    /// Where a program's file starts in this one, when it is in it.
    pub fn program(&self, path: &str, size: u64) -> Option<u64> {
        self.programs
            .iter()
            .find(|m| m.name == path.as_bytes() && m.size == size)
            .map(|m| m.offset)
    }
}

/// The update files in a folder, in the kernel's order.
pub fn files_in(folder: &[u8]) -> Vec<Vec<u8>> {
    use std::os::unix::ffi::OsStrExt;
    let entries = std::fs::read_dir(path(folder)).into_iter().flatten();
    entries
        .flatten()
        .map(|entry| entry.file_name().as_bytes().to_vec())
        .filter(|n| !n.starts_with(b".") && n.len() > SUFFIX.len() && n.ends_with(SUFFIX))
        .collect()
}
