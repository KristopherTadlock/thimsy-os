// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! System Update on the card (linux/docs/update.md; DECISIONS.md CU-UPDATER): the A/B update of
//! linux_handheld_plan.md 5.2, written anew (FlipBase's gptslot and mkupdate.py are BaseOS's files).
//!
//! The card's uboot, boot and root entries each sit in a pair of equal halves tiled from 8 MiB (IMPLEMENTATION.md E.6,
//! gpt_check's tiling rule): the entry names one half, the other is spare.
//!
//! - [`apply`] checks the update file against this unit, writes each image into its spare half while hashing it, reads
//!   every half back and compares, then names the new halves in entries 7 to 9 (uboot_next, boot_next, root_next) and
//!   writes the record: a trial of three boots. Entries 1 to 3 are not touched, so the card still boots the system it
//!   has.
//! - At the boot, boot.cmd finds the trial in the record, takes one of its boots and boots boot_next with root=PARTUUID
//!   of root_next and thimsy.slot=next; after three it marks the record failed and boots entries 1 to 3 as before.
//! - [`commit`], once a trial boot has proved itself (the session's Update module): entries 2 and 3 (and 1, see below)
//!   take the new halves' ranges, entries 7 to 9 go, the record is cleared. From then on the new system is the card's.
//! - [`settle`], at Nano's first frame on any other boot: a failed or abandoned trial is cleared, and
//!   sys.thimsy.update.result says the update was rolled back.
//!
//! U-Boot itself: the SPL may load u-boot.itb from the entry named uboot or from a fixed sector. Until Phase 0 says
//! which ([`SPL_FOLLOWS_UBOOT_ENTRY`], check U1), a new U-Boot is written to the uboot spare and copied over the running
//! one at commit, after the new kernel and root proved they boot; an unchanged U-Boot is not written at all.
//!
//! Everything it touches is in [`Options`], so the tests run every step on an image file with a fake GPT under a
//! temporary root.

use std::collections::BTreeMap;
use std::fs::File;
use std::io::{self, Read};
use std::os::unix::fs::FileExt;

use thimsy_base::{number, path, show, sys};

use crate::disk::Disk;
use crate::gpt::{Entry, Gpt, Guid};
use crate::hash::Sha256;
use crate::record::{self, FLAG_BOOT, FLAG_ROOT, FLAG_UBOOT, Record, State};
use crate::update_file::{Image, Manifest, Region};

/// The layout (IMPLEMENTATION.md E.6): the slotted regions are tiled from 8 MiB.
const LAYOUT_BASE: u64 = 8 << 20;
/// The record's sector: the last sector before the first slotted region, inside the idbloader's reserved area, which
/// the idbloader never fills (22-uboot.sh caps it at 16320 sectors from sector 64, and the RK3566 idbloader is far
/// smaller). boot.cmd reads and writes the same sector (3fff); linux/src/thimsy-update/tests/fixtures/trial.txt holds
/// both to it.
// TODO(Phase 0, check U2 in linux/docs/update.md): the bootrom, the SPL and U-Boot never read or write sector 16383, and
// boot.cmd's "mmc write" there works on the SD slot.
pub const RECORD_OFFSET: u64 = LAYOUT_BASE - record::BYTES as u64;
/// Boots the new system gets before U-Boot falls back (linux_handheld_plan.md 5.2: "rollback after three failed boots").
pub const TRIAL_BOOTS: u32 = 3;
/// Whether the SPL follows the uboot entry (true) or loads u-boot.itb from sector 16384 whatever the entry says (false).
// TODO(Phase 0, check U1 in linux/docs/update.md): read the rk3566 SPL's
// CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_USE_PARTITION(_NAME) and try a flipped uboot entry on the ARC.
const SPL_FOLLOWS_UBOOT_ENTRY: bool = false;

/// The last of the entries that name the running system; the new one's follow the card's other three.
const LAST_ACTIVE_ENTRY: usize = 3;

