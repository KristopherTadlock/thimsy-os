//! Writing a Thimsy Linux boot card (universal_installer.md 4.2 `sdcard:`,
//! linux_handheld_plan.md 8.5): stream the disk image onto the card, then
//! finish the GPT the image could not finish for itself -- the backup GPT
//! moves to the card's end and entry 6, the games drive, is created at full
//! card size, typed Linux reserved and named `games`, exactly the state
//! `D60firstboot` expects to format on first boot (A65: as much as possible
//! happens in the installer; the exFAT format and pack-in copy stay with
//! D60firstboot until the engine writes exFAT itself).
//!
//! The image is untrusted input and the target is a disk the user could
//! lose: every offset is checked, the GPT's CRCs must verify before a byte
//! is written, and the target must pass [`check_target`] (never a system
//! disk, never a partition, size confirmed by the caller).

use crate::awake::Awake;
use crate::error::EngineError;
use crate::{Code, Reporter};
use anyhow::{bail, Context, Result};
use sha2::{Digest, Sha256};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::Path;

pub const SECTOR: u64 = 512;
const MIB: u64 = 1 << 20;
/// Smallest games drive D60firstboot will make (its 64 MiB floor).
pub const MIN_GAMES_BYTES: u64 = 64 * MIB;
/// What an image whose programs are files on the games drive has there, in
/// the first 64 KiB of the place (linux/docs/programs.md 2): a sector of
/// text that says where the programs lie behind the partitions, and this
/// line over and over.
const GUARD_BYTES: u64 = 64 << 10;
const GUARD_MAGIC: &[u8] = b"THIMSYCARD1\n";
const GUARD_LINE: &[u8] = b"THIMSY NEW CARD\n";
/// GPT partition type: Linux reserved (what D60firstboot formats):
/// 8da63339-0007-60c0-c436-083ac8230908, D60firstboot's RESERVED. Not
/// 0fc63daf-8483-4772-8e79-3d69d8477de4 ("Linux filesystem data"): a
/// games entry typed that way is the user's as far as D60firstboot is
/// concerned, and it would never be formatted.
const TYPE_LINUX_RESERVED: [u8; 16] = guid(
    0x8da63339,
    0x0007,
    0x60c0,
    [0xc4, 0x36, 0x08, 0x3a, 0xc8, 0x23, 0x09, 0x08],
);
/// GPT partition type: Microsoft basic data (a finished games drive).
pub const TYPE_BASIC_DATA: [u8; 16] = guid(
    0xebd0a0a2,
    0xb9e5,
    0x4433,
    [0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7],
);

const fn guid(a: u32, b: u16, c: u16, d: [u8; 8]) -> [u8; 16] {
    let a = a.to_le_bytes();
    let b = b.to_le_bytes();
    let c = c.to_le_bytes();
    [
        a[0], a[1], a[2], a[3], b[0], b[1], c[0], c[1], d[0], d[1], d[2], d[3], d[4], d[5], d[6],
        d[7],
    ]
}

/// CRC-32 (IEEE), as GPT headers and entries use.
pub(crate) fn crc32(data: &[u8]) -> u32 {
    let mut crc = 0xffff_ffffu32;
    for &b in data {
        crc ^= b as u32;
        for _ in 0..8 {
            crc = (crc >> 1) ^ (0xedb8_8320 & (0u32).wrapping_sub(crc & 1));
        }
    }
    !crc
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GptEntry {
    pub type_guid: [u8; 16],
    pub unique_guid: [u8; 16],
    pub first_lba: u64,
    pub last_lba: u64,
    pub attrs: u64,
    pub name: String,
}

impl GptEntry {
    pub fn is_empty(&self) -> bool {
        self.type_guid == [0; 16]
    }
}

/// A parsed, CRC-verified GPT (primary header + entries).
#[derive(Debug, Clone)]
pub struct Gpt {
    pub disk_guid: [u8; 16],
    pub first_usable: u64,
    pub last_usable: u64,
    pub entry_size: u32,
    pub entries: Vec<GptEntry>,
}

fn u32le(b: &[u8], at: usize) -> Result<u32> {
    Ok(u32::from_le_bytes(
        b.get(at..at + 4)
            .context("GPT truncated")?
            .try_into()
            .unwrap(),
    ))
}
fn u64le(b: &[u8], at: usize) -> Result<u64> {
    Ok(u64::from_le_bytes(
        b.get(at..at + 8)
            .context("GPT truncated")?
            .try_into()
            .unwrap(),
    ))
}

/// Parses the GPT at the start of `disk` (512-byte sectors). Both CRCs must
/// verify; a table that doesn't is refused, never repaired.
pub fn read_gpt(disk: &mut (impl Read + Seek)) -> Result<Gpt> {
    let mut mbr = [0u8; 512];
    disk.seek(SeekFrom::Start(0))?;
    disk.read_exact(&mut mbr)
        .context("reading the protective MBR")?;
    if mbr[510] != 0x55 || mbr[511] != 0xaa || mbr[446 + 4] != 0xee {
        bail!("not a GPT disk image (no protective MBR)");
    }
    let mut hdr = [0u8; 512];
    disk.read_exact(&mut hdr)
        .context("reading the GPT header")?;
    parse_gpt(&hdr, disk, true)
}

/// `e` under `code`, unless something in its chain already carries a
/// code: a coded refusal keeps its own.
fn or_code(e: anyhow::Error, code: Code) -> anyhow::Error {
    if e.chain().any(|c| c.downcast_ref::<EngineError>().is_some()) {
        return e;
    }
    EngineError::new(code, format!("{e:#}")).into()
}

/// [`read_gpt`] for the image the user chose: a file that is not a GPT
/// disk image is the wrong file (`bad_package`), not an engine failure.
pub fn read_image_gpt(image: &mut (impl Read + Seek)) -> Result<Gpt> {
    read_gpt(image).map_err(|e| or_code(e, Code::BadPackage))
}

fn parse_gpt(hdr: &[u8; 512], disk: &mut (impl Read + Seek), primary: bool) -> Result<Gpt> {
    if &hdr[0..8] != b"EFI PART" {
        bail!("not a GPT disk image (bad header signature)");
    }
    let header_size = u32le(hdr, 12)? as usize;
    if !(92..=512).contains(&header_size) {
        bail!("GPT header size {header_size} is out of range");
    }
    let stored = u32le(hdr, 16)?;
    let mut check = hdr[..header_size].to_vec();
    check[16..20].copy_from_slice(&[0; 4]);
    if crc32(&check) != stored {
        bail!("GPT header CRC does not verify");
    }
    let first_usable = u64le(hdr, 40)?;
    let last_usable = u64le(hdr, 48)?;
    let disk_guid: [u8; 16] = hdr[56..72].try_into().unwrap();
    let entries_lba = u64le(hdr, 72)?;
    let count = u32le(hdr, 80)? as usize;
    let entry_size = u32le(hdr, 84)?;
    let entries_crc = u32le(hdr, 88)?;
    if count == 0 || count > 1024 || entry_size < 128 || entry_size % 8 != 0 {
        bail!("GPT entry table shape ({count} x {entry_size}) is out of range");
    }
    let bytes = count
        .checked_mul(entry_size as usize)
        .context("GPT entry table overflows")?;
    // The finished card's layout (write_gpt, D60firstboot, sfdisk's
    // gpt-bak-std) reserves 32 sectors for the entry table at each end.
    // A table that does not fit would have the backup entries written
    // over the games drive and the primary over entry 1.
    if bytes > 32 * SECTOR as usize {
        bail!("GPT entry table ({bytes} bytes) does not fit the 32 sectors reserved for it");
    }
    if primary && entries_lba != 2 {
        bail!("GPT entries start at LBA {entries_lba}, not 2");
    }
    if !primary && entries_lba <= last_usable {
        bail!("backup GPT entries at LBA {entries_lba} overlap the usable range");
    }
    let entry_sectors = (bytes as u64).div_ceil(SECTOR);
    if first_usable < 2 + entry_sectors || last_usable < first_usable {
        bail!("GPT usable range {first_usable}..={last_usable} overlaps the entry table");
    }
    let mut raw = vec![0u8; bytes];
    disk.seek(SeekFrom::Start(
        entries_lba
            .checked_mul(SECTOR)
            .context("entries LBA overflows")?,
    ))?;
    disk.read_exact(&mut raw)
        .context("reading the GPT entries")?;
    if crc32(&raw) != entries_crc {
        bail!("GPT entries CRC does not verify");
    }
    let mut entries = Vec::with_capacity(count);
    for i in 0..count {
        let e = &raw[i * entry_size as usize..(i + 1) * entry_size as usize];
        let name_units: Vec<u16> = e[56..128]
            .as_chunks::<2>()
            .0
            .iter()
            .map(|c| u16::from_le_bytes(*c))
            .take_while(|&u| u != 0)
            .collect();
        entries.push(GptEntry {
            type_guid: e[0..16].try_into().unwrap(),
            unique_guid: e[16..32].try_into().unwrap(),
            first_lba: u64le(e, 32)?,
            last_lba: u64le(e, 40)?,
            attrs: u64le(e, 48)?,
            name: String::from_utf16_lossy(&name_units),
        });
    }
    Ok(Gpt {
        disk_guid,
        first_usable,
        last_usable,
        entry_size,
        entries,
    })
}

/// The Linux boot image's entries 1-5, in order (linux/docs/init.md),
/// with the type GUIDs genimage writes and gpt_check.py holds: exactly
/// one vold-public entry (info, basic data) until games takes over.
pub const IMAGE_ENTRIES: [&str; 5] = ["uboot", "boot", "root", "data", "info"];
const IMAGE_TYPES: [[u8; 16]; 5] = [
    TYPE_LINUX_RESERVED,
    TYPE_LINUX_RESERVED,
    // B921B045-1DF0-41C3-AF44-4C6F280D3FAE, root ARM64.
    guid(
        0xb921b045,
        0x1df0,
        0x41c3,
        [0xaf, 0x44, 0x4c, 0x6f, 0x28, 0x0d, 0x3f, 0xae],
    ),
    // 933AC7E1-2EB4-4F13-B844-0E14E2AEF915, Linux home.
    guid(
        0x933ac7e1,
        0x2eb4,
        0x4f13,
        [0xb8, 0x44, 0x0e, 0x14, 0xe2, 0xae, 0xf9, 0x15],
    ),
    TYPE_BASIC_DATA,
];

/// Where entry 6 (games) goes on a card of `card_bytes`, given the image's
/// GPT: 2 MiB after the first 1 MiB boundary past the last image entry
/// (D60firstboot's rule), to the last usable sector. Refuses a card too
/// small for a 64 MiB games drive.
pub fn games_span(gpt: &Gpt, card_bytes: u64) -> Result<(u64, u64)> {
    let total_sectors = card_bytes / SECTOR;
    if total_sectors < 34 + 34 {
        return Err(EngineError::new(
            Code::DriveTooSmall,
            "the card is too small for a Thimsy Linux image",
        )
        .into());
    }
    let last_usable = total_sectors - 34;
    let first = games_start(gpt)?;
    if first > last_usable
        || (last_usable - first + 1)
            .checked_mul(SECTOR)
            .is_none_or(|b| b < MIN_GAMES_BYTES)
    {
        return Err(EngineError::new(
            Code::DriveTooSmall,
            format!(
                "the card leaves less than {} MiB for the games drive",
                MIN_GAMES_BYTES / MIB
            ),
        )
        .into());
    }
    Ok((first, last_usable))
}

/// The first sector of entry 6 (games), whatever the card.
fn games_start(gpt: &Gpt) -> Result<u64> {
    // Entries 1-5 only: an image that already carries a reserved games
    // entry (a card this installer finished, re-imaged) must not push
    // the new games drive past the old one's end.
    let image_end = gpt.entries[..5.min(gpt.entries.len())]
        .iter()
        .filter(|e| !e.is_empty())
        .map(|e| e.last_lba)
        .max()
        .context("the image's GPT has no entries")?;
    // First 1 MiB boundary after the image, plus D60firstboot's 2 MiB gap.
    let mib_sectors = MIB / SECTOR;
    let boundary = image_end
        .checked_add(1)
        .and_then(|e| e.div_ceil(mib_sectors).checked_mul(mib_sectors))
        .context("the image's entries run past any card")?;
    boundary
        .checked_add(2 * mib_sectors)
        .context("the image's entries run past any card")
}

/// Whether the image brings its programs behind its partitions: the guard
/// is whole at the place where the games drive goes.
pub fn has_guard(image: &mut (impl Read + Seek), gpt: &Gpt) -> Result<bool> {
    let Some(at) = games_start(gpt).ok().and_then(|s| s.checked_mul(SECTOR)) else {
        return Ok(false); // preflight says what is wrong with it
    };
    let read = |e: std::io::Error| {
        EngineError::new(Code::BadInput, format!("reading the Linux image: {e}"))
    };
    if at.saturating_add(GUARD_BYTES) > image.seek(SeekFrom::End(0)).map_err(read)? {
        return Ok(false);
    }
    let mut guard = vec![0u8; GUARD_BYTES as usize];
    image.seek(SeekFrom::Start(at)).map_err(read)?;
    image.read_exact(&mut guard).map_err(read)?;
    let (text, lines) = guard.split_at(SECTOR as usize);
    let filled = lines.chunks(GUARD_LINE.len()).all(|l| l == GUARD_LINE);
    Ok(filled && text.starts_with(GUARD_MAGIC))
}

/// Checks the image is a Thimsy Linux boot image: entries 1-5 as named, no
/// finished games drive already (entry 6 absent or Linux-reserved `games`).
pub fn check_linux_image(gpt: &Gpt) -> Result<()> {
    if gpt.entries.len() < 6 {
        bail!("not a Thimsy Linux image: the GPT has no room for the games entry");
    }
    for (i, want) in IMAGE_ENTRIES.iter().enumerate() {
        let e = gpt.entries.get(i).context("the image's GPT is too short")?;
        if e.is_empty()
            || e.name != *want
            || e.first_lba > e.last_lba
            || e.first_lba < gpt.first_usable
            || e.unique_guid == [0; 16]
            || e.type_guid != IMAGE_TYPES[i]
        {
            bail!(
                "not a Thimsy Linux image: entry {} is {:?}, expected {want:?}",
                i + 1,
                e.name
            );
        }
    }
    for (i, e) in gpt.entries.iter().enumerate().skip(6) {
        if !e.is_empty() {
            bail!(
                "not a Thimsy Linux image: unexpected entry {} ({:?})",
                i + 1,
                e.name
            );
        }
    }
    // No two image entries may overlap, and none may reach into where the
    // games drive will go (checked again by games_span's floor).
    let mut spans: Vec<(u64, u64)> = gpt.entries[..5]
        .iter()
        .map(|e| (e.first_lba, e.last_lba))
        .collect();
    spans.sort();
    for w in spans.windows(2) {
        if w[1].0 <= w[0].1 {
            bail!("not a Thimsy Linux image: entries overlap");
        }
    }
    // No two image entries share a unique GUID: root=PARTUUID= must name
    // exactly one of them.
    for i in 0..5 {
        for j in i + 1..5 {
            if gpt.entries[i].unique_guid == gpt.entries[j].unique_guid {
                bail!(
                    "not a Thimsy Linux image: entries {} and {} share a GUID",
                    i + 1,
                    j + 1
                );
            }
        }
    }
    if let Some(e6) = gpt.entries.get(5) {
        if !e6.is_empty()
            && !(e6.name == "games"
                && e6.type_guid == TYPE_LINUX_RESERVED
                && e6.first_lba <= e6.last_lba)
        {
            bail!(
                "not a Thimsy Linux image: entry 6 is {:?} and not the reserved games drive",
                e6.name
            );
        }
    }
    Ok(())
}

fn random_guid() -> [u8; 16] {
    let mut g = [0u8; 16];
    #[cfg(unix)]
    {
        if let Ok(mut f) = File::open("/dev/urandom") {
            if f.read_exact(&mut g).is_ok() {
                return finish_guid(g);
            }
        }
    }
    // Fallback (Windows until its broker lands): time, pid and a counter.
    // Uniqueness across cards is what matters, not unpredictability --
    // and within one card: finalize asks for up to seven GUIDs in a row,
    // and a coarse clock (Windows' is) would hand the same time to each,
    // so time+pid alone made them all identical. The counter keeps
    // successive calls distinct however coarse the clock.
    static COUNTER: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);
    let n = COUNTER.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    let t = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    g[..16].copy_from_slice(&fallback_guid(t, std::process::id(), n).to_le_bytes());
    finish_guid(g)
}

