//! Makes an exFAT volume by Microsoft's exFAT specification (revision 1.00):
//! the games drive the card writer makes before the device first starts
//! (OA-66 A65), so D60firstboot finds it ready.
//!
//! What is written, all of it fixed by the volume's size, where it starts on
//! the card, its label and its serial number:
//!
//! - the main and backup boot regions (sectors 0 to 11 and 12 to 23): the
//!   boot sector, eight extended boot sectors (`AA550000h` at their end), the
//!   OEM parameters sector and the reserved sector (zeros), and the checksum
//!   sector (the boot checksum of the first 11 sectors, skipping
//!   `VolumeFlags` and `PercentInUse`, repeated over the sector);
//! - one FAT, from the first 1 MiB boundary of the card after the boot
//!   regions; its length is 4 bytes for every cluster the volume could hold
//!   plus two, rounded up to a cluster, and the cluster heap starts at the
//!   next 1 MiB boundary of the card (mkfs.exfat's layout, so flash erase
//!   blocks line up);
//! - the allocation bitmap from cluster 2, the up-case table after it and
//!   the root directory after that (one cluster), each a FAT chain, their
//!   bits set in the bitmap and nothing else;
//! - the root directory: the volume label, the allocation bitmap's entry and
//!   the up-case table's entry with its checksum.
//!
//! The cluster size follows Microsoft's default for exFAT (the specification
//! itself recommends none): 4 KiB under 256 MiB, 32 KiB under 32 GiB,
//! 128 KiB from 32 GiB, which is also what mkfs.exfat picks, so the volume
//! is laid out as D60firstboot's `mkfs.exfat -L THIMSY` would lay it out. It
//! is doubled while the volume would have more clusters than the 2^24 - 2
//! the specification recommends (from 2 TiB).
//!
//! The up-case table is written compressed (identity runs as `FFFFh`,
//! count). The specification fixes its first 128 entries (only `a` to `z`
//! map, to `A` to `Z`); every other character of the Basic Multilingual Plane
//! maps to its upper case when that is one character there, from Rust's
//! Unicode tables, else to itself. Microsoft's recommended table (checksum
//! `E619D30Dh`) is not copied here; a volume carries its own table, and
//! readers use the one on the volume.
//!
//! The order of the writes ([`Format`]) keeps a volume that is cut off half
//! way from looking complete: the main boot region is written last.

use anyhow::{bail, Result};

/// Bytes per sector: cards are written with 512-byte sectors only.
pub const SECTOR: u64 = 512;
/// `BytesPerSectorShift` for [`SECTOR`].
const SECTOR_SHIFT: u8 = 9;
/// Sectors in each boot region.
pub const BOOT_REGION_SECTORS: u64 = 12;
/// The FAT and the cluster heap start on these boundaries of the card.
pub const ALIGN: u64 = 1 << 20;
/// The most clusters the specification recommends.
pub const RECOMMENDED_MAX_CLUSTERS: u64 = (1 << 24) - 2;
/// `ClusterCount`'s limit.
const MAX_CLUSTERS: u64 = (1 << 32) - 11;
/// The largest cluster the specification allows (32 MiB).
const MAX_CLUSTER_BYTES: u64 = 32 << 20;
/// The smallest volume the specification allows.
pub const MIN_VOLUME_BYTES: u64 = 1 << 20;
/// The longest volume label, in UTF-16 units.
pub const LABEL_UNITS: usize = 11;

/// Directory entry types.
pub const ENTRY_BITMAP: u8 = 0x81;
pub const ENTRY_UPCASE: u8 = 0x82;
pub const ENTRY_LABEL: u8 = 0x83;

/// FAT entries: the media mark (entry 0), entry 1, and the end of a chain.
const FAT_MEDIA: u32 = 0xFFFF_FFF8;
const FAT_END: u32 = 0xFFFF_FFFF;

/// `FileSystemRevision` 1.00.
const REVISION: u16 = 0x0100;
/// The jump instruction every exFAT boot sector starts with.
const JUMP: [u8; 3] = [0xEB, 0x76, 0x90];
/// `BootCode` when there is none: HLT.
const NO_BOOT_CODE: u8 = 0xF4;

/// The cluster size for a volume of `volume_bytes`: Microsoft's default,
/// doubled while there would be more than [`RECOMMENDED_MAX_CLUSTERS`].
pub fn cluster_bytes_for(volume_bytes: u64) -> u64 {
    let mut c: u64 = if volume_bytes < 256 << 20 {
        4 << 10
    } else if volume_bytes < 32 << 30 {
        32 << 10
    } else {
        128 << 10
    };
    while volume_bytes / c > RECOMMENDED_MAX_CLUSTERS && c < MAX_CLUSTER_BYTES {
        c *= 2;
    }
    c
}

