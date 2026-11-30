//! GPT building and reading, GUIDs (OA-9) and the one-volume rule.

use crate::gpt::{self, Entry, Guid, Spec, Table};

const MIB: u64 = 1 << 20;

fn guid(s: &str) -> Guid {
    Guid::parse(s).unwrap()
}

fn table() -> Table {
    let e = |name: &str, ty: &str, from: u64, mib: u64| Entry {
        name: name.into(),
        type_guid: guid(ty),
        guid: Guid::random().unwrap(),
        first_lba: from * MIB / 512,
        last_lba: (from + mib) * MIB / 512 - 1,
    };
    Table {
        disk_guid: Guid::random().unwrap(),
        entries: vec![
            e("uboot", "8DA63339-0007-60C0-C436-083AC8230908", 1, 1),
            e("root", "B921B045-1DF0-41C3-AF44-4C6F280D3FAE", 2, 2),
            e("info", "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", 4, 1),
        ],
    }
}

fn spec() -> Spec {
    Spec {
        disk_bytes: 6 * MIB,
        sector: 512,
        raw_end: MIB,
    }
}

#[test]
fn crc32_known_value() {
    assert_eq!(gpt::crc32(b"123456789"), 0xCBF4_3926);
    assert_eq!(gpt::crc32(b""), 0);
}

#[test]
fn guid_text_and_mixed_endian() {
    let g = guid("00112233-4455-6677-8899-aabbccddeeff");
    assert_eq!(g.to_string(), "00112233-4455-6677-8899-AABBCCDDEEFF");
    assert_eq!(
        g.to_disk(),
        [
            0x33, 0x22, 0x11, 0x00, 0x55, 0x44, 0x77, 0x66, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD,
            0xEE, 0xFF
        ]
    );
    assert_eq!(Guid::from_disk(&g.to_disk()), g);
    for bad in ["", "00112233-4455-6677-8899", "0011223g-4455-6677-8899-aabbccddeeff"] {
        assert!(Guid::parse(bad).is_err(), "{bad}");
    }
}

#[test]
fn random_guids_are_v4_distinct_and_not_pinned() {
    let pinned = guid("11111111-2222-5333-8444-555555555555");
    let (disk, parts) = gpt::random_guids(6, &[pinned]).unwrap();
    let mut all = parts.clone();
    all.push(disk);
    for g in &all {
        assert_eq!(g.version(), 4);
        assert_eq!(g.0[8] & 0xC0, 0x80, "RFC 4122 variant");
        assert_ne!(*g, pinned);
    }
    all.sort();
    all.dedup();
    assert_eq!(all.len(), 7);
}

#[test]
fn builds_a_table_that_reads_back() {
    let t = table();
    let b = gpt::build(&t, &spec()).unwrap();
    // The protective MBR, the header and 32 sectors of entries.
    assert_eq!(b.primary.len(), 34 * 512);
    assert_eq!(&b.primary[510..512], &[0x55, 0xAA]);
    assert_eq!(b.primary[446 + 4], 0xEE);
    assert_eq!(&b.primary[512..520], gpt::SIGNATURE);
    assert_eq!(b.backup.len(), 33 * 512);
    assert_eq!(b.backup_offset, 6 * MIB - 33 * 512);
    let mut disk = vec![0u8; (6 * MIB) as usize];
    disk[..b.primary.len()].copy_from_slice(&b.primary);
    let at = b.backup_offset as usize;
    disk[at..at + b.backup.len()].copy_from_slice(&b.backup);
    let mut read = |o: u64, buf: &mut [u8]| -> anyhow::Result<()> {
        buf.copy_from_slice(&disk[o as usize..o as usize + buf.len()]);
        Ok(())
    };
    let found = gpt::read(&mut read, 512, 6 * MIB).unwrap().unwrap();
    assert_eq!(found.table, t);
    assert_eq!(found.alternate_lba, 6 * MIB / 512 - 1);
    assert_eq!(found.backup_range(512, 6 * MIB), Some((6 * MIB - 33 * 512, 6 * MIB)));
    // First usable LBA at the end of the raw region, as genimage sets it.
    assert_eq!(crate::util::u64_at(&b.primary, 512 + 40), MIB / 512);
    let s = gpt::summary(&mut read, 512, 6 * MIB).unwrap();
    assert_eq!(s.id, format!("gpt:{}", t.disk_guid));
    assert_eq!(s, gpt::Summary::of(&t, 512));
    assert_eq!(s.offsets, [MIB, 2 * MIB, 4 * MIB]);
}