/// The entries an apply fills, in the regions' order: boot.cmd takes the new root by its number, and gpt_check.py checks
/// them (test_gpt_check.py holds the three together).
const NEXT_ENTRIES: [usize; 3] = [7, 8, 9];
const NEXT_NAMES: [&str; 3] = ["uboot_next", "boot_next", "root_next"];

impl Region {
    pub const fn next_entry(self) -> usize {
        NEXT_ENTRIES[self as usize]
    }

    fn next_name(self) -> &'static str {
        NEXT_NAMES[self as usize]
    }

    fn flag(self) -> u32 {
        [FLAG_UBOOT, FLAG_BOOT, FLAG_ROOT][self as usize]
    }
}

const LAST_NEXT_ENTRY: usize = Region::Root.next_entry();

/// A step that failed.
#[derive(Debug, PartialEq, Eq)]
pub struct Failed {
    /// Short; linux/docs/update.md lists them, and Nano's Linux Updater turns each into a sentence: nofile, format,
    /// damaged, device, family, signature, nodisk, emmc, layout, busy, space, io, readback.
    pub reason: &'static str,
    /// For the log.
    pub detail: String,
}

impl Failed {
    pub fn new(reason: &'static str, detail: impl Into<String>) -> Self {
        Self {
            reason,
            detail: detail.into(),
        }
    }
}

fn io_error(detail: String) -> Failed {
    Failed::new("io", detail)
}

fn layout(detail: String) -> Failed {
    Failed::new("layout", detail)
}

/// A step that is done, or had nothing to do.
#[derive(Debug, PartialEq, Eq)]
pub struct Done {
    /// "ok" (a checked file), "ready", "none" (nothing to do), "installed" or "rolled-back".
    pub what: &'static str,
    /// The update's, when known.
    pub version: Vec<u8>,
}

impl Done {
    fn new(what: &'static str, version: &[u8]) -> Self {
        Self {
            what,
            version: version.to_vec(),
        }
    }

    fn none() -> Self {
        Self::new("none", b"")
    }
}

pub type Outcome = Result<Done, Failed>;

/// Told a state ("checking", "writing", "verifying", "ready", "committing") and 0 to 100.
pub type Progress<'a> = Box<dyn Fn(&str, u32) + 'a>;
/// Told a line for the log.
pub type Log<'a> = Box<dyn Fn(&str) + 'a>;

pub struct Options<'a> {
    /// A prefix for /run, /sys, /proc and /dev ("" on a unit; the tests' folder).
    pub root: Vec<u8>,
    /// The boot card's whole-disk node; empty reads /run/thimsy/bootdisk.
    pub disk: Vec<u8>,
    /// ro.thimsy.device.id
    pub device: Vec<u8>,
    /// ro.thimsy.family
    pub family: Vec<u8>,
    pub spl_follows_uboot_entry: bool,
    /// Bytes per read and write.
    pub chunk: usize,
    pub progress: Progress<'a>,
    pub log: Log<'a>,
}

impl Default for Options<'_> {
    fn default() -> Self {
        Self {
            root: vec![],
            disk: vec![],
            device: vec![],
            family: vec![],
            spl_follows_uboot_entry: SPL_FOLLOWS_UBOOT_ENTRY,
            chunk: 1 << 20,
            progress: Box::new(|_, _| {}),
            log: Box::new(|_| {}),
        }
    }
}

fn first_line(text: &[u8]) -> &[u8] {
    let mut line = text.split(|c| *c == b'\n').next().unwrap_or_default();
    while let [rest @ .., b'\r' | b' '] = line {
        line = rest;
    }
    line
}

/// A name of a block device, as this family's kernels give them.
fn safe_name(name: &[u8]) -> bool {
    (1..=32).contains(&name.len()) && name.iter().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9'))
}

