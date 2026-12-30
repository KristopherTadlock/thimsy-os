// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Reads what the volume policy needs straight from the media, with no libblkid: the partition table (GPT entries' type
//! GUIDs and names, or MBR types) and the filesystem's type, serial, label and dirty flags for exFAT, FAT12/16/32, NTFS
//! and ext2/3/4. Serials are printed as util-linux and Android's blkid print them: FAT and exFAT "XXXX-XXXX" (upper
//! case), NTFS sixteen hex digits (upper case), ext4 the UUID in lower case with dashes.
//!
//! NTFS (CU-DRIVERS-4): "dirty" is anything that says Windows, or whatever wrote last, was not done with the volume:
//! its dirty flag and the others the kernel's driver takes for a reason not to write, a journal ($LogFile) that is
//! still open, which that driver does not look at, and any of the three that cannot be read or understood. Such a
//! volume is mounted read-only.
//!
//! A volume locked with BitLocker is known by its own signature: the To Go form for USB drives looks like a FAT drive,
//! with Windows' reader program on it, and must not be written to as one.
//!
//! Every byte here comes from a card that anybody may have made. A number of it is checked before it is a place, a
//! length or a count, and [`u16_at`] and the like say None past a buffer's end.

use std::cell::Cell;
use std::fs::{File, OpenOptions};
use std::io::{Seek, SeekFrom};
use std::os::unix::fs::{FileExt, OpenOptionsExt};

use thimsy_base::path;
use thimsy_base::sys::{EBUSY, ENOENT, O_NOFOLLOW, O_NONBLOCK, code, strerror};

use super::sys::{ENODEV, ENOMEDIUM, ENXIO, O_EXCL};
use crate::core::volume_policy::{FsInfo, FsType, Table};

/// Fills the buffer with what is at an offset; false on a short read or an error.
pub type Reader<'a> = &'a dyn Fn(u64, &mut [u8]) -> bool;

/// So many bytes at an offset.
fn read(r: Reader<'_>, at: u64, size: usize) -> Option<Vec<u8>> {
    let mut bytes = vec![0; size];
    r(at, &mut bytes).then_some(bytes)
}

fn bytes_at<const N: usize>(b: &[u8], at: usize) -> Option<[u8; N]> {
    b.get(at..)?.first_chunk().copied()
}

fn u16_at(b: &[u8], at: usize) -> Option<u16> {
    bytes_at(b, at).map(u16::from_le_bytes)
}

fn u32_at(b: &[u8], at: usize) -> Option<u32> {
    bytes_at(b, at).map(u32::from_le_bytes)
}

fn u64_at(b: &[u8], at: usize) -> Option<u64> {
    bytes_at(b, at).map(u64::from_le_bytes)
}

fn is_at(b: &[u8], at: usize, what: &[u8]) -> bool {
    b.get(at..).is_some_and(|b| b.starts_with(what))
}

/// UTF-16LE text up to a NUL as UTF-8; lone surrogates become U+FFFD.
fn utf16le(b: &[u8]) -> Vec<u8> {
    let units = b.as_chunks().0.iter().map(|unit| u16::from_le_bytes(*unit));
    let text = char::decode_utf16(units.take_while(|unit| *unit != 0));
    let text: String = text
        .map(|c| c.unwrap_or(char::REPLACEMENT_CHARACTER))
        .collect();
    text.into_bytes()
}

/// The label of an 8.3 directory entry: trailing spaces cut, bytes above 0x7F read as Latin-1.
fn fat_label(b: &[u8]) -> Vec<u8> {
    let end = b.iter().rposition(|c| !matches!(c, b' ' | 0));
    let label = &b[..end.map_or(0, |last| last + 1)];
    if label == b"NO NAME" {
        return Vec::new();
    }
    label
        .iter()
        .map(|c| char::from(*c))
        .collect::<String>()
        .into_bytes()
}

fn serial4x4(serial: u32) -> String {
    format!("{:04X}-{:04X}", serial >> 16, serial & 0xFFFF)
}

const SECTOR: usize = 512;

