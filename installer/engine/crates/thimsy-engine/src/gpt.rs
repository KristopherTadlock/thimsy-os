//! GPT for Thimsy Linux cards: the protective MBR, both headers and the entry
//! array built from a card layout, CRC32, GUIDs in GPT's mixed-endian byte
//! order, fresh random GUIDs for every card (OA-9), reading a table back, and
//! the one-volume rule Android's vold needs (exactly one entry of a type it
//! mounts, at entry 7 or lower; plan 8.2), and the types of the games drive
//! and of info once games is ready (OA-66 A65).
//!
//! The bytes follow genimage's `hdimage` (`image-hd.c`) so that a card made
//! with the release's pinned GUIDs equals genimage's image (D13): 128
//! entries of 128 bytes, the first usable LBA at the end of the last raw
//! region before the first entry, the last usable LBA 33 sectors before the
//! end, the backup entries and header in the last 33 sectors, and a
//! protective MBR with a zero disk signature.

use anyhow::{bail, Context, Result};

/// Entries in the table.
pub const ENTRIES: u64 = 128;
/// Bytes per entry.
pub const ENTRY_BYTES: u64 = 128;
/// GPT's signature.
pub const SIGNATURE: &[u8; 8] = b"EFI PART";
/// Header bytes.
const HEADER_BYTES: usize = 92;
/// GPT revision 1.0.
const REVISION: u32 = 0x0001_0000;

/// The type GUIDs Android's vold makes a public volume of (plan 8.2):
/// Microsoft basic data and Linux filesystem data.
pub const VOLD_TYPES: [&str; 2] = [
    "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7",
    "0FC63DAF-8483-4772-8E79-3D69D8477DE4",
];
/// The highest entry number vold mounts (8 minors per MMC disk).
pub const VOLD_MAX_ENTRY: usize = 7;
/// Microsoft basic data: the games drive's type, and info's in a written
/// image.
pub const BASIC_DATA: &str = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7";
/// Linux reserved: info's type once the games drive is ready
/// (D60firstboot's step 4), so games is the one entry vold mounts.
pub const LINUX_RESERVED: &str = "8DA63339-0007-60C0-C436-083AC8230908";
/// Longest entry name, in UTF-16 units.
pub const NAME_UNITS: usize = 36;

/// CRC32 (IEEE 802.3, reflected), as GPT uses.
pub fn crc32(data: &[u8]) -> u32 {
    const TABLE: [u32; 256] = {
        let mut t = [0u32; 256];
        let mut i = 0;
        while i < 256 {
            let mut c = i as u32;
            let mut k = 0;
            while k < 8 {
                c = if c & 1 != 0 {
                    0xEDB8_8320 ^ (c >> 1)
                } else {
                    c >> 1
                };
                k += 1;
            }
            t[i] = c;
            i += 1;
        }
        t
    };
    let mut c = 0xFFFF_FFFFu32;
    for &b in data {
        c = TABLE[((c ^ b as u32) & 0xFF) as usize] ^ (c >> 8);
    }
    c ^ 0xFFFF_FFFF
}

/// A GUID, held in its text order (`00112233-4455-6677-8899-AABBCCDDEEFF`
/// is bytes 00 11 .. FF).
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct Guid(pub [u8; 16]);

impl Guid {
    pub const NIL: Guid = Guid([0; 16]);

    /// Parses `8-4-4-4-12` hex digits, either case.
    pub fn parse(s: &str) -> Result<Guid> {
        let groups: Vec<&str> = s.split('-').collect();
        let lens: Vec<usize> = groups.iter().map(|g| g.len()).collect();
        let hex_only = groups
            .iter()
            .all(|g| g.bytes().all(|b| b.is_ascii_hexdigit()));
        if lens != [8, 4, 4, 4, 12] || !hex_only {
            bail!("{s:?} isn't a GUID");
        }
        let hex: String = groups.concat();
        let mut out = [0u8; 16];
        hex::decode_to_slice(&hex, &mut out).with_context(|| format!("{s:?} isn't a GUID"))?;
        Ok(Guid(out))
    }