#[test]
fn both_copies_agree_and_crcs_are_valid() {
    let b = gpt::build(&table(), &spec()).unwrap();
    let primary = &b.primary[512..1024];
    let backup = &b.backup[b.backup.len() - 512..];
    // Same entries, same entry CRC, swapped LBAs.
    assert_eq!(&b.primary[1024..], &b.backup[..b.backup.len() - 512]);
    assert_eq!(&primary[88..92], &backup[88..92]);
    assert_eq!(crate::util::u64_at(primary, 24), crate::util::u64_at(backup, 32));
    assert_eq!(crate::util::u64_at(primary, 32), crate::util::u64_at(backup, 24));
    for h in [primary, backup] {
        let mut c = h[..92].to_vec();
        let stored = crate::util::u32_at(&c, 16);
        c[16..20].fill(0);
        assert_eq!(gpt::crc32(&c), stored);
    }
    // A damaged header isn't a table.
    let mut damaged = b.primary.clone();
    damaged[512 + 30] ^= 1;
    let mut read = |o: u64, buf: &mut [u8]| -> anyhow::Result<()> {
        let n = buf.len();
        let src = damaged.get(o as usize..o as usize + n);
        match src {
            Some(s) => buf.copy_from_slice(s),
            None => buf.fill(0),
        }
        Ok(())
    };
    assert!(gpt::read(&mut read, 512, 6 * MIB).unwrap().is_none());
}

/// Reads `disk` (zeros past its bytes) as a disk of `disk_bytes`; a read
/// past `disk_bytes` fails, as on a real card.
fn read_disk(disk: &[u8], disk_bytes: u64) -> Option<gpt::Found> {
    let mut read = |o: u64, buf: &mut [u8]| -> anyhow::Result<()> {
        let end = o + buf.len() as u64;
        anyhow::ensure!(end <= disk_bytes, "a read at {o} runs past the disk's end");
        match disk.get(o as usize..end as usize) {
            Some(s) => buf.copy_from_slice(s),
            None => buf.fill(0),
        }
        Ok(())
    };
    gpt::read(&mut read, 512, disk_bytes).unwrap()
}

#[test]
fn a_header_off_lba_1_or_entries_outside_the_disk_are_no_table() {
    let b = gpt::build(&table(), &spec()).unwrap();
    // The primary with one header field changed and its CRC made right.
    let with = |off: usize, value: u64| -> Vec<u8> {
        let mut d = b.primary.clone();
        d[512 + off..512 + off + 8].copy_from_slice(&value.to_le_bytes());
        d[512 + 16..512 + 20].fill(0);
        let crc = gpt::crc32(&d[512..512 + 92]);
        d[512 + 16..512 + 20].copy_from_slice(&crc.to_le_bytes());
        d
    };
    assert!(read_disk(&b.primary, 6 * MIB).is_some());
    // A header that names another LBA as its own (a backup header copied
    // to LBA 1), though its CRC is right.
    assert!(read_disk(&with(24, 6 * MIB / 512 - 1), 6 * MIB).is_none());
    // An entry array that would run past the disk's end is never read.
    assert!(read_disk(&with(72, 6 * MIB / 512 - 8), 6 * MIB).is_none());
    assert!(read_disk(&with(72, u64::MAX / 256), 6 * MIB).is_none());
    // Or one on top of the header.
    assert!(read_disk(&with(72, 1), 6 * MIB).is_none());
    // A disk smaller than the table it holds.
    assert!(read_disk(&b.primary, 16 * 512).is_none());
}

#[test]
fn entries_outside_the_usable_sectors_are_refused() {
    let mut t = table();
    t.entries[2].last_lba = 6 * MIB / 512 - 2;
    assert!(gpt::build(&t, &spec()).is_err());
    let mut t = table();
    t.entries[0].first_lba = 100;
    assert!(gpt::build(&t, &spec()).is_err());
}

#[test]
fn vold_rule() {
    let t = table();
    gpt::check_vold(&t, "info").unwrap();
    let mut two = table();
    two.entries[1].type_guid = guid("0FC63DAF-8483-4772-8E79-3D69D8477DE4");
    assert!(gpt::check_vold(&two, "info").is_err());
    let mut unnamed = table();
    unnamed.entries[0].name.clear();
    assert!(gpt::check_vold(&unnamed, "info").is_err());
    // Info beyond entry 7.
    let mut far = table();
    let info = far.entries.pop().unwrap();
    for i in 0..5 {
        let mut e = far.entries[0].clone();
        e.name = format!("spare{i}");
        far.entries.push(e);
    }
    far.entries.push(info);
    assert_eq!(far.entries.len(), 8);
    let err = gpt::check_vold(&far, "info").unwrap_err();
    assert!(err.to_string().contains("entry 8"), "{err}");
}