/// The fallback GUID's bits: time in the low half (plus the counter, so
/// successive calls at one clock tick differ), pid in the high half.
fn fallback_guid(t: u128, pid: u32, counter: u64) -> u128 {
    t.wrapping_add(counter as u128) ^ ((pid as u128) << 64)
}

fn finish_guid(mut g: [u8; 16]) -> [u8; 16] {
    g[7] = (g[7] & 0x0f) | 0x40; // version 4 (time_hi_and_version, LE)
    g[8] = (g[8] & 0x3f) | 0x80;
    g
}

fn write_gpt(disk: &mut (impl Read + Write + Seek), gpt: &Gpt, card_bytes: u64) -> Result<()> {
    let total = card_bytes / SECTOR;
    let entry_bytes = gpt.entries.len() * gpt.entry_size as usize;
    let entry_sectors = (entry_bytes as u64).div_ceil(SECTOR);
    let mut raw = vec![0u8; entry_bytes];
    for (i, e) in gpt.entries.iter().enumerate() {
        let at = i * gpt.entry_size as usize;
        raw[at..at + 16].copy_from_slice(&e.type_guid);
        raw[at + 16..at + 32].copy_from_slice(&e.unique_guid);
        raw[at + 32..at + 40].copy_from_slice(&e.first_lba.to_le_bytes());
        raw[at + 40..at + 48].copy_from_slice(&e.last_lba.to_le_bytes());
        raw[at + 48..at + 56].copy_from_slice(&e.attrs.to_le_bytes());
        for (j, u) in e.name.encode_utf16().take(36).enumerate() {
            raw[at + 56 + j * 2..at + 58 + j * 2].copy_from_slice(&u.to_le_bytes());
        }
    }
    let entries_crc = crc32(&raw);
    let header = |my_lba: u64, alt_lba: u64, entries_lba: u64| -> [u8; 512] {
        let mut h = [0u8; 512];
        h[0..8].copy_from_slice(b"EFI PART");
        h[8..12].copy_from_slice(&0x0001_0000u32.to_le_bytes());
        h[12..16].copy_from_slice(&92u32.to_le_bytes());
        h[24..32].copy_from_slice(&my_lba.to_le_bytes());
        h[32..40].copy_from_slice(&alt_lba.to_le_bytes());
        h[40..48].copy_from_slice(&gpt.first_usable.to_le_bytes());
        h[48..56].copy_from_slice(&gpt.last_usable.to_le_bytes());
        h[56..72].copy_from_slice(&gpt.disk_guid);
        h[72..80].copy_from_slice(&entries_lba.to_le_bytes());
        h[80..84].copy_from_slice(&(gpt.entries.len() as u32).to_le_bytes());
        h[84..88].copy_from_slice(&gpt.entry_size.to_le_bytes());
        h[88..92].copy_from_slice(&entries_crc.to_le_bytes());
        let crc = crc32(&h[..92]);
        h[16..20].copy_from_slice(&crc.to_le_bytes());
        h
    };
    // Backup entries + header at the card's end first, then primary: a cut
    // between them leaves the image's own GPT, which D60firstboot finishes.
    let backup_entries_lba = total - 1 - entry_sectors;
    disk.seek(SeekFrom::Start(backup_entries_lba * SECTOR))?;
    disk.write_all(&raw)?;
    disk.seek(SeekFrom::Start((total - 1) * SECTOR))?;
    disk.write_all(&header(total - 1, 1, backup_entries_lba))?;
    disk.seek(SeekFrom::Start(2 * SECTOR))?;
    disk.write_all(&raw)?;
    disk.seek(SeekFrom::Start(SECTOR))?;
    disk.write_all(&header(1, total - 1, 2))?;
    disk.flush()?;
    Ok(())
}

/// A pinned (name-based, version 5) GUID, as the image's are (OA-9):
/// the same on every card written from it.
fn is_pinned(g: &[u8; 16]) -> bool {
    g[7] >> 4 == 5
}

/// What already sits where the games drive will go, mirroring
/// D60firstboot's create_entry: `Some(sectors)` for an old library a
/// re-written image must keep, `None` for anything else. A complete exFAT
/// keeps its own extent; a FAT or ext2/3/4 (the player formatted the drive
/// on a PC) gets every sector its filesystem can have, because the kernel
/// does not mount an ext4 that is longer than its partition. A read error
/// is an error, never "no library".
pub(crate) fn probe_library(
    disk: &mut (impl Read + Seek),
    first: u64,
    last_usable: u64,
) -> Result<Option<u64>> {
    if let Some(sectors) = exfat_library(disk, first, last_usable)? {
        return Ok(Some(sectors));
    }
    let other = other_library(disk, first)?;
    Ok(other.then_some(last_usable + 1 - first))
}

/// D60firstboot's other_library: whether a FAT or an ext2/3/4 starts at
/// sector `first`. The same tests in the same order: what is adopted here
/// is basic data, which D60firstboot never formats nor looks at again.
fn other_library(disk: &mut (impl Read + Seek), first: u64) -> Result<bool> {
    let mut b = [0u8; 2048];
    disk.seek(SeekFrom::Start(first * SECTOR))?;
    disk.read_exact(&mut b)
        .context("reading where the games drive will go")?;
    let u16le = |at: usize| u16::from_le_bytes([b[at], b[at + 1]]);
    // ext: the superblock at 1024, its magic at 56. The block group number
    // at 90 is 0 in the first superblock only: a copy that an older, larger
    // ext4 left in the middle of the card is no filesystem's start.
    if u16le(1080) == 0xef53 && u16le(1114) == 0 {
        return Ok(true);
    }
    // FAT: 55 AA, a jump, the sector size, sectors per cluster (a power of
    // two), reserved sectors and one or two FATs. exFAT and NTFS have zeros
    // there.
    Ok(u16le(510) == 0xaa55
        && matches!(b[0], 0xeb | 0xe9)
        && matches!(u16le(11), 512 | 1024 | 2048 | 4096)
        && b[13].is_power_of_two()
        && u16le(14) != 0
        && matches!(b[16], 1 | 2))
}

/// D60firstboot's probe_library: the extent in disk sectors of a complete
/// exFAT at sector `first`, whatever its label.
fn exfat_library(
    disk: &mut (impl Read + Seek),
    first: u64,
    last_usable: u64,
) -> Result<Option<u64>> {
    let mut boot = [0u8; 512];
    disk.seek(SeekFrom::Start(first * SECTOR))?;
    disk.read_exact(&mut boot)
        .context("reading where the games drive will go")?;
    if &boot[3..11] != b"EXFAT   " || boot[510] != 0x55 || boot[511] != 0xaa {
        return Ok(None);
    }
    let vol_len = u64le(&boot, 72)?;
    let heap = u32le(&boot, 88)? as u64;
    let root_cluster = u32le(&boot, 96)? as u64;
    let (bpss, spcs) = (boot[108] as u32, boot[109] as u32);
    if !(9..=12).contains(&bpss) || bpss + spcs > 25 || root_cluster < 2 || vol_len == 0 {
        return Ok(None);
    }
    let Some(root) = (root_cluster - 2)
        .checked_shl(spcs)
        .and_then(|r| heap.checked_add(r))
    else {
        return Ok(None);
    };
    if root >= vol_len || root << (bpss - 9) > last_usable - first {
        return Ok(None);
    }
    // The first cluster of the root directory, at most 4 KiB of it.
    let cluster = (1u64 << (bpss + spcs)).min(4096);
    let mut dir = vec![0u8; cluster as usize];
    disk.seek(SeekFrom::Start(first * SECTOR + (root << bpss)))?;
    disk.read_exact(&mut dir)
        .context("reading the old library's root directory")?;
    let (mut bitmap, mut upcase) = (false, false);
    for e in dir.as_chunks::<32>().0 {
        match e[0] {
            0 => break,
            0x81 => bitmap = true,
            0x82 => upcase = true,
            _ => {}
        }
    }
    if !bitmap || !upcase {
        return Ok(None);
    }
    // VolumeLength is in exFAT sectors; the extent in disk sectors,
    // clamped to the card (D60firstboot does the same).
    let sectors = vol_len.saturating_mul(1u64 << (bpss - 9));
    Ok(Some(sectors.min(last_usable + 1 - first)))
}

/// Whether the card's own table says that D60firstboot has not finished the
/// games drive at sector `first`: its entry 6 is still Linux reserved. An
/// exFAT there has only some of its files, and D60firstboot would format it
/// again. A card without a table that can be read has no such drive.
fn unfinished_drive(disk: &mut (impl Read + Seek), first: u64) -> bool {
    read_gpt(disk).is_ok_and(|gpt| {
        gpt.entries.get(5).is_some_and(|e| {
            e.type_guid == TYPE_LINUX_RESERVED && e.name == "games" && e.first_lba == first
        })
    })
}

/// [`probe_library`] before anything is erased, for the check and the
/// write: a drive that cannot be read there is refused while it is whole.
/// The exFAT of an [`unfinished_drive`] is no library; a FAT or ext2/3/4 is,
/// as D60firstboot makes neither.
pub(crate) fn kept_library(
    disk: &mut (impl Read + Seek),
    first: u64,
    last_usable: u64,
) -> Result<Option<u64>> {
    let unfinished = unfinished_drive(disk, first);
    let found = if unfinished && matches!(exfat_library(disk, first, last_usable), Ok(Some(_))) {
        Ok(None)
    } else {
        probe_library(disk, first, last_usable)
    };
    found.map_err(|e| {
        EngineError::new(
            Code::DriveProtected,
            format!("reading the drive where the games drive goes: {e:#}"),
        )
        .into()
    })
}

/// Finishes a freshly written card: the image's pinned GUIDs made
/// random (OA-9; D60firstboot expects an installer-written card to
/// arrive that way), entry 6 (games at full card size, Linux reserved
/// for D60firstboot to format -- or Microsoft basic data over the old
/// `library` ([`kept_library`]'s answer, from before the card's table was
/// erased), re-adopted and never formatted), and the backup GPT at the
/// card's end. Returns (first, last, adopted).
pub fn finalize_linux_card(
    disk: &mut (impl Read + Write + Seek),
    card_bytes: u64,
    library: Option<u64>,
) -> Result<(u64, u64, bool)> {
    let mut gpt = read_gpt(disk)?;
    check_linux_image(&gpt)?;
    let (first, last) = games_span(&gpt, card_bytes)?;
    if gpt.entries.len() < 6 {
        bail!("the image's GPT has no room for the games entry");
    }
    if is_pinned(&gpt.disk_guid) {
        gpt.disk_guid = random_guid();
    }
    for e in &mut gpt.entries[..5] {
        if is_pinned(&e.unique_guid) {
            e.unique_guid = random_guid();
        }
    }
    let (type_guid, last) = match library {
        Some(sectors) if sectors > 0 => (TYPE_BASIC_DATA, first + sectors - 1),
        _ => (TYPE_LINUX_RESERVED, last),
    };
    gpt.last_usable = card_bytes / SECTOR - 34;
    gpt.entries[5] = GptEntry {
        type_guid,
        unique_guid: random_guid(),
        first_lba: first,
        last_lba: last,
        attrs: 0,
        name: "games".into(),
    };
    write_gpt(disk, &gpt, card_bytes)?;
    // The protective MBR describes the card, not the image it came
    // from: one 0xee entry covering the disk, the rest zero.
    let total = card_bytes / SECTOR;
    let mut mbr = [0u8; 512];
    disk.seek(SeekFrom::Start(0))?;
    disk.read_exact(&mut mbr)?;
    mbr[446..510].fill(0);
    mbr[446 + 4] = 0xee;
    mbr[446 + 8..446 + 12].copy_from_slice(&1u32.to_le_bytes());
    let cover = (total - 1).min(u32::MAX as u64) as u32;
    mbr[446 + 12..446 + 16].copy_from_slice(&cover.to_le_bytes());
    mbr[510] = 0x55;
    mbr[511] = 0xaa;
    disk.seek(SeekFrom::Start(0))?;
    disk.write_all(&mbr)?;
    disk.flush()?;
    Ok((first, last, library.is_some()))
}

/// What writing a card did.
#[derive(Debug, Clone, serde::Serialize)]
pub struct CardWritten {
    pub image_bytes: u64,
    pub image_sha256: String,
    pub games_first_lba: u64,
    pub games_last_lba: u64,
    pub games_bytes: u64,
    /// An old library (exFAT, FAT or ext2/3/4) was re-adopted as the
    /// games drive.
    pub games_adopted: bool,
    /// [`programs_missing`].
    pub programs: Option<&'static str>,
}

/// "missing" when the image's programs do not come onto the card: they lie
/// where the library is that is kept. The player gets them from the update
/// file (linux/docs/programs.md 7.5).
pub fn programs_missing(guard: bool, adopted: bool) -> Option<&'static str> {
    (guard && adopted).then_some("missing")
}