fn probe_exfat(r: Reader<'_>, b: &[u8]) -> Option<FsInfo> {
    if !is_at(b, 3, b"EXFAT   ") {
        return None;
    }
    let (sector_shift, cluster_shift) = (b[108], b[109]);
    if !(9..=12).contains(&sector_shift) || cluster_shift > 25 - sector_shift {
        return None;
    }
    let label = || {
        let sector = 1u64 << sector_shift;
        let cluster = sector << cluster_shift; // 32 MiB at most
        let heap = u64::from(u32_at(b, 88)?);
        let root = u64::from(u32_at(b, 96)?).checked_sub(2)?;
        let folder = read(
            r,
            heap * sector + root * cluster,
            cluster.min(4096) as usize,
        )?;
        let entries = folder.as_chunks::<32>().0.iter();
        let label = entries.take_while(|e| e[0] != 0).find(|e| e[0] == 0x83)?;
        let units = usize::from(label[1].min(11));
        Some(utf16le(&label[2..2 + 2 * units]))
    };
    Some(FsInfo {
        fs: Some(FsType::Exfat),
        serial: serial4x4(u32_at(b, 100)?),
        dirty: u16_at(b, 106)? & 0x0002 != 0,
        label: label().unwrap_or_default(),
    })
}

/// BitLocker's boot sector: "-FVE-FS-" where a filesystem has its name (a fixed drive), or a FAT32 one's fields with
/// BitLocker's GUID after them (To Go; the second GUID is of a drive encrypted only where it was in use).
fn is_bitlocker(b: &[u8]) -> bool {
    const GUIDS: [[u8; 16]; 2] = [
        [
            0x3b, 0xd6, 0x67, 0x49, 0x29, 0x2e, 0xd8, 0x4a, 0x83, 0x99, 0xf6, 0xa3, 0x39, 0xe3,
            0xd0, 0x01,
        ],
        [
            0x3b, 0x4d, 0xa8, 0x92, 0x80, 0xdd, 0x0e, 0x4d, 0x9e, 0x4e, 0xb1, 0xe3, 0x28, 0x4e,
            0xae, 0xd8,
        ],
    ];
    is_at(b, 3, b"-FVE-FS-")
        || is_at(b, 3, b"MSWIN4.1") && GUIDS.iter().any(|guid| is_at(b, 424, guid))
}

/// An NTFS volume, read as fs/ntfs reads it (super.c, layout.h, logfile.c).
struct Ntfs<'a> {
    r: Reader<'a>,
    /// 2 MiB at most
    cluster_size: u64,
    /// Below 2^32, as is every cluster's number that is used
    clusters: u64,
    mft: u64,
    /// 512 to 4096
    record_size: usize,
}

/// The last two bytes of each 512-byte block are kept in the record's head and a counter stands in their place, so that
/// a record written half can be told (multi sector transfer protection). None when it was, else the record as it was
/// meant.
fn ntfs_fixup(mut record: Vec<u8>) -> Option<Vec<u8>> {
    let blocks = record.len() / SECTOR;
    let at = usize::from(u16_at(&record, 4)?);
    let count = usize::from(u16_at(&record, 6)?);
    if blocks == 0 || count != blocks + 1 || !at.is_multiple_of(2) || at < 8 || at + 2 * count > 510
    {
        return None;
    }
    let counter: [u8; 2] = bytes_at(&record, at)?;
    for i in 1..=blocks {
        let end = SECTOR * i - 2;
        if !is_at(&record, end, &counter) {
            return None;
        }
        let kept: [u8; 2] = bytes_at(&record, at + 2 * i)?;
        record.get_mut(end..end + 2)?.copy_from_slice(&kept);
    }
    Some(record)
}

/// The record's attribute of that type without a name, whole.
fn ntfs_attribute(record: &[u8], wanted: u32) -> Option<&[u8]> {
    const END: u32 = 0xFFFF_FFFF;
    let mut at = usize::from(u16_at(record, 20)?);
    let used = record.get(..u32_at(record, 24)? as usize).unwrap_or(record);
    if !at.is_multiple_of(8) || at < 42 {
        return None;
    }
    loop {
        let rest = used.get(at..).filter(|rest| rest.len() >= 24)?;
        let (kind, length) = (u32_at(rest, 0)?, u32_at(rest, 4)? as usize);
        if kind == END || length < 24 || !length.is_multiple_of(8) {
            return None;
        }
        let attribute = rest.get(..length)?;
        if kind == wanted && attribute[9] == 0 {
            return Some(attribute);
        }
        at += length;
    }
}