    /// The bytes as a GPT stores them: the first three fields little-endian.
    pub fn to_disk(&self) -> [u8; 16] {
        let b = &self.0;
        let mut d = *b;
        d[0..4].copy_from_slice(&[b[3], b[2], b[1], b[0]]);
        d[4..6].copy_from_slice(&[b[5], b[4]]);
        d[6..8].copy_from_slice(&[b[7], b[6]]);
        d
    }

    /// A GUID from the bytes a GPT stores.
    pub fn from_disk(d: &[u8]) -> Guid {
        let mut b = [0u8; 16];
        b.copy_from_slice(&d[..16]);
        b[0..4].copy_from_slice(&[d[3], d[2], d[1], d[0]]);
        b[4..6].copy_from_slice(&[d[5], d[4]]);
        b[6..8].copy_from_slice(&[d[7], d[6]]);
        Guid(b)
    }

    /// A random version-4 GUID from the operating system's generator.
    pub fn random() -> Result<Guid> {
        let mut b = [0u8; 16];
        fill_random(&mut b)?;
        b[6] = (b[6] & 0x0F) | 0x40;
        b[8] = (b[8] & 0x3F) | 0x80;
        Ok(Guid(b))
    }

    /// The version nibble (4 for random GUIDs, 5 for the pinned ones).
    pub fn version(&self) -> u8 {
        self.0[6] >> 4
    }

    pub fn is_nil(&self) -> bool {
        self.0 == [0; 16]
    }
}

impl std::fmt::Display for Guid {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let h = hex::encode_upper(self.0);
        write!(
            f,
            "{}-{}-{}-{}-{}",
            &h[0..8],
            &h[8..12],
            &h[12..16],
            &h[16..20],
            &h[20..32]
        )
    }
}

/// Fills `buf` from the operating system's random generator.
pub fn fill_random(buf: &mut [u8]) -> Result<()> {
    getrandom::fill(buf)
        .map_err(|e| anyhow::anyhow!("the system's random generator failed: {e}"))
}

/// One entry of a table.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Entry {
    pub name: String,
    pub type_guid: Guid,
    pub guid: Guid,
    pub first_lba: u64,
    /// Inclusive.
    pub last_lba: u64,
}

/// A whole table: the disk GUID and the entries in table order (entry 1
/// first).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Table {
    pub disk_guid: Guid,
    pub entries: Vec<Entry>,
}

/// What a card's table needs from its layout, in bytes.
#[derive(Debug, Clone)]
pub struct Spec {
    /// The image's size: the backup GPT ends here.
    pub disk_bytes: u64,
    /// Sector size of the card (512, or 4096 on a 4Kn drive).
    pub sector: u64,
    /// The end of the last raw region (outside the table) before the first
    /// entry, or 0: the first usable LBA, as genimage sets it.
    pub raw_end: u64,
}

/// The table's bytes and where they go.
#[derive(Debug, Clone)]
pub struct Built {
    /// LBA 0 to the end of the primary entries: the protective MBR, the
    /// primary header and the entries. Written at offset 0.
    pub primary: Vec<u8>,
    /// The backup entries and the backup header: the disk's last sectors.
    pub backup: Vec<u8>,
    /// Where `backup` goes.
    pub backup_offset: u64,
}

/// Sectors the entry array takes.
pub fn entry_sectors(sector: u64) -> u64 {
    (ENTRIES * ENTRY_BYTES).div_ceil(sector)
}

/// The first byte after the primary entries: raw regions must start at or
/// after it.
pub fn primary_end(sector: u64) -> u64 {
    (2 + entry_sectors(sector)) * sector
}

