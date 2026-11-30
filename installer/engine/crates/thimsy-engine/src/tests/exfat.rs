//! The games drive's exFAT (Microsoft's exFAT specification): volumes from
//! 4 GB to 1 TB made by `exfat::format` and read back by a small reader of
//! the tests' own, which checks the boot regions and their checksum, the
//! FAT chains, the allocation bitmap, the up-case table and its checksum,
//! and the label, and by the card writer's own check (what D60firstboot
//! checks before it adopts a drive).

use crate::cardwrite::{self, Exfat};
use crate::drives::Target;
use crate::exfat::{self, Format};
use crate::gpt;
use crate::util::{u16_at, u32_at, u64_at};
use anyhow::Result;
use std::collections::BTreeMap;

const GB: u64 = 1_000_000_000;
const MIB: u64 = 1 << 20;
/// RK3566's games start.
const START: u64 = 2474 * MIB;

/// A disk that keeps only the sectors written with something in them;
/// every other sector reads zero.
struct Sparse {
    size: u64,
    sectors: BTreeMap<u64, Vec<u8>>,
}

impl Sparse {
    fn new(size: u64) -> Sparse {
        Sparse {
            size,
            sectors: BTreeMap::new(),
        }
    }

    fn put(&mut self, offset: u64, data: &[u8]) {
        assert_eq!(offset % 512, 0);
        assert_eq!(data.len() % 512, 0);
        assert!(offset + data.len() as u64 <= self.size, "a write past the end");
        for (i, chunk) in data.chunks(512).enumerate() {
            let k = offset / 512 + i as u64;
            if chunk.iter().all(|&b| b == 0) {
                self.sectors.remove(&k);
            } else {
                self.sectors.insert(k, chunk.to_vec());
            }
        }
    }

    fn zero(&mut self, offset: u64, len: u64) {
        assert_eq!(offset % 512, 0);
        assert_eq!(len % 512, 0);
        let range = offset / 512..(offset + len) / 512;
        let keys: Vec<u64> = self.sectors.range(range).map(|(k, _)| *k).collect();
        for k in keys {
            self.sectors.remove(&k);
        }
    }

    fn get(&self, offset: u64, len: usize) -> Vec<u8> {
        let mut out = vec![0u8; len];
        let end = offset + len as u64;
        for (&k, data) in self.sectors.range(offset / 512..end.div_ceil(512)) {
            let s = k * 512;
            let (a, b) = (s.max(offset), (s + 512).min(end));
            out[(a - offset) as usize..(b - offset) as usize]
                .copy_from_slice(&data[(a - s) as usize..(b - s) as usize]);
        }
        out
    }

    /// Writes a volume at `at` as the card writer does: the zeros, then
    /// the regions in order.
    fn apply(&mut self, at: u64, f: &Format) {
        for &(o, len) in &f.zeros {
            self.zero(at + o, len);
        }
        for (o, data) in &f.regions {
            self.put(at + o, data);
        }
    }
}

impl Target for Sparse {
    fn size(&self) -> u64 {
        self.size
    }
    fn sector_bytes(&self) -> u64 {
        512
    }
    fn read_only(&self) -> bool {
        false
    }
    fn write_at(&mut self, offset: u64, data: &[u8]) -> Result<()> {
        self.put(offset, data);
        Ok(())
    }
    fn read_at(&mut self, offset: u64, buf: &mut [u8]) -> Result<()> {
        buf.copy_from_slice(&self.get(offset, buf.len()));
        Ok(())
    }
    fn flush(&mut self) -> Result<()> {
        Ok(())
    }
    fn eject(&mut self) -> Result<()> {
        Ok(())
    }
}

/// The specification's checksum step, written out as it states it.
fn step(sum: u32, byte: u8) -> u32 {
    ((sum & 1) << 31)
        .wrapping_add(sum >> 1)
        .wrapping_add(byte as u32)
}

/// What the reader finds in a volume.
struct Found {
    volume_bytes: u64,
    cluster_bytes: u64,
    label: Option<String>,
    /// The up-case table, expanded: one entry per character, 65,536.
    upcase: Vec<u16>,
}

