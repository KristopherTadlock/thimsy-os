// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Small file helpers and the sysfs reads the session needs. Every path is relative to a root (empty on a device; a
//! test tree under --root), so the same code reads a fake /sys.

use std::collections::BTreeMap;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::os::unix::ffi::{OsStrExt, OsStringExt};

use thimsy_base::{atomic_file, sys};

use crate::core::bytes::contains;
use crate::core::volume_policy::BlockDev;

const BLOCK: &[u8] = b"/sys/class/block/";

/// Bytes put together: `text([b"/sys/class/", name])`.
pub fn text<const N: usize>(parts: [&[u8]; N]) -> Vec<u8> {
    parts.concat()
}

/// A whole decimal number of at most 18 characters, its '-' among them.
pub fn parse_int(s: &[u8]) -> Option<i64> {
    let digits = s.strip_prefix(b"-").unwrap_or(s);
    if s.len() > 18 || digits.is_empty() || !digits.iter().all(u8::is_ascii_digit) {
        return None;
    }
    let value = digits.iter().fold(0, |v, c| v * 10 + i64::from(c - b'0'));
    Some(if digits.len() < s.len() {
        -value
    } else {
        value
    })
}

#[derive(Clone, Debug, Default)]
pub struct Sysfs {
    root: Vec<u8>,
}

impl Sysfs {
    pub fn new(root: impl Into<Vec<u8>>) -> Self {
        Self { root: root.into() }
    }

    pub fn root(&self) -> &[u8] {
        &self.root
    }

    /// root + abs ("/sys/..." -> "<root>/sys/...").
    pub fn path(&self, abs: impl AsRef<[u8]>) -> Vec<u8> {
        [&self.root[..], abs.as_ref()].concat()
    }

    /// Whether something is there, a link followed.
    pub fn exists(&self, abs: impl AsRef<[u8]>) -> bool {
        fs::metadata(thimsy_base::path(&self.path(abs))).is_ok()
    }

    pub fn read_all(&self, abs: impl AsRef<[u8]>) -> Option<Vec<u8>> {
        atomic_file::read(&self.path(abs)).ok()
    }

    /// The first line, without its newline. None if the file can't be read.
    pub fn read_line(&self, abs: impl AsRef<[u8]>) -> Option<Vec<u8>> {
        let mut all = self.read_all(abs)?;
        if let Some(end) = all.iter().position(|c| *c == b'\n') {
            all.truncate(end);
        }
        Some(all)
    }

    /// The first line as a number.
    pub fn read_int(&self, abs: impl AsRef<[u8]>) -> Option<i64> {
        parse_int(&self.read_line(abs)?)
    }

    /// Writes the value (no newline added) with O_WRONLY|O_TRUNC; sysfs ignores the truncation. The error is a text for
    /// the log: "open: No such file or directory".
    pub fn write(&self, abs: impl AsRef<[u8]>, value: impl AsRef<[u8]>) -> Result<(), String> {
        let value = value.as_ref();
        let why = |step: &str, code: i32| format!("{step}: {}", sys::strerror(code));
        let mut file = OpenOptions::new()
            .write(true)
            .truncate(true)
            .open(thimsy_base::path(&self.path(abs)))
            .map_err(|e| why("open", sys::code(&e)))?;
        loop {
            // One write: sysfs takes a value whole.
            return match file.write(value) {
                Ok(n) if n == value.len() => Ok(()),
                Ok(_) => Err(why("write", sys::EIO)),
                Err(e) if sys::code(&e) == sys::EINTR => continue,
                Err(e) => Err(why("write", sys::code(&e))),
            };
        }
    }

    /// The names in a folder, sorted, without "." and "..".
    pub fn list(&self, abs_dir: impl AsRef<[u8]>) -> Vec<Vec<u8>> {
        let Ok(entries) = fs::read_dir(thimsy_base::path(&self.path(abs_dir))) else {
            return Vec::new();
        };
        let mut names: Vec<_> = entries
            .map_while(Result::ok)
            .map(|e| e.file_name().into_vec())
            .collect();
        names.sort();
        names
    }

    /// KEY=VALUE lines of a uevent file.
    pub fn read_uevent(&self, abs: impl AsRef<[u8]>) -> BTreeMap<Vec<u8>, Vec<u8>> {
        let all = self.read_all(abs).unwrap_or_default();
        all.split(|c| *c == b'\n')
            .filter_map(|line| {
                let eq = line.iter().position(|c| *c == b'=')?;
                Some((line[..eq].to_vec(), line[eq + 1..].to_vec()))
            })
            .collect()
    }

    /// Where the path leads, every link followed.
    pub fn real_path(&self, abs: impl AsRef<[u8]>) -> Option<Vec<u8>> {
        let real = fs::canonicalize(thimsy_base::path(&self.path(abs))).ok()?;
        Some(real.as_os_str().as_bytes().to_vec())
    }

    /// The names of the block devices.
    pub fn block_names(&self) -> Vec<Vec<u8>> {
        self.list(BLOCK)
    }