/// The first byte after the last usable sector of a disk of `disk_bytes`:
/// the backup entries and header take the sectors from there to the end.
/// An entry that runs "to the end of the card" ends here, as sfdisk makes
/// it.
pub fn usable_end(disk_bytes: u64, sector: u64) -> u64 {
    (disk_bytes / sector).saturating_sub(1 + entry_sectors(sector)) * sector
}

/// Builds the table's bytes.
pub fn build(table: &Table, spec: &Spec) -> Result<Built> {
    let ss = spec.sector;
    if ss != 512 && ss != 4096 {
        bail!("{ss}-byte sectors aren't supported");
    }
    if spec.disk_bytes % ss != 0 {
        bail!("the image size isn't a whole number of sectors");
    }
    let sectors = spec.disk_bytes / ss;
    let es = entry_sectors(ss);
    if sectors < 2 * (2 + es) {
        bail!("the image is too small for a GPT");
    }
    if table.entries.len() as u64 > ENTRIES {
        bail!("more than {ENTRIES} entries");
    }
    let last = sectors - 1;
    let first_usable = spec.raw_end.max(primary_end(ss)).div_ceil(ss);
    let last_usable = last - es - 1;
    let mut array = vec![0u8; (es * ss) as usize];
    for (i, e) in table.entries.iter().enumerate() {
        if e.first_lba < first_usable || e.last_lba > last_usable || e.last_lba < e.first_lba {
            bail!("entry {} ({}) lies outside the usable sectors", i + 1, e.name);
        }
        let units: Vec<u16> = e.name.encode_utf16().collect();
        if units.len() > NAME_UNITS {
            bail!(
                "entry name {:?} is longer than {NAME_UNITS} characters",
                e.name
            );
        }
        let at = i * ENTRY_BYTES as usize;
        let r = &mut array[at..at + ENTRY_BYTES as usize];
        r[0..16].copy_from_slice(&e.type_guid.to_disk());
        r[16..32].copy_from_slice(&e.guid.to_disk());
        r[32..40].copy_from_slice(&e.first_lba.to_le_bytes());
        r[40..48].copy_from_slice(&e.last_lba.to_le_bytes());
        // Attributes (48..56) stay zero, as sfdisk leaves D60firstboot's
        // games entry.
        for (j, u) in units.iter().enumerate() {
            r[56 + 2 * j..58 + 2 * j].copy_from_slice(&u.to_le_bytes());
        }
    }
    let entries_crc = crc32(&array[..(ENTRIES * ENTRY_BYTES) as usize]);
    let header = |my: u64, alt: u64, entries_lba: u64| -> Vec<u8> {
        let mut h = vec![0u8; ss as usize];
        h[0..8].copy_from_slice(SIGNATURE);
        h[8..12].copy_from_slice(&REVISION.to_le_bytes());
        h[12..16].copy_from_slice(&(HEADER_BYTES as u32).to_le_bytes());
        // 16..20 header CRC, 20..24 reserved
        h[24..32].copy_from_slice(&my.to_le_bytes());
        h[32..40].copy_from_slice(&alt.to_le_bytes());
        h[40..48].copy_from_slice(&first_usable.to_le_bytes());
        h[48..56].copy_from_slice(&last_usable.to_le_bytes());
        h[56..72].copy_from_slice(&table.disk_guid.to_disk());
        h[72..80].copy_from_slice(&entries_lba.to_le_bytes());
        h[80..84].copy_from_slice(&(ENTRIES as u32).to_le_bytes());
        h[84..88].copy_from_slice(&(ENTRY_BYTES as u32).to_le_bytes());
        h[88..92].copy_from_slice(&entries_crc.to_le_bytes());
        let crc = crc32(&h[..HEADER_BYTES]);
        h[16..20].copy_from_slice(&crc.to_le_bytes());
        h
    };
    let mut primary = protective_mbr(spec.disk_bytes, ss);
    primary.extend_from_slice(&header(1, last, 2));
    primary.extend_from_slice(&array);
    let mut backup = array.clone();
    backup.extend_from_slice(&header(last, 1, last - es));
    Ok(Built {
        primary,
        backup,
        backup_offset: (last - es) * ss,
    })
}

