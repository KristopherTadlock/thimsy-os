// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The probes against images built here byte by byte: exFAT, FAT32, FAT16, NTFS, BitLocker, ext4, GPT and MBR.

use std::os::unix::fs::symlink;

use thimsy_base::path;

use crate::core::volume_policy::*;
use crate::io::blkid::*;
use crate::io::sys::make_fifo;
use crate::testing::{TempDir, text};

#[derive(Clone)]
struct Image(Vec<u8>);

impl Image {
    fn new(size: usize) -> Self {
        Self(vec![0; size])
    }

    /// A number's lowest `size` bytes, the lowest first.
    fn put(&mut self, at: usize, size: usize, value: u64) {
        self.0[at..at + size].copy_from_slice(&value.to_le_bytes()[..size]);
    }

    fn u8(&mut self, at: usize, value: u8) {
        self.0[at] = value;
    }

    fn u16(&mut self, at: usize, value: u16) {
        self.put(at, 2, value.into());
    }

    fn u32(&mut self, at: usize, value: u32) {
        self.put(at, 4, value.into());
    }

    fn u64(&mut self, at: usize, value: u64) {
        self.put(at, 8, value);
    }

    fn bytes(&mut self, at: usize, bytes: impl AsRef<[u8]>) {
        let bytes = bytes.as_ref();
        self.0[at..at + bytes.len()].copy_from_slice(bytes);
    }

    fn utf16(&mut self, at: usize, text: &str) {
        for (i, unit) in text.encode_utf16().enumerate() {
            self.u16(at + 2 * i, unit);
        }
    }

    /// An MBR's entry, from 0 on.
    fn mbr_entry(&mut self, n: usize, kind: u8, first: u32, length: u32) {
        let at = 446 + 16 * n;
        self.u16(510, 0xAA55);
        self.u8(at + 4, kind);
        self.u32(at + 8, first);
        self.u32(at + 12, length);
    }

    fn read(&self, at: u64, buffer: &mut [u8]) -> bool {
        let from = usize::try_from(at).ok().and_then(|at| self.0.get(at..));
        let there = from.and_then(|from| from.get(..buffer.len()));
        there.map(|there| buffer.copy_from_slice(there)).is_some()
    }

    fn probe(&self) -> Option<FsInfo> {
        probe_fs(&|at, buffer| self.read(at, buffer))
    }

    /// The filesystem, which there has to be.
    #[track_caller]
    fn fs(&self) -> FsInfo {
        self.probe().expect("a filesystem")
    }

    /// The table of a disk whose length is not known.
    fn table(&self) -> Result<PartTable, &'static str> {
        read_part_table(&|at, buffer| self.read(at, buffer), 512, 0)
    }

    /// The table of a disk as long as the image.
    fn disk_table(&self) -> Result<PartTable, &'static str> {
        let read = |at: u64, buffer: &mut [u8]| self.read(at, buffer);
        read_part_table(&read, 512, self.0.len() as u64)
    }
}

/// GUID text as GPT's mixed-endian bytes.
fn guid(text: &str) -> [u8; 16] {
    let digits: String = text.chars().filter(|c| *c != '-').collect();
    let byte = |i: usize| u8::from_str_radix(&digits[2 * i..2 * i + 2], 16).expect("hex");
    [3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15].map(byte)
}

/// exFAT: 512-byte sectors, 8 sectors per cluster, heap at sector 64, root directory at cluster 4.
fn exfat(dirty: bool, label: Option<&str>) -> Image {
    let mut img = Image::new(64 * 512 + 8 * 4096);
    img.u8(0, 0xEB);
    img.bytes(3, "EXFAT   ");
    img.u32(88, 64); // ClusterHeapOffset
    img.u32(96, 4); // FirstClusterOfRootDirectory
    img.u32(100, 0x9602_C755);
    img.u16(106, if dirty { 0x0002 } else { 0 });
    img.u8(108, 9); // BytesPerSectorShift
    img.u8(109, 3); // SectorsPerClusterShift
    img.u16(510, 0xAA55);
    let root = 64 * 512 + (4 - 2) * 4096;
    img.u8(root, 0x81); // allocation bitmap entry first
    if let Some(label) = label {
        img.u8(root + 32, 0x83);
        img.u8(root + 33, label.len() as u8);
        img.utf16(root + 34, label);
    }
    img
}

