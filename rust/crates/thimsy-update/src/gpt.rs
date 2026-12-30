// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The card's GPT, read and written whole (UEFI 2.10, section 5.3): the primary header at LBA 1 and its entry array, the
//! backup entry array and the backup header in the disk's last sectors, each with its CRC-32. [`Gpt::load`] takes the
//! primary when its header and array check out, else the backup (as U-Boot does, and the kernel with the `gpt` argument
//! that fit.py gives it). [`Gpt::save`] writes first the copy that is not in use, flushes, reads it back, and then the
//! other one: the backup first when [`Gpt::load`] took the primary, the primary first when it took the backup. So a power
//! cut always leaves one good copy, and both readers then see the old table or the new one.

use crate::bytes::{get16, get32, get64, put32, put64};
use crate::disk::Disk;
use crate::hash::crc32;

const SIGNATURE: &[u8; 8] = b"EFI PART";
const REVISION: u32 = 0x0001_0000;
const HEADER_SIZE: usize = 92;
const NAME_UNITS: usize = 36;
/// The least an entry takes, and what one has a meaning for.
const ENTRY_SIZE: usize = 128;

/// As stored on disk: the first three fields little-endian, the last two as written.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Guid(pub [u8; 16]);

impl Guid {
    /// From the canonical text's hex digits, as one number.
    pub const fn new(text: u128) -> Self {
        let b = text.to_be_bytes();
        Self([
            b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13],
            b[14], b[15],
        ])
    }

    fn at(bytes: &[u8], at: usize) -> Self {
        Self(std::array::from_fn(|i| bytes[at + i]))
    }

    pub fn is_zero(self) -> bool {
        self == Self::default()
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Entry {
    /// All zero: an unused entry.
    pub kind: Guid,
    pub unique: Guid,
    pub first: u64,
    /// Inclusive.
    pub last: u64,
    pub attributes: u64,
    /// ASCII, as Thimsy's names are; another character of another system's entry is read, and so written back, as "?".
    pub name: String,
}

impl Entry {
    pub fn used(&self) -> bool {
        !self.kind.is_zero()
    }

    pub fn sectors(&self) -> u64 {
        match self.last.checked_sub(self.first) {
            Some(more) if self.used() => more.checked_add(1).unwrap_or(0),
            _ => 0,
        }
    }

    fn decode(e: &[u8]) -> Self {
        Self {
            kind: Guid::at(e, 0),
            unique: Guid::at(e, 16),
            first: get64(e, 32),
            last: get64(e, 40),
            attributes: get64(e, 48),
            name: (0..NAME_UNITS)
                .map(|k| get16(e, 56 + 2 * k))
                .take_while(|unit| *unit != 0)
                .map(|unit| {
                    u8::try_from(unit)
                        .ok()
                        .filter(u8::is_ascii)
                        .map_or('?', char::from)
                })
                .collect(),
        }
    }

    fn encode(&self, e: &mut [u8]) {
        e[..16].copy_from_slice(&self.kind.0);
        e[16..32].copy_from_slice(&self.unique.0);
        put64(e, 32, self.first);
        put64(e, 40, self.last);
        put64(e, 48, self.attributes);
        for (k, c) in self.name.bytes().take(NAME_UNITS).enumerate() {
            e[56 + 2 * k] = c;
        }
    }
}

/// One copy of the table, as its header has it.
struct Copy {
    first_usable: u64,
    last_usable: u64,
    disk: Guid,
    entries_lba: u64,
    entries_crc: u32,
    entry_size: usize,
    entries: Vec<Entry>,
}

impl Copy {
    fn read(disk: &Disk, lba: u64) -> Result<Self, String> {
        let sector_size = disk.sector_size() as usize;
        let mut h = vec![0; sector_size];
        disk.read(disk.at(lba), &mut h)?;
        if h[..8] != *SIGNATURE {
            return Err(format!("no GPT header at LBA {lba}"));
        }
        let size = get32(&h, 12) as usize;
        if get32(&h, 8) != REVISION || !(HEADER_SIZE..=sector_size).contains(&size) {
            return Err(format!("an unknown GPT header at LBA {lba}"));
        }
        let crc = get32(&h, 16);
        put32(&mut h, 16, 0);
        if crc32(&h[..size]) != crc {
            return Err(format!("the GPT header at LBA {lba} fails its CRC"));
        }
        let (count, entry_size) = (get32(&h, 80) as usize, get32(&h, 84) as usize);
        if get64(&h, 24) != lba
            || !(ENTRY_SIZE..=4096).contains(&entry_size)
            || !entry_size.is_multiple_of(8)
            || !(1..=1024).contains(&count)
        {
            return Err(format!("a GPT header with impossible fields at LBA {lba}"));
        }
        let entries_lba = get64(&h, 72);
        let mut array = vec![0; (count * entry_size).next_multiple_of(sector_size)];
        disk.read(disk.at(entries_lba), &mut array)?;
        array.truncate(count * entry_size);
        let entries_crc = get32(&h, 88);
        if crc32(&array) != entries_crc {
            return Err(format!(
                "the GPT entry array of the header at LBA {lba} fails its CRC"
            ));
        }
        Ok(Self {
            first_usable: get64(&h, 40),
            last_usable: get64(&h, 48),
            disk: Guid::at(&h, 56),
            entries_lba,
            entries_crc,
            entry_size,
            entries: array.chunks_exact(entry_size).map(Entry::decode).collect(),
        })
    }
}

#[derive(Clone)]
pub struct Gpt {
    /// Entry 1 is the first (as U-Boot's "mmc 1:3" and the kernel's p3 count): [`Gpt::entry`].
    entries: Vec<Entry>,
    entry_size: usize,
    sector_size: u32,
    disk_sectors: u64,
    first_usable: u64,
    last_usable: u64,
    primary_entries: u64,
    backup_entries: u64,
    disk: Guid,
    loaded_crc: u32,
    from_backup: bool,
}

impl Gpt {
    /// An error when neither copy is valid.
    pub fn load(disk: &Disk) -> Result<Self, String> {
        let (sector_size, disk_sectors) = (disk.sector_size(), disk.sectors());
        if disk_sectors < 68 {
            return Err(format!("{} is too small for a GPT", disk.name()));
        }
        let (copy, from_backup) = match Copy::read(disk, 1) {
            Ok(copy) => (copy, false),
            Err(primary) => match Copy::read(disk, disk_sectors - 1) {
                Ok(copy) => (copy, true),
                Err(backup) => return Err(format!("{primary}; backup: {backup}")),
            },
        };
        let array = (copy.entries.len() * copy.entry_size).div_ceil(sector_size as usize) as u64;
        Ok(Self {
            entry_size: copy.entry_size,
            sector_size,
            disk_sectors,
            first_usable: copy.first_usable,
            last_usable: copy.last_usable,
            primary_entries: if from_backup { 2 } else { copy.entries_lba },
            backup_entries: (disk_sectors - 1)
                .checked_sub(array)
                .ok_or_else(|| format!("{} is too small for its GPT", disk.name()))?,
            disk: copy.disk,
            loaded_crc: copy.entries_crc,
            from_backup,
            entries: copy.entries,
        })
    }

    fn encode_header(&self, lba: u64, other: u64, entries: u64, crc: u32) -> Vec<u8> {
        let mut h = vec![0; self.sector_size as usize];
        h[..8].copy_from_slice(SIGNATURE);
        put32(&mut h, 8, REVISION);
        put32(&mut h, 12, HEADER_SIZE as u32);
        put64(&mut h, 24, lba);
        put64(&mut h, 32, other);
        put64(&mut h, 40, self.first_usable);
        put64(&mut h, 48, self.last_usable);
        h[56..72].copy_from_slice(&self.disk.0);
        put64(&mut h, 72, entries);
        put32(&mut h, 80, self.entries.len() as u32);
        put32(&mut h, 84, self.entry_size as u32);
        put32(&mut h, 88, crc);
        let crc = crc32(&h[..HEADER_SIZE]);
        put32(&mut h, 16, crc);
        h
    }

    /// Writes both copies (see above). The header's fields are kept; the CRCs are computed.
    pub fn save(&self, disk: &Disk) -> Result<(), String> {
        if disk.sector_size() != self.sector_size || disk.sectors() != self.disk_sectors {
            return Err("the GPT was read from another disk".into());
        }
        let mut array = vec![0; self.entries.len() * self.entry_size];
        for (entry, e) in self
            .entries
            .iter()
            .zip(array.chunks_exact_mut(self.entry_size))
        {
            if entry.used() {
                entry.encode(e);
            }
        }
        let crc = crc32(&array);
        array.resize(array.len().next_multiple_of(self.sector_size as usize), 0);
        let last = self.disk_sectors - 1;
        let mut copies = [
            (last, 1, self.backup_entries),
            (1, last, self.primary_entries),
        ];
        if self.from_backup {
            copies.reverse();
        }
        for (lba, other, entries) in copies {
            disk.write(disk.at(entries), &array)?;
            disk.write(disk.at(lba), &self.encode_header(lba, other, entries, crc))?;
            disk.flush()?;
            if Copy::read(disk, lba)?.entries_crc != crc {
                return Err("the partition table reads back different".into());
            }
        }
        Ok(())
    }

    /// Whether the copy that [`Gpt::load`] did not take is good and holds the same entries. For a table that is not
    /// changed yet.
    pub fn other_copy_same(&self, disk: &Disk) -> bool {
        let lba = if self.from_backup {
            1
        } else {
            self.disk_sectors - 1
        };
        Copy::read(disk, lba).is_ok_and(|copy| copy.entries_crc == self.loaded_crc)
    }

    /// The copy that was read was the backup: the primary was damaged.
    pub fn from_backup(&self) -> bool {
        self.from_backup
    }

    pub fn disk_guid(&self) -> Guid {
        self.disk
    }

    pub fn sector_size(&self) -> u32 {
        self.sector_size
    }

    pub fn count(&self) -> usize {
        self.entries.len()
    }

    /// By number, from 1.
    pub fn entry(&self, number: usize) -> &Entry {
        &self.entries[number - 1]
    }

    pub fn entry_mut(&mut self, number: usize) -> &mut Entry {
        &mut self.entries[number - 1]
    }

    /// A table made from scratch for a disk of this many 512-byte sectors: 128 entries of 128 bytes, the usual usable
    /// range.
    #[cfg(test)]
    pub fn new(disk_sectors: u64, disk: Guid) -> Self {
        let array = (128 * ENTRY_SIZE / 512) as u64;
        let backup_entries = disk_sectors - 1 - array;
        Self {
            entries: vec![Entry::default(); 128],
            entry_size: ENTRY_SIZE,
            sector_size: 512,
            disk_sectors,
            first_usable: 2 + array,
            last_usable: backup_entries - 1,
            primary_entries: 2,
            backup_entries,
            disk,
            loaded_crc: 0,
            from_backup: false,
        }
    }
}