/// genimage's CHS for an LBA (255 heads, 63 sectors a track).
fn chs(lba: u64) -> [u8; 3] {
    let lba = lba.min(u32::MAX as u64) as u32;
    let (hpc, spt) = (255u32, 63u32);
    let head = (lba / spt) % hpc;
    let c = lba / (spt * hpc);
    let s = if lba > 0 { lba % spt + 1 } else { 0 };
    [
        head as u8,
        (((c & 0x300) >> 2) | (s & 0xFF)) as u8,
        (c & 0xFF) as u8,
    ]
}

/// LBA 0: one partition record of type 0xEE from LBA 1 over the rest of the
/// image, a zero disk signature, and the boot signature.
fn protective_mbr(disk_bytes: u64, ss: u64) -> Vec<u8> {
    let mut m = vec![0u8; ss as usize];
    let rel = 1u64;
    let total = ((disk_bytes - ss) / ss).min(u32::MAX as u64);
    let r = &mut m[446..462];
    r[0] = 0x00;
    r[1..4].copy_from_slice(&chs(rel));
    r[4] = 0xEE;
    r[5..8].copy_from_slice(&chs(rel + total - 1));
    r[8..12].copy_from_slice(&(rel as u32).to_le_bytes());
    r[12..16].copy_from_slice(&(total as u32).to_le_bytes());
    m[510] = 0x55;
    m[511] = 0xAA;
    m
}

/// A primary GPT as read from a card, with where its backup lies.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Found {
    pub table: Table,
    /// The backup header's LBA, as the primary header names it.
    pub alternate_lba: u64,
    /// Sectors of the entry array.
    pub entry_sectors: u64,
    /// The last usable LBA, as the primary header names it.
    pub last_usable: u64,
}

impl Found {
    /// The byte range of the backup GPT (its entries and header), when it
    /// lies inside a disk of `disk_bytes`.
    pub fn backup_range(&self, sector: u64, disk_bytes: u64) -> Option<(u64, u64)> {
        let start = self
            .alternate_lba
            .checked_sub(self.entry_sectors)?
            .checked_mul(sector)?;
        let end = self.alternate_lba.checked_add(1)?.checked_mul(sector)?;
        (start > 0 && end <= disk_bytes).then_some((start, end))
    }
}