/// FAT32: 512-byte sectors, 1 sector per cluster, 32 reserved, 2 FATs of 600 sectors, root cluster 2.
fn fat32(boot_dirty: bool, fat_clean: bool, root_label: Option<&str>) -> Image {
    let mut img = Image::new(2 * 1024 * 1024);
    img.bytes(0, [0xEB, 0x58, 0x90]);
    img.bytes(3, "MSWIN4.1");
    img.u16(11, 512);
    img.u8(13, 1);
    img.u16(14, 32);
    img.u8(16, 2);
    img.u8(21, 0xF8);
    img.u32(32, 70000);
    img.u32(36, 600);
    img.u32(44, 2);
    img.u8(65, u8::from(boot_dirty));
    img.u8(66, 0x29);
    img.u32(67, 0x1234_ABCD);
    img.bytes(71, "BOOTLABEL  ");
    img.bytes(82, "FAT32   ");
    img.u16(510, 0xAA55);
    let fat = 32 * 512;
    img.u32(fat, 0x0FFF_FFF8);
    img.u32(fat + 4, if fat_clean { 0x0FFF_FFFF } else { 0x07FF_FFFF });
    let root = (32 + 2 * 600) * 512;
    if let Some(label) = root_label {
        img.bytes(root, "LONGNAME   "); // a long-name entry first, skipped
        img.u8(root + 11, 0x0F);
        img.bytes(root + 32, format!("{label:<11}"));
        img.u8(root + 32 + 11, 0x08);
    }
    img
}

/// FAT16: 512-byte sectors, 4 sectors per cluster, 4 reserved, 2 FATs of 32 sectors, 512 root entries.
fn fat16(fat_clean: bool) -> Image {
    let mut img = Image::new(1024 * 1024);
    img.bytes(0, [0xEB, 0x3C, 0x90]);
    img.u16(11, 512);
    img.u8(13, 4);
    img.u16(14, 4);
    img.u8(16, 2);
    img.u16(17, 512);
    img.u16(19, 40000);
    img.u8(21, 0xF8);
    img.u16(22, 32);
    img.u8(38, 0x29);
    img.u32(39, 0x00C0_FFEE);
    img.bytes(43, "NO NAME    ");
    img.bytes(54, "FAT16   ");
    img.u16(510, 0xAA55);
    let fat = 4 * 512;
    img.u16(fat, 0xFFF8);
    img.u16(fat + 2, if fat_clean { 0xFFFF } else { 0x7FFF });
    img
}

fn ext4() -> Image {
    let mut img = Image::new(4096);
    img.u16(1024 + 56, 0xEF53);
    img.u16(1024 + 58, 0x0001);
    let uuid = 0x0b1c2d3e_4f50_4162_8394_a5b6c7d8e9fa_u128;
    img.bytes(1024 + 104, uuid.to_be_bytes());
    img.bytes(1024 + 120, "storage");
    img
}

// NTFS as Windows formats a small drive: 512-byte sectors, 4 KiB clusters, 1 KiB MFT records. The MFT is at cluster 4,
// the journal at cluster 16. Its places in the image:
const NTFS_MFT: usize = 4 * 4096;
const NTFS_LOG: usize = 16 * 4096;
const NTFS_VOLUME: usize = NTFS_MFT + 3 * 1024;
const NTFS_LOG_RECORD: usize = NTFS_MFT + 2 * 1024;
const NTFS_SERIAL: &str = "01D7A5B2C3E4F506";

/// Puts the block-end marks in place, as a record is written (call it last).
fn ntfs_protect(img: &mut Image, at: usize, size: usize) {
    let marks = at + usize::from(u16::from_le_bytes([img.0[at + 4], img.0[at + 5]]));
    img.u16(marks, 0x0007);
    for i in 1..=size / 512 {
        let end = at + 512 * i - 2;
        let kept = [img.0[end], img.0[end + 1]];
        img.bytes(marks + 2 * i, kept);
        img.u16(end, 0x0007);
    }
}

fn ntfs_record_head(img: &mut Image, at: usize) {
    img.bytes(at, "FILE");
    img.u16(at + 4, 48); // the update sequence
    img.u16(at + 6, 3);
    img.u16(at + 20, 56); // the first attribute
    img.u16(at + 22, 1); // in use
    img.u32(at + 28, 1024);
}

/// One of the journal's restart pages.
#[derive(Clone, Copy)]
struct Page {
    in_use: u16,
    flags: u16,
    major: u16,
    lsn: u64,
}

const LET_GO: Page = Page {
    in_use: 0xFFFF,
    flags: 0,
    major: 1,
    lsn: 100,
};