impl Options<'_> {
    /// A small file under the root; what cannot be read is empty.
    fn read(&self, name: &str) -> Vec<u8> {
        let mut text = vec![];
        if let Ok(file) = File::open(path(&[&self.root, name.as_bytes()].concat())) {
            let _ = file.take(64 << 10).read_to_end(&mut text);
        }
        text
    }

    /// /run/thimsy/bootdisk (S00base, lib.sh's thimsy_save_bootdisk): KEY=VALUE lines.
    fn boot_disk(&self) -> BTreeMap<Vec<u8>, Vec<u8>> {
        let text = self.read("/run/thimsy/bootdisk");
        text.split(|c| *c == b'\n')
            .filter_map(|line| {
                let eq = line.iter().position(|c| *c == b'=')?;
                Some((line[..eq].to_vec(), first_line(&line[eq + 1..]).to_vec()))
            })
            .collect()
    }

    /// The whole-disk node, refusing an eMMC boot (the SD-only principle: Thimsy never writes internal storage) and a
    /// boot disk S00base did not find.
    fn disk_path(&self) -> Result<Vec<u8>, Failed> {
        if !self.disk.is_empty() {
            return Ok(self.disk.clone());
        }
        let about = self.boot_disk();
        let value = |key: &str| about.get(key.as_bytes()).map_or(&b""[..], |v| v);
        if value("BOOT_EMMC") == b"1" {
            let why = "this system runs from internal storage, which Thimsy never writes";
            return Err(Failed::new("emmc", why));
        }
        let name = value("BOOT_DISK");
        if !safe_name(name) {
            return Err(Failed::new(
                "nodisk",
                "no boot disk in /run/thimsy/bootdisk",
            ));
        }
        Ok([&self.root, &b"/dev/"[..], name].concat())
    }

    /// Where the running root starts, in 512-byte sectors (sysfs's unit).
    fn running_root(&self) -> Option<u64> {
        let part = self.boot_disk().remove(&b"ROOT_PART"[..])?;
        if !safe_name(&part) {
            return None;
        }
        let text = self.read(&format!("/sys/class/block/{}/start", show(&part)));
        let line = first_line(&text);
        match number::unsigned_long(line)? {
            (start, []) if !line.is_empty() => Some(start),
            _ => None,
        }
    }

    fn boot_id(&self) -> Vec<u8> {
        first_line(&self.read("/proc/sys/kernel/random/boot_id")).to_vec()
    }

    fn on_trial(&self) -> bool {
        booted_trial(&self.read("/proc/cmdline"))
    }

    fn say(&self, line: &str) {
        (self.log)(line);
    }
}

/// "thimsy.slot=next" is on the kernel's command line.
pub fn booted_trial(command_line: &[u8]) -> bool {
    command_line
        .split(|c| c.is_ascii_whitespace())
        .any(|word| word == b"thimsy.slot=next")
}

fn read_record(disk: &Disk) -> Result<Record, Failed> {
    let mut sector = [0; record::BYTES];
    disk.read(RECORD_OFFSET, &mut sector).map_err(io_error)?;
    Ok(Record::decode(&sector).unwrap_or_default())
}

fn write_record(disk: &Disk, record: &Record) -> Result<(), Failed> {
    disk.write(RECORD_OFFSET, &record.encode())
        .and_then(|()| disk.flush())
        .map_err(io_error)
}

/// No update pending; the version stays, for the messages.
fn clear_record(disk: &Disk, version: &[u8]) -> Result<(), Failed> {
    let none = Record {
        version: version.to_vec(),
        ..Default::default()
    };
    write_record(disk, &none)
}

/// A random (version 4) GUID for a new entry.
fn random_guid() -> Result<Guid, Failed> {
    let mut b = [0; 16];
    File::open("/dev/urandom")
        .and_then(|mut f| f.read_exact(&mut b))
        .map_err(|e| {
            io_error(format!(
                "no random numbers: {}",
                sys::strerror(sys::code(&e))
            ))
        })?;
    b[6] = b[6] & 0x0f | 0x40;
    b[8] = b[8] & 0x3f | 0x80;
    Ok(Guid::from_text_order(b))
}