/// Reads the primary GPT of a disk of `disk_bytes` through `read_at`
/// (offset, buffer). None when the disk has no valid primary GPT: no
/// signature, a bad CRC, a header that doesn't name LBA 1 as its own, an
/// entry array that doesn't lie inside the disk, or entries that don't
/// check out.
pub fn read(
    read_at: &mut dyn FnMut(u64, &mut [u8]) -> Result<()>,
    sector: u64,
    disk_bytes: u64,
) -> Result<Option<Found>> {
    if disk_bytes < 2 * sector {
        return Ok(None);
    }
    let mut h = vec![0u8; sector as usize];
    read_at(sector, &mut h)?;
    if &h[0..8] != SIGNATURE {
        return Ok(None);
    }
    let size = crate::util::u32_at(&h, 12) as usize;
    if !(HEADER_BYTES..=sector as usize).contains(&size) {
        return Ok(None);
    }
    let stored = crate::util::u32_at(&h, 16);
    let mut copy = h[..size].to_vec();
    copy[16..20].fill(0);
    if crc32(&copy) != stored {
        return Ok(None);
    }
    // The primary header lives at LBA 1 and says so.
    if crate::util::u64_at(&h, 24) != 1 {
        return Ok(None);
    }
    let entries_lba = crate::util::u64_at(&h, 72);
    let count = crate::util::u32_at(&h, 80) as u64;
    let esize = crate::util::u32_at(&h, 84) as u64;
    if count == 0 || count > 1024 || !(128..=1024).contains(&esize) || esize % 8 != 0 {
        return Ok(None);
    }
    let bytes = count * esize;
    let array_bytes = bytes.div_ceil(sector) * sector;
    // The entry array after the header, and inside the disk.
    let inside = entries_lba
        .checked_mul(sector)
        .and_then(|at| at.checked_add(array_bytes).map(|end| (at, end)));
    let Some((at, _)) = inside.filter(|&(_, end)| entries_lba >= 2 && end <= disk_bytes) else {
        return Ok(None);
    };
    let mut array = vec![0u8; array_bytes as usize];
    read_at(at, &mut array)?;
    if crc32(&array[..bytes as usize]) != crate::util::u32_at(&h, 88) {
        return Ok(None);
    }
    let mut entries = Vec::new();
    for i in 0..count as usize {
        let r = &array[i * esize as usize..(i + 1) * esize as usize];
        let type_guid = Guid::from_disk(&r[0..16]);
        if type_guid.is_nil() {
            // Unused; a GPT may leave gaps, kept as nil entries so indexes
            // stay entry numbers.
            entries.push(Entry {
                name: String::new(),
                type_guid,
                guid: Guid::NIL,
                first_lba: 0,
                last_lba: 0,
            });
            continue;
        }
        entries.push(Entry {
            name: crate::util::utf16_field(&r[56..128]),
            type_guid,
            guid: Guid::from_disk(&r[16..32]),
            first_lba: crate::util::u64_at(r, 32),
            last_lba: crate::util::u64_at(r, 40),
        });
    }
    // Trailing unused entries don't count.
    while entries.last().is_some_and(|e| e.type_guid.is_nil()) {
        entries.pop();
    }
    Ok(Some(Found {
        table: Table {
            disk_guid: Guid::from_disk(&h[56..72]),
            entries,
        },
        alternate_lba: crate::util::u64_at(&h, 32),
        entry_sectors: bytes.div_ceil(sector),
        last_usable: crate::util::u64_at(&h, 48),
    }))
}

/// Checks the one-volume rule: exactly one entry with a type vold mounts,
/// at entry [`VOLD_MAX_ENTRY`] or lower, and it is `public` (the info
/// entry, or the games entry once the card has one). Every entry needs a
/// name.
pub fn check_vold(table: &Table, public: &str) -> Result<()> {
    let vold: Vec<Guid> = VOLD_TYPES
        .iter()
        .map(|t| Guid::parse(t).expect("valid"))
        .collect();
    let mut mounted = Vec::new();
    for (i, e) in table.entries.iter().enumerate() {
        if e.type_guid.is_nil() {
            continue;
        }
        if e.name.is_empty() {
            bail!("entry {} has no name", i + 1);
        }
        if vold.contains(&e.type_guid) {
            mounted.push((i + 1, e.name.as_str()));
        }
    }
    match mounted.as_slice() {
        [(n, name)] if *name == public && *n <= VOLD_MAX_ENTRY => Ok(()),
        [(n, name)] if *name == public => {
            bail!("{public} is entry {n}; Android mounts entries up to {VOLD_MAX_ENTRY} only")
        }
        [(_, name)] => bail!("{name} is the entry Android mounts; it must be {public}"),
        [] => bail!("no entry is of a type Android mounts; {public} must be"),
        more => bail!(
            "{} entries are of types Android mounts; only {public} may be",
            more.len()
        ),
    }
}