/// Reads the exFAT at `at` of `disk`, checking the specification's rules
/// as it goes.
fn read_exfat(disk: &Sparse, at: u64) -> Found {
    let boot = disk.get(at, 12 * 512);
    let b = &boot[..512];
    assert_eq!(&b[0..3], &[0xEB, 0x76, 0x90], "JumpBoot");
    assert_eq!(&b[3..11], b"EXFAT   ");
    assert!(b[11..64].iter().all(|&x| x == 0), "MustBeZero");
    assert_eq!(u64_at(b, 64), at / 512, "PartitionOffset");
    let volume = u64_at(b, 72);
    let fat_off = u32_at(b, 80) as u64;
    let fat_len = u32_at(b, 84) as u64;
    let heap = u32_at(b, 88) as u64;
    let count = u32_at(b, 92) as u64;
    let root = u32_at(b, 96);
    assert_eq!(u16_at(b, 104), 0x0100, "FileSystemRevision");
    assert_eq!(u16_at(b, 106), 0, "VolumeFlags");
    assert_eq!(b[108], 9, "BytesPerSectorShift");
    let shift = b[109];
    assert!(shift <= 25 - 9, "SectorsPerClusterShift");
    assert_eq!(b[110], 1, "NumberOfFats");
    assert!(b[120..510].iter().all(|&x| x == 0xF4), "BootCode");
    assert_eq!(&b[510..512], &[0x55, 0xAA], "BootSignature");
    let spc = 1u64 << shift;
    let cb = spc * 512;
    // The ranges the specification gives each field.
    assert!(volume * 512 >= MIB, "VolumeLength");
    assert!(fat_off >= 24, "FatOffset");
    assert!(fat_len >= ((count + 2) * 4).div_ceil(512), "FatLength");
    assert!(heap >= fat_off + fat_len, "ClusterHeapOffset");
    assert_eq!(count, ((volume - heap) / spc).min((1 << 32) - 11), "ClusterCount");
    assert!((2..=count + 1).contains(&(root as u64)), "FirstClusterOfRootDirectory");
    // The FAT and the heap on 1 MiB boundaries of the card.
    assert_eq!((at + fat_off * 512) % MIB, 0);
    assert_eq!((at + heap * 512) % MIB, 0);
    // The extended boot sectors, the checksum sector and the backup.
    for s in 1..9 {
        assert_eq!(&boot[s * 512 + 508..s * 512 + 512], &[0, 0, 0x55, 0xAA]);
    }
    let mut sum = 0u32;
    for (i, &x) in boot[..11 * 512].iter().enumerate() {
        if !matches!(i, 106 | 107 | 112) {
            sum = step(sum, x);
        }
    }
    for w in boot[11 * 512..].chunks_exact(4) {
        assert_eq!(u32_at(w, 0), sum, "the boot checksum");
    }
    assert_eq!(disk.get(at + 12 * 512, 12 * 512), boot, "the backup boot region");

    let fat_at = at + fat_off * 512;
    let fat = |c: u64| u32_at(&disk.get(fat_at + c * 4, 4), 0);
    assert_eq!(fat(0), 0xFFFF_FFF8);
    assert_eq!(fat(1), 0xFFFF_FFFF);
    let cluster_at = |c: u32| at + heap * 512 + (c as u64 - 2) * cb;
    // A chain's first `len` bytes and its clusters; each chain is one run.
    let chain = |first: u32, len: u64| -> (Vec<u8>, Vec<u32>) {
        let (mut data, mut clusters) = (Vec::new(), Vec::new());
        let mut c = first;
        loop {
            assert!((2..=count + 1).contains(&(c as u64)), "cluster {c}");
            clusters.push(c);
            data.extend(disk.get(cluster_at(c), cb as usize));
            let next = fat(c as u64);
            if next == 0xFFFF_FFFF {
                break;
            }
            assert_eq!(next, c + 1, "a chain in one run");
            c = next;
        }
        assert_eq!(clusters.len() as u64, len.div_ceil(cb).max(1));
        data.truncate(len as usize);
        (data, clusters)
    };

    // The root directory.
    let (dir, root_clusters) = chain(root, cb);
    let (mut label, mut bitmap, mut upcase) = (None, None, None);
    for e in dir.chunks_exact(32) {
        match e[0] {
            0x00 => break,
            0x83 => {
                let n = e[1] as usize;
                assert!(n <= 11, "CharacterCount");
                let units: Vec<u16> = (0..n).map(|i| u16_at(e, 2 + 2 * i)).collect();
                label = Some(String::from_utf16(&units).unwrap());
            }
            0x81 => {
                assert_eq!(e[1], 0, "the first bitmap");
                bitmap = Some((u32_at(e, 20), u64_at(e, 24)));
            }
            0x82 => upcase = Some((u32_at(e, 4), u32_at(e, 20), u64_at(e, 24))),
            t => panic!("an entry of type {t:#04x} in a new volume"),
        }
    }
    let (bitmap_first, bitmap_len) = bitmap.expect("the allocation bitmap's entry");
    assert_eq!(bitmap_len, count.div_ceil(8), "the bitmap's length");
    let (bits, bitmap_clusters) = chain(bitmap_first, bitmap_len);
    let (checksum, upcase_first, upcase_len) = upcase.expect("the up-case table's entry");
    let (table, upcase_clusters) = chain(upcase_first, upcase_len);
    assert_eq!(table.iter().fold(0, |s, &x| step(s, x)), checksum, "TableChecksum");

    // The up-case table, expanded.
    let units: Vec<u16> = table.chunks_exact(2).map(|w| u16_at(w, 0)).collect();
    let mut up: Vec<u16> = Vec::new();
    let mut i = 0;
    while i < units.len() {
        // At character FFFFh, FFFFh is its mapping, not a run.
        if units[i] == 0xFFFF && up.len() < 0xFFFF {
            for _ in 0..units[i + 1] {
                up.push(up.len() as u16);
            }
            i += 2;
        } else {
            up.push(units[i]);
            i += 1;
        }
    }
    assert_eq!(up.len(), 0x10000, "the up-case table covers every character");

    // Exactly the three chains' clusters are allocated.
    let mut used: Vec<u32> = bitmap_clusters
        .iter()
        .chain(&upcase_clusters)
        .chain(&root_clusters)
        .copied()
        .collect();
    used.sort();
    let allocated: Vec<u32> = (0..count)
        .filter(|&k| (bits[(k / 8) as usize] >> (k % 8)) & 1 == 1)
        .map(|k| k as u32 + 2)
        .collect();
    assert_eq!(allocated, used);
    for k in count..bitmap_len * 8 {
        assert_eq!((bits[(k / 8) as usize] >> (k % 8)) & 1, 0, "a bit past the clusters");
    }
    assert_eq!(b[112] as u64, used.len() as u64 * 100 / count, "PercentInUse");
    assert!(heap * 512 + count * cb <= volume * 512);
    Found {
        volume_bytes: volume * 512,
        cluster_bytes: cb,
        label,
        upcase: up,
    }
}