/// The SHA-256 of `length` bytes of the disk from `offset`.
fn hash_disk(
    disk: &Disk,
    offset: u64,
    length: u64,
    chunk: usize,
    mut step: impl FnMut(u64),
) -> Result<String, Failed> {
    let mut sha = Sha256::new();
    let mut buffer = vec![0; chunk];
    let mut done = 0;
    while done < length {
        let part = &mut buffer[..chunk.min((length - done).try_into().unwrap_or(chunk))];
        disk.read(offset + done, part).map_err(io_error)?;
        sha.update(part);
        done += part.len() as u64;
        step(part.len() as u64);
    }
    Ok(sha.hex())
}

/// An image's bytes out of the update file, chunk by chunk, checked against its SHA-256 at the end.
fn read_image(
    file: &File,
    image: &Image,
    chunk: usize,
    mut each: impl FnMut(u64, &[u8]) -> Result<(), Failed>,
) -> Result<(), Failed> {
    let mut sha = Sha256::new();
    let mut buffer = vec![0; chunk];
    let mut done = 0;
    while done < image.size {
        let want = chunk.min((image.size - done).try_into().unwrap_or(chunk));
        let part = match file.read_at(&mut buffer[..want], image.offset + done) {
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Ok(n) if n > 0 => &buffer[..n],
            _ => {
                return Err(Failed::new(
                    "damaged",
                    format!("cannot read {}", show(&image.member)),
                ));
            }
        };
        sha.update(part);
        each(done, part)?;
        done += part.len() as u64;
    }
    if sha.hex().as_bytes() != image.sha256 {
        let why = format!("{} does not match its SHA-256", show(&image.member));
        return Err(Failed::new("damaged", why));
    }
    Ok(())
}

fn open_file(name: &[u8]) -> Result<File, Failed> {
    File::open(path(name)).map_err(|e| {
        let why = sys::strerror(sys::code(&e));
        Failed::new("nofile", format!("cannot open the file: {why}"))
    })
}

/// The entry that an apply made for a region, if it is there.
fn next_entry(gpt: &Gpt, region: Region) -> Option<&Entry> {
    if gpt.count() < region.next_entry() {
        return None;
    }
    let entry = gpt.entry(region.next_entry());
    (entry.used() && entry.name == region.next_name()).then_some(entry)
}

fn any_next_entry(gpt: &Gpt) -> bool {
    gpt.count() >= LAST_NEXT_ENTRY && Region::ALL.iter().any(|r| next_entry(gpt, *r).is_some())
}

/// Entries 7 to 9 may be used only by an earlier apply.
fn check_next_entries(gpt: &Gpt) -> Result<(), Failed> {
    if gpt.count() < LAST_NEXT_ENTRY {
        return Err(layout("layout: the GPT has fewer than 9 entries".into()));
    }
    for region in Region::ALL {
        let (n, entry) = (region.next_entry(), gpt.entry(region.next_entry()));
        if entry.used() && next_entry(gpt, region).is_none() {
            return Err(layout(format!(
                "layout: entry {n} is in use ({})",
                entry.name
            )));
        }
    }
    Ok(())
}

fn clear_next_entries(gpt: &mut Gpt) {
    for region in Region::ALL {
        if next_entry(gpt, region).is_some() {
            *gpt.entry_mut(region.next_entry()) = Entry::default();
        }
    }
}

/// The table as it is now, read again just before it is changed and written back whole. D60firstboot writes it too (the
/// games entry made, then typed basic data once it has its filesystem): an older copy written over that would undo it,
/// and D60firstboot formats a games entry that is not typed basic data. An error when an entry the update rests on (1 to
/// 3, 7 to 9) is no longer what `gpt` says.
fn reread_table(disk: &Disk, gpt: &mut Gpt) -> Result<(), Failed> {
    let now = Gpt::load(disk).map_err(layout)?;
    let ours = |n: &usize| *n <= LAST_ACTIVE_ENTRY || *n >= Region::Uboot.next_entry();
    let same = now.count() == gpt.count()
        && (1..=LAST_NEXT_ENTRY.min(now.count()))
            .filter(ours)
            .all(|n| {
                let (a, b) = (gpt.entry(n), now.entry(n));
                let what = |e: &Entry| (e.kind, e.first, e.last, e.name.clone());
                (!a.used() && !b.used()) || what(a) == what(b)
            });
    if !same {
        return Err(layout(
            "layout: the system's entries changed meanwhile".into(),
        ));
    }
    *gpt = now;
    Ok(())
}