/// A small attribute's value, which is in the record itself.
fn ntfs_value(attribute: &[u8]) -> Option<&[u8]> {
    let from = usize::from(u16_at(attribute, 20)?);
    if *attribute.get(8)? != 0 || from < 24 {
        return None;
    }
    attribute
        .get(from..)?
        .get(..u32_at(attribute, 16)? as usize)
}

/// A number of up to eight bytes, the lowest first, above bits that are all as `sign`.
fn ntfs_number(bytes: &[u8], sign: u64) -> u64 {
    let up = |number: u64, byte: &u8| number << 8 | u64::from(*byte);
    bytes.iter().rev().fold(sign, up)
}

/// What one of the journal's two restart pages says.
#[derive(Clone, Copy, PartialEq, Eq)]
enum NtfsLog {
    /// It was never written since the journal was made or emptied (all 0xFF)
    Empty,
    /// The number of its last entry: the higher one's page is the newer
    Clean(u64),
    Open(u64),
    /// Torn, or not understood
    Unknown,
}

fn ntfs_restart_page(page: &[u8]) -> NtfsLog {
    let understood = || {
        let checked = is_at(page, 0, b"CHKD");
        if !checked && !is_at(page, 0, b"RSTR") || u32_at(page, 16)? as usize != page.len() {
            return None;
        }
        let page = if checked && u16_at(page, 6)? == 0 {
            page.to_vec()
        } else {
            ntfs_fixup(page.to_vec())?
        };
        let area = usize::from(u16_at(&page, 24)?);
        if !area.is_multiple_of(8) || !(30..=SECTOR - 48).contains(&area) {
            return None;
        }
        let last = u64_at(&page, area)?;
        // Windows 8 and later keeps version 2.0 while it uses the volume and puts 1.1 back when it is done.
        let old_version = u16_at(&page, 28)? == 1 && u16_at(&page, 26)? == 1;
        let nobody = u16_at(&page, area + 12)? == 0xFFFF;
        let says_clean = u16_at(&page, area + 14)? & 0x0002 != 0;
        Some(if old_version && (nobody || says_clean) {
            NtfsLog::Clean(last)
        } else {
            NtfsLog::Open(last)
        })
    };
    if u32_at(page, 0) == Some(0xFFFF_FFFF) {
        return NtfsLog::Empty;
    }
    understood().unwrap_or(NtfsLog::Unknown)
}