#[test]
fn volumes_from_4_gb_to_1_tb_read_back() {
    for (card_gb, cluster) in [
        (4, 32 << 10),
        (16, 32 << 10),
        (32, 32 << 10),
        (64, 128 << 10),
        (256, 128 << 10),
        (512, 128 << 10),
        (1000, 128 << 10),
    ] {
        let card = card_gb * GB;
        let bytes = gpt::usable_end(card, 512) - START;
        let f = exfat::format(bytes, START, "THIMSY", 0x1234_5678).unwrap();
        let mut disk = Sparse::new(card);
        disk.apply(START, &f);
        let found = read_exfat(&disk, START);
        assert_eq!(found.volume_bytes, bytes, "{card_gb} GB");
        assert_eq!(found.cluster_bytes, cluster, "{card_gb} GB");
        assert_eq!(found.label.as_deref(), Some("THIMSY"));
        assert_eq!(f.geometry.cluster_bytes(), cluster);
        // The card writer's check, as D60firstboot's.
        assert_eq!(
            cardwrite::exfat_volume(&mut disk, START).unwrap(),
            Some(Exfat {
                bytes,
                label: Some("THIMSY".into()),
            }),
            "{card_gb} GB"
        );
        // The specification's first 128 entries, and a few beyond.
        for c in 0u16..0x80 {
            let want = if (0x61..=0x7A).contains(&c) { c - 0x20 } else { c };
            assert_eq!(found.upcase[c as usize], want, "{c:#x}");
        }
        for (c, want) in [
            (0xE9, 0xC9),
            (0xFF, 0x178),
            (0x3B1, 0x391),
            (0x430, 0x410),
            (0xDF, 0xDF),
            (0xFFFF, 0xFFFF),
        ] {
            assert_eq!(found.upcase[c], want, "{c:#x}");
        }
    }
}

