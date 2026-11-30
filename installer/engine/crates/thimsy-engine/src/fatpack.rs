//! Makes a card's info partition whole, in memory: a FAT12 or FAT16 volume
//! labelled `THIMSY-INFO` holding `README.TXT`, the hidden `firmware/`
//! folder with the device's firmware files, and `firmware.json`
//! (DEVICE-CATALOG 6.1). Nothing is edited on the card: the volume is made
//! here, written once and read back whole (linux-cfw-flow 5.4).
//!
//! Every byte is fixed by the inputs, so the same files give the same bytes.
//! The spec is the fork's `docs/linux/info-fat.md`, which the fork's
//! `tools/card_image.py` follows too; its rules, in short:
//!
//! - 512-byte sectors, 1 reserved sector, 2 FATs, 512 root entries, media
//!   0xF8, 32 sectors a track and 64 heads, the partition's offset as hidden
//!   sectors; FAT16 from 16 MiB, FAT12 below; the smallest power-of-two
//!   cluster that gives a FAT12 under 4,069 clusters or a FAT16 of 4,101 to
//!   32,768 clusters (2 KiB clusters at 64 MiB, RK3566's info; 4 KiB at
//!   96 MiB, the largest Snapdragon families' info, and at 128 MiB; 8 KiB
//!   at 256 MiB).
//! - Directory entries sorted by the UTF-8 bytes of their names (the volume
//!   label first in the root; `.` and `..` first elsewhere).
//! - A name that is a valid upper-case 8.3 name is written as that short name
//!   alone; any other name gets long-name entries and the short name
//!   `BASE~N.EXT`: the name's 8.3 characters upper-cased (others `_`, spaces
//!   and dots dropped), the base cut to fit, and N counting from 1, in sorted
//!   order, past every short name already in the folder.
//! - Clusters are given out from 2 in a pre-order walk (a folder, then what
//!   it holds, in sorted order), each file and folder in one run; an empty
//!   file has no cluster.
//! - Every time stamp is the release's `SOURCE_DATE_EPOCH`, clamped to
//!   FAT's 1980 to 2107; files have the archive attribute, folders the
//!   directory attribute, plus what the caller asks for (hidden and system
//!   for `firmware/` and `firmware.json`).
//! - Zeros everywhere else.
//!
//! The spec's golden fixture (info-fat.md section 10, the fork's
//! `linux/tests/fixtures/fwpack/`) is copied unchanged into
//! `src/tests/data/fwpack`; `tests/fatpack.rs` makes each of its cases and
//! checks the sha256 and the sector dumps, and that `Cards::firmware_json`
//! gives its `firmware.json`. A change to the spec reaches this crate as a
//! new copy of the fixture, never as a fixture written from this code.

use crate::error::Code;
use anyhow::{bail, Result};

pub const SECTOR: usize = 512;
const ROOT_ENTRIES: usize = 512;
const RESERVED: usize = 1;
const FATS: usize = 2;
const MEDIA: u8 = 0xF8;
/// FAT16 from this size, FAT12 below (DEVICE-CATALOG 6.1).
pub const FAT16_FROM: u64 = 16 << 20;

pub const ATTR_READ_ONLY: u8 = 0x01;
pub const ATTR_HIDDEN: u8 = 0x02;
pub const ATTR_SYSTEM: u8 = 0x04;
pub const ATTR_VOLUME: u8 = 0x08;
pub const ATTR_DIR: u8 = 0x10;
pub const ATTR_ARCHIVE: u8 = 0x20;
const ATTR_LFN: u8 = 0x0F;
/// The short names of a folder's `.` and `..` entries.
const DOT: &[u8; 11] = b".          ";
const DOTDOT: &[u8; 11] = b"..         ";

/// 1980-01-01T00:00:00Z and 2107-12-31T23:59:58Z: FAT's range.
const FAT_FIRST: u64 = 315_532_800;
const FAT_LAST: u64 = 4_354_819_198;

/// The volume: its size, where it starts on the card (for the boot
/// sector's hidden sectors), its label, serial and time stamp.
#[derive(Debug, Clone)]
pub struct Spec {
    pub bytes: u64,
    pub hidden_sectors: u32,
    pub label: String,
    pub serial: u32,
    pub epoch: u64,
}