/// Fresh random GUIDs for a disk and its `n` entries: version 4, distinct
/// from each other and from every GUID in `avoid` (the release's pinned
/// ones, OA-9).
pub fn random_guids(n: usize, avoid: &[Guid]) -> Result<(Guid, Vec<Guid>)> {
    let mut seen: std::collections::BTreeSet<Guid> = avoid.iter().copied().collect();
    let mut next = || -> Result<Guid> {
        loop {
            let g = Guid::random()?;
            if seen.insert(g) {
                return Ok(g);
            }
        }
    };
    let disk = next()?;
    let mut parts = Vec::with_capacity(n);
    for _ in 0..n {
        parts.push(next()?);
    }
    Ok((disk, parts))
}

/// What identifies a disk's partition table for the drive fingerprint: the
/// table's id and the partitions' start offsets in bytes, in table order.
/// The rules, which every host's drive layer must follow for the
/// `table_id` and partition offsets it reports (best by running
/// [`summary`] over a raw read of the disk's first sectors):
///
/// - a valid primary GPT (signature, header CRC, the header naming LBA 1 as
///   its own, the entry array inside the disk, and the entries' CRC): `gpt:`
///   and the disk GUID in upper case
///   (`gpt:7B0D2F6C-1A3E-5C4B-9D8E-0F1A2B3C4D5E`), and every used entry's
///   start, in entry order;
/// - else an MBR (0x55AA at 510) that isn't a FAT or exFAT boot sector, with
///   at least one used primary record: `mbr:` and the disk signature as
///   eight lower-case hex digits (`mbr:1234abcd`), and the used primary
///   records' starts in record order (logical partitions are not read);
/// - else none: an empty id and no offsets. A card formatted without a
///   partition table (a FAT or exFAT volume at sector 0, a "superfloppy")
///   counts as none.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Summary {
    pub id: String,
    pub offsets: Vec<u64>,
}

impl Summary {
    /// The summary of a GPT disk holding `table` with `sector`-byte sectors.
    pub fn of(table: &Table, sector: u64) -> Summary {
        Summary {
            id: format!("gpt:{}", table.disk_guid),
            offsets: table
                .entries
                .iter()
                .filter(|e| !e.type_guid.is_nil())
                .map(|e| e.first_lba * sector)
                .collect(),
        }
    }
}

/// Whether `s`, a disk's first sector (at least 512 bytes), is a FAT or
/// exFAT boot sector rather than an MBR: a jump instruction, then exFAT's
/// name, or a FAT boot sector's sector size and file system name.
pub fn volume_boot_sector(s: &[u8]) -> bool {
    if s.len() < 512 || !((s[0] == 0xEB && s[2] == 0x90) || s[0] == 0xE9) {
        return false;
    }
    if &s[3..11] == b"EXFAT   " {
        return true;
    }
    let bps = crate::util::u16_at(s, 11);
    let fat_name = &s[54..57] == b"FAT" || &s[82..87] == b"FAT32";
    matches!(bps, 512 | 1024 | 2048 | 4096) && fat_name
}

/// Reads the [`Summary`] of a disk of `disk_bytes` through `read_at`.
pub fn summary(
    read_at: &mut dyn FnMut(u64, &mut [u8]) -> Result<()>,
    sector: u64,
    disk_bytes: u64,
) -> Result<Summary> {
    if let Some(f) = read(read_at, sector, disk_bytes)? {
        return Ok(Summary::of(&f.table, sector));
    }
    let mut m = vec![0u8; sector as usize];
    read_at(0, &mut m)?;
    if m[510] != 0x55 || m[511] != 0xAA || volume_boot_sector(&m) {
        return Ok(Summary::default());
    }
    let mut offsets = Vec::new();
    for i in 0..4 {
        let r = &m[446 + 16 * i..462 + 16 * i];
        if r[4] != 0 && crate::util::u32_at(r, 12) != 0 {
            offsets.push(crate::util::u32_at(r, 8) as u64 * sector);
        }
    }
    if offsets.is_empty() {
        return Ok(Summary::default());
    }
    Ok(Summary {
        id: format!("mbr:{:08x}", crate::util::u32_at(&m, 440)),
        offsets,
    })
}