impl Ntfs<'_> {
    /// Record n of the MFT, in use. The first four (which also have a mirror) are in its first extent.
    fn record(&self, n: u64) -> Option<Vec<u8>> {
        let at = self.mft * self.cluster_size + n * self.record_size as u64;
        let record = read(self.r, at, self.record_size)?;
        let record = ntfs_fixup(record).filter(|record| is_at(record, 0, b"FILE"))?;
        (u16_at(&record, 22)? & 0x0001 != 0).then_some(record)
    }

    /// The first `want` bytes of a file whose data has places of its own (its "runs"), all of it on the drive.
    fn head(&self, data: &[u8], want: usize) -> Option<Vec<u8>> {
        let apart = *data.get(8)? == 1 && data.len() >= 64;
        // Not compressed, sparse or encrypted, and from the file's start.
        let plain = u16_at(data, 12)? == 0 && u64_at(data, 16)? == 0;
        // Its size, and what was written.
        let long = u64_at(data, 48)? >= want as u64 && u64_at(data, 56)? >= want as u64;
        let runs = usize::from(u16_at(data, 32)?);
        if !apart || !plain || !long || runs < 64 {
            return None;
        }
        let mut runs = data.get(runs..)?;
        let mut head = Vec::with_capacity(want);
        let mut cluster = 0u64;
        while head.len() < want {
            let (sizes, rest) = runs.split_first().filter(|(sizes, _)| **sizes != 0)?;
            let (of_length, of_place) = (usize::from(sizes & 0x0F), usize::from(sizes >> 4));
            if !(1..=8).contains(&of_length) || !(1..=8).contains(&of_place) {
                return None;
            }
            let (length, rest) = rest.split_at_checked(of_length)?;
            let (place, rest) = rest.split_at_checked(of_place)?;
            runs = rest;
            let length = ntfs_number(length, 0);
            // From the run before, backwards too.
            let sign = if *place.last()? & 0x80 != 0 {
                u64::MAX
            } else {
                0
            };
            cluster = cluster.wrapping_add(ntfs_number(place, sign));
            if length == 0 || cluster >= self.clusters || length > self.clusters - cluster {
                return None;
            }
            let here = (length * self.cluster_size).min((want - head.len()) as u64) as usize;
            head.extend(read(self.r, cluster * self.cluster_size, here)?);
        }
        Some(head)
    }

    /// Whether the journal has nothing left to do, None when that cannot be told. The newer of the two pages counts.
    /// One that is unknown may be the newer.
    fn log_is_clean(&self) -> Option<bool> {
        const LOG_MAX: u64 = 256 << 20;
        const ATTRIBUTES_ELSEWHERE: u32 = 0x20;
        let record = self.record(2)?;
        if ntfs_attribute(&record, ATTRIBUTES_ELSEWHERE).is_some() {
            return None;
        }
        let data = ntfs_attribute(&record, 0x80)?;
        let mut log = self.head(data, 8192)?;
        // A mount for writing fills all of it. Windows makes it 64 MB at most; one far larger was made by hand or is
        // damaged, and would keep the mount busy for minutes. The room it has, its size, what was written.
        for size in [40, 48, 56] {
            if u64_at(data, size)? > LOG_MAX {
                return None;
            }
        }
        let mut page = 4096;
        if u32_at(&log, 0)? != 0xFFFF_FFFF {
            page = u32_at(&log, 16)? as usize;
            if !(4096..=65536).contains(&page) || !page.is_power_of_two() {
                return None;
            }
        }
        if page != 4096 {
            log = self.head(data, 2 * page)?;
        }
        let (first, second) = log.split_at_checked(page)?;
        Some(
            match (ntfs_restart_page(first), ntfs_restart_page(second)) {
                (NtfsLog::Unknown, _) | (_, NtfsLog::Unknown) => return None,
                (NtfsLog::Empty, NtfsLog::Empty) => log.iter().all(|b| *b == 0xFF),
                (NtfsLog::Clean(_), NtfsLog::Empty | NtfsLog::Clean(_)) => true,
                (NtfsLog::Empty, NtfsLog::Clean(_)) => true,
                (NtfsLog::Clean(clean), NtfsLog::Open(open))
                | (NtfsLog::Open(open), NtfsLog::Clean(clean)) => clean > open,
                (NtfsLog::Open(_), _) | (_, NtfsLog::Open(_)) => false,
            },
        )
    }

    /// The volume's label, and whether everything says that it was left clean.
    fn volume(&self) -> (Vec<u8>, bool) {
        // VOLUME_MUST_MOUNT_RO_MASK: dirty, the journal's or the volume's format to change, chkdsk at work.
        const MUST_NOT_WRITE: u16 = 0xC027;
        const VOLUME_NAME: u32 = 0x60;
        const VOLUME_INFORMATION: u32 = 0x70;
        let Some(record) = self.record(3) else {
            return (Vec::new(), false);
        };
        let value = |kind| ntfs_value(ntfs_attribute(&record, kind)?);
        let label = value(VOLUME_NAME).map_or_else(Vec::new, |v| utf16le(&v[..v.len().min(256)]));
        let flags = value(VOLUME_INFORMATION).and_then(|v| u16_at(v, 10));
        let clean = flags.is_some_and(|flags| flags & MUST_NOT_WRITE == 0);
        (label, clean && self.log_is_clean() == Some(true))
    }
}

/// `b`: a boot sector that says it is NTFS's. None when what it says cannot be true.
fn probe_ntfs(r: Reader<'_>, b: &[u8]) -> Option<FsInfo> {
    let sector = u64::from(u16_at(b, 11)?);
    if !is_at(b, 510, &[0x55, 0xAA]) || !matches!(sector, 512 | 1024 | 2048 | 4096) {
        return None;
    }
    // Reserved sectors, FATs, root entries, both sector counts and the FAT's size: FAT's fields, zero here.
    let fats_own = (14..21).chain([22, 23]).chain(32..36);
    if fats_own.into_iter().any(|at| b[at] != 0) {
        return None;
    }
    // Sectors per cluster, or from 0xF4 on a power of two below zero.
    let per_cluster = match b[13] {
        small @ 0xF4.. => 1 << (256 - u32::from(small)),
        count => u64::from(count),
    };
    if !per_cluster.is_power_of_two() || per_cluster * sector > 2 << 20 {
        return None;
    }
    let cluster_size = per_cluster * sector;
    let clusters = u64_at(b, 40)? / per_cluster;
    let (mft, mirror) = (u64_at(b, 48)?, u64_at(b, 56)?);
    if clusters >> 32 != 0 || mft == 0 || mft >= clusters || mirror >= clusters {
        return None;
    }
    // An MFT record's and an index block's size: clusters, or a power of two below zero.
    let size = |said: u8| match said {
        0xE1..=0xF7 => Some(1u64 << (256 - u32::from(said))),
        1 | 2 | 4 | 8 | 16 | 32 | 64 => Some(u64::from(said) * cluster_size),
        _ => None,
    };
    let (record, index) = (size(b[64])?, size(b[68])?);
    // The driver takes no larger record.
    if !(512..=4096).contains(&record) || index < sector {
        return None;
    }
    let volume = Ntfs {
        r,
        cluster_size,
        clusters,
        mft,
        record_size: record as usize,
    };
    let (label, clean) = volume.volume();
    Some(FsInfo {
        fs: Some(FsType::Ntfs),
        serial: format!("{:016X}", u64_at(b, 72)?),
        label,
        dirty: !clean,
    })
}