/// Copies the new U-Boot over the running one. A copy left unfinished is a card that does not start, so the source is
/// read whole before the first write, only what differs is written (nothing, when a power cut came after an earlier
/// copy), and what does not read back right from the card is written again, three times at most.
fn copy_uboot(disk: &Disk, from: u64, to: u64, length: u64, chunk: usize) -> Result<(), Failed> {
    const PASSES: usize = 3;
    let mut last_error = None;
    let mut keep = |result: Result<(), String>| result.map_err(|e| last_error = Some(e)).is_ok();
    let mut want = vec![0; length as usize];
    // False: what is read may be the kernel's copy of a write the card never got, here at first one of an earlier
    // commit in this boot that was cut short.
    let mut flushed = keep(disk.flush());
    disk.read(from, &mut want).map_err(io_error)?;
    let mut have = vec![0; chunk];
    for pass in 0..=PASSES {
        let mut same = true;
        for (i, part) in want.chunks(chunk).enumerate() {
            let at = to + (i * chunk) as u64;
            let have = &mut have[..part.len()];
            if flushed && keep(disk.read(at, have)) && have == part {
                continue;
            }
            same = false;
            if pass < PASSES {
                keep(disk.write(at, part));
            }
        }
        if same {
            return Ok(());
        }
        if pass < PASSES {
            flushed = keep(disk.flush());
        }
    }
    Err(match last_error {
        Some(why) => io_error(why),
        None => Failed::new("readback", "the copied U-Boot reads back different"),
    })
}

/// One slotted region of the card: which half is in use, and which is spare.
#[derive(Debug)]
pub struct Slot {
    pub region: Region,
    /// The entry that names the active half (1 to 3).
    pub entry: usize,
    /// Where its pair starts.
    pub pair: u64,
    /// Of one half.
    pub sectors: u64,
    pub active: u64,
    pub spare: u64,
}

/// The three slots from the table. An error ("layout: ...") when the card does not have the A/B layout: a missing entry,
/// an entry that is in neither half of its pair, or data inside a pair.
pub fn slots(gpt: &Gpt) -> Result<[Slot; 3], String> {
    let start = LAYOUT_BASE / u64::from(gpt.sector_size());
    let mut pair = start;
    let mut slot = |region: Region| {
        let name = region.name();
        let entry = gpt
            .find(name)
            .filter(|n| *n <= LAST_ACTIVE_ENTRY)
            .ok_or_else(|| format!("layout: no entry {name} among entries 1 to 3"))?;
        let (sectors, active) = (gpt.entry(entry).sectors(), gpt.entry(entry).first);
        // Where both halves end, on a disk whose bytes can be counted.
        let end = sectors
            .checked_mul(2)
            .and_then(|both| both.checked_add(pair))
            .filter(|end| end.checked_mul(gpt.sector_size().into()).is_some());
        let spare = match end {
            Some(_) if sectors > 0 && active == pair => pair + sectors,
            Some(_) if sectors > 0 && active == pair + sectors => pair,
            _ => {
                return Err(format!(
                    "layout: {name} is in neither half of its pair at LBA {pair}"
                ));
            }
        };
        let slot = Slot {
            region,
            entry,
            pair,
            sectors,
            active,
            spare,
        };
        pair += 2 * sectors;
        Ok(slot)
    };
    let slots = [
        slot(Region::Uboot)?,
        slot(Region::Boot)?,
        slot(Region::Root)?,
    ];
    // Nothing else may sit in a pair (data starts right behind root's).
    for n in LAST_ACTIVE_ENTRY + 1..=gpt.count() {
        let entry = gpt.entry(n);
        let ours = Region::ALL
            .iter()
            .any(|r| r.next_entry() == n && next_entry(gpt, *r).is_some());
        if entry.used() && !ours && entry.first < pair && entry.last >= start {
            return Err(format!(
                "layout: entry {n} ({}) lies inside the A/B halves",
                entry.name
            ));
        }
    }
    Ok(slots)
}