/// Every check that can fail before a byte is written, shared by the
/// write and the CLI's dry run so the two cannot disagree. `guard` is
/// [`has_guard`]'s answer for the image. Returns the games span.
/// A file that is not a Thimsy Linux image is `bad_package`; a card too
/// small for it is `drive_too_small`.
pub fn preflight(gpt: &Gpt, image_bytes: u64, card_bytes: u64, guard: bool) -> Result<(u64, u64)> {
    check_linux_image(gpt).map_err(|e| or_code(e, Code::BadPackage))?;
    let span = games_span(gpt, card_bytes).map_err(|e| or_code(e, Code::BadPackage))?;
    if image_bytes == 0 || !image_bytes.is_multiple_of(SECTOR) {
        return Err(EngineError::new(
            Code::BadInput,
            "the Linux image is empty or not a whole number of sectors",
        )
        .into());
    }
    // Every image entry must lie inside the image, and the image must
    // end before the games drive starts: writing past it would erase
    // the start of an old library the finalize step would re-adopt. One
    // with the guard goes on there, and write_linux_card stops before it
    // on a card with a library.
    if gpt.entries[..5]
        .iter()
        .any(|e| e.last_lba >= image_bytes / SECTOR)
    {
        return Err(EngineError::new(
            Code::BadPackage,
            "not a Thimsy Linux image: an entry runs past the end of the image",
        )
        .into());
    }
    if !guard && image_bytes > span.0 * SECTOR {
        return Err(EngineError::new(
            Code::BadPackage,
            "not a Thimsy Linux image: the image runs into where the games drive goes",
        )
        .into());
    }
    // The card's backup GPT comes behind the image's programs.
    let tables = if guard {
        BACKUP_GPT_SECTORS * SECTOR
    } else {
        0
    };
    if image_bytes > card_bytes - tables {
        return Err(EngineError::new(
            Code::DriveTooSmall,
            "the card is smaller than the Linux image",
        )
        .into());
    }
    Ok(span)
}

/// Hashes the whole image, with the `check_image` stage/progress.
/// The dry-run check always reports this hash, pinned or not, so the
/// write can repeat it as `--expect-sha256` and an image file swapped
/// since the check is refused before anything is erased.
pub fn hash_image(image: &mut File, rep: &Reporter) -> Result<String> {
    let len = image.metadata()?.len();
    rep.stage("check_image", "Checking the image");
    crate::util::sha256_range(image, 0, len, &mut |d, t| {
        rep.progress("Checking the image", d, t)
    })
}

/// Hashes the whole image and refuses it unless it is `expected`
/// (64 hex digits, either case). Runs before a byte of the card is
/// touched, so a corrupt or wrong download never erases anything.
/// Returns the image's sha256.
pub fn check_image_sha256(image: &mut File, expected: &str, rep: &Reporter) -> Result<String> {
    let want = crate::util::normalize_sha256(expected).ok_or_else(|| {
        EngineError::new(
            Code::BadInput,
            "the expected image sha256 is not 64 hex digits",
        )
    })?;
    let got = hash_image(image, rep)?;
    if got != want {
        return Err(EngineError::new(
            Code::HashMismatch,
            format!("the Linux image has sha256 {got}, expected {want}"),
        )
        .hint("The file is damaged or a different version. Delete it and download again.")
        .into());
    }
    Ok(got)
}

/// Whether a BLKFLSBUF failure is fatal: EACCES/EPERM only means no
/// CAP_SYS_ADMIN, and the checked fadvise already dropped the cache.
#[cfg(target_os = "linux")]
fn blkflsbuf_is_fatal(e: &std::io::Error) -> bool {
    !matches!(e.raw_os_error(), Some(libc::EACCES) | Some(libc::EPERM))
}

/// Drops the OS page/buffer cache for `disk` so the read-back verify
/// reads the card, not the bytes just written through the same fd: a
/// fake-capacity card that silently drops writes would otherwise
/// verify from cache. (A card that aliases high addresses onto low
/// ones can still pass a read-back of what was just written; no
/// read-back catches that.) The caller has `sync_all`ed first, so the pages
/// are clean and droppable. On Linux every target gets
/// `posix_fadvise(POSIX_FADV_DONTNEED)` -- checked, and a failure is a
/// verify failure, never a pass from cache -- and a block device also
/// gets BLKFLSBUF (flush the buffer cache). BLKFLSBUF needs
/// CAP_SYS_ADMIN, so a non-root writer (the disk group, a udev rule, a
/// future broker) gets EACCES/EPERM from it after the whole card is
/// written; that alone is not fatal, because the checked fadvise above
/// already dropped the cached pages. Any other BLKFLSBUF failure is a
/// verify failure. On macOS `F_NOCACHE` (also checked) makes the
/// following reads bypass the cache.
/// Other hosts have no real-card write yet (see [`check_target`]), so
/// there is nothing to invalidate there.
fn invalidate_card_cache(disk: &File) -> Result<()> {
    #[cfg(target_os = "linux")]
    {
        use std::os::unix::fs::FileTypeExt;
        use std::os::unix::io::AsRawFd;
        let fd = disk.as_raw_fd();
        // SAFETY: fd is the open card handle; fadvise/ioctl only
        // advise/flush the cache for it. posix_fadvise returns the
        // error number directly (0 on success), not -1/errno.
        let rc = unsafe { libc::posix_fadvise(fd, 0, 0, libc::POSIX_FADV_DONTNEED) };
        if rc != 0 {
            return Err(EngineError::new(
                Code::VerifyFailed,
                format!(
                    "could not drop the card's cache before checking it: {}",
                    std::io::Error::from_raw_os_error(rc)
                ),
            )
            .into());
        }
        let is_block = disk
            .metadata()
            .map(|m| m.file_type().is_block_device())
            .unwrap_or(false);
        if is_block {
            // BLKFLSBUF: _IO(0x12, 97), flush the buffer cache.
            const BLKFLSBUF: libc::c_ulong = 0x1261;
            // SAFETY: as above; BLKFLSBUF takes no argument.
            let rc = unsafe { libc::ioctl(fd, BLKFLSBUF) };
            if rc != 0 {
                let e = std::io::Error::last_os_error();
                if blkflsbuf_is_fatal(&e) {
                    return Err(EngineError::new(
                        Code::VerifyFailed,
                        format!("could not flush the card's cache before checking it: {e}"),
                    )
                    .into());
                }
            }
        }
    }
    #[cfg(target_os = "macos")]
    {
        use std::os::unix::io::AsRawFd;
        // SAFETY: fd is the open card handle; F_NOCACHE only sets
        // the cache policy for reads through it.
        let rc = unsafe { libc::fcntl(disk.as_raw_fd(), libc::F_NOCACHE, 1) };
        if rc != 0 {
            return Err(EngineError::new(
                Code::VerifyFailed,
                format!(
                    "could not bypass the card's cache before checking it: {}",
                    std::io::Error::last_os_error()
                ),
            )
            .into());
        }
    }
    #[cfg(not(any(target_os = "linux", target_os = "macos")))]
    {
        let _ = disk;
    }
    Ok(())
}

/// Streams `image` onto `disk` (its programs not, when the card's library is
/// kept), finalizes the GPT for a card of
/// `card_bytes`, and reads the image region back to verify it. The caller
/// has already passed [`check_target`]; `disk` is opened read/write.
/// When `expected_sha256` is set (the catalog's published hash, or the
/// caller's), the image must hash to it before the card is touched.
/// `unchanged` is asked right before the first byte is erased, after that
/// hash: it takes minutes, and a card can be swapped in its reader
/// meanwhile. It refuses a drive that is not the one that was checked.
pub fn write_linux_card(
    image: &mut File,
    disk: &mut File,
    card_bytes: u64,
    expected_sha256: Option<&str>,
    unchanged: &dyn Fn() -> Result<()>,
    rep: &Reporter,
) -> Result<CardWritten> {
    let image_bytes = image.metadata()?.len();
    // Validate the image before touching the card.
    let gpt = read_image_gpt(image)?;
    let guard = has_guard(image, &gpt)?;
    let (games_first, games_last) = preflight(&gpt, image_bytes, card_bytes, guard)?;
    let expected = match expected_sha256 {
        Some(expected) => Some(check_image_sha256(image, expected, rep)?),
        None => None,
    };
    unchanged()?;
    // The open drive's own size, not the path's: every offset below is
    // counted from it.
    let size = disk.seek(SeekFrom::End(0)).map_err(|e| {
        EngineError::new(
            Code::DriveProtected,
            format!("reading the drive's size: {e}"),
        )
    })?;
    if size != card_bytes {
        return Err(changed(size, card_bytes));
    }
    let library = kept_library(disk, games_first, games_last)?;
    // Over a library go neither the guard nor the programs: the image is
    // written to the end of its table's 1 MiB tail.
    let written = if guard && library.is_some() {
        games_first * SECTOR - MIB
    } else {
        image_bytes
    };

    // From the first byte erased to the last one read back.
    let _awake = Awake::hold("Writing the card", rep);
    rep.stage("write_card", "Writing the card");
    // The last moment to stop: from the first byte erased on, a write goes
    // to its end, whether or not the app is there to see it.
    crate::tools::app_still_there("stopped before the card was erased")?;
    let image_sha256 = stream_image(
        image,
        disk,
        (written, image_bytes),
        card_bytes,
        expected.as_deref(),
        rep,
    )?;

    let (first, last, adopted) = finalize_linux_card(disk, card_bytes, library)
        .map_err(|e| or_code(e, Code::WriteFailed))?;
    disk.sync_all()
        .map_err(|e| EngineError::new(Code::WriteFailed, format!("flushing the card: {e}")))?;
    // Read the card back, not the page cache the writes just filled.
    invalidate_card_cache(disk)?;

    rep.stage("verify_card", "Checking the card");
    let span = (first, last, adopted);
    verify_linux_card(image, disk, written, card_bytes, span, rep)?;
    Ok(CardWritten {
        image_bytes,
        image_sha256,
        games_first_lba: first,
        games_last_lba: last,
        games_bytes: (last - first + 1) * SECTOR,
        games_adopted: adopted,
        programs: programs_missing(guard, adopted),
    })
}

/// The sectors of a partition table: the protective MBR and the primary
/// GPT at the start (34), the backup GPT at the end (33).
const PRIMARY_GPT_SECTORS: u64 = 34;
const BACKUP_GPT_SECTORS: u64 = 33;

/// Writes the image onto the card so that a write cut short at any point
/// leaves no partition table, never a half-written bootable one
/// (linux_handheld_plan.md 8.5): the card's old tables are zeroed first
/// (its MBR and primary GPT, and its backup GPT at the end, so the kernel
/// finds neither), the image goes on from its second MiB, and the first
/// MiB -- the image's MBR and primary GPT -- is written last, after the
/// rest is flushed. The old backup GPT's 33 sectors are outside every
/// partition, so an old library the finalize step re-adopts is untouched.
/// Of the image's bytes (the second of `bytes`) only the first number is
/// written; the rest is read for the hash.
/// Returns the image's sha256. When that is not `expected`, the image file
/// changed since it was checked: the first MiB is not written, so the mix
/// on the card never starts. Any failure here is `write_failed`: the
/// card's old tables are already gone.
fn stream_image(
    image: &mut (impl Read + Seek),
    disk: &mut File,
    bytes: (u64, u64),
    card_bytes: u64,
    expected: Option<&str>,
    rep: &Reporter,
) -> Result<String> {
    let (written, image_bytes) = bytes;
    let failed = |what: &str, e: std::io::Error| -> anyhow::Error {
        EngineError::new(Code::WriteFailed, format!("{what}: {e}")).into()
    };
    let zeros = vec![0u8; (PRIMARY_GPT_SECTORS * SECTOR) as usize];
    disk.seek(SeekFrom::Start(0))
        .and_then(|_| disk.write_all(&zeros))
        .map_err(|e| failed("clearing the card's partition table", e))?;
    let backup_at = card_bytes - BACKUP_GPT_SECTORS * SECTOR;
    disk.seek(SeekFrom::Start(backup_at))
        .and_then(|_| disk.write_all(&zeros[..(BACKUP_GPT_SECTORS * SECTOR) as usize]))
        .map_err(|e| failed("clearing the card's backup partition table", e))?;
    disk.sync_all()
        .map_err(|e| failed("flushing the card", e))?;

    let hold = written.min(MIB);
    let mut head = vec![0u8; hold as usize];
    image
        .seek(SeekFrom::Start(0))
        .and_then(|_| image.read_exact(&mut head))
        .map_err(|e| failed("reading the image", e))?;
    let mut hasher = Sha256::new();
    hasher.update(&head);
    image
        .seek(SeekFrom::Start(hold))
        .and_then(|_| disk.seek(SeekFrom::Start(hold)))
        .map_err(|e| failed("writing the card", e))?;
    let mut done = hold;
    let mut buf = vec![0u8; MIB as usize];
    while done < image_bytes {
        let end = if done < written { written } else { image_bytes };
        let want = ((end - done).min(MIB)) as usize;
        image
            .read_exact(&mut buf[..want])
            .map_err(|e| failed("reading the image", e))?;
        hasher.update(&buf[..want]);
        if done < written {
            disk.write_all(&buf[..want])
                .map_err(|e| failed("writing the card", e))?;
        }
        done += want as u64;
        rep.progress("Writing the card", done - hold, image_bytes);
    }
    disk.sync_all()
        .map_err(|e| failed("flushing the card", e))?;
    let image_sha256: String = hasher
        .finalize()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect();
    if expected.is_some_and(|want| want != image_sha256) {
        return Err(EngineError::new(
            Code::WriteFailed,
            "the Linux image changed while it was being written",
        )
        .into());
    }
    // The partition table last: until here the card has none.
    disk.seek(SeekFrom::Start(0))
        .and_then(|_| disk.write_all(&head))
        .map_err(|e| failed("writing the card", e))?;
    disk.sync_all()
        .map_err(|e| failed("flushing the card", e))?;
    rep.progress("Writing the card", image_bytes, image_bytes);
    Ok(image_sha256)
}

