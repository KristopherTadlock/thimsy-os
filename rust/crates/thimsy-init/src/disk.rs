// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The disk that the system started from, in the kernel's view (/sys/class/block).

use std::path::PathBuf;

use crate::Root;
use crate::root::is_own_file;
use crate::values::{first_line, value_of, whole_lines, words};

/// The kernel's name of a disk's partition: mmcblk1p6, sda6.
pub fn partition_name(disk: &str, number: u32) -> String {
    let between = if disk.ends_with(|c: char| c.is_ascii_digit()) {
        "p"
    } else {
        ""
    };
    format!("{disk}{between}{number}")
}

/// A device's name, which paths are made of.
fn device_name(text: &[u8]) -> Option<String> {
    let name = std::str::from_utf8(text).ok()?;
    let plain = !matches!(name, "" | "." | "..") && !name.contains(['/', '\0']);
    plain.then(|| name.to_owned())
}

impl Root {
    /// The kernel's folder of a disk or a partition.
    pub fn block(&self, name: &str) -> PathBuf {
        self.path("/sys/class/block").join(name)
    }

    /// Every disk and partition, by name.
    fn blocks(&self) -> Vec<String> {
        let Ok(entries) = std::fs::read_dir(self.path("/sys/class/block")) else {
            return Vec::new();
        };
        let mut names: Vec<_> = entries
            .flatten()
            .filter_map(|entry| entry.file_name().into_string().ok())
            .collect();
        names.sort_unstable();
        names
    }

    /// The disk that the root was mounted from: what S00base found (thimsy_save_bootdisk), else what the kernel says
    /// now. None when neither does.
    pub fn boot_disk(&self) -> Option<String> {
        self.saved_boot_disk()
            .or_else(|| self.disk_of(&self.root_partition()?))
    }

    fn saved_boot_disk(&self) -> Option<String> {
        // Its folder is one that nano may write. Where S00base could not save it, the name is still free there.
        let file = self.path("/run/thimsy/bootdisk");
        if !is_own_file(&file) {
            return None;
        }
        let text = std::fs::read(file).ok()?;
        device_name(value_of(whole_lines(&text), "BOOT_DISK")?)
    }

    /// The partition that is the root. The mounted root's major:minor is what the kernel really used, so it wins: two
    /// cards written from one image have the same PARTUUIDs. root=PARTUUID= and root=/dev/NAME of the command line
    /// count when the mounted root is no partition that can be seen here.
    fn root_partition(&self) -> Option<String> {
        self.mounted_root().or_else(|| self.root_by_command_line())
    }

    fn mounted_root(&self) -> Option<String> {
        let text = std::fs::read(self.path("/proc/self/mountinfo")).ok()?;
        // ID PARENT MAJOR:MINOR ROOT MOUNT-POINT ...; the last one on / covers those before it.
        let number = whole_lines(&text)
            .filter_map(|line| {
                let mut words = words(line).skip(2);
                let (number, _, mount_point) = (words.next()?, words.next()?, words.next()?);
                (mount_point == b"/").then_some(number)
            })
            .last()?;
        self.blocks()
            .into_iter()
            .find(|name| first_line(&self.block(name).join("dev")).as_deref() == Some(number))
    }

    fn root_by_command_line(&self) -> Option<String> {
        let line = first_line(&self.path("/proc/cmdline"))?;
        let root = words(&line)
            .filter_map(|word| word.strip_prefix(b"root="))
            .last()?;
        if let Some(guid) = root.strip_prefix(b"PARTUUID=") {
            // Something may follow it: "/PARTNROFF=1".
            let guid = guid.split(|c| *c == b'/').next().unwrap_or_default();
            self.partition_with_guid(&guid.to_ascii_lowercase())
        } else {
            let name = device_name(root.strip_prefix(b"/dev/")?)?;
            self.block(&name).exists().then_some(name)
        }
    }

    fn partition_with_guid(&self, guid: &[u8]) -> Option<String> {
        let has_it = |name: &String| {
            let text = std::fs::read(self.block(name).join("uevent")).unwrap_or_default();
            value_of(whole_lines(&text), "PARTUUID")
                .is_some_and(|value| !value.is_empty() && value.eq_ignore_ascii_case(guid))
        };
        let mut found: Vec<_> = self.blocks().into_iter().filter(has_it).collect();
        if found.len() > 1 {
            let guid = thimsy_base::show(guid);
            let message = format!(
                "root=PARTUUID={guid} is on {} partitions; not guessing",
                found.len()
            );
            self.warn("boot-disk", &message);
            return None;
        }
        found.pop()
    }

    /// The disk that a partition is on; a disk without partitions is itself.
    fn disk_of(&self, partition: &str) -> Option<String> {
        if !self.block(partition).join("partition").exists() {
            return Some(partition.to_owned());
        }
        self.blocks()
            .into_iter()
            .find(|disk| self.block(disk).join(partition).is_dir())
    }

    /// Whether the disk is internal storage: its type is MMC. An SD card's is SD, and others (virtio, USB) have none.
    pub fn is_emmc(&self, disk: &str) -> bool {
        first_line(&self.block(disk).join("device/type")).as_deref() == Some(b"MMC")
    }
}