/// Reads the update file's manifest and checks it against the unit (device, family, signature).
fn check_manifest(o: &Options, file: &[u8]) -> Result<Manifest, Failed> {
    let manifest = Manifest::open(file)?;
    if o.device.is_empty() || manifest.device != o.device {
        let unit = if o.device.is_empty() {
            "unknown".into()
        } else {
            show(&o.device)
        };
        let why = format!(
            "the file is for {}, this unit is {unit}",
            show(&manifest.device)
        );
        return Err(Failed::new("device", why));
    }
    if manifest.family != o.family {
        let why = format!("the file is for family {}", show(&manifest.family));
        return Err(Failed::new("family", why));
    }
    // The security audit's slot (TODO.md, "signed updates"): no scheme is known yet.
    if manifest.signature != b"none" {
        let why = format!(
            "signature scheme {} is not known here",
            show(&manifest.signature)
        );
        return Err(Failed::new("signature", why));
    }
    Ok(manifest)
}

/// The same, and reads every image and compares its SHA-256.
pub fn check(o: &Options, file: &[u8]) -> Result<Manifest, Failed> {
    let manifest = check_manifest(o, file)?;
    let file = open_file(file)?;
    for image in &manifest.images {
        read_image(&file, image, o.chunk, |_, _| Ok(()))?;
    }
    Ok(manifest)
}