/// A file to put in the volume: its `/`-separated path, its length, its
/// contents (may be empty when only [`plan`] is asked) and attributes to
/// add to the archive attribute.
#[derive(Debug, Clone)]
pub struct File<'a> {
    pub path: String,
    pub len: u64,
    pub data: &'a [u8],
    pub attr: u8,
}

/// A folder to make even if no file is in it, with attributes to add to
/// the directory attribute.
#[derive(Debug, Clone)]
pub struct Dir {
    pub path: String,
    pub attr: u8,
}

/// Cluster size and counts of a volume.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Geometry {
    pub fat16: bool,
    pub total_sectors: usize,
    pub sectors_per_cluster: usize,
    pub fat_sectors: usize,
    pub root_sectors: usize,
    pub clusters: usize,
}

impl Geometry {
    pub fn cluster_bytes(&self) -> usize {
        self.sectors_per_cluster * SECTOR
    }
    fn data_offset(&self) -> usize {
        (RESERVED + FATS * self.fat_sectors + self.root_sectors) * SECTOR
    }
}

/// The geometry of a volume of `bytes`.
pub fn geometry(bytes: u64) -> Result<Geometry> {
    if bytes % SECTOR as u64 != 0 {
        bail!("the info partition isn't a whole number of sectors");
    }
    let total = bytes / SECTOR as u64;
    if total > u32::MAX as u64 || total < 64 {
        bail!("an info partition of {bytes} bytes isn't supported");
    }
    let total = total as usize;
    let fat16 = bytes >= FAT16_FROM;
    let root_sectors = ROOT_ENTRIES * 32 / SECTOR;
    let (min, max) = if fat16 {
        (4085 + 16, 32_768)
    } else {
        (16, 4085 - 17)
    };
    let mut spc = 1;
    while spc <= 128 {
        let mut fat_sectors = 1;
        let clusters = loop {
            let used = RESERVED + FATS * fat_sectors + root_sectors;
            if used >= total {
                break 0;
            }
            let clusters = (total - used) / spc;
            let need = if fat16 {
                (clusters + 2) * 2
            } else {
                ((clusters + 2) * 3 + 1) / 2
            };
            if need.div_ceil(SECTOR) <= fat_sectors {
                break clusters;
            }
            fat_sectors += 1;
        };
        if (min..=max).contains(&clusters) {
            return Ok(Geometry {
                fat16,
                total_sectors: total,
                sectors_per_cluster: spc,
                fat_sectors,
                root_sectors,
                clusters,
            });
        }
        spc *= 2;
    }
    bail!("an info partition of {bytes} bytes has no clear FAT12 or FAT16 cluster size")
}

/// FAT's (date, time) for an epoch, UTC, clamped to FAT's range.
pub fn fat_datetime(epoch: u64) -> (u16, u16) {
    let e = epoch.clamp(FAT_FIRST, FAT_LAST);
    let (y, m, d) = crate::runlog::civil_from_days((e / 86_400) as i64);
    let s = e % 86_400;
    let date = (((y - 1980) as u16) << 9) | ((m as u16) << 5) | d as u16;
    let (hour, minute, second) = ((s / 3600) as u16, ((s / 60) % 60) as u16, (s % 60) as u16);
    let time = (hour << 11) | (minute << 5) | (second / 2);
    (date, time)
}

/// One file or folder of the tree.
struct Item<'a> {
    name: String,
    attr: u8,
    /// A file's contents (None: a folder).
    data: Option<&'a [u8]>,
    len: u64,
    children: Vec<usize>,
    short: [u8; 11],
    long: bool,
    first: usize,
    clusters: usize,
}

/// The volume's tree with its clusters given out.
struct Laid<'a> {
    geo: Geometry,
    items: Vec<Item<'a>>,
}

const ROOT: usize = 0;

fn is_short_char(c: char) -> bool {
    c.is_ascii_uppercase() || c.is_ascii_digit() || "!#$%&'()-@^_`{}~".contains(c)
}

