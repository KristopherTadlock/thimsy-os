// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What a place on the disk holds, by the first bytes there. The installer makes the same tests, in its sdcard.rs:
//! change both together.

/// There are fewer bytes than the answer needs.
#[derive(Debug, PartialEq, Eq)]
pub struct TooShort;

/// The little-endian number of `N` bytes at `at`.
fn number<const N: usize>(bytes: &[u8], at: usize) -> Result<u64, TooShort> {
    let bytes = bytes.get(at..at + N).ok_or(TooShort)?;
    Ok(bytes
        .iter()
        .rev()
        .fold(0, |n, byte| n << 8 | u64::from(*byte)))
}

/// An exFAT's boot sector.
#[derive(Debug, PartialEq, Eq)]
pub struct ExFat {
    /// VolumeLength, in sectors of its own
    pub length: u64,
    /// Its sectors' bytes, as a power of two
    pub shift: u32,
    /// The first sector of its clusters
    pub heap: u64,
    /// The first sector of its root directory
    pub root: u64,
    /// Bytes in a cluster
    pub cluster: u64,
}

/// None when there is none: no signature, or fields that no exFAT has.
pub fn exfat(boot: &[u8]) -> Result<Option<ExFat>, TooShort> {
    if boot.get(3..11).ok_or(TooShort)? != b"EXFAT   " || number::<2>(boot, 510)? != 0xaa55 {
        return Ok(None);
    }
    let length = number::<8>(boot, 72)?;
    let heap = number::<4>(boot, 88)?;
    let root_cluster = number::<4>(boot, 96)?;
    let shift = u32::from(boot[108]);
    let cluster_shift = u32::from(boot[109]);
    if !(9..=12).contains(&shift)
        || shift + cluster_shift > 25
        || root_cluster < 2
        || i64::try_from(length).is_err()
    {
        return Ok(None);
    }
    let root = heap + ((root_cluster - 2) << cluster_shift);
    Ok((root < length).then_some(ExFat {
        length,
        shift,
        heap,
        root,
        cluster: 1 << (shift + cluster_shift),
    }))
}

/// The volume's label, "" for none, by the start of its root directory: ASCII as it is, any other character as '?'.
/// None when the directory has no allocation bitmap or no up-case table: a format that was cut before it wrote them.
pub fn exfat_label(directory: &[u8]) -> Result<Option<String>, TooShort> {
    if directory.len() < 32 {
        return Err(TooShort);
    }
    let (mut bitmap, mut upcase) = (false, false);
    let mut label = String::new();
    for entry in directory.chunks_exact(32) {
        match entry[0] {
            0 => break, // the end of the directory
            0x81 => bitmap = true,
            0x82 => upcase = true,
            0x83 => {
                let characters = entry[2..]
                    .chunks_exact(2)
                    .take(usize::from(entry[1]).min(11));
                label = characters
                    .map(|unit| match unit {
                        [c @ b' '..=b'~', 0] => char::from(*c),
                        _ => '?',
                    })
                    .collect();
            }
            _ => {}
        }
    }
    Ok((bitmap && upcase).then_some(label))
}

/// A FAT or an ext2/3/4, the kinds that thimsy-session mounts beside exFAT, by the fields that it looks at, in the
/// first 2 KiB. None for anything else.
pub fn other(start: &[u8]) -> Result<Option<&'static str>, TooShort> {
    // ext: the superblock at 1024, its magic at 56. The block group number at 90 is 0 in the first superblock only: a
    // copy that an older, larger ext4 left in the middle of the card is no filesystem's start.
    if number::<2>(start, 1024 + 56)? == 0xef53 && number::<2>(start, 1024 + 90)? == 0 {
        return Ok(Some("an ext4"));
    }
    // FAT: 55 AA, a jump, the sector size, sectors per cluster (a power of two), reserved sectors and one or two FATs.
    // exFAT has zeros there.
    let is_fat = number::<2>(start, 510)? == 0xaa55
        && matches!(start[0], 0xeb | 0xe9)
        && matches!(number::<2>(start, 11)?, 512 | 1024 | 2048 | 4096)
        && start[13].is_power_of_two()
        && number::<2>(start, 14)? > 0
        && matches!(start[16], 1 | 2);
    Ok(is_fat.then_some("a FAT"))
}

/// The volume's id as thimsy-session names its folder (/storage/ID; VolumePolicy's volumeIdFor, Blkid's serial4x4): the
/// boot sector's VolumeSerialNumber as XXXX-XXXX.
pub fn exfat_id(boot: &[u8]) -> Option<String> {
    let serial = number::<4>(boot, 100).ok().filter(|n| *n != 0)?;
    Some(format!("{:04X}-{:04X}", serial >> 16, serial & 0xffff))
}