/// `log`: its restart pages; None: emptied (all 0xFF).
fn ntfs_with(volume_flags: u16, label: &str, log: Option<[Page; 2]>) -> Image {
    let mut img = Image::new(24 * 4096);
    img.u8(0, 0xEB);
    img.bytes(3, "NTFS    ");
    img.u16(11, 512);
    img.u8(13, 8);
    img.u8(21, 0xF8);
    img.u64(40, 24 * 8); // sectors
    img.u64(48, 4); // $MFT
    img.u64(56, 12); // its mirror
    img.u8(64, 0xF6); // 1 KiB records
    img.u8(68, 0x01); // an index block is one cluster
    img.u64(72, 0x01D7_A5B2_C3E4_F506);
    img.u16(510, 0xAA55);

    // $Volume: its name and its information.
    ntfs_record_head(&mut img, NTFS_VOLUME);
    let mut at = NTFS_VOLUME + 56;
    let name = (24 + 2 * label.len()).next_multiple_of(8);
    img.u32(at, 0x60);
    img.u32(at + 4, name as u32);
    img.u32(at + 16, 2 * label.len() as u32);
    img.u16(at + 20, 24);
    img.utf16(at + 24, label);
    at += name;
    img.u32(at, 0x70);
    img.u32(at + 4, 40);
    img.u32(at + 16, 12);
    img.u16(at + 20, 24);
    img.u8(at + 24 + 8, 3);
    img.u8(at + 24 + 9, 1);
    img.u16(at + 24 + 10, volume_flags);
    at += 40;
    img.u32(at, 0xFFFF_FFFF);
    img.u32(NTFS_VOLUME + 24, (at + 8 - NTFS_VOLUME) as u32);
    ntfs_protect(&mut img, NTFS_VOLUME, 1024);

    // $LogFile: 16 KiB in two runs, the second one before the first.
    ntfs_record_head(&mut img, NTFS_LOG_RECORD);
    at = NTFS_LOG_RECORD + 56;
    img.u32(at, 0x80);
    img.u32(at + 4, 72);
    img.u8(at + 8, 1);
    img.u64(at + 24, 3); // the last cluster
    img.u16(at + 32, 64); // where the runs are
    for size in [40, 48, 56] {
        img.u64(at + size, 16384);
    }
    img.bytes(at + 64, [0x11, 3, 16]); // 3 clusters at 16
    img.bytes(at + 67, [0x11, 1, 0xFE]); // 1 cluster at 16 - 2
    img.u32(at + 72, 0xFFFF_FFFF);
    img.u32(NTFS_LOG_RECORD + 24, 56 + 72 + 8);
    ntfs_protect(&mut img, NTFS_LOG_RECORD, 1024);

    img.0[NTFS_LOG..NTFS_LOG + 3 * 4096].fill(0xFF);
    for (i, page) in log.iter().flatten().enumerate() {
        let p = NTFS_LOG + 4096 * i;
        img.0[p..p + 4096].fill(0);
        img.bytes(p, "RSTR");
        img.u16(p + 4, 30);
        img.u16(p + 6, 9);
        img.u32(p + 16, 4096);
        img.u32(p + 20, 4096);
        img.u16(p + 24, 48);
        img.u16(p + 26, 1);
        img.u16(p + 28, page.major);
        img.u64(p + 48, page.lsn);
        img.u16(p + 48 + 12, page.in_use);
        img.u16(p + 48 + 14, page.flags);
        ntfs_protect(&mut img, p, 4096);
    }
    img
}

fn ntfs() -> Image {
    ntfs_with(0, "GAMES", None)
}

/// With restart pages that say the journal was closed.
fn ntfs_closed() -> Image {
    let second = Page { lsn: 101, ..LET_GO };
    ntfs_with(0, "GAMES", Some([LET_GO, second]))
}

/// A GPT with Thimsy's card layout (E.6): entries 1 to 5.
fn gpt(games_type: &str) -> Image {
    const COUNT: usize = 128;
    const SIZE: usize = 128;
    let mut img = Image::new(64 * 512);
    img.mbr_entry(0, 0xEE, 1, 0xFFFF_FFFF);
    let array = 2 * 512;
    for (i, (part_type, name, first, last)) in [
        (TYPE_LINUX_RESERVED, "uboot", 16384, 32767),
        (TYPE_LINUX_RESERVED, "boot", 49152, 131_071),
        (
            "B921B045-1DF0-41C3-AF44-4C6F280D3FAE",
            "root",
            212_992,
            2_310_143,
        ),
        (TYPE_LINUX_HOME, "data", 4_407_296, 4_931_583),
        (games_type, "games", 4_931_584, 30_000_000),
    ]
    .into_iter()
    .enumerate()
    {
        let e = array + i * SIZE;
        img.bytes(e, guid(part_type));
        img.bytes(e + 16, guid("11111111-2222-3333-4444-555555555555"));
        img.u8(e + 16, i as u8 + 1);
        img.u64(e + 32, first);
        img.u64(e + 40, last);
        img.utf16(e + 56, name);
    }
    let h = 512;
    img.bytes(h, "EFI PART");
    img.u32(h + 8, 0x0001_0000);
    img.u32(h + 12, 92);
    img.u64(h + 24, 1);
    img.u64(h + 72, 2);
    img.u32(h + 80, COUNT as u32);
    img.u32(h + 84, SIZE as u32);
    let sum = crc32(&img.0[array..array + COUNT * SIZE]);
    img.u32(h + 88, sum);
    sum_header(&mut img, h);
    img
}