/// Where everything of a volume is. Offsets and lengths in sectors from the
/// volume's start, as the boot sector holds them, unless they say bytes.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Geometry {
    /// `VolumeLength`.
    pub volume_sectors: u64,
    /// `PartitionOffset`: where the volume starts on the card.
    pub partition_offset: u64,
    pub fat_offset: u32,
    pub fat_length: u32,
    pub heap_offset: u32,
    pub cluster_count: u32,
    /// `SectorsPerClusterShift`.
    pub cluster_shift: u8,
    /// The allocation bitmap's length in bytes; it starts at cluster 2.
    pub bitmap_bytes: u64,
    pub upcase_cluster: u32,
    /// The up-case table's length in bytes.
    pub upcase_bytes: u64,
    pub root_cluster: u32,
}

impl Geometry {
    pub fn cluster_bytes(&self) -> u64 {
        SECTOR << self.cluster_shift
    }

    /// Where `cluster` starts, in bytes from the volume's start.
    pub fn cluster_offset(&self, cluster: u32) -> u64 {
        self.heap_offset as u64 * SECTOR + (cluster as u64 - 2) * self.cluster_bytes()
    }

    /// Clusters `bytes` take.
    fn clusters_for(&self, bytes: u64) -> u32 {
        bytes.div_ceil(self.cluster_bytes()) as u32
    }

    /// The clusters in use: the bitmap's, the up-case table's and the root
    /// directory's, which are clusters 2 to the root's.
    pub fn used_clusters(&self) -> u32 {
        self.root_cluster - 1
    }
}

/// The geometry of a volume of `volume_bytes` that starts `offset` bytes
/// into the card.
pub fn geometry(volume_bytes: u64, offset: u64) -> Result<Geometry> {
    layout(volume_bytes, offset, upcase_table().len() as u64)
}

fn layout(volume_bytes: u64, offset: u64, upcase_bytes: u64) -> Result<Geometry> {
    if volume_bytes % SECTOR != 0 || offset % SECTOR != 0 {
        bail!("an exFAT volume must be whole sectors and start on one");
    }
    if volume_bytes < MIN_VOLUME_BYTES {
        bail!("an exFAT volume of {volume_bytes} bytes is too small");
    }
    let too_large = || anyhow::anyhow!("an exFAT volume of {volume_bytes} bytes is too large");
    let round = |n: u64, to: u64| n.div_ceil(to) * to;
    let c = cluster_bytes_for(volume_bytes);
    let cluster_shift = (c / SECTOR).trailing_zeros() as u8;
    // The volume's end must be a byte offset of the card.
    offset.checked_add(volume_bytes).ok_or_else(too_large)?;
    let fat_off = round(offset + BOOT_REGION_SECTORS * 2 * SECTOR, ALIGN) - offset;
    let fat_len = round((volume_bytes.div_ceil(c) + 2) * 4, c);
    let heap_off = round(offset + fat_off + fat_len, ALIGN) - offset;
    if heap_off >= volume_bytes {
        bail!("an exFAT volume of {volume_bytes} bytes is too small");
    }
    let cluster_count = ((volume_bytes - heap_off) / c).min(MAX_CLUSTERS);
    let sectors = |bytes: u64| u32::try_from(bytes / SECTOR).map_err(|_| too_large());
    let mut g = Geometry {
        volume_sectors: volume_bytes / SECTOR,
        partition_offset: offset / SECTOR,
        fat_offset: sectors(fat_off)?,
        fat_length: sectors(fat_len)?,
        heap_offset: sectors(heap_off)?,
        cluster_count: cluster_count as u32,
        cluster_shift,
        bitmap_bytes: cluster_count.div_ceil(8),
        upcase_cluster: 0,
        upcase_bytes,
        root_cluster: 0,
    };
    let bitmap_clusters = g.clusters_for(g.bitmap_bytes) as u64;
    let upcase_clusters = g.clusters_for(upcase_bytes) as u64;
    if bitmap_clusters + upcase_clusters + 1 > cluster_count {
        bail!("an exFAT volume of {volume_bytes} bytes is too small");
    }
    g.upcase_cluster = (2 + bitmap_clusters) as u32;
    g.root_cluster = (2 + bitmap_clusters + upcase_clusters) as u32;
    Ok(g)
}