#[test]
fn mbr_and_blank_disks() {
    let mut m = vec![0u8; 512];
    m[440..444].copy_from_slice(&0x1234_ABCDu32.to_le_bytes());
    m[446 + 4] = 0x0C;
    m[446 + 8..446 + 12].copy_from_slice(&8192u32.to_le_bytes());
    m[446 + 12..446 + 16].copy_from_slice(&1000u32.to_le_bytes());
    m[510] = 0x55;
    m[511] = 0xAA;
    let disk = {
        let mut d = m.clone();
        d.resize(4096, 0);
        d
    };
    let mut read = |o: u64, buf: &mut [u8]| -> anyhow::Result<()> {
        buf.copy_from_slice(&disk[o as usize..o as usize + buf.len()]);
        Ok(())
    };
    let s = gpt::summary(&mut read, 512, 4096).unwrap();
    assert_eq!(s.id, "mbr:1234abcd");
    assert_eq!(s.offsets, [8192 * 512]);
    let blank = vec![0u8; 4096];
    let mut read = |o: u64, buf: &mut [u8]| -> anyhow::Result<()> {
        buf.copy_from_slice(&blank[o as usize..o as usize + buf.len()]);
        Ok(())
    };
    assert_eq!(gpt::summary(&mut read, 512, 4096).unwrap(), gpt::Summary::default());
}

#[test]
fn a_volume_at_sector_0_is_no_table() {
    // A FAT32 card formatted without a partition table.
    let mut fat32 = vec![0u8; 4096];
    fat32[0..3].copy_from_slice(&[0xEB, 0x58, 0x90]);
    fat32[3..11].copy_from_slice(b"MSDOS5.0");
    fat32[11..13].copy_from_slice(&512u16.to_le_bytes());
    fat32[82..90].copy_from_slice(b"FAT32   ");
    // Boot code bytes where an MBR's records would be.
    fat32[446..510].fill(0x7A);
    fat32[510] = 0x55;
    fat32[511] = 0xAA;
    // FAT16, and exFAT.
    let mut fat16 = fat32.clone();
    fat16[82..90].fill(0);
    fat16[54..62].copy_from_slice(b"FAT16   ");
    let mut exfat = fat32.clone();
    exfat[0..3].copy_from_slice(&[0xEB, 0x76, 0x90]);
    exfat[3..11].copy_from_slice(b"EXFAT   ");
    exfat[11..13].fill(0);
    exfat[82..90].fill(0);
    for disk in [fat32, fat16, exfat] {
        assert!(gpt::volume_boot_sector(&disk[..512]));
        let mut read = |o: u64, buf: &mut [u8]| -> anyhow::Result<()> {
            buf.copy_from_slice(&disk[o as usize..o as usize + buf.len()]);
            Ok(())
        };
        assert_eq!(gpt::summary(&mut read, 512, 4096).unwrap(), gpt::Summary::default());
    }
    // An MBR's boot code starts otherwise.
    let mut mbr = vec![0u8; 512];
    mbr[0..2].copy_from_slice(&[0x33, 0xC0]);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;
    assert!(!gpt::volume_boot_sector(&mbr));
}

#[test]
fn usable_end_is_where_the_backup_gpt_starts() {
    // An entry may run up to it, and no further (a games drive "to the end
    // of the card", as sfdisk makes it).
    let end = gpt::usable_end(6 * MIB, 512);
    assert_eq!(end, 6 * MIB - 33 * 512);
    assert_eq!(gpt::usable_end(6 * MIB, 4096), 6 * MIB - 5 * 4096);
    assert_eq!(gpt::usable_end(512, 512), 0);
    let mut t = table();
    let last = t.entries.last().unwrap().last_lba;
    t.entries.push(Entry {
        name: "games".into(),
        type_guid: guid(gpt::BASIC_DATA),
        guid: Guid::random().unwrap(),
        first_lba: last + 1,
        last_lba: end / 512 - 1,
    });
    gpt::build(&t, &spec()).unwrap();
    t.entries.last_mut().unwrap().last_lba += 1;
    assert!(gpt::build(&t, &spec()).is_err());
    assert_eq!(guid(gpt::LINUX_RESERVED).to_string(), gpt::LINUX_RESERVED);
}