/// The GPT header's own sum, anew.
fn sum_header(img: &mut Image, at: usize) {
    img.u32(at + 16, 0);
    let sum = crc32(&img.0[at..at + 92]);
    img.u32(at + 16, sum);
}

#[test]
fn crc_32() {
    assert_eq!(crc32(b"123456789"), 0xCBF4_3926);
    assert_eq!(crc32(b""), 0);
}

#[test]
fn exfat_serial_label_and_dirty_flag() {
    let fs = exfat(false, Some("THIMSY")).fs();
    assert_eq!(fs.fs, Some(FsType::Exfat));
    assert_eq!(fs.serial, "9602-C755");
    assert_eq!(text(&fs.label), "THIMSY");
    assert!(!fs.dirty);
    let dirty = exfat(true, None).fs();
    assert!(dirty.dirty);
    assert_eq!(text(&dirty.label), "");
}

#[test]
fn fat32_reads_the_root_directory_label_and_both_dirty_flags() {
    let clean = fat32(false, true, Some("GAMES")).fs();
    assert_eq!(clean.fs, Some(FsType::Vfat));
    assert_eq!(clean.serial, "1234-ABCD");
    assert_eq!(text(&clean.label), "GAMES");
    assert!(!clean.dirty);
    assert_eq!(text(fat32(false, true, None).fs().label), "BOOTLABEL");
    assert!(fat32(true, true, None).fs().dirty);
    assert!(fat32(false, false, None).fs().dirty);
}

#[test]
fn fat_16() {
    let fs = fat16(true).fs();
    assert_eq!(fs.fs, Some(FsType::Vfat));
    assert_eq!(fs.serial, "00C0-FFEE");
    assert_eq!(text(&fs.label), ""); // "NO NAME"
    assert!(!fs.dirty);
    assert!(fat16(false).fs().dirty);
}

#[test]
fn ntfs_serial_and_label() {
    let fs = ntfs().fs();
    assert_eq!(fs.fs, Some(FsType::Ntfs));
    assert_eq!(fs.serial, NTFS_SERIAL);
    assert_eq!(text(&fs.label), "GAMES");
    assert!(!fs.dirty);
    let none = ntfs_with(0, "", None).fs();
    assert_eq!(text(&none.label), "");
    assert!(!none.dirty);
}

#[test]
fn an_ntfs_volume_windows_marked_is_unclean() {
    // Dirty, a journal to resize, to upgrade at the next mount, mounted by an old Windows; chkdsk at work.
    for flag in [0x0001, 0x0002, 0x0004, 0x0020, 0x4000, 0x8000] {
        let fs = ntfs_with(flag, "GAMES", None).fs();
        assert_eq!(fs.fs, Some(FsType::Ntfs), "{flag}");
        assert!(fs.dirty, "{flag}");
        assert_eq!(text(&fs.label), "GAMES", "{flag}");
    }
    // Says nothing of its state (its change journal is being deleted).
    assert!(!ntfs_with(0x0010, "GAMES", None).fs().dirty);
}

#[test]
fn an_ntfs_journal_still_open_is_unclean() {
    assert!(!ntfs_closed().fs().dirty);
    // (in_use, flags, major) of both pages, and their numbers.
    const FREE: u16 = 0xFFFF;
    for (what, pages, lsn, dirty) in [
        (
            "open in the newer page",
            [(FREE, 0, 1), (0, 0, 1)],
            [100, 101],
            true,
        ),
        (
            "open in the newer page, the first",
            [(0, 0, 1), (FREE, 0, 1)],
            [102, 101],
            true,
        ),
        (
            "open in the older page only",
            [(0, 0, 1), (FREE, 0, 1)],
            [100, 101],
            false,
        ),
        (
            "a client is listed, but the volume was let go",
            [(0, 2, 1), (0, 2, 1)],
            [100, 101],
            false,
        ),
        (
            "Windows 8 and later has it in use",
            [(FREE, 2, 2), (FREE, 2, 2)],
            [100, 101],
            true,
        ),
        (
            "the newer of the two only",
            [(FREE, 2, 1), (FREE, 2, 2)],
            [100, 101],
            true,
        ),
        (
            "neither is newer, and one is open",
            [(FREE, 0, 1), (0, 0, 1)],
            [100, 100],
            true,
        ),
    ] {
        let page = |i: usize| {
            let (in_use, flags, major) = pages[i];
            Page {
                in_use,
                flags,
                major,
                lsn: lsn[i],
            }
        };
        let log = Some([page(0), page(1)]);
        assert_eq!(ntfs_with(0, "GAMES", log).fs().dirty, dirty, "{what}");
    }
}