/// A volume's bytes, in the order they are written, offsets in bytes from
/// the volume's start: first `zeros` (offset, length), then `regions`
/// (offset, data; whole sectors), the main boot region last.
#[derive(Debug, Clone)]
pub struct Format {
    pub geometry: Geometry,
    pub zeros: Vec<(u64, u64)>,
    pub regions: Vec<(u64, Vec<u8>)>,
}

/// Checks a volume label: at most [`LABEL_UNITS`] UTF-16 units, none of
/// the characters a file name can't have.
pub fn check_label(label: &str) -> Result<Vec<u16>> {
    let units: Vec<u16> = label.encode_utf16().collect();
    if units.len() > LABEL_UNITS {
        bail!("the exFAT label {label:?} is longer than {LABEL_UNITS} characters");
    }
    let bad = |u: u16| u < 0x20 || "\"*/:<>?\\|".encode_utf16().any(|b| b == u);
    if units.iter().any(|&u| bad(u)) {
        bail!("the exFAT label {label:?} has a character a label can't have");
    }
    Ok(units)
}

/// Makes a volume of `volume_bytes` that starts `offset` bytes into the
/// card, labelled `label`, with `serial` as its serial number.
pub fn format(volume_bytes: u64, offset: u64, label: &str, serial: u32) -> Result<Format> {
    let units = check_label(label)?;
    let table = upcase_table();
    let g = layout(volume_bytes, offset, table.len() as u64)?;
    let cb = g.cluster_bytes();
    let pad = |mut v: Vec<u8>, to: u64| {
        let len = (v.len() as u64).div_ceil(to) * to;
        v.resize(len as usize, 0);
        v
    };
    let mut regions = Vec::new();
    let mut zeros = Vec::new();

    // The FAT: its entries up to the root directory's, the rest zero.
    let mut fat = vec![0u8; (g.root_cluster as usize + 1) * 4];
    let mut put = |cluster: u32, value: u32| {
        let at = cluster as usize * 4;
        fat[at..at + 4].copy_from_slice(&value.to_le_bytes());
    };
    put(0, FAT_MEDIA);
    put(1, FAT_END);
    let runs = [
        (2, g.upcase_cluster - 2),
        (g.upcase_cluster, g.root_cluster - g.upcase_cluster),
        (g.root_cluster, 1),
    ];
    for (first, count) in runs {
        for i in 0..count {
            let next = if i + 1 < count { first + i + 1 } else { FAT_END };
            put(first + i, next);
        }
    }
    let fat = pad(fat, SECTOR);
    let fat_at = g.fat_offset as u64 * SECTOR;
    let fat_bytes = g.fat_length as u64 * SECTOR;
    if (fat.len() as u64) < fat_bytes {
        zeros.push((fat_at + fat.len() as u64, fat_bytes - fat.len() as u64));
    }
    regions.push((fat_at, fat));

    // The allocation bitmap: the used clusters' bits.
    let mut bitmap = vec![0u8; g.bitmap_bytes as usize];
    for k in 0..g.used_clusters() as usize {
        bitmap[k / 8] |= 1 << (k % 8);
    }
    regions.push((g.cluster_offset(2), pad(bitmap, cb)));

    // The up-case table.
    let checksum = table_checksum(&table);
    regions.push((g.cluster_offset(g.upcase_cluster), pad(table, cb)));

    // The root directory: the label, the bitmap and the up-case table.
    let mut root = vec![0u8; cb as usize];
    root[0] = ENTRY_LABEL;
    root[1] = units.len() as u8;
    for (i, u) in units.iter().enumerate() {
        root[2 + 2 * i..4 + 2 * i].copy_from_slice(&u.to_le_bytes());
    }
    let e = &mut root[32..64];
    e[0] = ENTRY_BITMAP;
    e[20..24].copy_from_slice(&2u32.to_le_bytes());
    e[24..32].copy_from_slice(&g.bitmap_bytes.to_le_bytes());
    let e = &mut root[64..96];
    e[0] = ENTRY_UPCASE;
    e[4..8].copy_from_slice(&checksum.to_le_bytes());
    e[20..24].copy_from_slice(&g.upcase_cluster.to_le_bytes());
    e[24..32].copy_from_slice(&g.upcase_bytes.to_le_bytes());
    regions.push((g.cluster_offset(g.root_cluster), root));

    // The boot regions: the backup, then the main one last.
    let boot = boot_region(&g, serial);
    regions.push((BOOT_REGION_SECTORS * SECTOR, boot.clone()));
    regions.push((0, boot));
    Ok(Format {
        geometry: g,
        zeros,
        regions,
    })
}