pub fn apply(o: &Options, file: &[u8]) -> Outcome {
    (o.progress)("checking", 0);
    let manifest = check_manifest(o, file)?;
    let version = &manifest.version;
    if o.on_trial() {
        let why = "this boot is the trial of an update that is not yet the card's";
        return Err(Failed::new("busy", why));
    }
    let disk = Disk::open(&o.disk_path()?, true).map_err(io_error)?;
    // An apply whose session ended goes on writing, and the new session knows nothing of it.
    if !disk.lock() {
        return Err(Failed::new(
            "busy",
            "another thimsy-update is writing the card",
        ));
    }
    let mut gpt = Gpt::load(&disk).map_err(layout)?;
    let slots = slots(&gpt).map_err(layout)?;
    check_next_entries(&gpt)?;

    // Never write the halves the running root is in.
    let running = o
        .running_root()
        .ok_or_else(|| layout("cannot tell where the running root starts".into()))?;
    let per_sector = u64::from(gpt.sector_size() / 512);
    for slot in &slots {
        if (slot.spare * per_sector..(slot.spare + slot.sectors) * per_sector).contains(&running) {
            let why = format!("the running root is in {}'s spare half", slot.region.name());
            return Err(Failed::new("busy", why));
        }
    }

    // What to write: each image into its region's spare; U-Boot only when it changed.
    let mut jobs = vec![];
    for slot in &slots {
        let Some(image) = manifest.image(slot.region) else {
            continue;
        };
        if image.size > disk.at(slot.sectors) {
            let why = format!(
                "{} is larger than the {} entry",
                show(&image.member),
                slot.region.name()
            );
            return Err(Failed::new("space", why));
        }
        if slot.region == Region::Uboot {
            let have = hash_disk(&disk, disk.at(slot.active), image.size, o.chunk, |_| {})?;
            if have.as_bytes() == image.sha256 {
                o.say("U-Boot is unchanged; not written");
                continue;
            }
        }
        jobs.push((image, slot));
    }
    let total: u64 = jobs.iter().map(|(image, _)| 2 * image.size).sum();

    // Before the first write: a file that went away with its drive costs no waiting trial.
    let file = open_file(file)?;

    // An earlier trial that never booted goes first, so a power cut from here on leaves a card that boots its current
    // system: the record, then the entries.
    let old = read_record(&disk)?;
    if old.state != State::None || any_next_entry(&gpt) {
        clear_record(&disk, &old.version)?;
        reread_table(&disk, &mut gpt)?;
        clear_next_entries(&mut gpt);
        gpt.save(&disk).map_err(io_error)?;
        o.say("an earlier update that had not been started was dropped");
    }

    let (mut progressed, mut shown) = (0, None);
    let mut step = |state: &str, bytes: u64| {
        progressed += bytes;
        let percent = (u128::from(progressed) * 100 / u128::from(total.max(1))).min(99) as u32;
        if shown.replace(percent) != Some(percent) {
            (o.progress)(state, percent);
        }
    };
    for (image, slot) in &jobs {
        let (member, region) = (show(&image.member), slot.region.name());
        o.say(&format!(
            "writing {member} into {region}'s spare half at LBA {}",
            slot.spare
        ));
        read_image(&file, image, o.chunk, |done, part| {
            disk.write(disk.at(slot.spare) + done, part)
                .map_err(io_error)?;
            step("writing", part.len() as u64);
            Ok(())
        })?;
    }
    disk.flush().map_err(io_error)?;
    for (image, slot) in &jobs {
        let back = hash_disk(&disk, disk.at(slot.spare), image.size, o.chunk, |n| {
            step("verifying", n)
        })?;
        if back.as_bytes() != image.sha256 {
            let why = format!("{}'s spare half reads back different", slot.region.name());
            return Err(Failed::new("readback", why));
        }
    }

    // Name the new halves in the table as it is after these minutes, then start the trial.
    reread_table(&disk, &mut gpt)?;
    let mut flags = 0;
    for (_, slot) in &jobs {
        *gpt.entry_mut(slot.region.next_entry()) = Entry {
            kind: gpt.entry(slot.entry).kind,
            unique: random_guid()?,
            first: slot.spare,
            last: slot.spare + slot.sectors - 1,
            attributes: 0,
            name: slot.region.next_name().into(),
        };
        flags |= slot.region.flag();
    }
    gpt.save(&disk).map_err(io_error)?;
    let trial = Record {
        state: State::Trial,
        tries: TRIAL_BOOTS,
        flags,
        version: version.clone(),
        boot_id: o.boot_id(),
    };
    write_record(&disk, &trial)?;
    o.say(&format!(
        "update {} is ready: the next boot tries it",
        show(version)
    ));
    (o.progress)("ready", 100);
    Ok(Done::new("ready", version))
}

pub fn commit(o: &Options) -> Outcome {
    if !o.on_trial() {
        return Ok(Done::none());
    }
    let disk = Disk::open(&o.disk_path()?, true).map_err(io_error)?;
    // Another updater is at work.
    if !disk.lock() {
        return Ok(Done::none());
    }
    let mut gpt = Gpt::load(&disk).map_err(layout)?;
    let slots = slots(&gpt).map_err(layout)?;
    let next = |region| next_entry(&gpt, region).map(|e| (e.first, e.last));
    let (uboot_next, Some(boot_next), Some(root_next)) =
        (next(Region::Uboot), next(Region::Boot), next(Region::Root))
    else {
        // Committed already.
        return Ok(Done::none());
    };
    let per_sector = u64::from(gpt.sector_size() / 512);
    if o.running_root()
        .is_none_or(|start| root_next.0.checked_mul(per_sector) != Some(start))
    {
        return Err(Failed::new("busy", "the running root is not root_next"));
    }
    let version = read_record(&disk)?.version;
    (o.progress)("committing", 0);

    // U-Boot's entry moves only where the SPL follows it (linux/docs/update.md, check U1). Otherwise a changed U-Boot is
    // copied over the running one first, before the table changes, the one step with no way back: a copy that fails
    // leaves the trial and uboot_next in place, so the next trial boot's first frame tries it again; a power cut after
    // the copy and before the table is saved gives another trial boot, whose commit finds nothing left to copy.
    let [uboot, boot, root] = &slots;
    let mut moved = vec![(boot, boot_next), (root, root_next)];
    if let Some(next) = uboot_next {
        if o.spl_follows_uboot_entry {
            moved.push((uboot, next));
        } else {
            o.say("copying the new U-Boot over the running one");
            let [from, to, length] = [next.0, uboot.active, uboot.sectors].map(|lba| disk.at(lba));
            copy_uboot(&disk, from, to, length, o.chunk)?;
        }
    }

    // Then the table: from now on the card boots the new system by its plain names.
    reread_table(&disk, &mut gpt)?;
    for (slot, (first, last)) in moved {
        let active = gpt.entry_mut(slot.entry);
        (active.first, active.last) = (first, last);
    }
    clear_next_entries(&mut gpt);
    gpt.save(&disk).map_err(io_error)?;
    clear_record(&disk, &version)?;
    o.say(&format!(
        "update {} is now the card's system",
        show(&version)
    ));
    (o.progress)("installed", 100);
    Ok(Done::new("installed", &version))
}