#[test]
fn an_ntfs_journal_that_cannot_be_understood_is_unclean() {
    const DATA: usize = NTFS_LOG_RECORD + 56;
    let good = ntfs_closed();
    assert!(!good.fs().dirty);
    for (what, at, value) in [
        ("a torn page", NTFS_LOG + 4096 + 1022, 0x55),
        ("no page", NTFS_LOG, b'X'),
        ("a page size of nothing", NTFS_LOG + 17, 0),
        ("an odd page size", NTFS_LOG + 16, 1),
        ("a restart area past its block", NTFS_LOG + 25, 0xFF),
        ("an update sequence past its block", NTFS_LOG + 5, 0xFF),
        ("runs past the attribute", DATA + 32, 0xF0),
        ("a run past the drive", DATA + 66, 23),
        ("a run before the drive", DATA + 66, 0x80),
        ("a sparse run", DATA + 64, 0x01),
        ("a run length of 15 bytes", DATA + 64, 0x1F),
        ("a compressed journal", DATA + 12, 1),
        ("a journal in its record", DATA + 8, 0),
        ("a journal of no size", DATA + 49, 0),
        ("room for a journal of 1 TB", DATA + 45, 1),
        ("a journal of 1 TB", DATA + 53, 1),
        ("a journal of which 1 TB was written", DATA + 61, 1),
        ("an attribute of no length", DATA + 4, 0),
        ("an attribute past its record", DATA + 6, 1),
        ("a journal that is deleted", NTFS_LOG_RECORD + 22, 0),
        ("no $Volume", NTFS_VOLUME, b'B'),
        ("a torn $Volume", NTFS_VOLUME + 510, 0x55),
        ("attributes that start nowhere", NTFS_VOLUME + 21, 0xFF),
    ] {
        let mut img = good.clone();
        img.u8(at, value);
        let fs = img.fs();
        assert_eq!(fs.fs, Some(FsType::Ntfs), "{what}");
        assert_eq!(fs.serial, NTFS_SERIAL, "{what}");
        assert!(fs.dirty, "{what}");
    }
    // One stray byte in a journal that says it is empty.
    let mut stray = ntfs();
    stray.u8(NTFS_LOG + 5000, 0);
    assert!(stray.fs().dirty);
}

#[test]
fn an_ntfs_boot_sector_that_cannot_be_true_is_no_filesystem() {
    let good = ntfs();
    for (what, at, value, size) in [
        ("no signature", 510, 0, 2),
        ("a sector of 100 bytes", 11, 100, 2),
        ("no sectors in a cluster", 13, 0, 1),
        ("three sectors in a cluster", 13, 3, 1),
        ("a cluster of 4 MiB", 13, 0xF3, 1),
        ("a FAT's reserved sectors", 14, 32, 2),
        ("a FAT's sector count", 32, 70000, 4),
        ("no clusters", 40, 7, 8),
        ("more clusters than there can be", 40, u64::MAX, 8),
        ("no MFT", 48, 0, 8),
        ("the MFT past the end", 48, 24, 8),
        ("its mirror past the end", 56, u64::MAX, 8),
        ("no record size", 64, 0, 1),
        ("a record of 256 bytes", 64, 0xF8, 1),
        ("a record of 2 GiB", 64, 0xE1, 1),
        ("a record of two clusters", 64, 2, 1),
        ("no index size", 68, 0, 1),
    ] {
        let mut img = good.clone();
        img.put(at, size, value);
        assert_eq!(img.probe(), None, "{what}");
    }
    // Nor is an ext4 superblock looked for behind it, left from what the drive was before.
    let mut old = good;
    old.u64(48, 0);
    old.bytes(1024, &ext4().0[1024..2048]);
    assert_eq!(old.probe(), None);
}

