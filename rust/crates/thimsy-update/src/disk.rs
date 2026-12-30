// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The boot card as an update sees it: the whole-disk node (/dev/mmcblk1), or in the tests a plain image file. Update
//! files and what an update has on the games drive are read and written with it too.

use std::cell::Cell;
use std::fs::{File, OpenOptions, TryLockError};
use std::io;
use std::os::unix::fs::{FileExt, FileTypeExt, OpenOptionsExt};

use thimsy_base::{path, show, sys};

use crate::kernel;

/// Reads and writes by byte offset, every one whole (a short read or write is an error). [`Disk::flush`] makes what was
/// written durable and drops the kernel's cached copy, so that a read afterwards comes from the card: the read-back
/// check.
///
/// Device fact (TODO Phase 0, check U4 in linux/docs/update.md): the kernel lets the whole-disk node be opened for
/// writing while root and data, two of its partitions, are mounted (CONFIG_BLK_DEV_WRITE_MOUNTED does not refuse it,
/// since only the partitions are claimed), and BLKFLSBUF after fsync really makes the next read go to the card on the SD
/// host driver.
pub struct Disk {
    file: File,
    /// for messages
    name: String,
    block: bool,
    sector_size: u32,
    size: Cell<u64>,
    /// A write may go on past the end: a new file.
    growing: bool,
}

pub(crate) fn why(error: &io::Error) -> String {
    sys::strerror(sys::code(error))
}

impl Disk {
    pub fn open(name: &[u8], writable: bool) -> Result<Self, String> {
        let shown = show(name).into_owned();
        let file = OpenOptions::new()
            .read(true)
            .write(writable)
            .custom_flags(sys::O_NONBLOCK) // a FIFO is not waited on
            .open(path(name))
            .map_err(|e| format!("cannot open {shown}: {}", why(&e)))?;
        Self::adopt(file, shown, false)
    }

    /// The same for a file that is open already. `growing`: [`Disk::write`] may go on past its end.
    pub fn adopt(file: File, shown: String, growing: bool) -> Result<Self, String> {
        let about = file
            .metadata()
            .map_err(|e| format!("cannot stat {shown}: {}", why(&e)))?;
        let block = about.file_type().is_block_device();
        let (mut sector_size, mut size) = (512, about.len());
        if block {
            if let Some(given) = kernel::sector_size(&file)
                .ok()
                .and_then(|s| u32::try_from(s).ok())
                && given.is_power_of_two()
                && (512..=4096).contains(&given)
            {
                sector_size = given;
            }
            size = kernel::size(&file).map_err(|e| format!("cannot size {shown}: {}", why(&e)))?;
        } else if !about.is_file() {
            return Err(format!("{shown} is neither a block device nor a file"));
        }
        Ok(Self {
            file,
            name: shown,
            block,
            sector_size,
            size: Cell::new(size),
            growing,
        })
    }

    /// Takes the disk for this program until it is closed. False when another program holds it so.
    pub fn lock(&self) -> bool {
        !matches!(self.file.try_lock(), Err(TryLockError::WouldBlock))
    }

    pub fn name(&self) -> &str {
        &self.name
    }

    pub fn size(&self) -> u64 {
        self.size.get()
    }

    /// The logical sector size; 512 for a file.
    pub fn sector_size(&self) -> u32 {
        self.sector_size
    }

    pub fn sectors(&self) -> u64 {
        self.size.get() / u64::from(self.sector_size)
    }

    /// Where a sector starts. One that no disk has is past every disk's end.
    pub fn at(&self, lba: u64) -> u64 {
        lba.saturating_mul(self.sector_size.into())
    }

    fn holds(&self, offset: u64, length: usize) -> bool {
        self.size
            .get()
            .checked_sub(offset)
            .is_some_and(|left| length as u64 <= left)
    }

    pub fn read(&self, offset: u64, out: &mut [u8]) -> Result<(), String> {
        if !self.holds(offset, out.len()) {
            return Err(format!("a read past the end of {}", self.name));
        }
        self.file
            .read_exact_at(out, offset)
            .map_err(|e| match e.kind() {
                io::ErrorKind::UnexpectedEof => format!("a short read of {}", self.name),
                _ => format!("read {}: {}", self.name, why(&e)),
            })
    }

    pub fn write(&self, offset: u64, data: &[u8]) -> Result<(), String> {
        if !self.growing && !self.holds(offset, data.len()) {
            return Err(format!("a write past the end of {}", self.name));
        }
        #[cfg(test)]
        crate::tests::watch::before_write(&self.name, &self.file, offset, data)?;
        let end = offset.saturating_add(data.len() as u64);
        self.size.set(self.size.get().max(end));
        self.file
            .write_all_at(data, offset)
            .map_err(|e| match e.kind() {
                io::ErrorKind::WriteZero => format!("a short write to {}", self.name),
                _ => format!("write {}: {}", self.name, why(&e)),
            })
    }

    pub fn flush(&self) -> Result<(), String> {
        self.file
            .sync_all()
            .map_err(|e| format!("fsync {}: {}", self.name, why(&e)))?;
        if self.block {
            kernel::drop_buffers(&self.file)
                .map_err(|e| format!("BLKFLSBUF {}: {}", self.name, why(&e)))?;
        } else {
            kernel::drop_cache(&self.file);
        }
        #[cfg(test)]
        crate::tests::watch::flushed(&self.name);
        Ok(())
    }
}