fn probe_fat(r: Reader<'_>, b: &[u8]) -> Option<FsInfo> {
    if !is_at(b, 510, &[0x55, 0xAA]) || !matches!(b[0], 0xEB | 0xE9) {
        return None;
    }
    let short = |at| u16_at(b, at).map(u64::from);
    let long = |at| u32_at(b, at).map(u64::from);
    let sector = short(11)?;
    let per_cluster = u64::from(b[13]);
    let reserved = short(14)?;
    let fats = u64::from(b[16]);
    let root_entries = short(17)?;
    if !matches!(sector, 512 | 1024 | 2048 | 4096) || !per_cluster.is_power_of_two() {
        return None;
    }
    if reserved == 0 || !(1..=2).contains(&fats) {
        return None;
    }
    let fat32 = short(22)? == 0;
    let fat_sectors = if fat32 { long(36)? } else { short(22)? };
    let total = Some(short(19)?).filter(|n| *n != 0).or(long(32))?;
    if fat_sectors == 0 {
        return None;
    }
    let before_root = reserved + fats * fat_sectors;
    let clusters = total
        .checked_sub(before_root + (root_entries * 32).div_ceil(sector))
        .filter(|data| *data != 0)?
        / per_cluster;
    let fat12 = !fat32 && clusters < 4085;

    let more = &b[if fat32 { 64 } else { 36 }..]; // drive number, state, signature, serial, label
    let serial = match more[2] {
        0x28 | 0x29 => serial4x4(u32_at(more, 3)?),
        _ => String::new(),
    };
    let boot_label = match more[2] {
        0x29 => fat_label(&more[7..18]),
        _ => Vec::new(),
    };
    // FAT[1]'s clean-shutdown bit, as dosfstools reads it.
    let left_open = || {
        let fat = read(r, reserved * sector, 8)?;
        Some(if fat32 {
            u32_at(&fat, 4)? & 0x0800_0000 == 0
        } else {
            u16_at(&fat, 2)? & 0x8000 == 0
        })
    };
    let dirty = more[1] & 0x01 != 0 || !fat12 && left_open() == Some(true);

    // The root directory's volume-label entry wins over the boot sector's, as in util-linux.
    let root_label = || {
        const MOST: u64 = 16384;
        let mut at = before_root * sector;
        let mut size = root_entries * 32;
        if fat32 {
            let cluster = per_cluster * sector;
            at += long(44)?.checked_sub(2)? * cluster;
            size = cluster;
        }
        let folder = read(r, at, size.min(MOST) as usize)?;
        let entries = folder.as_chunks::<32>().0.iter();
        let label = entries.take_while(|e| e[0] != 0).find(|e| {
            let (deleted, attributes) = (e[0] == 0xE5, e[11]);
            // 0x0F: a long-name entry; 0x08: a label; 0x10: a folder.
            !deleted && attributes != 0x0F && attributes & 0x18 == 0x08
        })?;
        let mut name: [u8; 11] = bytes_at(label, 0)?;
        if name[0] == 0x05 {
            name[0] = 0xE5;
        }
        Some(fat_label(&name))
    };
    Some(FsInfo {
        fs: Some(FsType::Vfat),
        serial,
        label: root_label().unwrap_or(boot_label),
        dirty,
    })
}