/// Reads the written card back: the finished GPT (entry 6 as finalized,
/// the backup agreeing with the primary) and the image's first
/// `image_bytes` (all that was written) byte for byte, except what finalize
/// rewrote by design. `span` is finalize's (first, last, adopted). Every
/// failure, a read error included, is `verify_failed`: the card did not
/// read back as written.
fn verify_linux_card(
    image: &mut (impl Read + Seek),
    disk: &mut (impl Read + Seek),
    image_bytes: u64,
    card_bytes: u64,
    span: (u64, u64, bool),
    rep: &Reporter,
) -> Result<()> {
    let (first, last, adopted) = span;
    let failed =
        |message: String| -> anyhow::Error { EngineError::new(Code::VerifyFailed, message).into() };
    let gpt =
        read_gpt(disk).map_err(|e| failed(format!("the card's GPT did not read back: {e:#}")))?;
    // Not check_linux_image: an adopted games drive is basic data, which
    // that check rightly refuses in an image.
    let e6 = gpt
        .entries
        .get(5)
        .ok_or_else(|| failed("the card's GPT has no games entry".into()))?;
    let want_type = if adopted {
        TYPE_BASIC_DATA
    } else {
        TYPE_LINUX_RESERVED
    };
    if e6.first_lba != first
        || e6.last_lba != last
        || e6.type_guid != want_type
        || e6.name != "games"
    {
        return Err(failed(
            "the games entry did not read back as written".into(),
        ));
    }
    // The backup GPT at the card's end must parse and agree.
    let total = card_bytes / SECTOR;
    let mut tail = [0u8; 512];
    let backup = disk
        .seek(SeekFrom::Start((total - 1) * SECTOR))
        .and_then(|_| disk.read_exact(&mut tail))
        .map_err(anyhow::Error::from)
        .and_then(|_| parse_gpt(&tail, disk, false))
        .map_err(|e| failed(format!("the card's backup GPT did not read back: {e:#}")))?;
    if backup.entries != gpt.entries || backup.disk_guid != gpt.disk_guid {
        return Err(failed("the backup GPT does not match the primary".into()));
    }
    image
        .seek(SeekFrom::Start(0))
        .map_err(|e| failed(format!("reading the image: {e}")))?;
    disk.seek(SeekFrom::Start(0))
        .map_err(|e| failed(format!("reading the card back: {e}")))?;
    let mut checked = 0u64;
    while checked < image_bytes {
        let want = ((image_bytes - checked).min(MIB)) as usize;
        let mut a = vec![0u8; want];
        let mut b = vec![0u8; want];
        image
            .read_exact(&mut a)
            .map_err(|e| failed(format!("reading the image: {e}")))?;
        disk.read_exact(&mut b)
            .map_err(|e| failed(format!("reading the card back: {e}")))?;
        // Sectors 1..34 hold the primary GPT we rewrote; the backup GPT
        // sits past the image. Sector 0's partition area (bytes
        // 446..510) is rewritten too: finalize_linux_card zeroes it and
        // writes the one protective entry covering the card, where the
        // image's covers the image. Everything else -- sector 0's boot
        // code and signature included -- must match byte for byte.
        let start_sector = checked / SECTOR;
        for s in 0..(want as u64 / SECTOR) {
            if (1..PRIMARY_GPT_SECTORS).contains(&(start_sector + s)) {
                continue;
            }
            let at = (s * SECTOR) as usize;
            let (a, b) = (&a[at..at + SECTOR as usize], &b[at..at + SECTOR as usize]);
            let same = if start_sector + s == 0 {
                a[..446] == b[..446] && a[510..] == b[510..]
            } else {
                a == b
            };
            if !same {
                return Err(failed(format!(
                    "the card does not match the image at sector {}",
                    start_sector + s
                )));
            }
        }
        checked += want as u64;
        rep.progress("Checking the card", checked, image_bytes);
    }
    Ok(())
}

/// A target the caller may write: its size, confirmed against the size the
/// user approved (`confirm_size`), so a swapped card is `drive_changed`.
#[derive(Debug, Clone)]
pub struct Target {
    pub size: u64,
    /// A regular file (test-hooks only; never a real card).
    pub is_file: bool,
    /// The drive's serial/CID when the host reports one: a same-size
    /// card swapped between check and write is `drive_changed`. The
    /// dry run reports it (`drive_serial`) and the write confirms it
    /// (`--confirm-serial`, [`check_confirm_serial`]).
    pub serial: Option<String>,
    /// The kernel's sequence number of the disk (Linux, `diskseq`), new
    /// whenever a card is put in: it tells two cards in one USB reader
    /// apart, whose serial is the reader's. Reported and confirmed like
    /// the serial (`drive_seq`, `--confirm-seq`, [`check_confirm_seq`]).
    pub seq: Option<String>,
}

/// The identity binding between a dry-run check and the write that
/// repeats it: `confirm` is the serial the check reported (`None`:
/// the caller is not binding, e.g. a first check; `Some("")`: the
/// check reported no serial, so the drive must still report none;
/// `Some(s)`: the drive must still report exactly `s`). A mismatch is
/// `drive_changed`: the card at this path is not the card that was
/// checked, however equal its size. Where the host reports no serial, or
/// the reader's for every card (USB readers), this misses a same-size
/// swap: [`check_confirm_seq`] is for that.
pub fn check_confirm_serial(target: &Target, confirm: Option<&str>) -> Result<()> {
    if confirmed(target.serial.as_deref(), confirm) {
        Ok(())
    } else {
        Err(EngineError::new(
            Code::DriveChanged,
            "that is not the drive that was checked; its serial changed, \
             so check it again before writing",
        )
        .into())
    }
}

/// As [`check_confirm_serial`], for the disk's sequence number: a card
/// taken out since the check is `drive_changed`, whichever card is in the
/// reader now. The same card put back is refused too; checking it again is
/// all that costs.
pub fn check_confirm_seq(target: &Target, confirm: Option<&str>) -> Result<()> {
    if confirmed(target.seq.as_deref(), confirm) {
        Ok(())
    } else {
        Err(EngineError::new(
            Code::DriveChanged,
            "the card was taken out or changed since the check, so check \
             it again before writing",
        )
        .into())
    }
}

/// Whether the drive still reports what the check did (`Some("")`: the
/// check reported nothing; `None`: the caller is not binding).
fn confirmed(now: Option<&str>, confirm: Option<&str>) -> bool {
    confirm.is_none_or(|c| now.unwrap_or_default() == c)
}

/// Disk-safety rules (universal_installer.md 7.3, linux_handheld_plan.md
/// 8.5): system disks are never offered, partitions are refused, and the
/// size must match what the user confirmed. Real-card enumeration and the
/// elevation broker are per-host; Linux is implemented, other hosts refuse
/// until theirs lands. A regular file is accepted only under `test-hooks`.
pub fn check_target(path: &Path, confirm_size: u64) -> Result<Target> {
    let meta = std::fs::metadata(path)
        .with_context(|| format!("the drive {} cannot be read", path.display()))?;
    if meta.is_file() {
        if cfg!(feature = "test-hooks") {
            let size = meta.len();
            if size != confirm_size {
                return Err(changed(size, confirm_size));
            }
            return Ok(Target {
                size,
                is_file: true,
                serial: None,
                seq: None,
            });
        }
        return Err(EngineError::new(
            Code::DriveProtected,
            "that is a file, not a card or USB drive",
        )
        .into());
    }
    // Anything that is neither a regular file nor a block device (a
    // folder, a FIFO, a socket) is drive_protected on every host,
    // before the OS split: on macOS/Windows it is not a drive this
    // host merely cannot write yet, and the protocol sample for it
    // must not depend on the host running the test.
    #[cfg(unix)]
    {
        use std::os::unix::fs::FileTypeExt;
        if !meta.file_type().is_block_device() {
            return Err(
                EngineError::new(Code::DriveProtected, "that is not a card or USB drive").into(),
            );
        }
    }
    #[cfg(not(unix))]
    if meta.is_dir() {
        return Err(
            EngineError::new(Code::DriveProtected, "that is not a card or USB drive").into(),
        );
    }
    #[cfg(target_os = "linux")]
    {
        linux::check(path, confirm_size, &meta)
    }
    #[cfg(not(target_os = "linux"))]
    {
        let _ = confirm_size;
        Err(EngineError::new(
            Code::UnsupportedHost,
            "writing a card from this computer is not supported yet",
        )
        .into())
    }
}

/// Opens a drive that passed [`check_target`]: to read for the check, or
/// with `write` for the write. On Linux the open is exclusive (`O_EXCL`):
/// the kernel refuses it while anything holds the drive or a part of it,
/// also what /proc does not show here (a mount in another namespace, a
/// further drive of a btrfs or ZFS pool), and no automounter can mount it
/// mid-write. The check opens it the same way, so it never approves a
/// drive the write would then refuse. The handle must be the drive the
/// path names, not one swapped in under it.
pub fn open_drive(drive: &Path, target: &Target, write: bool) -> Result<File> {
    let mut open = std::fs::OpenOptions::new();
    open.read(true).write(write);
    // Not for test-hook files.
    #[cfg(target_os = "linux")]
    if !target.is_file {
        use std::os::unix::fs::OpenOptionsExt;
        open.custom_flags(libc::O_EXCL);
    }
    #[cfg(not(target_os = "linux"))]
    let _ = target;
    let disk = open.open(drive).map_err(|e| open_failed(drive, &e))?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt;
        let (hm, dm) = (disk.metadata()?, std::fs::metadata(drive)?);
        if hm.dev() != dm.dev() || hm.ino() != dm.ino() || hm.rdev() != dm.rdev() {
            return Err(EngineError::new(
                Code::DriveChanged,
                "the drive changed while it was being opened",
            )
            .into());
        }
    }
    Ok(disk)
}

/// Why a drive that passed [`check_target`] could not be opened: no
/// permission, or (Linux, with `O_EXCL`) something took it since. Both are
/// `drive_protected`, on the check and the write alike.
pub fn open_failed(drive: &Path, e: &std::io::Error) -> EngineError {
    #[cfg(target_os = "linux")]
    if e.raw_os_error() == Some(libc::EBUSY) {
        return EngineError::new(
            Code::DriveProtected,
            "that drive is in use; unmount it first",
        );
    }
    EngineError::new(
        Code::DriveProtected,
        format!("opening the drive {}: {e}", drive.display()),
    )
}

fn changed(size: u64, confirm_size: u64) -> anyhow::Error {
    EngineError::new(
        Code::DriveChanged,
        format!("the drive is {size} bytes, not the {confirm_size} bytes that were confirmed"),
    )
    .into()
}

#[cfg(target_os = "linux")]
mod linux {
    use super::*;
    use std::os::unix::fs::{FileTypeExt, MetadataExt};
    use std::path::PathBuf;

    pub fn check(path: &Path, confirm_size: u64, meta: &std::fs::Metadata) -> Result<Target> {
        if !meta.file_type().is_block_device() {
            return Err(
                EngineError::new(Code::DriveProtected, "that is not a card or USB drive").into(),
            );
        }
        let name = path
            .file_name()
            .map(|n| n.to_string_lossy().into_owned())
            .unwrap_or_default();
        let serial = check_facts(Path::new("/sys"), Path::new("/proc"), &name, meta.rdev())?;
        let size = block_size(path)?;
        if size != confirm_size {
            return Err(changed(size, confirm_size));
        }
        Ok(Target {
            size,
            is_file: false,
            serial,
            // After block_size opened the drive: that is when the kernel
            // looks for a changed card and counts it.
            seq: disk_seq(Path::new("/sys"), &name),
        })
    }

    /// The disk's sequence number: the kernel gives it a new one when the
    /// drive appears and when its medium changes. `None` on a kernel that
    /// has no `diskseq`.
    pub(super) fn disk_seq(sys: &Path, name: &str) -> Option<String> {
        fact(sys.join("block").join(name).join("diskseq"))
    }

    /// The kernel's dev_t encoding of a device number.
    pub(super) fn makedev(maj: u64, min: u64) -> u64 {
        ((maj & 0xfff) << 8) | (min & 0xff) | ((min & !0xff) << 12) | ((maj & !0xfff) << 32)
    }

    fn protected(message: impl Into<String>) -> anyhow::Error {
        EngineError::new(Code::DriveProtected, message).into()
    }

    /// A small sysfs file's text, trimmed; `None` when missing or empty.
    fn fact(path: PathBuf) -> Option<String> {
        let text = std::fs::read_to_string(path).ok()?.trim().to_string();
        (!text.is_empty()).then_some(text)
    }

    /// Every rule about the disk `name` that sysfs and procfs decide
    /// (`sys` is `/sys`, `proc` is `/proc`), and its serial. `rdev` is the
    /// chosen node's own device number.
    pub(super) fn check_facts(
        sys: &Path,
        proc: &Path,
        name: &str,
        rdev: u64,
    ) -> Result<Option<String>> {
        // Whole disks only: sdX, mmcblkN, nvmeXnY -- never a partition.
        if !is_whole_disk(name) {
            return Err(protected(format!(
                "{name} is a partition; choose the whole card or drive"
            )));
        }
        let disk = sys.join("block").join(name);
        // The name must be the device itself, not a link or node that
        // borrows a card's name for another disk: the node's rdev must
        // be the one sysfs gives /sys/block/<name>.
        let sys_dev = fact(disk.join("dev")).and_then(|t| {
            let (major, minor) = t.split_once(':')?;
            Some(makedev(major.parse().ok()?, minor.parse().ok()?))
        });
        if sys_dev != Some(rdev) {
            return Err(protected(
                "that path does not name the drive it points at; choose the drive itself",
            ));
        }
        // Nothing on the disk may be in use: no mounted partition (the
        // disk holding / included), no swap, and no holder (dm/md/LUKS
        // over a partition is how a system disk hides).
        let mut dirs = vec![disk.clone()];
        if let Ok(entries) = std::fs::read_dir(&disk) {
            for e in entries.flatten() {
                let part = e.file_name().to_string_lossy().into_owned();
                if part.starts_with(name) && part != name {
                    dirs.push(e.path());
                }
            }
        }
        let in_use = |mountpoint: Option<&str>| {
            protected(if mountpoint == Some("/") {
                "that is the disk this computer starts from"
            } else {
                "that drive is in use; unmount it first"
            })
        };
        // Mounted partitions by device number, not mount-source name:
        // by-uuid paths and /dev/root name the same partition.
        let numbers: Vec<String> = dirs.iter().filter_map(|d| fact(d.join("dev"))).collect();
        if let Ok(mountinfo) = std::fs::read_to_string(proc.join("self/mountinfo")) {
            for line in mountinfo.lines() {
                let fields: Vec<&str> = line.split(' ').collect();
                let dev = fields.get(2).copied().unwrap_or_default();
                if numbers.iter().any(|n| n == dev) {
                    return Err(in_use(fields.get(4).copied()));
                }
            }
        }
        // By name too: a btrfs mount has an anonymous device number.
        if let Ok(mounts) = std::fs::read_to_string(proc.join("mounts")) {
            for line in mounts.lines() {
                let mut f = line.split(' ');
                if f.next().is_some_and(|dev| same_disk(dev, name)) {
                    return Err(in_use(f.next()));
                }
            }
        }
        if let Ok(swaps) = std::fs::read_to_string(proc.join("swaps")) {
            if swaps.lines().skip(1).any(|l| {
                l.split_whitespace()
                    .next()
                    .is_some_and(|dev| same_disk(dev, name))
            }) {
                return Err(protected("that drive is in use as swap"));
            }
        }
        let held = |d: &PathBuf| {
            std::fs::read_dir(d.join("holders")).is_ok_and(|mut it| it.next().is_some())
        };
        if dirs.iter().any(held) {
            return Err(protected(
                "that drive is in use by another device (encryption, RAID or LVM)",
            ));
        }
        // Removable media, or an SD card in an MMC slot, only. eMMC is
        // mmcblk too and is the computer's own storage: its device type
        // is "MMC", a card's is "SD". A fixed internal disk needs the
        // typed confirmation flow, which is not built yet, so it is
        // refused.
        let removable = fact(disk.join("removable")).as_deref() == Some("1");
        let mmc_type = fact(disk.join("device/type"));
        let sd = mmc_type.as_deref() == Some("SD");
        let emmc = mmc_type.as_deref() == Some("MMC");
        if emmc || (!removable && !sd) {
            return Err(protected(
                "that looks like a fixed internal disk, not a card or USB drive",
            ));
        }
        // 512-byte logical sectors only: the GPT geometry assumes them.
        let logical = fact(disk.join("queue/logical_block_size"));
        if logical.and_then(|t| t.parse::<u64>().ok()) != Some(SECTOR) {
            return Err(protected("that drive does not use 512-byte sectors"));
        }
        if fact(disk.join("ro")).as_deref() == Some("1") {
            return Err(protected(
                "that drive is read-only; check the card's lock switch",
            ));
        }
        // The best identity sysfs offers for this drive: an SD card's
        // CID in an MMC slot, a USB drive's serial, or its WWID; an empty
        // one is no identity, so the next is asked. (A card in a USB
        // reader may only ever show the reader's serial; then only
        // disk_seq tells a same-size swap in the same reader.)
        Ok(["device/cid", "device/serial", "device/wwid"]
            .iter()
            .find_map(|f| fact(disk.join(f))))
    }