#[test]
fn the_cluster_size_follows_the_volume_size() {
    for (bytes, cluster) in [
        (100 * MIB, 4 << 10),
        (256 * MIB - 512, 4 << 10),
        (256 * MIB, 32 << 10),
        (4 * GB, 32 << 10),
        ((32 << 30) - 512, 32 << 10),
        (32 << 30, 128 << 10),
        (1000 * GB, 128 << 10),
        // Past 2^24 - 2 clusters of 128 KiB: doubled.
        (2 << 40, 256 << 10),
    ] {
        assert_eq!(exfat::cluster_bytes_for(bytes), cluster, "{bytes}");
    }
}

#[test]
fn the_up_case_table_is_the_specifications_recommended_one() {
    let table = exfat::upcase_table();
    assert_eq!(table.len(), 5836);
    assert_eq!(table.len(), exfat::RECOMMENDED_UPCASE.len() * 2);
    // Table 25's checksum, by the specification's own steps and by the
    // writer's.
    let sum = table.iter().fold(0, |s, &x| step(s, x));
    assert_eq!(sum, 0xE619_D30D);
    assert_eq!(exfat::table_checksum(&table), sum);
    assert_eq!(exfat::RECOMMENDED_UPCASE_CHECKSUM, sum);
    // The first 128 entries are written out, as the specification fixes
    // them: only a to z map, to A to Z.
    for c in 0u16..0x80 {
        let want = if (0x61..=0x7A).contains(&c) { c - 0x20 } else { c };
        assert_eq!(exfat::RECOMMENDED_UPCASE[c as usize], want, "{c:#x}");
    }
    // A volume's up-case table is this one.
    let f = exfat::format(4 * GB, START, "THIMSY", 0).unwrap();
    assert_eq!(f.geometry.upcase_bytes, 5836);
}

#[test]
fn the_main_boot_region_is_written_last() {
    let bytes = 8 * GB;
    let f = exfat::format(bytes, START, "THIMSY", 7).unwrap();
    let n = f.regions.len();
    assert_eq!(f.regions[n - 1].0, 0);
    assert_eq!(f.regions[n - 2].0, 12 * 512);
    // Cut off before its last write, the volume is no exFAT: the boot
    // sector is still the zeros the card writer's wipe left.
    let mut disk = Sparse::new(START + bytes);
    for &(o, len) in &f.zeros {
        disk.zero(START + o, len);
    }
    for (o, data) in &f.regions[..n - 1] {
        disk.put(START + o, data);
    }
    assert_eq!(cardwrite::exfat_volume(&mut disk, START).unwrap(), None);
    disk.put(START, &f.regions[n - 1].1);
    assert!(cardwrite::exfat_volume(&mut disk, START).unwrap().is_some());
}

#[test]
fn the_serial_number_is_the_callers_and_nothing_else_changes() {
    let one = exfat::format(4 * GB, START, "THIMSY", 1).unwrap();
    let two = exfat::format(4 * GB, START, "THIMSY", 2).unwrap();
    let boot = |f: &Format| f.regions.last().unwrap().1.clone();
    assert_eq!(u32_at(&boot(&one), 100), 1);
    assert_eq!(u32_at(&boot(&two), 100), 2);
    assert_eq!(one.regions.len(), two.regions.len());
    for (a, b) in one.regions.iter().zip(&two.regions).take(one.regions.len() - 2) {
        assert_eq!(a, b);
    }
}

#[test]
fn labels_and_sizes_are_checked() {
    assert!(exfat::check_label("THIMSY").is_ok());
    assert!(exfat::check_label("").is_ok());
    assert!(exfat::check_label("ELEVEN CHAR").is_ok());
    assert!(exfat::check_label("TWELVE CHARS").is_err());
    assert!(exfat::check_label("A/B").is_err());
    assert!(exfat::check_label("A\u{1}").is_err());
    // Under the specification's 1 MiB, not whole sectors, or too small to
    // hold its bitmap, up-case table and root past the 1 MiB alignment.
    assert!(exfat::format(MIB - 512, START, "THIMSY", 0).is_err());
    assert!(exfat::format(4 * GB + 1, START, "THIMSY", 0).is_err());
    assert!(exfat::format(4 * GB, START + 1, "THIMSY", 0).is_err());
    assert!(exfat::format(2 * MIB, START, "THIMSY", 0).is_err());
    assert!(exfat::format(4 * GB, START, "TWELVE CHARS", 0).is_err());
}