fn probe_ext(r: Reader<'_>) -> Option<FsInfo> {
    let sb = read(r, 1024, 256)?;
    if u16_at(&sb, 56)? != 0xEF53 {
        return None;
    }
    // ext's UUID is stored big-endian (RFC 4122 order), unlike GPT's mixed-endian GUIDs.
    let u = u128::from_be_bytes(bytes_at(&sb, 104)?);
    let label = sb[120..136].split(|c| *c == 0).next();
    Some(FsInfo {
        fs: Some(FsType::Ext4),
        serial: format!(
            "{:08x}-{:04x}-{:04x}-{:04x}-{:012x}",
            u >> 96,
            u >> 80 & 0xFFFF,
            u >> 64 & 0xFFFF,
            u >> 48 & 0xFFFF,
            u & 0xFFFF_FFFF_FFFF
        ),
        label: label.unwrap_or_default().to_vec(),
        dirty: u16_at(&sb, 58)? & 0x0001 == 0,
    })
}

/// The first filesystem recognised (BitLocker, exFAT, NTFS, FAT, ext), if any.
pub fn probe_fs(r: Reader<'_>) -> Option<FsInfo> {
    let Some(boot) = read(r, 0, SECTOR) else {
        return probe_ext(r);
    };
    if is_bitlocker(&boot) {
        return Some(FsInfo {
            fs: Some(FsType::Bitlocker),
            ..FsInfo::default()
        });
    }
    if let Some(fs) = probe_exfat(r, &boot) {
        return Some(fs);
    }
    if is_at(&boot, 3, b"NTFS    ") {
        // One that is a broken NTFS: what an older filesystem left further in is not looked for.
        return probe_ntfs(r, &boot);
    }
    probe_fat(r, &boot).or_else(|| probe_ext(r))
}

fn reader(file: &File) -> impl Fn(u64, &mut [u8]) -> bool {
    move |at, buffer| file.read_exact_at(buffer, at).is_ok()
}

/// The same of a device; nothing when it cannot be opened.
pub fn probe_fs_file(node: &[u8]) -> Option<FsInfo> {
    probe_fs(&reader(&File::open(path(node)).ok()?))
}

/// Whether Windows is hibernated on the NTFS volume mounted at `root`, as the kernel's driver decides it (which then
/// mounts read-only and says so only in the kernel's log): hiberfil.sys is there and is shorter than 4 KiB, or its
/// first 4 KiB are not all zero.
pub fn windows_hibernated(root: &[u8]) -> bool {
    const HEAD: usize = 4096;
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(O_NOFOLLOW | O_NONBLOCK)
        .open(path(&[root, b"/hiberfil.sys"].concat()));
    let Ok(file) = file else {
        return false;
    };
    // One that is too short cannot be read as far.
    file.metadata().is_ok_and(|about| about.is_file())
        && read(&reader(&file), 0, HEAD).is_none_or(|head| head.iter().any(|b| *b != 0))
}

/// Whether something holds a block device: a mount, one that was detached but still has files open included, or a
/// program that opened it for itself alone.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DeviceHold {
    /// Also when the device is not there
    Free,
    Held,
    Unknown,
}

pub fn device_hold(node: &[u8]) -> DeviceHold {
    let opened = OpenOptions::new()
        .read(true)
        .custom_flags(O_EXCL | O_NONBLOCK)
        .open(path(node));
    match opened.map_err(|e| code(&e)) {
        Ok(_) | Err(ENOENT | ENXIO | ENODEV | ENOMEDIUM) => DeviceHold::Free,
        Err(EBUSY) => DeviceHold::Held,
        Err(_) => DeviceHold::Unknown,
    }
}