    pub(super) fn is_whole_disk(name: &str) -> bool {
        if let Some(rest) = name.strip_prefix("mmcblk") {
            return !rest.is_empty() && rest.bytes().all(|b| b.is_ascii_digit());
        }
        if let Some(rest) = name.strip_prefix("nvme") {
            // nvme0n1 whole, nvme0n1p1 partition.
            let mut parts = rest.split('n');
            return matches!((parts.next(), parts.next(), parts.next()),
                (Some(a), Some(b), None)
                if !a.is_empty() && a.bytes().all(|c| c.is_ascii_digit())
                && !b.is_empty() && b.bytes().all(|c| c.is_ascii_digit()));
        }
        // sdX / vdX / xvdX: letters only, no partition number.
        (name.starts_with("sd") || name.starts_with("vd") || name.starts_with("xvd"))
            && name.bytes().all(|b| b.is_ascii_alphabetic())
            && name.len() >= 3
    }

    /// Whether `mount_dev` is the disk `name` or one of its partitions:
    /// sda's are sda1.., a name ending in a digit (mmcblk0, nvme0n1) has
    /// mmcblk0p1.. -- so mmcblk10p1 is not mmcblk1's.
    pub(super) fn same_disk(mount_dev: &str, name: &str) -> bool {
        let base = mount_dev.rsplit('/').next().unwrap_or(mount_dev);
        let Some(rest) = base.strip_prefix(name) else {
            return false;
        };
        let number = if name.ends_with(|c: char| c.is_ascii_digit()) {
            rest.strip_prefix('p')
        } else {
            Some(rest)
        };
        rest.is_empty()
            || number.is_some_and(|n| !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit()))
    }

    fn block_size(path: &Path) -> Result<u64> {
        // BLKGETSIZE64; seeking a block device also works on Linux and
        // needs no ioctl numbers per architecture.
        let mut f = File::open(path).map_err(|e| open_failed(path, &e))?;
        let size = f.seek(SeekFrom::End(0)).unwrap_or(0);
        if size == 0 {
            return Err(protected("the drive reports no size; is a card in it?"));
        }
        Ok(size)
    }
}

