// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The swap file's folder on the games drive and its cover (DECISIONS.md CU-MEMORY): everything but thimsy-swap finds
//! an empty, read-only folder there. thimsy-swap mounts it on the drive in the main system; the other views of the
//! drive (a launch, Syncthing, a USB slot) follow what is mounted on it. Before a file is made each view of each
//! program is looked at. No system calls.

use thimsy_base::json;

use crate::words;

pub const FOLDER: &str = ".thimsy-swap";

pub fn folder_of(drive: &[u8]) -> Vec<u8> {
    [drive, b"/", FOLDER.as_bytes()].concat()
}

/// The drive that may hold the swap file, from volumes.json's text: the boot card's mounted, writable exFAT drive.
pub fn swap_drive_of(volumes_json: &[u8]) -> Option<Vec<u8>> {
    let doc = json::parse(volumes_json, json::ParseOptions::default()).ok()?;
    let drive = doc["volumes"].elements().iter().find(|v| {
        v["state"].as_bytes() == Some(b"mounted")
            && v["boot_disk"].as_bool(false)
            && !v["read_only"].as_bool(false)
            && v["fs"].as_bytes() == Some(b"exfat")
            && v["path"]
                .as_bytes()
                .is_some_and(|path| path.starts_with(b"/"))
    })?;
    drive["path"].as_bytes().map(<[u8]>::to_vec)
}

/// One line of mountinfo.
struct Mount<'a> {
    id: &'a [u8],
    parent: &'a [u8],
    device: &'a [u8],
    root: &'a [u8],
    at: &'a [u8],
}

impl<'a> Mount<'a> {
    fn read(line: &'a [u8]) -> Option<Self> {
        let mut words = words(line);
        Some(Self {
            id: words.next()?,
            parent: words.next()?,
            device: words.next()?,
            root: words.next()?,
            at: words.next()?,
        })
    }
}

/// The first mount of the drive in this mountinfo text (/proc/PID/mountinfo) through which the swap folder can be
/// reached; None when each has its cover. `device` is the drive's "major:minor".
pub fn uncovered_mount<'a>(mountinfo: &'a [u8], device: &str) -> Option<&'a [u8]> {
    let all: Vec<Mount> = mountinfo
        .split(|c| *c == b'\n')
        .filter_map(Mount::read)
        .collect();
    let open = |m: &&Mount| {
        let in_folder = m
            .root
            .strip_prefix(b"/")
            .and_then(|root| root.strip_prefix(FOLDER.as_bytes()));
        if let Some(b"" | [b'/', ..]) = in_folder {
            return true; // the folder itself is mounted somewhere
        }
        if m.root != b"/" {
            return false; // a folder of the drive beside it
        }
        let place = folder_of(if m.at == b"/" { b"" } else { m.at });
        let covers = |c: &Mount| c.parent == m.id && c.at == place && c.device != device.as_bytes();
        !all.iter().any(covers)
    };
    let mut drives = all.iter().filter(|m| m.device == device.as_bytes());
    drives.find(open).map(|m| m.at)
}