/// `name` as its own 8.3 short name, when it is one.
fn exact_short(name: &str) -> Option<[u8; 11]> {
    if name == "." || name == ".." || name.starts_with('.') {
        return None;
    }
    let (base, ext) = match name.split_once('.') {
        Some((b, e)) => {
            if e.is_empty() || e.contains('.') {
                return None;
            }
            (b, e)
        }
        None => (name, ""),
    };
    if base.is_empty() || base.len() > 8 || ext.len() > 3 {
        return None;
    }
    if !base.chars().chain(ext.chars()).all(is_short_char) {
        return None;
    }
    let mut out = [b' '; 11];
    out[..base.len()].copy_from_slice(base.as_bytes());
    out[8..8 + ext.len()].copy_from_slice(ext.as_bytes());
    Some(out)
}

/// The 8.3 characters of part of a name.
fn short_chars(s: &str) -> String {
    s.chars()
        .filter(|c| *c != ' ' && *c != '.')
        .map(|c| {
            let u = c.to_ascii_uppercase();
            if is_short_char(u) {
                u
            } else {
                '_'
            }
        })
        .collect()
}

/// A generated `BASE~N.EXT` short name not in `used`.
fn generated_short(
    name: &str,
    used: &mut std::collections::BTreeSet<[u8; 11]>,
) -> [u8; 11] {
    let (stem, ext) = match name.rfind('.') {
        Some(i) if i > 0 => (&name[..i], &name[i + 1..]),
        _ => (name, ""),
    };
    let mut base = short_chars(stem);
    if base.is_empty() {
        base.push('_');
    }
    let ext: String = short_chars(ext).chars().take(3).collect();
    let mut n = 1u32;
    loop {
        let tail = format!("~{n}");
        let keep = 8 - tail.len();
        let b: String = base.chars().take(keep).chain(tail.chars()).collect();
        let mut out = [b' '; 11];
        out[..b.len()].copy_from_slice(b.as_bytes());
        out[8..8 + ext.len()].copy_from_slice(ext.as_bytes());
        if used.insert(out) {
            return out;
        }
        n += 1;
    }
}

/// The checksum long-name entries carry of their short name.
fn short_checksum(short: &[u8; 11]) -> u8 {
    short
        .iter()
        .fold(0u8, |s, &c| ((s & 1) << 7).wrapping_add(s >> 1).wrapping_add(c))
}

/// Long-name entries for `name`, in the order they are written (the last
/// piece first).
fn long_entries(name: &str, checksum: u8) -> Vec<[u8; 32]> {
    let mut units: Vec<u16> = name.encode_utf16().collect();
    let n = units.len().div_ceil(13);
    if units.len() % 13 != 0 {
        units.push(0);
        while units.len() % 13 != 0 {
            units.push(0xFFFF);
        }
    }
    let mut out = Vec::with_capacity(n);
    for i in (0..n).rev() {
        let mut e = [0u8; 32];
        e[0] = (i + 1) as u8 | if i == n - 1 { 0x40 } else { 0 };
        e[11] = ATTR_LFN;
        e[13] = checksum;
        let piece = &units[i * 13..i * 13 + 13];
        let at = |k: usize| -> usize {
            match k {
                0..=4 => 1 + 2 * k,
                5..=10 => 14 + 2 * (k - 5),
                _ => 28 + 2 * (k - 11),
            }
        };
        for (k, u) in piece.iter().enumerate() {
            e[at(k)..at(k) + 2].copy_from_slice(&u.to_le_bytes());
        }
        out.push(e);
    }
    out
}

fn long_count(item: &Item) -> usize {
    if item.long {
        item.name.encode_utf16().count().div_ceil(13)
    } else {
        0
    }
}

/// Directory entries a folder needs.
fn entry_count(items: &[Item], dir: usize) -> usize {
    let own = if dir == ROOT { 1 } else { 2 };
    own + items[dir]
        .children
        .iter()
        .map(|&c| 1 + long_count(&items[c]))
        .sum::<usize>()
}

fn full(what: impl std::fmt::Display) -> anyhow::Error {
    let message = format!("the info partition is full: {what}");
    crate::error::EngineError::new(Code::BadPackage, message)
        .hint("This Thimsy Linux release can't be used. Report it, then try again with the next release.")
        .into()
}

fn bad_path(path: &str, why: &str) -> anyhow::Error {
    crate::error::EngineError::new(
        Code::BadPackage,
        format!("{path:?} can't go in the info partition: {why}"),
    )
    .hint("This Thimsy Linux release can't be used. Report it, then try again with the next release.")
    .into()
}

