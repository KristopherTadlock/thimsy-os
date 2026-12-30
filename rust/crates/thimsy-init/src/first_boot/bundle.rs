// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The programs and games that a new card brings along (linux/docs/programs.md 2 and 5), in a system whose programs are
//! files on the games drive.
//!
//! They are an archive, the bundle, behind the image's partitions, in the place that the games drive gets, and
//! /usr/share/thimsy/card-layout says where. The kernel fills a new exFAT from its first cluster on, so the copies end
//! before the bundle, which is only read: a power cut before the retype just does it all again.
//!
//! The copy takes minutes. "D60firstboot stop", which rcK calls, makes a file (`STOP`) that is looked for before each
//! piece and each check, so that the copy ends within a second.

use std::ffi::{OsStr, OsString};
use std::os::unix::ffi::OsStrExt;
use std::path::Path;

use thimsy_base::show;

use super::packins::{SEED, Seeded};
use super::table::sectors;
use super::{Call, Card, Failed, GAMES_ENTRY, STOP, filesystem};
use crate::values::{trim, value_of, whole_lines};

/// The list of the programs. A system that has it is filled from the bundle.
pub(super) const PROGRAMS: &str = "/usr/share/thimsy/programs.json";
/// The sums of their files, as "sha256sum -c" reads them, by their names in Linux/opt
const PROGRAM_SUMS: &str = "/usr/share/thimsy/programs.sha256";
const CARD_LAYOUT: &str = "/usr/share/thimsy/card-layout";
/// The bundle's first MiB begins with this line and one with its id. The rest of the bundle is the archive.
const MAGIC: &[u8] = b"THIMSYBUNDLE1";
const PIECE_MIB: i64 = 8;

const MIB: i64 = super::table::MIB;
const COPYING: &str = "Copying the programs and games.";

/// Where the archive is, in MiB of the disk.
struct Archive {
    start: i64,
    size: i64,
}

/// Whether the bundle's first block names the one with this id.
fn is_header_of(block: &[u8], id: &[u8]) -> bool {
    let mut lines = whole_lines(block);
    !id.is_empty()
        && lines.next() == Some(MAGIC)
        && lines.next().and_then(|line| line.strip_prefix(b"id=")) == Some(id)
}