// ---- partition tables --------------------------------------------------------------------------

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PartEntry {
    /// The table entry, from 1 on
    pub index: i32,
    /// GPT: the type GUID, upper case; MBR: two lower-case hex digits
    pub part_type: String,
    /// GPT: its name as UTF-8
    pub name: Vec<u8>,
    /// GPT: its unique GUID, lower case
    pub part_uuid: String,
    pub first: u64,
    /// An MBR entry's: not past the disk's end, when that is known
    pub last: u64,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PartTable {
    /// Gpt or Mbr
    pub table: Table,
    pub entries: Vec<PartEntry>,
}

impl PartTable {
    pub fn entry(&self, index: i32) -> Option<&PartEntry> {
        self.entries.iter().find(|e| e.index == index)
    }

    /// Whether the kernel's partition `partn`, from sector `start` on and `sectors` long (both of 512 bytes; 0: not
    /// known), is the one the table has under that number. The images start the kernel with `gpt`, so it takes a GPT an
    /// earlier use left at the card's end for the card's table, whatever the MBR says: its partitions then lie anywhere
    /// in today's, or start where today's starts and end inside its filesystem. A logical partition (5 and up on an
    /// MBR) must lie in an extended one, and `part_uuid`, the kernel's PARTUUID for it (empty: not known), must not be
    /// a GPT's: that is an old partition inside today's extended one.
    pub fn lists(
        &self,
        partn: i32,
        start: u64,
        sectors: u64,
        sector_size: u32,
        part_uuid: &[u8],
    ) -> bool {
        let per_block = u64::from(sector_size / 512);
        // Numbers from the card, which may be of any size.
        let begin = |e: &PartEntry| e.first.wrapping_mul(per_block);
        let end = |e: &PartEntry| e.last.wrapping_add(1).wrapping_mul(per_block);
        if let Some(e) = self.entry(partn) {
            // On a GPT card the kernel has read the same entry.
            let as_long = || {
                self.table != Table::Mbr || sectors == 0 || end(e) == start.wrapping_add(sectors)
            };
            return start == 0 || begin(e) == start && as_long();
        }
        // The kernel gives a GPT's partition a GUID (36 characters) and an MBR's "xxxxxxxx-nn". The four primary
        // entries need no such look: an old partition with today's very start and length is today's.
        if self.table != Table::Mbr || partn < 5 || part_uuid.len() == 36 {
            return false;
        }
        let its_end = start.wrapping_add(sectors.max(1));
        self.entries
            .iter()
            .filter(|e| matches!(e.part_type.as_str(), "05" | "0f" | "85"))
            .any(|e| start == 0 || start > begin(e) && its_end <= end(e))
    }
}

/// The standard CRC-32 (zlib's), as GPT uses.
pub fn crc32(data: &[u8]) -> u32 {
    let mut crc = !0;
    for byte in data {
        crc ^= u32::from(*byte);
        for _ in 0..8 {
            crc = crc >> 1 ^ if crc & 1 == 1 { 0xEDB8_8320 } else { 0 };
        }
    }
    !crc
}

/// GPT's mixed-endian GUID bytes as "XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX", upper case.
pub fn guid_text(guid: [u8; 16]) -> String {
    let [a0, a1, a2, a3, b0, b1, c0, c1, d0, d1, e @ ..] = guid;
    let (a, b) = (
        u32::from_le_bytes([a0, a1, a2, a3]),
        u16::from_le_bytes([b0, b1]),
    );
    let (c, d) = (u16::from_le_bytes([c0, c1]), u16::from_be_bytes([d0, d1]));
    let e = e.iter().fold(0, |e, byte| e << 8 | u64::from(*byte));
    format!("{a:08X}-{b:04X}-{c:04X}-{d:04X}-{e:012X}")
}

/// The GPT whose header is at a block, both CRCs checked. An error says why there is none.
fn read_gpt(r: Reader<'_>, sector_size: u32, block: u64) -> Result<PartTable, &'static str> {
    // Out of range it wraps to some place: one that the card does not have fails to be read, and any other has no such
    // header, or none with its CRC.
    let at = |block: u64| block.wrapping_mul(u64::from(sector_size));
    let header = read(r, at(block), sector_size as usize)
        .filter(|header| is_at(header, 0, b"EFI PART"))
        .ok_or("a protective MBR without a readable GPT")?;
    const HEADER: &str = "GPT header size";
    let long = |at| u32_at(&header, at).ok_or(HEADER);
    let size = long(12)? as usize;
    let mut summed = header
        .get(..size)
        .filter(|_| size >= 92)
        .ok_or(HEADER)?
        .to_vec();
    summed[16..20].fill(0);
    if crc32(&summed) != long(16)? {
        return Err("GPT header CRC");
    }
    let entries = u64_at(&header, 72).ok_or(HEADER)?;
    let (count, entry_size) = (long(80)? as usize, long(84)? as usize);
    if !(1..=1024).contains(&count)
        || !(128..=4096).contains(&entry_size)
        || !entry_size.is_multiple_of(8)
    {
        return Err("GPT entry array");
    }
    let array = read(r, at(entries), count * entry_size).ok_or("GPT entry array unreadable")?;
    if crc32(&array) != long(88)? {
        return Err("GPT entry array CRC");
    }
    let entry = |(e, index): (&[u8], i32)| {
        let part_type: [u8; 16] = bytes_at(e, 0)?;
        (part_type != [0; 16]).then_some(PartEntry {
            index,
            part_type: guid_text(part_type),
            part_uuid: guid_text(bytes_at(e, 16)?).to_ascii_lowercase(),
            first: u64_at(e, 32)?,
            last: u64_at(e, 40)?,
            name: utf16le(e.get(56..128)?),
        })
    };
    Ok(PartTable {
        table: Table::Gpt,
        entries: array
            .chunks_exact(entry_size)
            .zip(1..)
            .filter_map(entry)
            .collect(),
    })
}

/// The table the card really has: a GPT (header and entry array, both CRCs checked) behind a protective MBR, from the
/// primary or, when that is torn, from the backup in the disk's last sector (`disk_bytes`; 0: not known, no backup);
/// else an MBR (primary entries only). A GPT beside an MBR of another kind, or beside a filesystem's own boot sector,
/// is left over from an earlier use of the card and is not read.
pub fn read_part_table(
    r: Reader<'_>,
    sector_size: u32,
    disk_bytes: u64,
) -> Result<PartTable, &'static str> {
    if !(512..=4096).contains(&sector_size) {
        return Err("bad sector size");
    }
    let blocks = disk_bytes / u64::from(sector_size);
    let sector0 = read(r, 0, SECTOR);
    let readable = sector0.is_some();
    let Some(mbr) = sector0.filter(|b| is_at(b, 510, &[0x55, 0xAA])) else {
        return read_gpt(r, sector_size, 1).map_err(|_| {
            if readable {
                "no partition table"
            } else {
                "unreadable"
            }
        });
    };
    let entries = mbr[446..510].as_chunks::<16>().0;
    if entries.iter().any(|e| e[4] == 0xEE) {
        return read_gpt(r, sector_size, 1).or_else(|why| {
            // The primary's fault is the one to know, not the backup's.
            let backup = blocks.checked_sub(1).filter(|last| *last > 1).ok_or(why)?;
            read_gpt(r, sector_size, backup).map_err(|_| why)
        });
    }
    if entries.iter().any(|e| !matches!(e[0], 0x00 | 0x80)) {
        return Err("not an MBR");
    }
    let entry = |(e, index): (&[u8; 16], i32)| {
        let (first, length) = (u32_at(e, 8)?, u32_at(e, 12)?);
        // Type 00 with a length is a partition to the kernel too: an installer's ISO written to a stick has one.
        if e[4] == 0 && length == 0 {
            return None;
        }
        let first = u64::from(first);
        let mut last = first.wrapping_add(u64::from(length)).wrapping_sub(1);
        // Some cameras write an entry past the card's end; the kernel cuts the partition there.
        if blocks > first {
            last = last.min(blocks - 1);
        }
        Some(PartEntry {
            index,
            part_type: format!("{:02x}", e[4]),
            name: Vec::new(),
            part_uuid: String::new(),
            first,
            last,
        })
    };
    Ok(PartTable {
        table: Table::Mbr,
        entries: entries.iter().zip(1..).filter_map(entry).collect(),
    })
}

/// Why a device has no partition table.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct NoTable {
    pub why: String,
    /// The card could not be read (pulled, worn out), whatever is on it
    pub unread: bool,
}

pub fn read_part_table_file(node: &[u8], sector_size: u32) -> Result<PartTable, NoTable> {
    let mut file = File::open(path(node)).map_err(|e| NoTable {
        why: format!("open: {}", strerror(code(&e))),
        unread: true,
    })?;
    let bytes = file.seek(SeekFrom::End(0)).unwrap_or(0); // a block device's too
    // A read past the card's end is a table that says so; any other that fails is the card's fault.
    let unread = Cell::new(bytes == 0);
    let read = reader(&file);
    let noting = |at: u64, buffer: &mut [u8]| {
        let done = read(at, buffer);
        if !done && at <= bytes && buffer.len() as u64 <= bytes - at {
            unread.set(true);
        }
        done
    };
    read_part_table(&noting, sector_size, bytes).map_err(|why| NoTable {
        why: why.to_owned(),
        unread: unread.get(),
    })
}