pub fn settle(o: &Options) -> Outcome {
    // A trial boot is commit's work.
    if o.on_trial() {
        return Ok(Done::none());
    }
    let disk = Disk::open(&o.disk_path()?, true).map_err(io_error)?;
    if !disk.lock() {
        return Ok(Done::none());
    }
    let record = read_record(&disk)?;
    let mut gpt = Gpt::load(&disk).map_err(layout)?;
    let entries = any_next_entry(&gpt);
    let tried = match record.state {
        State::None if !entries => return Ok(Done::none()),
        // Written in this boot: it waits for the reboot that starts it.
        State::Trial if !record.boot_id.is_empty() && record.boot_id == o.boot_id() => {
            return Ok(Done::none());
        }
        State::None => false,
        State::Trial => entries,
        State::Failed => true,
    };
    let version = &record.version;
    if record.state != State::None {
        clear_record(&disk, version)?;
    }
    if entries {
        reread_table(&disk, &mut gpt)?;
        clear_next_entries(&mut gpt);
        gpt.save(&disk).map_err(io_error)?;
    }
    if !tried {
        // What an earlier card or a cut left.
        return Ok(Done::new("none", version));
    }
    o.say(&format!(
        "update {} did not start; the card keeps its system",
        show(version)
    ));
    Ok(Done::new("rolled-back", version))
}

/// Key=value lines about the card: the slots, the next entries, the record.
pub fn status(o: &Options) -> Vec<u8> {
    let name = match o.disk_path() {
        Ok(name) => name,
        Err(e) => return format!("error={}\n", e.reason).into(),
    };
    let (disk, gpt) = match Disk::open(&name, false).and_then(|d| Gpt::load(&d).map(|g| (d, g))) {
        Ok(both) => both,
        Err(why) => return format!("error={why}\n").into(),
    };
    let mut out = [&b"disk="[..], &name, b"\n"].concat();
    let mut line =
        |key: &str, value: &[u8]| out.extend([key.as_bytes(), b"=", value, b"\n"].concat());
    match slots(&gpt) {
        Ok(slots) => {
            for slot in slots {
                let name = slot.region.name();
                line(
                    &format!("{name}.half"),
                    if slot.active == slot.pair { b"a" } else { b"b" },
                );
                line(
                    &format!("{name}.active_lba"),
                    slot.active.to_string().as_bytes(),
                );
                line(
                    &format!("{name}.spare_lba"),
                    slot.spare.to_string().as_bytes(),
                );
            }
        }
        Err(why) => line("layout", why.as_bytes()),
    }
    for region in Region::ALL {
        if let Some(entry) = next_entry(&gpt, region) {
            line(
                &format!("{}_lba", region.next_name()),
                entry.first.to_string().as_bytes(),
            );
        }
    }
    if let Ok(record) = read_record(&disk) {
        let state = ["none", "trial", "failed"][record.state as usize];
        line("record.state", state.as_bytes());
        line("record.tries", record.tries.to_string().as_bytes());
        line("record.version", &record.version);
    }
    line("trial_boot", if o.on_trial() { b"1" } else { b"0" });
    out
}