impl Card<'_> {
    fn is_stopped(&self) -> bool {
        self.root.path(STOP).exists()
    }

    /// The archive behind the new exFAT. None (told) when there is none for this system, or when the copies would
    /// reach it.
    fn find_archive(&mut self) -> Option<Archive> {
        let layout = std::fs::read(self.root.path(CARD_LAYOUT)).unwrap_or_default();
        let value = |key| value_of(whole_lines(&layout), key).unwrap_or_default();
        let number = |key| sectors(value(key));
        let (Some(start), Some(size), Some(copies)) = (
            number("bundle.start"),
            number("bundle.size"),
            number("bundle.copy"),
        ) else {
            self.warn("the system does not say where the card's programs are");
            return None;
        };
        let start_byte = start * 512;
        let device = self.device.clone();
        let header = self.read_blocks(&device, start_byte, 1).ok()?;
        if !is_header_of(&header, value("bundle.id")) {
            self.warn("no programs for this system behind the games drive");
            return None;
        }
        let node = self.root.path("/dev").join(&self.part);
        let boot = self.read_blocks(&node, 0, 1).ok()?;
        let exfat = filesystem::exfat(&boot).ok()??;
        let games = self.table.entry(GAMES_ENTRY)?.start * self.table.sector;
        let first_cluster = games + i64::try_from(exfat.heap << exfat.shift).ok()?;
        if first_cluster + copies > start_byte {
            self.warn("the programs behind the games drive are in the way of their copies");
            return None;
        }
        Some(Archive {
            start: start_byte / MIB + 1,
            size: size / MIB - 1,
        })
    }

    /// The archive to the tool that was started, in pieces, so that a stop is heard; a line of the setup log at each
    /// tenth. False when not all of it was read. (BusyBox's tar reads its input to the end. GNU's would end at the end
    /// of the archive, before the zeros behind it, which counts as not read.)
    fn read_archive(&mut self, archive: &Archive) -> bool {
        let mut source = OsString::from("if=");
        source.push(&self.device);
        let (mut at, mut tenth) = (0, 1);
        while at < archive.size {
            if self.is_stopped() {
                return false;
            }
            let count = PIECE_MIB.min(archive.size - at);
            let args = [
                source.clone(),
                "bs=1048576".into(),
                format!("skip={}", archive.start + at).into(),
                format!("count={count}").into(),
            ];
            let call = Call::new("dd", args).into_started();
            if self.system.run(call).is_none() {
                return false;
            }
            at += count;
            while tenth < 10 && at * 10 >= archive.size * tenth {
                self.setup_step(&format!("{} %", tenth * 10));
                tenth += 1;
            }
        }
        true
    }

    /// Every program's file on the mounted drive against its sum. One that is wrong goes when `is_last`. False when one
    /// is wrong or missing, or on a stop.
    fn check_programs(&mut self, is_last: bool) -> bool {
        let folder = self.root.path(SEED).join("Linux/opt");
        let sums = std::fs::read(self.root.path(PROGRAM_SUMS)).unwrap_or_default();
        let mut is_whole = true;
        for line in whole_lines(&sums).map(trim) {
            let end = line.iter().position(|c| matches!(c, b' ' | b'\t'));
            let Some((sum, name)) = end.map(|at| (&line[..at], trim(&line[at..]))) else {
                continue;
            };
            if self.is_stopped() {
                return false;
            }
            let line = [sum, b"  ", name, b"\n"].concat();
            let call = Call::new("sha256sum", ["-c"])
                .with_input(&line)
                .in_folder(folder.clone())
                .without_log();
            if self.system.run(call).is_some() {
                continue;
            }
            is_whole = false;
            self.warn(&format!("{} is not whole on the new drive", show(name)));
            if is_last {
                let file = folder.join(OsStr::from_bytes(name));
                self.system.change(&file);
                let _ = std::fs::remove_file(file);
            }
        }
        is_whole
    }

    /// The archive's files onto the new exFAT, and what came to the card compared. False when something is missing.
    fn copy_archive(&mut self, archive: &Archive, is_last: bool) -> bool {
        let seed = self.root.path(SEED);
        if !self.mount_seed(&seed, Some("programs")) {
            return false;
        }
        // At the lowest priority: Nano runs, and the user is in the setup.
        let args = ["-x", "-o", "-f", "-", "-C"].map(OsStr::new);
        let tar = Call::new("tar", args.into_iter().chain([seed.as_ref()]));
        let is_read = self.system.start(tar) && self.read_archive(archive);
        let is_written = self.system.finish();
        if self.is_stopped() {
            return false; // rcK unmounts it
        }
        let _ = self.sync();
        // Mounted again, so that the check reads the card and not the memory.
        if !self.close_seed(&seed) || !self.mount_seed(&seed, None) {
            return false;
        }
        let is_whole = self.check_programs(is_last);
        if self.is_stopped() {
            return false;
        }
        self.close_seed(&seed);
        is_read && is_written && is_whole
    }

    fn go_on(&self) -> Result<(), Failed> {
        if self.is_stopped() {
            self.warn("the device switches off: the copy starts again at the next boot");
            return Err(Failed);
        }
        Ok(())
    }

    /// The programs and the pack-in games onto the exFAT just made, in the place of `seed`. A copy that is not whole is
    /// made once more on a new exFAT, whose first cluster is where the kernel begins: over the first copy the files
    /// would lie behind it, up to the bundle. An error when nothing more is to be done in this start.
    pub(super) fn seed_bundle(&mut self) -> Result<Seeded, Failed> {
        let Some(archive) = self.find_archive() else {
            return Ok(Seeded::Partly);
        };
        self.setup_step(COPYING);
        self.log(&format!(
            "copying the programs and games onto {}",
            self.part
        ));
        if self.copy_archive(&archive, false) {
            return Ok(Seeded::All);
        }
        self.go_on()?;
        // A mount that failed may have been made all the same, and nothing is formatted while it is mounted.
        let seed = self.root.path(SEED);
        if self.seed_is_mounted || (self.is_mounted(&seed) && !self.close_seed(&seed)) {
            return Ok(Seeded::Partly);
        }
        self.warn("the programs were not copied whole: once more");
        self.setup_step(COPYING);
        self.make_exfat()?;
        if self.copy_archive(&archive, true) {
            return Ok(Seeded::All);
        }
        self.go_on()?;
        Ok(Seeded::Partly)
    }

    fn is_mounted(&self, place: &Path) -> bool {
        let mounts = std::fs::read(self.root.path("/proc/mounts")).unwrap_or_default();
        let place = [b" ", place.as_os_str().as_bytes(), b" "].concat();
        mounts.windows(place.len()).any(|part| part == place)
    }
}

#[cfg(test)]
mod tests {
    use super::is_header_of;

    #[test]
    fn a_bundle_is_told_by_its_whole_header() {
        let of = |text: &[u8]| is_header_of(text, b"ab12");
        assert!(of(b"THIMSYBUNDLE1\nid=ab12\n\0\0\0"));
        for wrong in [
            &b""[..],
            b"THIMSYBUNDLE1\n",
            b"THIMSYBUNDLE1\nid=ab12",
            b"THIMSYBUNDLE1\nid=ab123\n",
            b"THIMSYBUNDLE1\nid=ab1\n",
            b"THIMSYBUNDLE2\nid=ab12\n",
            b"\nTHIMSYBUNDLE1\nid=ab12\n",
            b"THIMSYCARD1\nid=ab12\n",
        ] {
            assert!(!of(wrong), "{wrong:?}");
        }
        assert!(!is_header_of(b"THIMSYBUNDLE1\nid=\n", b""));
    }
}