/// Whatever a drive holds, the probe reads inside its own buffers (a read outside is a panic) and ends.
#[test]
fn an_ntfs_image_with_any_byte_changed_is_read_safely() {
    let good = ntfs_closed();
    let mut img = good.clone();
    let records = [NTFS_VOLUME, NTFS_LOG_RECORD, NTFS_LOG];
    let places = (0..80).chain(records.into_iter().flat_map(|at| at..at + 160));
    for at in places {
        for value in [0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF] {
            img.u8(at, value);
            let fs = img.probe().and_then(|fs| fs.fs);
            assert!(matches!(fs, None | Some(FsType::Ntfs)), "{at}");
        }
        img.u8(at, good.0[at]);
    }
}

#[test]
fn a_bitlocker_drive_is_known_by_its_own_signature() {
    let mut fixed = ntfs();
    fixed.bytes(3, "-FVE-FS-");
    assert_eq!(fixed.fs().fs, Some(FsType::Bitlocker));
    assert_eq!(fixed.fs().serial, "");
    // To Go on a USB drive: a FAT32 drive to look at, which must not be written to as one.
    for id in [
        0x3bd6_6749_292e_d84a_8399_f6a3_39e3_d001_u128, // to go
        0x3b4d_a892_80dd_0e4d_9e4e_b1e3_284e_aed8,      // used space only
    ] {
        let mut usb = fat32(false, true, Some("GAMES"));
        assert_eq!(usb.fs().fs, Some(FsType::Vfat));
        usb.bytes(424, id.to_be_bytes());
        assert_eq!(usb.fs().fs, Some(FsType::Bitlocker));
        assert_eq!(text(usb.fs().label), "");
    }
}

#[test]
fn a_hibernated_windows_is_told_by_its_file() {
    const FILE: &str = "/hiberfil.sys";
    let t = TempDir::new();
    let asleep = || windows_hibernated(t.path());
    let remove = || std::fs::remove_file(path(&t.at(FILE))).expect("removed");
    assert!(!asleep()); // most drives
    t.write(FILE, [0; 8192]);
    assert!(!asleep()); // Windows is awake, or was shut down
    let mut memory = [0; 8192];
    memory[..4].copy_from_slice(b"HIBR");
    t.write(FILE, memory);
    assert!(asleep());
    t.write(FILE, "short");
    assert!(asleep());
    remove();
    symlink("/etc/passwd", path(&t.at(FILE))).expect("a link");
    assert!(!asleep()); // a link is not followed
    remove();
    make_fifo(&t.at(FILE), 0o600).expect("a FIFO");
    assert!(!asleep()); // and nothing is waited for
}

#[test]
fn ext4_uuid_and_label() {
    let fs = ext4().fs();
    assert_eq!(fs.fs, Some(FsType::Ext4));
    assert_eq!(fs.serial, "0b1c2d3e-4f50-4162-8394-a5b6c7d8e9fa");
    assert_eq!(text(&fs.label), "storage");
}

#[test]
fn nothing_known() {
    assert_eq!(Image::new(8192).probe(), None);
    let mut ntfs = Image::new(8192);
    ntfs.u8(0, 0xEB);
    ntfs.bytes(3, "NTFS    ");
    ntfs.u16(11, 512);
    ntfs.u8(13, 8);
    ntfs.u16(510, 0xAA55);
    assert_eq!(ntfs.probe(), None);
}

/// The type of a table's entry.
#[track_caller]
fn type_of(table: &PartTable, index: i32) -> &str {
    &table.entry(index).expect("an entry").part_type
}

#[test]
fn gpt_entries_with_types_and_names() {
    let t = gpt(TYPE_BASIC_DATA).table().expect("a table");
    assert_eq!(t.table, Table::Gpt);
    assert_eq!(t.entries.len(), 5);
    assert_eq!(type_of(&t, 5), TYPE_BASIC_DATA);
    assert_eq!(text(&t.entry(5).expect("games").name), "games");
    assert_eq!(type_of(&t, 4), TYPE_LINUX_HOME);
    assert_eq!(type_of(&t, 1), TYPE_LINUX_RESERVED);
    assert_eq!(text(&t.entry(1).expect("uboot").name), "uboot");
    assert_eq!(t.entry(6), None);
    let reserved = gpt(TYPE_LINUX_RESERVED).table().expect("a table");
    assert_eq!(type_of(&reserved, 5), TYPE_LINUX_RESERVED);
}

#[test]
fn gpt_with_a_bad_crc_is_refused() {
    let mut img = gpt(TYPE_BASIC_DATA);
    img.0[2 * 512 + 4 * 128 + 56] ^= 1; // the games name, without fixing the array CRC
    let why = img.table().expect_err("no table");
    assert!(why.contains("CRC"), "{why}");
}