    fn block_line(&self, name: &[u8], file: &str) -> Option<Vec<u8>> {
        self.read_line(text([BLOCK, name, b"/", file.as_bytes()]))
    }

    fn block_int(&self, name: &[u8], file: &str) -> Option<i64> {
        parse_int(&self.block_line(name, file)?)
    }

    fn is_partition(&self, name: &[u8]) -> bool {
        self.exists(text([BLOCK, name, b"/partition"]))
    }

    /// The disk that a block device belongs to; the name itself for a disk.
    pub fn disk_of(&self, name: &[u8]) -> Vec<u8> {
        if !self.is_partition(name) {
            return name.to_vec();
        }
        // Real sysfs: the class entry links to .../block/<disk>/<part>; its parent is the disk.
        let real = self.real_path(text([BLOCK, name])).unwrap_or_default();
        if let Some(disk) = thimsy_base::path(&real).parent()
            && let Some(disk_name) = disk.file_name().filter(|n| *n != "block")
            && disk.join("dev").exists()
        {
            return disk_name.as_bytes().to_vec();
        }
        // A tree where the partition directories sit inside the disk's directory.
        let holds = |disk: &Vec<u8>| {
            let inside = self.path(text([BLOCK, disk, b"/", name]));
            disk != name && thimsy_base::path(&inside).is_dir()
        };
        let disk = self.block_names().into_iter().find(holds);
        disk.unwrap_or_else(|| name.to_vec())
    }

    /// Whether the disk's device/type is MMC (internal storage; SD cards say SD).
    pub fn is_emmc(&self, disk: &[u8]) -> bool {
        self.block_line(disk, "device/type").as_deref() == Some(b"MMC")
    }

    pub fn emmc_disks(&self) -> Vec<Vec<u8>> {
        let mut disks = self.block_names();
        disks.retain(|name| !self.is_partition(name) && self.is_emmc(name));
        disks
    }

    pub fn logical_block_size(&self, disk: &[u8]) -> u32 {
        match self.block_int(disk, "queue/logical_block_size") {
            Some(1024) => 1024,
            Some(2048) => 2048,
            Some(4096) => 4096,
            _ => 512,
        }
    }

    /// What sysfs says of a block device (no partition type, no filesystem); None when it has no entry.
    pub fn block_dev(&self, name: &[u8]) -> Option<BlockDev> {
        if !self.exists(text([BLOCK, name])) {
            return None;
        }
        let partition = self.is_partition(name);
        let disk = self.disk_of(name);
        let mut uevent = self.read_uevent(text([BLOCK, name, b"/uevent"]));
        let mut said = |key: &str| uevent.remove(key.as_bytes()).unwrap_or_default();
        let number = |said: Option<i64>| said.and_then(|n| i32::try_from(n).ok()).unwrap_or(0);
        let mut partn = number(parse_int(&said("PARTN")));
        if partition && partn == 0 {
            partn = number(self.block_int(name, "partition"));
        }
        let above_zero = |file| {
            self.block_int(name, file)
                .and_then(|v| u64::try_from(v).ok())
        };
        let start = above_zero("start").filter(|_| partition);
        // The kind, from the disk's device: SD by its MMC type, USB and virtio by the device path.
        let device = self.real_path(text([BLOCK, &disk])).unwrap_or_default();
        let kind = if self.block_line(&disk, "device/type").as_deref() == Some(b"SD") {
            "sd"
        } else if contains(&device, "/usb") {
            "usb"
        } else if contains(&device, "/virtio") || disk.starts_with(b"vd") {
            "virtio"
        } else {
            "other"
        };
        let has_partitions = || {
            let mut names = self.block_names().into_iter();
            names.any(|n| n != name && self.is_partition(&n) && self.disk_of(&n) == name)
        };
        Some(BlockDev {
            name: name.to_vec(),
            partition,
            partn,
            part_name: said("PARTNAME"),
            part_uuid: said("PARTUUID"),
            size_bytes: above_zero("size").unwrap_or(0).wrapping_mul(512),
            start_sector: start.unwrap_or(0),
            read_only: self.block_line(name, "ro").as_deref() == Some(b"1"),
            emmc: self.is_emmc(&disk),
            disk_has_partitions: !partition && has_partitions(),
            kind,
            disk,
            ..BlockDev::default()
        })
    }

    /// Every /sys/class/backlight device, by name. A device with two panels has one for each (the RG DS: "backlight"
    /// and "backlight1"); they are set, blanked and lit together, as nano-144's NanoBacklight.h drives every node.
    pub fn backlights(&self) -> Vec<Vec<u8>> {
        const DIR: &str = "/sys/class/backlight";
        self.list(DIR)
            .iter()
            .map(|name| text([DIR.as_bytes(), b"/", name]))
            .collect()
    }

    /// The first of them.
    pub fn backlight(&self) -> Option<Vec<u8>> {
        self.backlights().into_iter().next()
    }
}
