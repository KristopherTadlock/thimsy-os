// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! CardNotice: tells the player why a card or USB drive shows nothing when its partition table is the reason. The
//! kernel then shows partitions of an earlier use of the card, none of which the session mounts (REFACTORING-197), and
//! only the session's log said so.
//!
//! volumes.json names such disks ("wrong_table"; the session's volumes have the rule). At each
//! sys.thimsy.volumes.serial the module waits until the list has been still for 2 s, as a card's partitions are
//! announced one by one, and then writes one wrong_table notice for Nano's shared banner (battery.rs has the format)
//! when a disk is there that it has not told of. A disk is told of once while it is in: the disks are kept in
//! /run/thimsy/session, so a session started again does not repeat it, and one that has gone from the list is
//! forgotten, so putting the card in again says it again.
//!
//! The cards that are in at boot are found about when the home comes up. The notice is therefore one of those the home
//! also shows when it finds them at its first look (nanoprompt::startNotice). One that no Nano has shown by the time
//! its card is out is taken back, so no home says it later with no card in.
//!
//! The same for an NTFS drive that is mounted read-only for what Windows left on it (CU-DRIVERS-4; volumes.json
//! "read_only_why"): games save nothing on it, and the player can only guess why. One notice for each reason. With a
//! wrong_table one to say as well, it comes when that one's time is over.

use std::collections::BTreeSet;

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::json::{self, Value};
use thimsy_base::show;

use super::battery::{PROMPT_DIR, TOAST_KEY, next_toast_generation, notice_json, write_notice};
use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module};
use crate::core::usb_gadget::{VOLUMES_JSON, VOLUMES_SERIAL_KEY};

pub fn make() -> Box<dyn Module> {
    Box::new(CardNotice::default())
}

/// Nano's kWrongTableKey (nano/NanoPrompt.h)
const WRONG_TABLE: &str = "wrong_table";
/// Why an NTFS drive is read-only ("read_only_why"), and the notice for it: Nano's kDriveUncleanKey and
/// kDriveHibernatedKey
const READ_ONLY_WHY: [(&str, &str); 2] = [
    ("unclean", "drive_unclean"),
    ("hibernated", "drive_hibernated"),
];
/// The disks told of, a line each
pub const TOLD_FILE: &str = "/run/thimsy/session/wrong-table-told";
/// "<device> <why>", a line each
const READ_ONLY_TOLD_FILE: &str = "/run/thimsy/session/read-only-told";
/// The last such notice Nano showed
pub const SHOWN_KEY: &str = "sys.gammaos.prompt.toast_start";
/// The list of the volumes has not changed for that long.
pub const STILL: Ms = 2000;
/// The longest Nano shows a banner
pub const SHOWN: Ms = 10_000;

const TIMER_LOOK: i32 = 1;

type Told = BTreeSet<Vec<u8>>;

#[derive(Default)]
struct CardNotice {
    disks: Told,
    read_only: Told,
}

fn read_told(ctx: &Context, file: &str) -> Told {
    let text = atomic_file::read(&ctx.path(file)).unwrap_or_default();
    let lines = text.split_inclusive(|c| *c == b'\n');
    lines
        .map(|line| line.strip_suffix(b"\n").unwrap_or(line).to_vec())
        .collect()
}

fn keep_told(ctx: &Context, file: &str, told: &Told) {
    let lines: Vec<u8> = told
        .iter()
        .flat_map(|t| [t.as_slice(), b"\n"].concat())
        .collect();
    let options = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    if let Err(why) = atomic_file::write(&ctx.path(file), &lines, &options) {
        ctx.log(format!("cannot keep which drives were told of: {why}"));
    }
}