/// The image with a card's length: its GPT also in its last 33 sectors, as the backup.
fn with_backup(primary: &Image) -> Image {
    let sectors = 128;
    let (array, header) = (sectors - 33, sectors - 1);
    let mut img = Image::new(sectors * 512);
    img.bytes(0, &primary.0);
    img.bytes(array * 512, &primary.0[2 * 512..34 * 512]);
    img.bytes(header * 512, &primary.0[512..2 * 512]);
    let h = header * 512;
    img.u64(h + 24, header as u64);
    img.u64(h + 72, array as u64);
    sum_header(&mut img, h);
    img
}

/// The kernel and U-Boot do the same: without it the boot card's games were not found, and every partition of another
/// card counted as a drive.
#[test]
fn a_torn_primary_gpt_is_read_from_its_backup() {
    let mut img = with_backup(&gpt(TYPE_BASIC_DATA));
    img.0[512 + 60] ^= 1; // the primary header
    let t = img.disk_table().expect("the backup");
    assert_eq!(t.table, Table::Gpt);
    assert_eq!(type_of(&t, 5), TYPE_BASIC_DATA);
    assert_eq!(type_of(&t, 4), TYPE_LINUX_HOME);
    // Both torn: what is wrong with the primary is said.
    img.0[127 * 512 + 60] ^= 1;
    let why = img.disk_table().expect_err("no table");
    assert!(why.contains("CRC"), "{why}");
}

/// A Thimsy card with another system's MBR image written over its start: the old GPT is still at the card's end, and
/// with some tools at its start too.
#[test]
fn an_older_gpt_beside_an_mbr_is_not_the_cards_table() {
    let mut img = with_backup(&gpt(TYPE_BASIC_DATA));
    img.mbr_entry(0, 0x0C, 8192, 100_000);
    let t = img.disk_table().expect("a table");
    assert_eq!(t.table, Table::Mbr);
    assert_eq!(t.entries.len(), 1);
    assert!(t.lists(1, 8192, 0, 512, b""));
    assert!(!t.lists(1, 16384, 0, 512, b"")); // the old uboot
    assert!(!t.lists(5, 4_931_584, 0, 512, b"")); // the old games
    // An old partition that starts where the new one does, but ends inside its filesystem.
    assert!(t.lists(1, 8192, 100_000, 512, b""));
    assert!(!t.lists(1, 8192, 16384, 512, b""));
    // A filesystem with no table at all, on a card that had one: its boot code is where an MBR's entries are.
    img.u8(446, 0x20);
    assert!(img.disk_table().is_err());
}

#[test]
fn a_card_that_cannot_be_read_is_not_a_wrong_table() {
    let unread = |node: &[u8]| {
        let error = read_part_table_file(node, 512).expect_err("no table");
        error.unread
    };
    assert!(unread(b"/dev/thimsy-no-such-device"));
    let t = TempDir::new();
    let node = t.at("/node");
    // No length: a reader whose card was just pulled.
    t.write("/node", "");
    assert!(unread(&node));
    // Read, and no table there.
    t.write("/node", vec![0; 128 * 512]);
    assert!(!unread(&node));
    // A GPT whose entries would lie past the card's end: read, and wrong.
    let mut img = gpt(TYPE_BASIC_DATA);
    img.u64(512 + 72, 1_000_000);
    sum_header(&mut img, 512);
    img.0.resize(128 * 512, 0);
    t.write("/node", &img.0);
    assert!(!unread(&node));
}

#[test]
fn where_a_tables_partitions_are() {
    let t = gpt(TYPE_BASIC_DATA).table().expect("a table");
    assert!(t.lists(5, 4_931_584, 0, 512, b""));
    assert!(t.lists(5, 0, 0, 512, b"")); // the kernel's start not known
    assert!(!t.lists(5, 4_931_585, 0, 512, b""));
    assert!(!t.lists(6, 4_931_584, 0, 512, b""));
    assert!(t.lists(5, 4_931_584 * 8, 0, 4096, b"")); // a drive with 4096-byte sectors
    // Logical partitions, which the table read does not list, lie in the extended one.
    let mut img = Image::new(4096);
    img.mbr_entry(0, 0x0C, 2048, 100_000);
    img.mbr_entry(1, 0x0F, 102_048, 5000);
    let t = img.table().expect("a table");
    assert!(t.lists(5, 104_096, 0, 512, b""));
    assert!(!t.lists(5, 4_931_584, 0, 512, b""));
    assert!(!t.lists(3, 104_096, 0, 512, b""));
    assert!(t.lists(5, 104_096, 2952, 512, b"")); // up to the extended one's end
    assert!(!t.lists(5, 104_096, 2953, 512, b"")); // an old one that goes on past it
}