/// Builds the tree and gives out its clusters.
fn lay_out<'a>(spec: &Spec, files: &[File<'a>], dirs: &[Dir]) -> Result<Laid<'a>> {
    let geo = geometry(spec.bytes)?;
    let mut items: Vec<Item<'a>> = vec![Item {
        name: String::new(),
        attr: ATTR_DIR,
        data: None,
        len: 0,
        children: Vec::new(),
        short: [b' '; 11],
        long: false,
        first: 0,
        clusters: 0,
    }];
    // The folder at `parts`, made as needed.
    fn folder<'a>(items: &mut Vec<Item<'a>>, parts: &[&str], path: &str) -> Result<usize> {
        let mut at = ROOT;
        for p in parts {
            let found = items[at]
                .children
                .iter()
                .copied()
                .find(|&c| items[c].name.to_uppercase() == p.to_uppercase());
            at = match found {
                Some(c) if items[c].data.is_none() && items[c].name == *p => c,
                Some(_) => return Err(bad_path(path, "it clashes with another name")),
                None => {
                    items.push(Item {
                        name: p.to_string(),
                        attr: ATTR_DIR,
                        data: None,
                        len: 0,
                        children: Vec::new(),
                        short: [b' '; 11],
                        long: false,
                        first: 0,
                        clusters: 0,
                    });
                    let i = items.len() - 1;
                    items[at].children.push(i);
                    i
                }
            };
        }
        Ok(at)
    }
    let split = |path: &str| -> Result<Vec<String>> {
        let parts: Vec<String> = path.split('/').map(str::to_string).collect();
        for p in &parts {
            if p.is_empty() || p == "." || p == ".." {
                return Err(bad_path(path, "it isn't a plain relative path"));
            }
            if p.encode_utf16().count() > 255 {
                return Err(bad_path(path, "a name is longer than 255 characters"));
            }
            if p.chars().any(|c| (c as u32) < 0x20 || "\"*:<>?\\|".contains(c))
                || p.ends_with(' ')
                || p.ends_with('.')
            {
                return Err(bad_path(path, "a name has a character FAT refuses"));
            }
        }
        Ok(parts)
    };
    for d in dirs {
        let parts = split(&d.path)?;
        let refs: Vec<&str> = parts.iter().map(String::as_str).collect();
        let i = folder(&mut items, &refs, &d.path)?;
        items[i].attr |= d.attr;
    }
    for f in files {
        let parts = split(&f.path)?;
        let (name, up) = parts.split_last().expect("split gives one part at least");
        let refs: Vec<&str> = up.iter().map(String::as_str).collect();
        let dir = folder(&mut items, &refs, &f.path)?;
        let upper = name.to_uppercase();
        if items[dir]
            .children
            .iter()
            .any(|&c| items[c].name.to_uppercase() == upper)
        {
            return Err(bad_path(&f.path, "it clashes with another name"));
        }
        if f.len > u32::MAX as u64 {
            return Err(bad_path(&f.path, "it is 4 GiB or larger"));
        }
        items.push(Item {
            name: name.clone(),
            attr: ATTR_ARCHIVE | f.attr,
            data: Some(f.data),
            len: f.len,
            children: Vec::new(),
            short: [b' '; 11],
            long: false,
            first: 0,
            clusters: 0,
        });
        let i = items.len() - 1;
        items[dir].children.push(i);
    }
    // Sorted children, and their short names.
    let folders: Vec<usize> = (0..items.len())
        .filter(|&i| items[i].data.is_none())
        .collect();
    for d in folders {
        let mut kids = std::mem::take(&mut items[d].children);
        kids.sort_by(|&a, &b| items[a].name.as_bytes().cmp(items[b].name.as_bytes()));
        let mut used = std::collections::BTreeSet::new();
        for &k in &kids {
            if let Some(s) = exact_short(&items[k].name) {
                items[k].short = s;
                used.insert(s);
            }
        }
        for &k in &kids {
            if exact_short(&items[k].name).is_none() {
                let s = generated_short(&items[k].name, &mut used);
                items[k].short = s;
                items[k].long = true;
            }
        }
        items[d].children = kids;
    }
    if entry_count(&items, ROOT) > ROOT_ENTRIES {
        return Err(full("too many names in the top folder"));
    }
    // Clusters, in a pre-order walk.
    let cb = geo.cluster_bytes();
    let mut next = 2usize;
    let mut stack: Vec<usize> = items[ROOT].children.iter().rev().copied().collect();
    while let Some(i) = stack.pop() {
        let n = match items[i].data {
            Some(_) => (items[i].len as usize).div_ceil(cb),
            None => (entry_count(&items, i) * 32).div_ceil(cb).max(1),
        };
        if n > 0 {
            items[i].first = next;
            items[i].clusters = n;
            next += n;
        }
        if items[i].data.is_none() {
            stack.extend(items[i].children.iter().rev().copied());
        }
    }
    let used = next - 2;
    if used > geo.clusters {
        return Err(full(format!(
            "it needs {used} clusters of {cb} bytes and has {}",
            geo.clusters
        )));
    }
    Ok(Laid { geo, items })
}