/// Every card told of is out, or shows a drive after all. A notice that a Nano has shown runs out by itself, as the
/// player may be reading it with the card in hand; one written since is not ours.
fn take_back(ctx: &Context, notice: &str) {
    let current = ctx.value(TOAST_KEY);
    let generation = next_toast_generation(&current) - 1;
    if current != generation.to_string().as_bytes() || ctx.value(SHOWN_KEY) == current {
        return;
    }
    let banner = atomic_file::read(&ctx.path(format!("{PROMPT_DIR}/toast.json")));
    if banner.is_ok_and(|text| text == notice_json(generation, notice, "", SHOWN)) {
        ctx.set(TOAST_KEY, [&current[..], b"|hide"].concat());
    }
}

/// A list of volumes.json.
fn list<'a>(volumes: &'a Value, name: &[u8]) -> &'a [Value] {
    volumes.find(name).map_or(&[], Value::elements)
}

/// A text of a volume there; empty when it has none.
fn text<'a>(volume: &'a Value, name: &[u8]) -> &'a [u8] {
    let value = volume.find(name).and_then(Value::as_bytes);
    value.unwrap_or_default()
}

impl CardNotice {
    /// True when a notice was written.
    fn tell_of_tables(&mut self, ctx: &Context, volumes: &Value) -> bool {
        let found: Vec<&[u8]> = list(volumes, b"wrong_table")
            .iter()
            .map(|disk| disk.as_bytes().unwrap_or_default())
            .collect();
        let disks: Told = found.iter().map(|disk| disk.to_vec()).collect();
        if disks == self.disks {
            return false;
        }
        let before = std::mem::replace(&mut self.disks, disks);
        keep_told(ctx, TOLD_FILE, &self.disks);
        if self.disks.is_empty() {
            take_back(ctx, WRONG_TABLE);
        }
        let untold = found.iter().filter(|disk| !before.contains(**disk));
        let untold: String = untold.map(|disk| format!(" {}", show(disk))).collect();
        if untold.is_empty() {
            return false;
        }
        ctx.log(format!(
            "nothing on{untold} can be used: the partition table does not match"
        ));
        write_notice(ctx, WRONG_TABLE, "", SHOWN);
        ctx.set_timer_in(TIMER_LOOK, SHOWN);
        true
    }

    fn tell_of_read_only_drives(&mut self, ctx: &Context, volumes: &Value) {
        let mut drives = Told::new();
        let mut untold = None;
        for volume in list(volumes, b"volumes") {
            let why = text(volume, b"read_only_why");
            let known = READ_ONLY_WHY.iter().find(|(w, _)| w.as_bytes() == why);
            let Some((_, notice)) = known.filter(|_| text(volume, b"state") == b"mounted") else {
                continue;
            };
            let drive = [text(volume, b"dev"), b" ", why].concat();
            if !self.read_only.contains(&drive) {
                untold = Some(notice);
            }
            drives.insert(drive);
        }
        if drives == self.read_only {
            return;
        }
        for (why, notice) in READ_ONLY_WHY {
            let has = |told: &Told| {
                let ends = |t: &Vec<u8>| t.len() > why.len() && t.ends_with(why.as_bytes());
                told.iter().any(ends)
            };
            if has(&self.read_only) && !has(&drives) {
                take_back(ctx, notice);
            }
        }
        self.read_only = drives;
        keep_told(ctx, READ_ONLY_TOLD_FILE, &self.read_only);
        if let Some(notice) = untold {
            write_notice(ctx, notice, "", SHOWN);
        }
    }
}

impl Module for CardNotice {
    fn name(&self) -> &'static str {
        "CardNotice"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.watch(VOLUMES_SERIAL_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.disks = read_told(ctx, TOLD_FILE);
        self.read_only = read_told(ctx, READ_ONLY_TOLD_FILE);
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, _value: &[u8]) {
        ctx.set_timer_in(TIMER_LOOK, STILL);
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        let Ok(text) = atomic_file::read(&ctx.path(VOLUMES_JSON)) else {
            return;
        };
        let Ok(volumes) = json::parse(&text, Default::default()) else {
            return;
        };
        if !self.tell_of_tables(ctx, &volumes) {
            self.tell_of_read_only_drives(ctx, &volumes);
        }
    }
}