/// A smaller MBR image written raw over a Thimsy card, its extended partition then grown to the card's end: the kernel
/// takes the old GPT there, and its info (5) and games (6) lie inside the extended one.
#[test]
fn an_old_partition_inside_todays_extended_one_is_told_by_the_kernels_part_uuid() {
    const GPT_UUID: &[u8] = b"0fc63daf-8483-4772-8e79-3d69d8477de4";
    let mut img = Image::new(4096);
    img.mbr_entry(0, 0x0C, 2048, 100_000);
    img.mbr_entry(1, 0x05, 102_048, 60_000_000);
    let t = img.table().expect("a table");
    assert!(!t.lists(5, 4_931_584, 32768, 512, GPT_UUID)); // the old info
    assert!(!t.lists(6, 5_066_752, 50_000_000, 512, GPT_UUID)); // the old games
    // The card's own logical partitions, with the PARTUUID an MBR's have, and with none.
    assert!(t.lists(5, 104_096, 4_000_000, 512, b"1a2b3c4d-05"));
    assert!(t.lists(6, 5_066_752, 50_000_000, 512, b"00000000-06"));
    assert!(t.lists(6, 5_066_752, 50_000_000, 512, b""));
    // A primary partition that today's table has at that very place and length stays the card's own, whichever table
    // the kernel read it from.
    assert!(t.lists(1, 2048, 100_000, 512, GPT_UUID));
    // And on a GPT card every partition has a GUID.
    let t = gpt(TYPE_BASIC_DATA).table().expect("a table");
    assert!(t.lists(5, 4_931_584, 0, 512, GPT_UUID));
}

/// A Linux installer written to a stick: the whole image is a partition of type 00 from sector 0, which the kernel
/// shows, and its EFI files are a second one inside it.
#[test]
fn an_iso_images_partition_with_no_type_is_in_its_table() {
    let mut img = Image::new(4096);
    img.mbr_entry(0, 0x00, 0, 1_000_000);
    img.u8(446, 0x80);
    img.mbr_entry(1, 0xEF, 4000, 9000);
    let t = img.table().expect("a table");
    assert_eq!(t.entries.len(), 2); // the two empty entries, type 00 with no length, are none
    assert_eq!(type_of(&t, 1), "00");
    assert!(t.lists(1, 0, 1_000_000, 512, b""));
    assert!(t.lists(2, 4000, 9000, 512, b""));
    assert!(!t.lists(1, 16384, 8192, 512, b"")); // an older table's first
}

/// Some cameras write such an entry; the kernel cuts the partition at the card's end.
#[test]
fn an_mbr_partition_past_the_cards_end_is_still_the_cards_own() {
    let mut img = Image::new(128 * 512);
    img.mbr_entry(0, 0x0C, 32, 1000);
    let t = img.disk_table().expect("a table");
    assert!(t.lists(1, 32, 96, 512, b""));
    assert!(!t.lists(1, 32, 48, 512, b""));
}

#[test]
fn a_file_or_a_missing_node_is_held_by_nothing() {
    // A card that was pulled.
    assert_eq!(device_hold(b"/dev/thimsy-no-such-device"), DeviceHold::Free);
    let t = TempDir::new();
    t.write("/file", "");
    assert_eq!(device_hold(&t.at("/file")), DeviceHold::Free);
}

#[test]
fn mbr_types() {
    let mut img = Image::new(4096);
    img.mbr_entry(0, 0x0C, 2048, 100_000);
    img.mbr_entry(1, 0x05, 102_048, 5000);
    let t = img.table().expect("a table");
    assert_eq!(t.table, Table::Mbr);
    assert_eq!(t.entries.len(), 2);
    assert_eq!(type_of(&t, 1), "0c");
    assert_eq!(type_of(&t, 2), "05");
    assert!(Image::new(4096).table().is_err());
}

/// An entry of no length at the disk's start would end before it.
#[test]
fn an_mbr_entry_that_ends_before_it_starts_is_no_place() {
    let mut img = Image::new(4096);
    img.mbr_entry(0, 0x0C, 0, 0);
    let t = img.table().expect("a table");
    assert_eq!(t.entry(1).map(|e| (e.first, e.last)), Some((0, u64::MAX)));
    assert!(t.lists(1, 0, 8, 512, b""));
    assert!(!t.lists(1, 8, 8, 512, b""));
}

#[test]
fn guids_as_text() {
    assert_eq!(guid_text(guid(TYPE_BASIC_DATA)), TYPE_BASIC_DATA);
    assert_eq!(
        guid_text(guid(TYPE_BASIC_DATA)).to_ascii_lowercase(),
        "ebd0a0a2-b9e5-4433-87c0-68b6b72699c7"
    );
}