/// Clusters the volume would use, of how many: fails as [`make`] would
/// (the info partition is full, or a path can't go in it).
pub fn plan(spec: &Spec, files: &[File], dirs: &[Dir]) -> Result<(usize, usize)> {
    let laid = lay_out(spec, files, dirs)?;
    let used = laid.items.iter().map(|i| i.clusters).sum::<usize>();
    Ok((used, laid.geo.clusters))
}

fn dir_entry(
    short: &[u8; 11],
    attr: u8,
    cluster: usize,
    size: u32,
    date: u16,
    time: u16,
) -> [u8; 32] {
    let mut e = [0u8; 32];
    e[0..11].copy_from_slice(short);
    e[11] = attr;
    // 12: NT case bits, 13: creation tenths: zero.
    e[14..16].copy_from_slice(&time.to_le_bytes());
    e[16..18].copy_from_slice(&date.to_le_bytes());
    e[18..20].copy_from_slice(&date.to_le_bytes());
    // 20..22: high cluster word, zero on FAT12 and FAT16.
    e[22..24].copy_from_slice(&time.to_le_bytes());
    e[24..26].copy_from_slice(&date.to_le_bytes());
    e[26..28].copy_from_slice(&(cluster as u16).to_le_bytes());
    e[28..32].copy_from_slice(&size.to_le_bytes());
    e
}