// Kept last: `dev i18n-strings` stops reading a file at its first test-only
// item.

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use std::io::Cursor;

    /// A synthetic Thimsy Linux image: GPT entries 1-5, `mib` MiB long.
    pub(crate) fn linux_image(mib: u64) -> Vec<u8> {
        linux_image_sized(mib, [16, 64, 512, 256, 64])
    }

    /// As `linux_image`, with entry sizes in MiB: a small image whose
    /// file ends before the games drive starts, as a published image
    /// does (the 1 GiB fixture's entries end at 913 MiB, so a whole
    /// 1 GiB file would run into the games span and preflight refuses).
    pub(crate) fn linux_image_sized(mib: u64, sizes: [u64; 5]) -> Vec<u8> {
        let total = mib * MIB / SECTOR;
        let names = ["uboot", "boot", "root", "data", "info"];
        let mut entries = Vec::new();
        let mut at = 2048u64; // 1 MiB
        for (i, name) in names.iter().enumerate() {
            let size = sizes[i] * MIB / SECTOR;
            entries.push(GptEntry {
                type_guid: IMAGE_TYPES[i],
                unique_guid: [i as u8 + 1; 16],
                first_lba: at,
                last_lba: at + size - 1,
                attrs: 0,
                name: name.to_string(),
            });
            at += size;
        }
        while entries.len() < 128 {
            entries.push(GptEntry {
                type_guid: [0; 16],
                unique_guid: [0; 16],
                first_lba: 0,
                last_lba: 0,
                attrs: 0,
                name: String::new(),
            });
        }
        let gpt = Gpt {
            disk_guid: [9; 16],
            first_usable: 34,
            last_usable: total - 34,
            entry_size: 128,
            entries,
        };
        let mut img = vec![0u8; (mib * MIB) as usize];
        img[446 + 4] = 0xee;
        img[510] = 0x55;
        img[511] = 0xaa;
        let mut cur = Cursor::new(&mut img);
        write_gpt(&mut cur, &gpt, mib * MIB).unwrap();
        img
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn blkflsbuf_permission_errors_are_not_fatal() {
        // A non-root writer has no CAP_SYS_ADMIN for BLKFLSBUF; the
        // checked fadvise is its invalidation, so these must not fail
        // the verify after the card is written. Anything else does.
        for errno in [libc::EACCES, libc::EPERM] {
            assert!(!blkflsbuf_is_fatal(&std::io::Error::from_raw_os_error(
                errno
            )));
        }
        for errno in [libc::EINVAL, libc::EIO, libc::ENOTTY] {
            assert!(blkflsbuf_is_fatal(&std::io::Error::from_raw_os_error(
                errno
            )));
        }
    }

    #[test]
    fn fallback_guids_differ_at_one_clock_tick() {
        // finalize asks for up to seven GUIDs in a row; at one coarse
        // clock tick time+pid alone made them identical (duplicate
        // unique GUIDs on the card). The counter separates them.
        let guids: Vec<u128> = (0..7).map(|n| fallback_guid(12345, 42, n)).collect();
        let mut sorted = guids.clone();
        sorted.sort_unstable();
        sorted.dedup();
        assert_eq!(sorted.len(), guids.len());
        assert_ne!(fallback_guid(12345, 42, 0), fallback_guid(12345, 43, 0));
    }

    #[test]
    fn crc32_matches_the_standard_check_value() {
        assert_eq!(crc32(b"123456789"), 0xcbf4_3926);
    }

    #[test]
    fn games_span_follows_d60firstboot() {
        let img = linux_image(1024);
        let mut cur = Cursor::new(img);
        let gpt = read_gpt(&mut cur).unwrap();
        check_linux_image(&gpt).unwrap();
        // Entries end at 1+16+64+512+256+64 = 913 MiB; +2 MiB gap.
        let (first, last) = games_span(&gpt, 8 * 1024 * MIB).unwrap();
        assert_eq!(first, 915 * MIB / SECTOR);
        assert_eq!(last, 8 * 1024 * MIB / SECTOR - 34);
        // A card that leaves under 64 MiB for games is refused.
        assert!(games_span(&gpt, 960 * MIB).is_err());
    }

    #[test]
    fn finalize_creates_the_reserved_games_entry() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let card = d.path().join("card.img");
        let img = linux_image(1024);
        std::fs::write(&card, &img).unwrap();
        let f = std::fs::OpenOptions::new().write(true).open(&card).unwrap();
        f.set_len(8 * 1024 * MIB).unwrap();
        drop(f);
        let mut f = std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open(&card)
            .unwrap();
        let (first, last, adopted) = finalize_linux_card(&mut f, 8 * 1024 * MIB, None).unwrap();
        assert!(!adopted);
        let gpt = read_gpt(&mut f).unwrap();
        let e6 = &gpt.entries[5];
        assert_eq!(e6.name, "games");
        assert_eq!(e6.type_guid, TYPE_LINUX_RESERVED);
        assert_eq!((e6.first_lba, e6.last_lba), (first, last));
        assert_eq!(gpt.last_usable, 8 * 1024 * MIB / SECTOR - 34);
        // Backup header at the card's end parses too.
        let mut tail = vec![0u8; 512];
        f.seek(SeekFrom::Start(8 * 1024 * MIB - 512)).unwrap();
        f.read_exact(&mut tail).unwrap();
        assert_eq!(&tail[0..8], b"EFI PART");
    }

    #[test]
    fn a_foreign_image_is_refused() {
        let mut img = linux_image(1024);
        // Rename entry 1 in place and fix the entries CRC: still refused.
        let at = 2 * 512 + 56;
        img[at] = b'x';
        let crc = crc32(&img[2 * 512..2 * 512 + 128 * 128]);
        img[512 + 88..512 + 92].copy_from_slice(&crc.to_le_bytes());
        img[512 + 16..512 + 20].copy_from_slice(&[0; 4]);
        let hcrc = crc32(&img[512..512 + 92]);
        img[512 + 16..512 + 20].copy_from_slice(&hcrc.to_le_bytes());
        let mut cur = Cursor::new(img);
        let gpt = read_gpt(&mut cur).unwrap();
        assert!(check_linux_image(&gpt).is_err());
    }

    #[test]
    fn the_reserved_type_is_the_one_d60firstboot_looks_for() {
        // 8da63339-0007-60c0-c436-083ac8230908 in GPT byte order.
        assert_eq!(
            TYPE_LINUX_RESERVED,
            [
                0x39, 0x33, 0xa6, 0x8d, 0x07, 0x00, 0xc0, 0x60, 0xc4, 0x36, 0x08, 0x3a, 0xc8, 0x23,
                0x09, 0x08
            ]
        );
    }

    #[test]
    fn finalize_adopts_an_old_library_and_randomizes_pinned_guids() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let card = d.path().join("card.img");
        let mut img = linux_image(1024);
        // Pin the disk GUID and entry 1's unique GUID (version 5).
        img[512 + 56 + 7] = 0x50;
        img[2 * 512 + 16 + 7] = 0x50;
        let crc = crc32(&img[2 * 512..2 * 512 + 128 * 128]);
        img[512 + 88..512 + 92].copy_from_slice(&crc.to_le_bytes());
        img[512 + 16..512 + 20].copy_from_slice(&[0; 4]);
        let hcrc = crc32(&img[512..512 + 92]);
        img[512 + 16..512 + 20].copy_from_slice(&hcrc.to_le_bytes());
        std::fs::write(&card, &img).unwrap();
        let mut f = std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open(&card)
            .unwrap();
        f.set_len(8 * 1024 * MIB).unwrap();
        // A complete exFAT where games will go (915 MiB).
        let games = 915 * MIB;
        old_library(&mut f, games, 1024 * MIB);
        let end = 8 * 1024 * MIB / SECTOR - 34;
        let library = kept_library(&mut f, games / SECTOR, end).unwrap();
        let (first, last, adopted) = finalize_linux_card(&mut f, 8 * 1024 * MIB, library).unwrap();
        assert!(adopted);
        assert_eq!(first, games / SECTOR);
        assert_eq!(last, first + 1024 * MIB / SECTOR - 1);
        let gpt = read_gpt(&mut f).unwrap();
        assert_eq!(gpt.entries[5].type_guid, TYPE_BASIC_DATA);
        assert_eq!(gpt.disk_guid[7] >> 4, 4, "pinned disk GUID randomized");
        assert_eq!(
            gpt.entries[0].unique_guid[7] >> 4,
            4,
            "pinned entry GUID randomized"
        );
    }

    fn rep() -> Reporter {
        Reporter::new(std::sync::Arc::new(crate::events::MemorySink::default()))
    }

    /// An old library of `bytes` at byte `at`: an exFAT boot sector, and a
    /// root directory with its bitmap and up-case entries.
    fn old_library(f: &mut File, at: u64, bytes: u64) {
        let mut boot = [0u8; 512];
        boot[3..11].copy_from_slice(b"EXFAT   ");
        boot[72..80].copy_from_slice(&(bytes / SECTOR).to_le_bytes());
        boot[88..92].copy_from_slice(&2048u32.to_le_bytes()); // heap, sectors
        boot[96..100].copy_from_slice(&2u32.to_le_bytes()); // root cluster
        boot[108] = 9; // 512-byte sectors
        boot[109] = 3; // 8 sectors per cluster
        boot[510] = 0x55;
        boot[511] = 0xaa;
        f.seek(SeekFrom::Start(at)).unwrap();
        f.write_all(&boot).unwrap();
        f.seek(SeekFrom::Start(at + 2048 * SECTOR)).unwrap();
        let mut dir = [0u8; 64];
        dir[0] = 0x81;
        dir[32] = 0x82;
        f.write_all(&dir).unwrap();
    }

    /// The boot sector Windows' format writes for a FAT32.
    pub(crate) fn fat32_boot() -> [u8; 512] {
        let mut b = [0u8; 512];
        b[..11].copy_from_slice(b"\xeb\x58\x90MSDOS5.0");
        b[11..13].copy_from_slice(&512u16.to_le_bytes());
        b[13] = 32; // sectors per cluster
        b[14..16].copy_from_slice(&32u16.to_le_bytes()); // reserved sectors
        b[16] = 2; // FATs
        b[82..90].copy_from_slice(b"FAT32   ");
        b[510] = 0x55;
        b[511] = 0xaa;
        b
    }

    /// The first 2 KiB of an ext2/3/4: an empty boot block and the
    /// superblock that block group `group` keeps.
    fn ext_start(group: u16) -> [u8; 2048] {
        let mut b = [0u8; 2048];
        b[1080..1082].copy_from_slice(&0xef53u16.to_le_bytes());
        b[1114..1116].copy_from_slice(&group.to_le_bytes());
        b
    }

    /// A 1 MiB disk with `start` at sector 8, and what is found there with
    /// sector 2000 the last usable one.
    fn probe_at_8(start: &[u8]) -> Option<u64> {
        let mut disk = vec![0u8; MIB as usize];
        disk[8 * 512..8 * 512 + start.len()].copy_from_slice(start);
        probe_library(&mut Cursor::new(disk), 8, 2000).unwrap()
    }

    /// The kinds D60firstboot keeps beside exFAT, to the last usable sector.
    #[test]
    fn a_fat_or_ext_library_is_found_to_the_last_usable_sector() {
        assert_eq!(probe_at_8(&fat32_boot()), Some(1993));
        // A small FAT16 of another tool: the long jump, one FAT.
        let mut fat16 = fat32_boot();
        fat16[0] = 0xe9;
        fat16[13] = 1;
        fat16[14] = 1;
        fat16[16] = 1;
        fat16[82..90].fill(0);
        assert_eq!(probe_at_8(&fat16), Some(1993));
        assert_eq!(probe_at_8(&ext_start(0)), Some(1993));
    }

    /// What D60firstboot formats is not adopted: as basic data it would
    /// never be formatted, and never be a games drive.
    #[test]
    fn what_is_no_library_is_not_adopted() {
        assert_eq!(probe_at_8(&[]), None);
        // A copy of the superblock of an older, larger ext4.
        assert_eq!(probe_at_8(&ext_start(3)), None);
        // NTFS: a jump and a sector size, but no reserved sectors or FATs.
        let mut ntfs = fat32_boot();
        ntfs[3..11].copy_from_slice(b"NTFS    ");
        ntfs[14..17].fill(0);
        assert_eq!(probe_at_8(&ntfs), None);
        // An exFAT whose format was cut before its root directory.
        let mut torn = [0u8; 512];
        torn[..11].copy_from_slice(b"\xeb\x76\x90EXFAT   ");
        torn[72..80].copy_from_slice(&1000u64.to_le_bytes());
        torn[88..92].copy_from_slice(&100u32.to_le_bytes());
        torn[96..100].copy_from_slice(&2u32.to_le_bytes());
        torn[108] = 9;
        torn[109] = 3;
        torn[510] = 0x55;
        torn[511] = 0xaa;
        assert_eq!(probe_at_8(&torn), None);
        // Each field of a FAT's boot sector, wrong by itself.
        for (what, at, value) in [
            ("no jump", 0, 0),
            ("768-byte sectors", 12, 3),
            ("no sectors per cluster", 13, 0),
            ("three sectors per cluster", 13, 3),
            ("no reserved sectors", 14, 0),
            ("no FAT", 16, 0),
            ("three FATs", 16, 3),
            ("no signature", 511, 0),
        ] {
            let mut b = fat32_boot();
            b[at] = value;
            assert_eq!(probe_at_8(&b), None, "{what}");
        }
    }

    /// A complete exFAT is looked for first and keeps its own extent, also
    /// over what an older ext4 left in its third sector.
    #[test]
    fn an_exfat_library_keeps_its_own_extent() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let mut disk = card_with(d.path(), &[], 4 * MIB);
        disk.seek(SeekFrom::Start(8 * SECTOR)).unwrap();
        disk.write_all(&ext_start(0)).unwrap();
        old_library(&mut disk, 8 * SECTOR, 2 * MIB);
        assert_eq!(probe_library(&mut disk, 8, 8000).unwrap(), Some(4096));
    }

    /// A card that cannot be read past its first sector there is refused,
    /// never taken for one without a library.
    #[test]
    fn an_unreadable_start_is_refused_not_taken_for_empty() {
        let mut disk = Cursor::new(vec![0u8; 10 * 512]);
        let err = kept_library(&mut disk, 8, 2000).unwrap_err();
        assert_eq!(
            crate::error::code_of(&err).0,
            Code::DriveProtected,
            "{err:#}"
        );
    }

    /// End to end: the synthetic image (whose protective MBR covers the
    /// image, CHS and all, as genimage writes it) onto a larger card
    /// file. The read-back must accept the sector 0 and GPT finalize
    /// rewrote, and refuse nothing else.
    #[test]
    fn write_linux_card_end_to_end() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let mut img = linux_image_sized(12, [1, 2, 4, 2, 1]);
        // genimage's protective entry: CHS filled, start 1, size the image.
        img[446 + 1] = 0x00;
        img[446 + 2] = 0x02;
        img[446 + 3] = 0x00;
        img[446 + 5] = 0xff;
        img[446 + 6] = 0xff;
        img[446 + 7] = 0xff;
        img[446 + 8..446 + 12].copy_from_slice(&1u32.to_le_bytes());
        let cover = (12 * MIB / SECTOR - 1) as u32;
        img[446 + 12..446 + 16].copy_from_slice(&cover.to_le_bytes());
        // Boot code the read-back must still compare.
        img[..446].copy_from_slice(&[0x5a; 446]);
        let sha = crate::util::sha256_hex(&img);
        let image_path = d.path().join("image.img");
        std::fs::write(&image_path, &img).unwrap();
        let card_path = d.path().join("card.img");
        let card = std::fs::File::create(&card_path).unwrap();
        card.set_len(128 * MIB).unwrap();
        drop(card);
        let mut image = File::open(&image_path).unwrap();
        let mut disk = std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open(&card_path)
            .unwrap();
        // Upper-case expected hash is accepted.
        let r = write_linux_card(
            &mut image,
            &mut disk,
            128 * MIB,
            Some(&sha.to_ascii_uppercase()),
            &|| Ok(()),
            &rep(),
        )
        .unwrap();
        assert_eq!(r.image_sha256, sha);
        assert_eq!(r.image_bytes, 12 * MIB);
        assert!(!r.games_adopted);
        let gpt = read_gpt(&mut disk).unwrap();
        assert_eq!(gpt.entries[5].name, "games");
        assert_eq!(gpt.entries[5].type_guid, TYPE_LINUX_RESERVED);
        // Sector 0 now covers the card, boot code kept.
        let mut mbr = [0u8; 512];
        disk.seek(SeekFrom::Start(0)).unwrap();
        disk.read_exact(&mut mbr).unwrap();
        assert_eq!(&mbr[..446], &[0x5a; 446]);
        assert_eq!(mbr[446 + 4], 0xee);
        let cover = u32::from_le_bytes(mbr[446 + 12..446 + 16].try_into().unwrap());
        assert_eq!(cover as u64, 128 * MIB / SECTOR - 1);
    }

    /// A wrong expected hash refuses before the card is touched.
    #[test]
    fn write_linux_card_refuses_a_wrong_expected_hash_before_erasing() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let img = linux_image_sized(12, [1, 2, 4, 2, 1]);
        let image_path = d.path().join("image.img");
        std::fs::write(&image_path, &img).unwrap();
        let card_path = d.path().join("card.img");
        std::fs::write(&card_path, vec![0xa5; MIB as usize]).unwrap();
        let card = std::fs::OpenOptions::new()
            .write(true)
            .open(&card_path)
            .unwrap();
        card.set_len(128 * MIB).unwrap();
        drop(card);
        let mut image = File::open(&image_path).unwrap();
        let mut disk = std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open(&card_path)
            .unwrap();
        let err = write_linux_card(
            &mut image,
            &mut disk,
            128 * MIB,
            Some(&"0".repeat(64)),
            &|| Ok(()),
            &rep(),
        )
        .unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::HashMismatch);
        // The card still holds its sentinel, byte for byte.
        let mut head = vec![0u8; MIB as usize];
        disk.seek(SeekFrom::Start(0)).unwrap();
        disk.read_exact(&mut head).unwrap();
        assert!(head.iter().all(|&b| b == 0xa5));
        // A malformed expected hash is bad input, also before erasing.
        let err = check_image_sha256(&mut image, "not-a-hash", &rep()).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadInput);
    }

    #[test]
    fn a_bad_crc_is_refused() {
        let mut img = linux_image_sized(12, [1, 2, 4, 2, 1]);
        img[2 * 512 + 100] ^= 0xff;
        let mut cur = Cursor::new(img);
        assert!(read_gpt(&mut cur).is_err());
    }

    #[test]
    fn confirm_serial_binds_the_checked_drive() {
        let target = |serial: Option<&str>| Target {
            size: 4096,
            is_file: false,
            serial: serial.map(str::to_string),
            seq: None,
        };
        // Not binding (a first check): anything passes.
        assert!(check_confirm_serial(&target(Some("ABC")), None).is_ok());
        assert!(check_confirm_serial(&target(None), None).is_ok());
        // The checked serial, still there: passes. A same-size swap
        // (another serial, or none where one was reported): refused.
        assert!(check_confirm_serial(&target(Some("ABC")), Some("ABC")).is_ok());
        assert!(check_confirm_serial(&target(Some("XYZ")), Some("ABC")).is_err());
        assert!(check_confirm_serial(&target(None), Some("ABC")).is_err());
        // The check reported no serial: still none passes, one
        // appearing (a different drive) is refused.
        assert!(check_confirm_serial(&target(None), Some("")).is_ok());
        assert!(check_confirm_serial(&target(Some("ABC")), Some("")).is_err());
    }

    /// Two cards in one USB reader: the same size and the reader's serial.
    #[test]
    fn confirm_seq_refuses_a_card_swapped_in_the_same_reader() {
        let target = |seq: Option<&str>| Target {
            size: 4096,
            is_file: false,
            serial: Some("READER".to_string()),
            seq: seq.map(str::to_string),
        };
        check_confirm_serial(&target(Some("24")), Some("READER")).unwrap();
        let err = check_confirm_seq(&target(Some("24")), Some("23")).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::DriveChanged);
        // The card that was checked, and a first check.
        assert!(check_confirm_seq(&target(Some("23")), Some("23")).is_ok());
        assert!(check_confirm_seq(&target(Some("23")), None).is_ok());
        // A kernel without the number: still none passes.
        assert!(check_confirm_seq(&target(None), Some("")).is_ok());
        assert!(check_confirm_seq(&target(Some("23")), Some("")).is_err());
        assert!(check_confirm_seq(&target(None), Some("23")).is_err());
    }

    /// A folder is drive_protected on every host, not
    /// unsupported_host on the hosts with no card writer yet: the
    /// refusal happens before the OS split.
    #[test]
    fn a_folder_target_is_drive_protected_on_every_host() {
        let dir = tempfile::tempdir().unwrap();
        let err = check_target(dir.path(), 4096).unwrap_err();
        let code = err.downcast_ref::<EngineError>().map(|e| e.code);
        assert_eq!(code, Some(Code::DriveProtected), "{err}");
        assert!(err.to_string().contains("not a card or USB drive"), "{err}");
    }

    /// A card file of `bytes` holding `image`, opened read/write.
    fn card_with(d: &Path, image: &[u8], bytes: u64) -> File {
        let path = d.join("card.img");
        std::fs::write(&path, image).unwrap();
        let f = std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open(&path)
            .unwrap();
        f.set_len(bytes).unwrap();
        f
    }

    /// A card that does not read back as written is verify_failed, not
    /// internal: here its backup GPT (the card's last sector) is gone,
    /// as on a fake-capacity card that drops writes at its end.
    #[test]
    fn a_card_that_lost_its_backup_gpt_fails_verify() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let img = linux_image_sized(12, [1, 2, 4, 2, 1]);
        let mut disk = card_with(d.path(), &img, 128 * MIB);
        let span = finalize_linux_card(&mut disk, 128 * MIB, None).unwrap();
        let mut image = Cursor::new(img);
        verify_linux_card(&mut image, &mut disk, 12 * MIB, 128 * MIB, span, &rep()).unwrap();
        // A card that ends early (a read error) is verify_failed too.
        let mut head = vec![0u8; 6 * MIB as usize];
        disk.seek(SeekFrom::Start(0)).unwrap();
        disk.read_exact(&mut head).unwrap();
        let mut short = Cursor::new(head);
        let err = verify_linux_card(&mut image, &mut short, 12 * MIB, 128 * MIB, span, &rep())
            .unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::VerifyFailed, "{err:#}");
        disk.seek(SeekFrom::Start(128 * MIB - SECTOR)).unwrap();
        disk.write_all(&[0u8; SECTOR as usize]).unwrap();
        let err = verify_linux_card(&mut image, &mut disk, 12 * MIB, 128 * MIB, span, &rep())
            .unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::VerifyFailed, "{err:#}");
    }

    /// A write cut short leaves no partition table: the card's old one is
    /// cleared first and the image's is written last.
    #[test]
    fn a_write_cut_short_leaves_no_partition_table() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        // The card already holds a finished Thimsy card's tables.
        let img = linux_image_sized(12, [1, 2, 4, 2, 1]);
        let mut disk = card_with(d.path(), &img, 128 * MIB);
        finalize_linux_card(&mut disk, 128 * MIB, None).unwrap();
        assert!(read_gpt(&mut disk).is_ok());
        // An image that ends 4 MiB early (cut off while it was read).
        let mut image = Cursor::new(img[..8 * MIB as usize].to_vec());
        let r = stream_image(
            &mut image,
            &mut disk,
            (12 * MIB, 12 * MIB),
            128 * MIB,
            None,
            &rep(),
        );
        let err = r.unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::WriteFailed, "{err:#}");
        // No primary GPT, no protective MBR, no backup GPT at the end.
        assert!(read_gpt(&mut disk).is_err());
        let mut lba1 = [0u8; 512];
        disk.seek(SeekFrom::Start(SECTOR)).unwrap();
        disk.read_exact(&mut lba1).unwrap();
        assert_ne!(&lba1[0..8], b"EFI PART");
        let mut tail = [0u8; 512];
        disk.seek(SeekFrom::Start(128 * MIB - SECTOR)).unwrap();
        disk.read_exact(&mut tail).unwrap();
        assert_ne!(&tail[0..8], b"EFI PART");
        // The image's second MiB onward was written; its first MiB not.
        let mut second = vec![0u8; MIB as usize];
        disk.seek(SeekFrom::Start(MIB)).unwrap();
        disk.read_exact(&mut second).unwrap();
        assert_eq!(second, img[MIB as usize..2 * MIB as usize]);
    }

    /// The image file and a 128 MiB card with a library from an earlier
    /// card where the image's games drive goes (13 MiB).
    fn image_and_used_card(d: &Path) -> (File, File, String) {
        let img = linux_image_sized(12, [1, 2, 4, 2, 1]);
        let path = d.join("image.img");
        std::fs::write(&path, &img).unwrap();
        let mut disk = card_with(d, &[0xa5; MIB as usize], 128 * MIB);
        old_library(&mut disk, 13 * MIB, 64 * MIB);
        let sha = crate::util::sha256_hex(&img);
        (File::open(&path).unwrap(), disk, sha)
    }

    #[track_caller]
    fn first_mib_untouched(disk: &mut File) {
        let mut head = vec![0u8; MIB as usize];
        disk.seek(SeekFrom::Start(0)).unwrap();
        disk.read_exact(&mut head).unwrap();
        assert!(head.iter().all(|&b| b == 0xa5));
    }

    /// Held from the first byte erased to the last one read back, not while
    /// the image is only read.
    #[test]
    fn the_computer_stays_awake_while_the_card_is_written_and_checked() {
        use crate::awake::test::{held, Span};
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let (mut image, mut disk, sha) = image_and_used_card(d.path());
        let (rep, span) = Span::reporter();
        let unchanged = || {
            assert!(!held());
            Ok(())
        };
        write_linux_card(
            &mut image,
            &mut disk,
            128 * MIB,
            Some(&sha),
            &unchanged,
            &rep,
        )
        .unwrap();
        assert_eq!(span.at("Checking the image"), Some(false));
        for name in ["write_card", "Writing the card", "verify_card"] {
            assert_eq!(span.at(name), Some(true), "{name}");
        }
        assert_eq!(span.at("Checking the card"), Some(true));
        assert!(!held());
    }

    /// The app is gone once the event `at` was sent: a stage, or a progress
    /// label.
    struct AppGoneAt(&'static str);
    impl crate::events::Sink for AppGoneAt {
        fn emit(&self, event: &crate::events::Event) {
            use crate::events::Event;
            let said = match event {
                Event::Stage { stage, .. } => stage,
                Event::Progress { label, .. } => label,
                _ => return,
            };
            if said == self.0 {
                crate::tools::test::PARENT_GONE.with(|g| g.set(true));
            }
        }
    }

    #[test]
    fn a_card_write_whose_app_is_gone_stops_before_the_erase_and_never_after_it() {
        let write = |at: &'static str| {
            let d = tempfile::Builder::new()
                .tempdir_in(env!("CARGO_MANIFEST_DIR"))
                .unwrap();
            let (mut image, mut disk, sha) = image_and_used_card(d.path());
            let rep = Reporter::new(std::sync::Arc::new(AppGoneAt(at)));
            let r = write_linux_card(
                &mut image,
                &mut disk,
                128 * MIB,
                Some(&sha),
                &|| Ok(()),
                &rep,
            );
            crate::tools::test::PARENT_GONE.with(|g| g.set(false));
            (r, disk, d)
        };
        // While the image is checked, for minutes.
        let (r, mut disk, _d) = write("Checking the image");
        let err = r.unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::Cancelled, "{err:#}");
        first_mib_untouched(&mut disk);
        // Once erased: it is written, given its games drive and read back.
        for at in ["Writing the card", "verify_card"] {
            let (r, mut disk, _d) = write(at);
            assert_eq!(r.unwrap().image_bytes, 12 * MIB, "{at}");
            assert_eq!(read_gpt(&mut disk).unwrap().entries[5].name, "games");
        }
    }

    #[test]
    fn a_card_write_that_fails_lets_the_computer_sleep_again() {
        use crate::awake::test::{held, Span};
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let (mut image, _, sha) = image_and_used_card(d.path());
        // Opened for reading only: the first write fails.
        let mut disk = File::open(d.path().join("card.img")).unwrap();
        let (rep, span) = Span::reporter();
        let err = write_linux_card(
            &mut image,
            &mut disk,
            128 * MIB,
            Some(&sha),
            &|| Ok(()),
            &rep,
        )
        .unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::WriteFailed, "{err:#}");
        assert_eq!(span.at("write_card"), Some(true));
        assert!(!held());
    }

    #[test]
    fn a_card_write_refused_before_it_starts_never_asks_to_stay_awake() {
        use crate::awake::test::asked;
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let (mut image, mut disk, _) = image_and_used_card(d.path());
        let other = "0".repeat(64);
        let before = asked();
        write_linux_card(
            &mut image,
            &mut disk,
            128 * MIB,
            Some(&other),
            &|| Ok(()),
            &rep(),
        )
        .unwrap_err();
        assert_eq!(asked(), before);
    }

    /// An old library survives a whole write, and is the games drive.
    #[test]
    fn a_write_keeps_an_old_library() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let (mut image, mut disk, sha) = image_and_used_card(d.path());
        let r = write_linux_card(
            &mut image,
            &mut disk,
            128 * MIB,
            Some(&sha),
            &|| Ok(()),
            &rep(),
        )
        .unwrap();
        assert!(r.games_adopted);
        assert_eq!(r.games_first_lba, 13 * MIB / SECTOR);
        assert_eq!(r.games_bytes, 64 * MIB);
        let gpt = read_gpt(&mut disk).unwrap();
        assert_eq!(gpt.entries[5].type_guid, TYPE_BASIC_DATA);
        let mut boot = [0u8; 512];
        disk.seek(SeekFrom::Start(13 * MIB)).unwrap();
        disk.read_exact(&mut boot).unwrap();
        assert_eq!(&boot[3..11], b"EXFAT   ");
    }

    /// The 12 MiB image with the guard at 13 MiB, where the games drive
    /// goes, and its programs from 20 MiB to its end at 22 MiB.
    pub(crate) fn linux_image_with_programs() -> Vec<u8> {
        let mut img = linux_image_sized(12, [1, 2, 4, 2, 1]);
        img.resize(22 * MIB as usize, 0);
        let at = 13 * MIB as usize;
        let text = b"THIMSYCARD1\nbundle.start=40960\nbundle.size=2097152\nbundle.id=00\n";
        img[at..at + text.len()].copy_from_slice(text);
        for line in img[at + 512..at + GUARD_BYTES as usize].chunks_mut(16) {
            line.copy_from_slice(b"THIMSY NEW CARD\n");
        }
        img[20 * MIB as usize..].fill(0xb7);
        img
    }

    #[test]
    fn the_guard_is_there_whole_or_not_at_all() {
        let img = linux_image_with_programs();
        let gpt = read_gpt(&mut Cursor::new(&img)).unwrap();
        assert!(has_guard(&mut Cursor::new(&img), &gpt).unwrap());
        let at = 13 * MIB as usize;
        for (what, byte) in [
            ("the magic", at),
            ("the first line", at + 512),
            ("the last line", at + GUARD_BYTES as usize - 1),
        ] {
            let mut bad = img.clone();
            bad[byte] ^= 1;
            assert!(!has_guard(&mut Cursor::new(&bad), &gpt).unwrap(), "{what}");
        }
        for end in [12 * MIB, 13 * MIB + GUARD_BYTES - 1] {
            let short = &img[..end as usize];
            assert!(!has_guard(&mut Cursor::new(short), &gpt).unwrap(), "{end}");
        }
    }

    /// A new card gets the image with its programs; one with a library only
    /// the partitions, up to the end of the table's 1 MiB tail.
    #[test]
    fn the_programs_come_onto_a_new_card_and_not_over_a_library() {
        for library in [false, true] {
            let d = tempfile::Builder::new()
                .tempdir_in(env!("CARGO_MANIFEST_DIR"))
                .unwrap();
            let img = linux_image_with_programs();
            let path = d.path().join("image.img");
            std::fs::write(&path, &img).unwrap();
            let used = vec![0xa5; 24 * MIB as usize];
            let mut disk = card_with(d.path(), &used, 128 * MIB);
            if library {
                old_library(&mut disk, 13 * MIB, 64 * MIB);
            }
            let mut before = vec![0u8; 12 * MIB as usize];
            disk.seek(SeekFrom::Start(12 * MIB)).unwrap();
            disk.read_exact(&mut before).unwrap();
            let sha = crate::util::sha256_hex(&img);
            for expected in [None, Some(sha.as_str())] {
                if !library && expected.is_some() {
                    // The first round's guard is no library.
                    assert_eq!(probe_library(&mut disk, 26624, 200_000).unwrap(), None);
                }
                let r = write_linux_card(
                    &mut File::open(&path).unwrap(),
                    &mut disk,
                    128 * MIB,
                    expected,
                    &|| Ok(()),
                    &rep(),
                )
                .unwrap();
                assert_eq!(r.games_adopted, library);
                assert_eq!(r.programs, library.then_some("missing"));
                assert_eq!((r.image_bytes, r.image_sha256), (22 * MIB, sha.clone()));
                let mut after = vec![0u8; 12 * MIB as usize];
                disk.seek(SeekFrom::Start(12 * MIB)).unwrap();
                disk.read_exact(&mut after).unwrap();
                if library {
                    assert!(after == before);
                } else {
                    assert!(after[..10 * MIB as usize] == img[12 * MIB as usize..]);
                    assert!(after[10 * MIB as usize..] == before[10 * MIB as usize..]);
                }
            }
        }
    }

    /// The first start was cut while it copied the programs: entry 6 is still
    /// Linux reserved over a complete exFAT. The card is written whole, and
    /// D60firstboot makes the drive again. Once it is basic data, or on FAT,
    /// it is a library.
    #[test]
    fn a_drive_whose_first_start_was_cut_is_no_library() {
        for (done, fat) in [(false, false), (true, false), (false, true)] {
            let d = tempfile::Builder::new()
                .tempdir_in(env!("CARGO_MANIFEST_DIR"))
                .unwrap();
            let img = linux_image_with_programs();
            let path = d.path().join("image.img");
            std::fs::write(&path, &img).unwrap();
            let mut disk = card_with(d.path(), &img, 128 * MIB);
            let library = done.then_some(64 * MIB / SECTOR);
            finalize_linux_card(&mut disk, 128 * MIB, library).unwrap();
            if fat {
                disk.seek(SeekFrom::Start(13 * MIB)).unwrap();
                disk.write_all(&fat32_boot()).unwrap();
            } else {
                old_library(&mut disk, 13 * MIB, 64 * MIB);
            }
            let r = write_linux_card(
                &mut File::open(&path).unwrap(),
                &mut disk,
                128 * MIB,
                None,
                &|| Ok(()),
                &rep(),
            )
            .unwrap();
            let kept = done || fat;
            assert_eq!(r.games_adopted, kept, "{done} {fat}");
            assert_eq!(r.programs, kept.then_some("missing"));
            let e6 = &read_gpt(&mut disk).unwrap().entries[5];
            assert_eq!(e6.type_guid == TYPE_BASIC_DATA, kept);
            let mut start = [0u8; 11];
            disk.seek(SeekFrom::Start(13 * MIB)).unwrap();
            disk.read_exact(&mut start).unwrap();
            assert_eq!(&start == b"THIMSYCARD1", !kept);
        }
    }

    /// So does one the player formatted on a PC: every byte of it stays, up
    /// to the last usable sector, and the card reads back as written.
    #[test]
    fn a_write_keeps_a_library_on_fat_or_ext4() {
        for start in [&fat32_boot()[..], &ext_start(0)[..]] {
            let d = tempfile::Builder::new()
                .tempdir_in(env!("CARGO_MANIFEST_DIR"))
                .unwrap();
            let img = linux_image_sized(12, [1, 2, 4, 2, 1]);
            let path = d.path().join("image.img");
            std::fs::write(&path, &img).unwrap();
            let mut disk = card_with(d.path(), &[0xa5; MIB as usize], 128 * MIB);
            let last = 128 * MIB / SECTOR - 34;
            disk.seek(SeekFrom::Start(13 * MIB)).unwrap();
            disk.write_all(start).unwrap();
            disk.seek(SeekFrom::Start(last * SECTOR)).unwrap();
            disk.write_all(&[0x77; SECTOR as usize]).unwrap();
            let r = write_linux_card(
                &mut File::open(&path).unwrap(),
                &mut disk,
                128 * MIB,
                None,
                &|| Ok(()),
                &rep(),
            )
            .unwrap();
            assert!(r.games_adopted);
            assert_eq!((r.games_first_lba, r.games_last_lba), (26624, last));
            assert_eq!(r.games_bytes, (last - 26624 + 1) * SECTOR);
            let gpt = read_gpt(&mut disk).unwrap();
            assert_eq!(gpt.entries[5].type_guid, TYPE_BASIC_DATA);
            assert_eq!(gpt.entries[5].last_lba, last);
            let mut kept = vec![0u8; start.len()];
            disk.seek(SeekFrom::Start(13 * MIB)).unwrap();
            disk.read_exact(&mut kept).unwrap();
            assert_eq!(kept, start);
            let mut end = [0u8; SECTOR as usize];
            disk.seek(SeekFrom::Start(last * SECTOR)).unwrap();
            disk.read_exact(&mut end).unwrap();
            assert_eq!(end, [0x77; SECTOR as usize]);
        }
    }

    /// A drive that changed since the check, or whose handle is of another
    /// size than the one confirmed, is refused with every byte in place.
    #[test]
    fn a_drive_that_changed_is_refused_before_erasing() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let (mut image, mut disk, sha) = image_and_used_card(d.path());
        let err = write_linux_card(
            &mut image,
            &mut disk,
            128 * MIB,
            Some(&sha),
            &|| Err(changed(64 * MIB, 128 * MIB)),
            &rep(),
        )
        .unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::DriveChanged, "{err:#}");
        first_mib_untouched(&mut disk);
        for confirmed in [100 * MIB, 256 * MIB] {
            let err = write_linux_card(
                &mut image,
                &mut disk,
                confirmed,
                Some(&sha),
                &|| Ok(()),
                &rep(),
            )
            .unwrap_err();
            assert_eq!(crate::error::code_of(&err).0, Code::DriveChanged, "{err:#}");
            first_mib_untouched(&mut disk);
        }
    }

    /// An image file that changed after it was checked leaves a card with
    /// no partition table, not one that starts from a mix of two images.
    #[test]
    fn an_image_that_changed_while_it_was_written_leaves_no_partition_table() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let img = linux_image_sized(12, [1, 2, 4, 2, 1]);
        let mut disk = card_with(d.path(), &img, 128 * MIB);
        let checked = crate::util::sha256_hex(&img);
        let mut now = img;
        now[5 * MIB as usize] ^= 0xff;
        let err = stream_image(
            &mut Cursor::new(now),
            &mut disk,
            (12 * MIB, 12 * MIB),
            128 * MIB,
            Some(&checked),
            &rep(),
        )
        .unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::WriteFailed, "{err:#}");
        assert!(err.to_string().contains("changed"), "{err}");
        assert!(read_gpt(&mut disk).is_err());
    }

    /// The image the user chose is bad_package when it is not a Thimsy
    /// Linux image, and drive_too_small only for a card too small.
    #[test]
    fn preflight_refusals_carry_their_codes() {
        let code = |r: Result<(u64, u64)>| crate::error::code_of(&r.unwrap_err()).0;
        let img = linux_image_sized(12, [1, 2, 4, 2, 1]);
        let gpt = read_gpt(&mut Cursor::new(img.clone())).unwrap();
        preflight(&gpt, 12 * MIB, 128 * MIB, false).unwrap();
        // Not a whole number of sectors, or empty.
        assert_eq!(
            code(preflight(&gpt, 12 * MIB + 1, 128 * MIB, false)),
            Code::BadInput
        );
        assert_eq!(code(preflight(&gpt, 0, 128 * MIB, false)), Code::BadInput);
        // An entry past the image's end (the file is cut short).
        assert_eq!(
            code(preflight(&gpt, 4 * MIB, 128 * MIB, true)),
            Code::BadPackage
        );
        // The image runs into where the games drive goes (entries end at
        // 11 MiB; the games drive starts 2 MiB later, at 13 MiB), which only
        // one with programs behind its partitions may.
        assert_eq!(
            code(preflight(&gpt, 15 * MIB, 128 * MIB, false)),
            Code::BadPackage
        );
        preflight(&gpt, 15 * MIB, 128 * MIB, true).unwrap();
        // They end before the card's own backup GPT.
        assert_eq!(
            code(preflight(&gpt, 128 * MIB, 128 * MIB, true)),
            Code::DriveTooSmall
        );
        // A card smaller than the image, and one with no room for games.
        assert_eq!(
            code(preflight(&gpt, 12 * MIB, 8 * MIB, false)),
            Code::DriveTooSmall
        );
        assert_eq!(
            code(preflight(&gpt, 12 * MIB, 64 * MIB, false)),
            Code::DriveTooSmall
        );
        // A foreign GPT image, and a file that is no GPT image at all.
        let mut foreign = img.clone();
        foreign[2 * 512 + 56] = b'x';
        let crc = crc32(&foreign[2 * 512..2 * 512 + 128 * 128]);
        foreign[512 + 88..512 + 92].copy_from_slice(&crc.to_le_bytes());
        foreign[512 + 16..512 + 20].copy_from_slice(&[0; 4]);
        let hcrc = crc32(&foreign[512..512 + 92]);
        foreign[512 + 16..512 + 20].copy_from_slice(&hcrc.to_le_bytes());
        let gpt = read_image_gpt(&mut Cursor::new(foreign)).unwrap();
        assert_eq!(
            code(preflight(&gpt, 12 * MIB, 128 * MIB, false)),
            Code::BadPackage
        );
        let err = read_image_gpt(&mut Cursor::new(vec![0u8; MIB as usize])).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadPackage);
        let mut bad_crc = img;
        bad_crc[2 * 512 + 100] ^= 0xff;
        let err = read_image_gpt(&mut Cursor::new(bad_crc)).unwrap_err();
        assert_eq!(crate::error::code_of(&err).0, Code::BadPackage);
    }

    /// Without test hooks a regular file is never a card; with them, a
    /// file of another size than the one confirmed is a changed drive.
    #[test]
    fn check_target_refuses_files_and_unconfirmed_sizes() {
        let d = tempfile::Builder::new()
            .tempdir_in(env!("CARGO_MANIFEST_DIR"))
            .unwrap();
        let path = d.path().join("card.img");
        std::fs::File::create(&path)
            .unwrap()
            .set_len(4 * MIB)
            .unwrap();
        let err = check_target(&path, 8 * MIB).unwrap_err();
        let want = if cfg!(feature = "test-hooks") {
            Code::DriveChanged
        } else {
            Code::DriveProtected
        };
        assert_eq!(crate::error::code_of(&err).0, want, "{err:#}");
        if cfg!(feature = "test-hooks") {
            let t = check_target(&path, 4 * MIB).unwrap();
            assert!(t.is_file);
            assert_eq!(t.size, 4 * MIB);
        } else {
            let err = check_target(&path, 4 * MIB).unwrap_err();
            assert_eq!(crate::error::code_of(&err).0, Code::DriveProtected);
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn whole_disks_and_their_partitions() {
        for name in [
            "sda", "sdab", "vdb", "xvda", "mmcblk0", "mmcblk12", "nvme0n1",
        ] {
            assert!(linux::is_whole_disk(name), "{name}");
        }
        for name in [
            "sda1",
            "sd",
            "mmcblk",
            "mmcblk0p1",
            "nvme0n1p1",
            "nvme0",
            "loop0",
            "dm-0",
        ] {
            assert!(!linux::is_whole_disk(name), "{name}");
        }
        assert!(linux::same_disk("/dev/sda", "sda"));
        assert!(linux::same_disk("/dev/sda2", "sda"));
        assert!(linux::same_disk("/dev/mmcblk0p1", "mmcblk0"));
        assert!(linux::same_disk("/dev/nvme0n1p3", "nvme0n1"));
        assert!(!linux::same_disk("/dev/sdab", "sda"));
        assert!(!linux::same_disk("/dev/mmcblk10p1", "mmcblk1"));
    }

    /// The error a drive that will not open gives, on the check and the
    /// write alike: drive_protected, never internal.
    #[test]
    fn a_drive_that_will_not_open_is_drive_protected() {
        let drive = Path::new("/dev/sdx");
        let denied = std::io::Error::from(std::io::ErrorKind::PermissionDenied);
        let err = open_failed(drive, &denied);
        assert_eq!(err.code, Code::DriveProtected);
        assert!(err.message.contains("/dev/sdx"), "{err}");
        #[cfg(target_os = "linux")]
        {
            // O_EXCL on a disk something took since the check.
            let busy = std::io::Error::from_raw_os_error(libc::EBUSY);
            let err = open_failed(drive, &busy);
            assert_eq!(err.code, Code::DriveProtected);
            assert!(err.message.contains("unmount it first"), "{err}");
        }
    }

    /// `linux::check_facts` over a made-up /sys and /proc: which disks may
    /// be erased. Each test starts from an accepted card and changes one
    /// fact; every refusal has the same code, so its message is checked.
    #[cfg(target_os = "linux")]
    mod disk_facts {
        use super::*;
        use std::path::PathBuf;

        struct Host {
            dir: tempfile::TempDir,
            name: &'static str,
            rdev: u64,
        }

        impl Host {
            fn new(name: &'static str, major: u64, minor: u64) -> Host {
                let host = Host {
                    dir: tempfile::tempdir().unwrap(),
                    name,
                    rdev: linux::makedev(major, minor),
                };
                host.sys("dev", &format!("{major}:{minor}\n"));
                host.sys("ro", "0\n");
                host.sys("queue/logical_block_size", "512\n");
                let root = "22 1 259:2 / / rw,relatime shared:1 - ext4 /dev/nvme0n1p2 rw\n";
                host.proc("self/mountinfo", root);
                host.proc("mounts", "/dev/nvme0n1p2 / ext4 rw,relatime 0 0\n");
                host.proc("swaps", "Filename Type Size Used Priority\n");
                host
            }

            /// An SD card in an MMC slot: not "removable", type SD.
            fn sd_card() -> Host {
                let host = Host::new("mmcblk1", 179, 32);
                host.sys("removable", "0\n");
                host.sys("device/type", "SD\n");
                host.sys("device/cid", "035344534e333247\n");
                host.sys("mmcblk1p1/dev", "179:33\n");
                host
            }

            /// A USB card reader or stick.
            fn usb_drive() -> Host {
                let host = Host::new("sdb", 8, 16);
                host.sys("removable", "1\n");
                host.sys("sdb1/dev", "8:17\n");
                host
            }

            fn write(&self, path: PathBuf, text: &str) {
                std::fs::create_dir_all(path.parent().unwrap()).unwrap();
                std::fs::write(path, text).unwrap();
            }

            fn sys(&self, file: &str, text: &str) {
                let disk = self.dir.path().join("sys/block").join(self.name);
                self.write(disk.join(file), text);
            }

            fn proc(&self, file: &str, text: &str) {
                self.write(self.dir.path().join("proc").join(file), text);
            }

            /// Adds a line to a /proc file.
            fn proc_line(&self, file: &str, line: &str) {
                let path = self.dir.path().join("proc").join(file);
                let text = std::fs::read_to_string(&path).unwrap();
                std::fs::write(path, format!("{text}{line}\n")).unwrap();
            }

            fn remove(&self, file: &str) {
                let disk = self.dir.path().join("sys/block").join(self.name);
                std::fs::remove_file(disk.join(file)).unwrap();
            }

            fn check(&self) -> Result<Option<String>> {
                let (sys, proc) = (self.dir.path().join("sys"), self.dir.path().join("proc"));
                linux::check_facts(&sys, &proc, self.name, self.rdev)
            }

            #[track_caller]
            fn refused(&self, why: &str) {
                let err = self.check().unwrap_err();
                assert_eq!(crate::error::code_of(&err).0, Code::DriveProtected);
                assert!(err.to_string().contains(why), "{err}");
            }
        }

        #[test]
        fn an_sd_card_in_an_mmc_slot_is_accepted_with_its_cid() {
            let serial = Host::sd_card().check().unwrap();
            assert_eq!(serial.as_deref(), Some("035344534e333247"));
        }

        #[test]
        fn a_removable_usb_drive_is_accepted_with_the_identity_it_has() {
            let host = Host::usb_drive();
            // Nothing reported: no identity, still accepted.
            assert_eq!(host.check().unwrap(), None);
            host.sys("device/wwid", "naa.5001\n");
            assert_eq!(host.check().unwrap().as_deref(), Some("naa.5001"));
            // An empty serial is no serial: the wwid is still asked.
            host.sys("device/serial", " \n");
            assert_eq!(host.check().unwrap().as_deref(), Some("naa.5001"));
            host.sys("device/serial", "ABC123\n");
            assert_eq!(host.check().unwrap().as_deref(), Some("ABC123"));
        }

        #[test]
        fn the_disks_sequence_number_is_read_where_the_kernel_has_it() {
            let host = Host::usb_drive();
            let sys = host.dir.path().join("sys");
            assert_eq!(linux::disk_seq(&sys, "sdb"), None);
            host.sys("diskseq", "23\n");
            assert_eq!(linux::disk_seq(&sys, "sdb").as_deref(), Some("23"));
        }

        #[test]
        fn a_partition_is_refused() {
            let host = Host::usb_drive();
            let (sys, proc) = (host.dir.path().join("sys"), host.dir.path().join("proc"));
            let err = linux::check_facts(&sys, &proc, "sdb1", 0).unwrap_err();
            assert!(err.to_string().contains("is a partition"), "{err}");
        }

        #[test]
        fn a_node_that_borrows_another_disks_name_is_refused() {
            let mut host = Host::usb_drive();
            host.rdev = linux::makedev(8, 0);
            host.refused("does not name the drive");
            // sysfs that names no device number proves nothing.
            let host = Host::usb_drive();
            host.remove("dev");
            host.refused("does not name the drive");
        }

        #[test]
        fn device_numbers_are_encoded_as_the_kernel_does() {
            assert_eq!(linux::makedev(8, 0), 0x800);
            assert_eq!(linux::makedev(259, 300), 0x11_032c);
            let host = Host::new("nvme1n1", 259, 300);
            host.sys("removable", "1\n");
            host.check().unwrap();
        }

        #[test]
        fn a_mounted_partition_is_refused_whatever_names_it() {
            // By its number: /proc/mounts names it by uuid.
            let host = Host::usb_drive();
            let mount = "90 22 8:17 / /media/u/CARD rw - exfat /dev/disk/by-uuid/1234-ABCD rw";
            host.proc_line("self/mountinfo", mount);
            host.proc_line(
                "mounts",
                "/dev/disk/by-uuid/1234-ABCD /media/u/CARD exfat rw 0 0",
            );
            host.refused("in use; unmount");
            // By its name alone.
            let host = Host::usb_drive();
            host.proc_line("mounts", "/dev/sdb1 /media/u/CARD exfat rw 0 0");
            host.refused("in use; unmount");
            // The whole disk, mounted without a partition table.
            let host = Host::usb_drive();
            host.proc_line("self/mountinfo", "90 22 8:16 / /mnt rw - vfat /dev/sdb rw");
            host.refused("in use; unmount");
        }

        #[test]
        fn the_disk_holding_the_root_is_named_as_such() {
            // An ordinary root, by its number.
            let host = Host::usb_drive();
            host.proc("self/mountinfo", "22 1 8:17 / / rw - ext4 /dev/sdb1 rw\n");
            host.refused("starts from");
            // A btrfs root: an anonymous number, only its name says which.
            let host = Host::usb_drive();
            let root = "22 1 0:25 /@ / rw - btrfs /dev/sdb1 rw\n";
            host.proc("self/mountinfo", root);
            host.proc("mounts", "/dev/sdb1 / btrfs rw 0 0\n");
            host.refused("starts from");
        }

        #[test]
        fn another_disks_mount_and_swap_do_not_refuse_this_one() {
            let host = Host::sd_card();
            host.proc_line("self/mountinfo", "91 22 179:161 / /mnt rw - ext4 x rw");
            host.proc_line("mounts", "/dev/mmcblk10p1 /mnt ext4 rw 0 0");
            host.proc_line("swaps", "/dev/mmcblk10p2 partition 1 0 -2");
            host.check().unwrap();
        }

        #[test]
        fn swap_and_holders_are_refused() {
            let host = Host::usb_drive();
            host.proc_line("swaps", "/dev/sdb1 partition 1000 0 -2");
            host.refused("as swap");
            for held in ["holders/dm-0/dev", "sdb1/holders/md0/dev"] {
                let host = Host::usb_drive();
                host.sys(held, "253:0\n");
                host.refused("encryption, RAID or LVM");
            }
        }

        #[test]
        fn the_computers_own_storage_is_refused() {
            // eMMC, even one that calls itself removable.
            for removable in ["0\n", "1\n"] {
                let host = Host::sd_card();
                host.sys("device/type", "MMC\n");
                host.sys("removable", removable);
                host.refused("fixed internal disk");
            }
            let host = Host::usb_drive();
            host.sys("removable", "0\n");
            host.refused("fixed internal disk");
        }

        #[test]
        fn other_sector_sizes_and_read_only_cards_are_refused() {
            let host = Host::usb_drive();
            host.sys("queue/logical_block_size", "4096\n");
            host.refused("512-byte sectors");
            host.remove("queue/logical_block_size");
            host.refused("512-byte sectors");
            let host = Host::sd_card();
            host.sys("ro", "1\n");
            host.refused("read-only");
        }
    }
}