/// One boot region: 12 sectors.
fn boot_region(g: &Geometry, serial: u32) -> Vec<u8> {
    let ss = SECTOR as usize;
    let mut r = vec![0u8; BOOT_REGION_SECTORS as usize * ss];
    let b = &mut r[..ss];
    b[0..3].copy_from_slice(&JUMP);
    b[3..11].copy_from_slice(b"EXFAT   ");
    // 11..64 must be zero.
    b[64..72].copy_from_slice(&g.partition_offset.to_le_bytes());
    b[72..80].copy_from_slice(&g.volume_sectors.to_le_bytes());
    b[80..84].copy_from_slice(&g.fat_offset.to_le_bytes());
    b[84..88].copy_from_slice(&g.fat_length.to_le_bytes());
    b[88..92].copy_from_slice(&g.heap_offset.to_le_bytes());
    b[92..96].copy_from_slice(&g.cluster_count.to_le_bytes());
    b[96..100].copy_from_slice(&g.root_cluster.to_le_bytes());
    b[100..104].copy_from_slice(&serial.to_le_bytes());
    b[104..106].copy_from_slice(&REVISION.to_le_bytes());
    // 106..108 VolumeFlags: none.
    b[108] = SECTOR_SHIFT;
    b[109] = g.cluster_shift;
    b[110] = 1; // NumberOfFats
    b[111] = 0x80; // DriveSelect
    b[112] = (g.used_clusters() as u64 * 100 / g.cluster_count as u64) as u8;
    b[120..510].fill(NO_BOOT_CODE);
    b[510] = 0x55;
    b[511] = 0xAA;
    // The extended boot sectors: their signature at the end.
    for s in 1..9 {
        let end = (s + 1) * ss;
        r[end - 4..end].copy_from_slice(&[0x00, 0x00, 0x55, 0xAA]);
    }
    // Sectors 9 (OEM parameters) and 10 (reserved) stay zero.
    let sum = boot_checksum(&r[..11 * ss]);
    for chunk in r[11 * ss..].chunks_exact_mut(4) {
        chunk.copy_from_slice(&sum.to_le_bytes());
    }
    r
}

/// The boot checksum of a boot region's first 11 sectors: every byte but
/// `VolumeFlags` (106, 107) and `PercentInUse` (112).
pub fn boot_checksum(sectors: &[u8]) -> u32 {
    let mut sum = 0u32;
    for (i, &b) in sectors.iter().enumerate() {
        if i == 106 || i == 107 || i == 112 {
            continue;
        }
        sum = sum.rotate_right(1).wrapping_add(b as u32);
    }
    sum
}

/// The up-case table's checksum, over all of its bytes.
pub fn table_checksum(data: &[u8]) -> u32 {
    data.iter()
        .fold(0u32, |sum, &b| sum.rotate_right(1).wrapping_add(b as u32))
}

/// The upper case of `c`, a character of the Basic Multilingual Plane, as
/// the up-case table maps it.
pub fn upper(c: u16) -> u16 {
    if c < 0x80 {
        return if (0x61..=0x7A).contains(&c) { c - 0x20 } else { c };
    }
    let Some(ch) = char::from_u32(c as u32) else {
        return c;
    };
    let mut up = ch.to_uppercase();
    match (up.next(), up.next()) {
        (Some(u), None) if (u as u32) < 0xFFFF => u as u32 as u16,
        _ => c,
    }
}

/// The up-case table, compressed: a mapped character as its upper case, a
/// run of three or more characters that map to themselves as `FFFFh` and
/// the run's length, a shorter run written out. A run that reaches `FFFFh`
/// is always written as a run, since `FFFFh` itself marks one.
pub fn upcase_table() -> Vec<u8> {
    let mut units: Vec<u16> = Vec::new();
    let mut c: u32 = 0;
    while c <= 0xFFFF {
        let u = upper(c as u16);
        if u != c as u16 {
            units.push(u);
            c += 1;
            continue;
        }
        let start = c;
        while c <= 0xFFFF && upper(c as u16) == c as u16 {
            c += 1;
        }
        let mut len = c - start;
        if len >= 3 || c > 0xFFFF {
            while len > 0 {
                let n = len.min(0xFFFF);
                units.push(0xFFFF);
                units.push(n as u16);
                len -= n;
            }
        } else {
            units.extend((start..c).map(|x| x as u16));
        }
    }
    units.iter().flat_map(|u| u.to_le_bytes()).collect()
}