/// Makes the whole volume.
pub fn make(spec: &Spec, files: &[File], dirs: &[Dir]) -> Result<Vec<u8>> {
    for f in files {
        if f.data.len() as u64 != f.len {
            bail!(
                "{}: {} bytes given for a file of {}",
                f.path,
                f.data.len(),
                f.len
            );
        }
    }
    let laid = lay_out(spec, files, dirs)?;
    let geo = laid.geo;
    let items = &laid.items;
    let mut img = vec![0u8; spec.bytes as usize];
    let (date, time) = fat_datetime(spec.epoch);
    let label = label11(&spec.label)?;

    // Boot sector and BPB (the FAT12/16 layout).
    let bs = &mut img[0..SECTOR];
    bs[0..3].copy_from_slice(&[0xEB, 0x3C, 0x90]);
    bs[3..11].copy_from_slice(b"MSWIN4.1");
    bs[11..13].copy_from_slice(&(SECTOR as u16).to_le_bytes());
    bs[13] = geo.sectors_per_cluster as u8;
    bs[14..16].copy_from_slice(&(RESERVED as u16).to_le_bytes());
    bs[16] = FATS as u8;
    bs[17..19].copy_from_slice(&(ROOT_ENTRIES as u16).to_le_bytes());
    let (small, large) = if geo.total_sectors < 0x10000 {
        (geo.total_sectors as u16, 0u32)
    } else {
        (0u16, geo.total_sectors as u32)
    };
    bs[19..21].copy_from_slice(&small.to_le_bytes());
    bs[21] = MEDIA;
    bs[22..24].copy_from_slice(&(geo.fat_sectors as u16).to_le_bytes());
    bs[24..26].copy_from_slice(&32u16.to_le_bytes());
    bs[26..28].copy_from_slice(&64u16.to_le_bytes());
    bs[28..32].copy_from_slice(&spec.hidden_sectors.to_le_bytes());
    bs[32..36].copy_from_slice(&large.to_le_bytes());
    bs[36] = 0x80;
    bs[38] = 0x29;
    bs[39..43].copy_from_slice(&spec.serial.to_le_bytes());
    bs[43..54].copy_from_slice(&label);
    bs[54..62].copy_from_slice(if geo.fat16 { b"FAT16   " } else { b"FAT12   " });
    // Not bootable: hlt; jmp $-1.
    bs[62..65].copy_from_slice(&[0xF4, 0xEB, 0xFD]);
    bs[510] = 0x55;
    bs[511] = 0xAA;

    // The FATs.
    let eoc: u32 = if geo.fat16 { 0xFFFF } else { 0xFFF };
    let mut fat_entries = vec![0u32; geo.clusters + 2];
    fat_entries[0] = (if geo.fat16 { 0xFF00 } else { 0xF00 }) | MEDIA as u32;
    fat_entries[1] = eoc;
    for it in items {
        for k in 0..it.clusters {
            let c = it.first + k;
            fat_entries[c] = if k + 1 < it.clusters {
                (c + 1) as u32
            } else {
                eoc
            };
        }
    }
    let mut fat = vec![0u8; geo.fat_sectors * SECTOR];
    for (c, &v) in fat_entries.iter().enumerate() {
        if geo.fat16 {
            fat[2 * c..2 * c + 2].copy_from_slice(&(v as u16).to_le_bytes());
        } else {
            let off = c * 3 / 2;
            if c % 2 == 0 {
                fat[off] = (v & 0xFF) as u8;
                fat[off + 1] = (fat[off + 1] & 0xF0) | (v >> 8) as u8;
            } else {
                fat[off] = (fat[off] & 0x0F) | ((v & 0x0F) << 4) as u8;
                fat[off + 1] = (v >> 4) as u8;
            }
        }
    }
    for k in 0..FATS {
        let at = (RESERVED + k * geo.fat_sectors) * SECTOR;
        img[at..at + fat.len()].copy_from_slice(&fat);
    }

    // Folders and files.
    let cb = geo.cluster_bytes();
    let cluster_at = |c: usize| geo.data_offset() + (c - 2) * cb;
    let entries_of = |dir: usize, parent_first: usize| -> Vec<[u8; 32]> {
        let mut out = Vec::new();
        if dir == ROOT {
            out.push(dir_entry(&label, ATTR_VOLUME, 0, 0, date, time));
        } else {
            let first = items[dir].first;
            out.push(dir_entry(DOT, ATTR_DIR, first, 0, date, time));
            out.push(dir_entry(DOTDOT, ATTR_DIR, parent_first, 0, date, time));
        }
        for &c in &items[dir].children {
            let it = &items[c];
            if it.long {
                out.extend(long_entries(&it.name, short_checksum(&it.short)));
            }
            let size = it.len as u32;
            out.push(dir_entry(&it.short, it.attr, it.first, size, date, time));
        }
        out
    };
    let root_at = (RESERVED + FATS * geo.fat_sectors) * SECTOR;
    for (i, e) in entries_of(ROOT, 0).iter().enumerate() {
        img[root_at + 32 * i..root_at + 32 * i + 32].copy_from_slice(e);
    }
    // Each folder's entries ("..": 0 when the parent is the top folder).
    let mut stack: Vec<(usize, usize)> =
        items[ROOT].children.iter().map(|&c| (c, 0)).collect();
    while let Some((i, parent_first)) = stack.pop() {
        let it = &items[i];
        match it.data {
            Some(data) => {
                if it.clusters > 0 {
                    let at = cluster_at(it.first);
                    img[at..at + data.len()].copy_from_slice(data);
                }
            }
            None => {
                let at = cluster_at(it.first);
                for (k, e) in entries_of(i, parent_first).iter().enumerate() {
                    img[at + 32 * k..at + 32 * k + 32].copy_from_slice(e);
                }
                stack.extend(it.children.iter().map(|&c| (c, it.first)));
            }
        }
    }
    Ok(img)
}

/// A volume label as 11 bytes: upper-case 8.3 characters, padded.
fn label11(label: &str) -> Result<[u8; 11]> {
    if label.is_empty()
        || label.len() > 11
        || !label.chars().all(|c| is_short_char(c) || c == ' ')
    {
        bail!("{label:?} isn't a FAT volume label");
    }
    let mut out = [b' '; 11];
    out[..label.len()].copy_from_slice(label.as_bytes());
    Ok(out)
}
