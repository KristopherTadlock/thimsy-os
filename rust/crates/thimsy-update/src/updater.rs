// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! System Update on the running device (linux/docs/update.md; DECISIONS.md CU-ONE-COPY). The card has one copy of the
//! system, which is running and so cannot be written; its boot half (the kernel and the start system) is there twice.
//!
//! - [`apply`] checks the update file against this device, copies the system to system.bak on the games drive and puts what
//!   makes the new one into system.new beside it, reads both back, fills the boot half that is not in use, and writes the
//!   record: the next start is the start system's.
//! - (start) The start system writes the new system and gives it three starts (starter.rs).
//! - [`commit`], on a start on trial that has proved itself: the new boot half becomes the card's, the record is cleared
//!   and the two files go.
//! - [`get_programs`] copies programs the user wants back from an update file (linux/docs/programs.md, 6.5).
//! - [`settle`], at the menu of any other start: says how an update ended, and makes the two records, the two partition
//!   tables and the drive's folder what they are with no update. Before D60firstboot has finished a new card's table it
//!   leaves the table alone.
//!
//! Everything it touches is in [`Options`], so the tests run every step on an image file and cut the power between any two
//! writes.

use std::cell::Cell;
use std::collections::BTreeSet;
use std::fs::File;
use std::io::Read;

use thimsy_base::{number, path, show};

use crate::block_map::{self, BLOCK, Run, SystemReader};
use crate::bytes::get32;
use crate::card::{
    BOOT_ENTRY, BOOT_NEXT_ENTRY, BOOT_NEXT_NAME, CHUNK, GAMES_ENTRY, QUIET, Shape,
    boot_image_bytes, boot_next, clear_boot_next, copy_to_card, first_start_done, hash_range, part,
    reread_table,
};
use crate::disk::Disk;
use crate::folder::{self, BACKUP, FOLDERS, Folder, NEW, new_file_head};
use crate::gpt::{Entry, Gpt, Guid};
use crate::hash::Sha256;
use crate::power::Power;
use crate::programs::{self, Program, ProgramList};
use crate::record::{
    Ended, FLAG_BACKUP, FLAG_FILES_LEFT, FLAG_WHOLE, Pair, Record, Step, Sum, TRIAL_BOOTS,
};
use crate::text::{first_line, read_small, value_of, word_of, words};
use crate::update_file::{Failed, UpdateFile, files_in};

/// Starts of the new system that show the menu before the update is kept.
const GOOD_STARTS: u32 = 1;
/// The least battery to install with, in percent.
const APPLY_BATTERY: i32 = 30;
/// How much of the games drive an update leaves free.
pub const DRIVE_SPARE: u64 = 16 << 20;

/// A step that is done, or had nothing to do.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Done {
    /// "ok" (a checked file), "none" (nothing to do), "ready", "installed", "rolled-back", "not-installed", or "done" for
    /// [`get_programs`].
    pub what: &'static str,
    /// The update's, when known.
    pub version: Vec<u8>,
    /// commit and settle: done but for the update's files, as the games drive is not mounted yet. A settle once it is
    /// deletes them.
    pub files_left: bool,
}

impl Done {
    fn new(what: &'static str, version: &[u8]) -> Self {
        Self {
            what,
            version: version.to_vec(),
            files_left: false,
        }
    }

    fn none() -> Self {
        Self::new("none", b"")
    }
}

pub type Outcome = Result<Done, Failed>;

fn failed(reason: impl Into<Vec<u8>>) -> impl FnOnce(String) -> Failed {
    move |why| Failed::new(reason, why)
}

fn io(why: String) -> Failed {
    Failed::new("io", why)
}

fn layout(why: impl Into<String>) -> Failed {
    Failed::new("layout", why)
}

fn busy(why: &str) -> Failed {
    Failed::new("busy", why)
}

/// The update starts from another system than the one that runs.
fn start(version: &[u8], why: &str) -> Failed {
    Failed::new([b"start:", version].concat(), why)
}

/// Told a state ("checking", "writing", "verifying", "ready", "committing", "installed"; [`get_programs`]' "copying") and
/// 0 to 100.
pub type Progress<'a> = Box<dyn Fn(&str, u32) + 'a>;
/// Told a line for the log.
pub type Log<'a> = Box<dyn Fn(&str) + 'a>;

pub struct Options<'a> {
    /// A prefix for /run, /sys, /proc, /storage, /usr and /dev ("" on a unit; the tests' folder).
    pub root: Vec<u8>,
    /// The boot card's whole-disk node; empty reads /run/thimsy/bootdisk.
    pub disk: Vec<u8>,
    /// The games drive's folder; empty looks it up in /proc/self/mountinfo.
    pub games: Vec<u8>,
    /// ro.thimsy.device.id
    pub device: Vec<u8>,
    /// ro.thimsy.family
    pub family: Vec<u8>,
    /// ro.thimsy.version, the running one's.
    pub version: Vec<u8>,
    /// The screen's language, for the start system.
    pub language: Vec<u8>,
    /// The user agreed to have no way back.
    pub without_backup: bool,
    pub progress: Progress<'a>,
    pub log: Log<'a>,
}

impl Default for Options<'_> {
    fn default() -> Self {
        Self {
            root: vec![],
            disk: vec![],
            games: vec![],
            device: vec![],
            family: vec![],
            version: vec![],
            language: vec![],
            without_backup: false,
            progress: Box::new(|_, _| {}),
            log: Box::new(|_| {}),
        }
    }
}

/// A name of a block device, as this family's kernels give them.
fn safe_name(name: &[u8]) -> bool {
    (1..=32).contains(&name.len()) && name.iter().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9'))
}

/// A folder of /proc/self/mountinfo, whose spaces and such are \040.
fn unescaped(text: &[u8]) -> Vec<u8> {
    let mut out = vec![];
    let mut rest = text;
    while let [c, after @ ..] = rest {
        rest = after;
        match after.split_at_checked(3) {
            Some((digits, after)) if *c == b'\\' => {
                let digits = digits.iter().take_while(|c| matches!(c, b'0'..=b'7'));
                let value = digits.fold(0u32, |v, c| v << 3 | u32::from(c - b'0'));
                out.push(value as u8);
                rest = after;
            }
            _ => out.push(*c),
        }
    }
    out
}

impl Options<'_> {
    fn under_root(&self, name: &str) -> Vec<u8> {
        [&self.root, name.as_bytes()].concat()
    }

    fn read(&self, name: &str) -> Vec<u8> {
        read_small(&self.under_root(name))
    }

    /// The first line of a file under the root.
    fn line(&self, name: &str) -> Vec<u8> {
        first_line(&self.read(name)).to_vec()
    }

    fn is_there(&self, name: &str) -> bool {
        std::fs::symlink_metadata(path(&self.under_root(name))).is_ok()
    }

    /// A value of /run/thimsy/bootdisk (S00base, lib.sh's thimsy_save_bootdisk): KEY=VALUE lines.
    fn boot_disk(&self, key: &str) -> Vec<u8> {
        value_of(&self.read("/run/thimsy/bootdisk"), key).to_vec()
    }

    /// The whole-disk node, refusing an eMMC boot (the SD-only principle: Thimsy never writes internal storage) and a
    /// boot disk S00base did not find.
    fn disk_path(&self) -> Result<Vec<u8>, Failed> {
        if !self.disk.is_empty() {
            return Ok(self.disk.clone());
        }
        if self.boot_disk("BOOT_EMMC") == b"1" {
            let why = "this system runs from internal storage, which Thimsy never writes";
            return Err(Failed::new("emmc", why));
        }
        let disk = self.boot_disk("BOOT_DISK");
        if !safe_name(&disk) {
            let why = "no boot disk in /run/thimsy/bootdisk";
            return Err(Failed::new("nodisk", why));
        }
        Ok([&self.root, &b"/dev/"[..], &disk].concat())
    }

    /// Whether the running system is the card's system entry (sysfs counts in 512-byte sectors).
    fn running_root_is(&self, shape: &Shape) -> bool {
        let part = self.boot_disk("ROOT_PART");
        let start = shape
            .root
            .saturating_mul(u64::from(shape.sector_size / 512));
        safe_name(&part)
            && self.line(&format!("/sys/class/block/{}/start", show(&part)))
                == start.to_string().as_bytes()
    }

    fn boot_id(&self) -> Vec<u8> {
        self.line("/proc/sys/kernel/random/boot_id")
    }

    fn command_line(&self) -> Vec<u8> {
        self.line("/proc/cmdline")
    }

    fn on_trial(&self) -> bool {
        booted_trial(&self.command_line())
    }

    /// The boot card's games drive: where its partition is mounted, writable and with a filesystem the start system can
    /// read. Several mounts of it (the launch views): the first of the whole drive.
    fn games_folder(&self) -> Option<Vec<u8>> {
        if !self.games.is_empty() {
            return Some(self.games.clone());
        }
        let disk = self.boot_disk("BOOT_DISK");
        if !safe_name(&disk) {
            return None;
        }
        let p = if disk.last().is_some_and(u8::is_ascii_digit) {
            "p"
        } else {
            ""
        };
        let node = format!("/sys/class/block/{}{p}{GAMES_ENTRY}/dev", show(&disk));
        let device = self.line(&node);
        if device.is_empty() {
            return None;
        }
        self.read("/proc/self/mountinfo")
            .split(|c| *c == b'\n')
            .find_map(|line| {
                let mut fields = words(line);
                let (mounted, from) = (fields.nth(2)?, fields.next()?);
                let (at, options) = (fields.next()?, fields.next()?);
                let kind = fields.skip_while(|word| *word != b"-").nth(1)?;
                let writable = options.split(|c| *c == b',').any(|word| word == b"rw");
                (mounted == device
                    && from == b"/"
                    && matches!(kind, b"exfat" | b"vfat" | b"ext4")
                    && writable)
                    .then(|| [&self.root[..], &unescaped(at)].concat())
            })
    }

    /// D60firstboot is at work on the card's table (its lock).
    fn first_start_at_work(&self) -> Result<(), Failed> {
        if self.is_there("/run/thimsy/boot/firstboot.lock") {
            return Err(busy("the card's first start is still being finished"));
        }
        Ok(())
    }

    /// The running system's list of its programs. None when it has none, or none that can be read: nothing is deleted
    /// then.
    fn running_programs(&self) -> Option<ProgramList> {
        let file = Disk::open(&self.under_root(programs::LIST), false).ok()?;
        let mut text = vec![0; file.size().min(programs::MAX_LIST) as usize];
        file.read(0, &mut text)
            .and_then(|()| ProgramList::parse(&text))
            .inspect_err(|why| self.say(why))
            .ok()
    }

    fn say(&self, line: &str) {
        (self.log)(line);
    }

    fn report(&self, state: &str, percent: u32) {
        (self.progress)(state, percent);
    }
}

/// "thimsy.slot=next" is on the kernel's command line.
pub fn booted_trial(command_line: &[u8]) -> bool {
    word_of(command_line, "thimsy.slot") == b"next"
}

/// The boot card, open and locked, with its table. An apply whose session ended goes on writing, and the new session knows
/// nothing of it: the lock says so.
struct OpenCard {
    disk: Disk,
    gpt: Gpt,
    shape: Shape,
}

impl OpenCard {
    fn open(o: &Options) -> Result<Self, Failed> {
        let disk = Disk::open(&o.disk_path()?, true).map_err(io)?;
        if !disk.lock() {
            return Err(busy("another thimsy-update is writing the card"));
        }
        let gpt = Gpt::load(&disk).map_err(layout)?;
        let shape = Shape::read(&gpt).map_err(layout)?;
        Ok(Self { disk, gpt, shape })
    }
}

/// The table is read again, changed and written, both copies.
fn change_table(disk: &Disk, gpt: &mut Gpt, change: impl FnOnce(&mut Gpt)) -> Result<(), Failed> {
    reread_table(disk, gpt).map_err(layout)?;
    change(gpt);
    gpt.save(disk).map_err(io)
}

/// Never 0, which is what an idle record has.
fn random_word() -> u32 {
    let mut word = [0; 4];
    let read = File::open("/dev/urandom").and_then(|mut f| f.read_exact(&mut word));
    match u32::from_ne_bytes(word) {
        v @ 1.. if read.is_ok() => v,
        _ => 1,
    }
}

/// A random (version 4) GUID for boot_next.
fn random_guid() -> Guid {
    let mut b = [0; 16];
    for word in b.as_chunks_mut().0 {
        *word = random_word().to_ne_bytes();
    }
    b[7] = b[7] & 0x0f | 0x40; // the version is in the third field, low byte first
    b[8] = b[8] & 0x3f | 0x80;
    Guid(b)
}

/// The start system has work to do, by the record: a normal start then only came about because the loader could not read
/// the record. Everything the way on needs stays as it is.
fn start_systems_turn(record: &Record, gpt: &Gpt) -> bool {
    match record.step {
        Step::Writing | Step::Restoring => true,
        Step::Trial => boot_next(gpt).is_some(),
        Step::Idle | Step::Ready => false,
    }
}

/// The folders of Linux/opt that an update wrote down (folder.rs): with them the files of a program that only one of the
/// two systems knows are found as well.
fn folders_of(folder: &Folder) -> BTreeSet<Vec<u8>> {
    let text = folder.read(FOLDERS).ok().and_then(|file| {
        let mut text = vec![0; Some(file.size()).filter(|n| *n <= 65536)? as usize];
        file.read(0, &mut text).ok().map(|()| text)
    });
    let text = text.unwrap_or_default();
    text.split(|c| *c == b'\n').map(<[u8]>::to_vec).collect()
}

/// Clears what an update leaves: the record, boot_next, two tables that differ, and the drive's files, among them the
/// programs that neither the running system nor `next` names. The record says that there may be files until they are
/// deleted, as the games drive is often not mounted yet when the menu shows. True when they are still there for that
/// reason.
fn tidy(
    o: &Options,
    (disk, gpt): (&Disk, &mut Gpt),
    have: &Pair,
    next: Option<&ProgramList>,
) -> Result<bool, Failed> {
    let blank = Record::default().encode();
    let update = have.value.encode() != blank;
    let rest = Record {
        flags: if update { FLAG_FILES_LEFT } else { 0 },
        ..Default::default()
    };
    if !have.same || have.value.encode() != rest.encode() {
        rest.write(disk).map_err(io)?;
    }
    let torn = gpt.from_backup() || !gpt.other_copy_same(disk);
    if boot_next(gpt).is_some() || (torn && first_start_done(gpt)) {
        change_table(disk, gpt, clear_boot_next)?;
    }
    let Some(games) = o.games_folder() else {
        return Ok(update);
    };
    let folder = Folder::open(&games, folder::UPDATE, false).ok();
    if let Some(running) = o.running_programs() {
        let in_use: Vec<_> = [Some(&running), next].into_iter().flatten().collect();
        let folders = folder.as_ref().map(folders_of).unwrap_or_default();
        programs::clean(&games, &in_use, folders);
    }
    if let Some(folder) = folder {
        for name in [BACKUP, NEW, FOLDERS] {
            folder.remove(name.as_bytes());
        }
        if update {
            folder.sync().map_err(io)?;
        }
    }
    if update {
        Record::default().write(disk).map_err(io)?;
    }
    Ok(false)
}

/// The files that lead from the running system to `last`, the first one first: last itself when it is whole or starts from
/// the running system, else the steps in between that lie beside it.
fn chain_to(running: &str, o: &Options, last: UpdateFile) -> Option<Vec<UpdateFile>> {
    let folder_end = last
        .path
        .iter()
        .rposition(|c| *c == b'/')
        .map_or(0, |i| i + 1);
    let folder = last.path[..folder_end].to_vec();
    let mut chain = vec![last]; // the last one first, until the end
    let mut beside: Option<Vec<UpdateFile>> = None;
    while let Some(from) = &chain.last()?.manifest.from
        && from.root.sha != running
    {
        let beside = beside.get_or_insert_with(|| {
            let fits = |file: &UpdateFile| {
                !file.manifest.is_whole()
                    && file.manifest.device == o.device
                    && file.manifest.layout == chain[0].manifest.layout
            };
            files_in(&folder)
                .iter()
                .filter_map(|name| UpdateFile::open(&[&folder[..], name].concat()).ok())
                .filter(fits)
                .collect()
        });
        let i = beside.iter().position(|u| u.manifest.root == from.root)?;
        chain.push(beside.remove(i)); // each at most once, so this ends
    }
    chain.reverse();
    Some(chain)
}

/// Whether the new system's program is to be put on the drive: not when it is there, and not when the user removed it,
/// which is when the running system knows it and its file is not there.
fn wants_program(games: &[u8], running: &ProgramList, program: &Program) -> bool {
    !program.is_there(games)
        && running
            .find(&program.id)
            .is_none_or(|old| old.size_there(games).is_some())
}

/// A program's file to copy, and where it is.
struct Copy<'a> {
    program: &'a Program,
    from: (&'a Disk, u64),
}

impl Copy<'_> {
    /// What it takes of a drive whose files take whole clusters.
    fn room(&self, cluster: u64) -> u64 {
        let size = self.program.size;
        size.checked_next_multiple_of(cluster).unwrap_or(u64::MAX)
    }
}

/// "space" with what is needed and what is missing, in MB.
fn no_space(need: u64, room: u64) -> Failed {
    let megabytes = |bytes: u64| bytes.div_ceil(1_000_000);
    let (need, missing) = (megabytes(need), megabytes(need - room));
    Failed::new(
        format!("space:{need}:{missing}"),
        "the games drive is too full",
    )
}

/// Reads the update file's manifest and shape and checks them against the unit.
fn check_shape(o: &Options, file: &[u8]) -> Result<UpdateFile, Failed> {
    let update = UpdateFile::open(file)?;
    let m = &update.manifest;
    if o.device.is_empty() || m.device != o.device {
        let unit = if o.device.is_empty() {
            "unknown".into()
        } else {
            show(&o.device)
        };
        let why = format!("the file is for {}, this unit is {unit}", show(&m.device));
        return Err(Failed::new("device", why));
    }
    if m.family != o.family {
        let why = format!("the file is for family {}", show(&m.family));
        return Err(Failed::new("family", why));
    }
    // The security audit's slot (TODO.md, "signed updates"): no scheme is known yet.
    if m.signature != b"none" {
        let why = format!("signature scheme {} is not known here", show(&m.signature));
        return Err(Failed::new("signature", why));
    }
    let known = |what: &[u8]| {
        if what.is_empty() {
            "an unknown one".into()
        } else {
            show(what).into_owned()
        }
    };
    let text = o.read("/usr/share/thimsy/card-layout");
    let card = value_of(&text, "layout");
    if card.is_empty() || m.layout != card {
        return Err(layout(format!(
            "the file is for the card layout {}, this card has {}",
            show(&m.layout),
            known(card)
        )));
    }
    let line = o.command_line();
    let loader = word_of(&line, "thimsy.loader");
    if m.loader > 0 && (number::int(loader) as u32) < m.loader {
        let why = format!(
            "the update needs loader {}, this card has {}",
            m.loader,
            known(loader)
        );
        return Err(Failed::new("loader", why));
    }
    Ok(update)
}

fn check_blocks(update: &UpdateFile) -> bool {
    hash_range(&update.file, update.blocks_at, update.blocks_size, QUIET)
        .is_ok_and(|sha| sha == update.manifest.blocks_sha)
}

/// thimsy-update check: the file is for this unit, and its blocks, its boot image and its programs are what their SHA-256
/// says.
pub fn check(o: &Options, file: &[u8]) -> Outcome {
    let update = check_shape(o, file)?;
    let m = &update.manifest;
    let damaged = |why: String| Err(Failed::new("damaged", why));
    if !check_blocks(&update) {
        return damaged("the blocks do not match their SHA-256".into());
    }
    let is = |at: u64, size: u64, want: &str| {
        hash_range(&update.file, at, size, QUIET).is_ok_and(|sha| sha == want)
    };
    if let Some(at) = update.boot_at
        && !is(at, m.boot.size, &m.boot.sha)
    {
        return damaged("boot.img does not match its SHA-256".into());
    }
    let list = parse_list(&update)?.unwrap_or_default();
    for program in &list.programs {
        let good = match update.program(&program.path(), program.size) {
            Some(at) => is(at, program.size, &program.sha),
            None => !m.is_whole(), // a step has only what changed
        };
        if !good {
            return damaged(format!("{} is not what the list names", program.path()));
        }
    }
    Ok(Done::new("ok", &m.version))
}

/// The new system's list of programs, when it has one.
fn parse_list(update: &UpdateFile) -> Result<Option<ProgramList>, Failed> {
    if update.program_list.is_empty() {
        return Ok(None);
    }
    ProgramList::parse(&update.program_list)
        .map(Some)
        .map_err(failed("format"))
}

/// One scale from 0 to 99 over all of the work.
struct Meter<'a> {
    o: &'a Options<'a>,
    total: Cell<u64>,
    moved: Cell<u64>,
    last: Cell<Option<u32>>,
}

impl Meter<'_> {
    fn state(&self, state: &'static str) -> impl Fn(u64) + '_ {
        move |bytes| {
            self.moved.set(self.moved.get() + bytes);
            let percent = (self.moved.get() * 100)
                .checked_div(self.total.get())
                .map_or(99, |percent| percent.min(99) as u32);
            if self.last.replace(Some(percent)) != Some(percent) {
                self.o.report(state, percent);
            }
        }
    }
}

/// The running system's length: the EROFS's own (the card's record of it).
fn running_size(card: &OpenCard) -> Result<u64, Failed> {
    let mut superblock = [0; 128];
    let at = card.shape.root_at().saturating_add(1024);
    card.disk.read(at, &mut superblock).map_err(io)?;
    if get32(&superblock, 0) != 0xe0f5_e1e2 || superblock[12] != 12 {
        let why = "the system entry holds no EROFS with 4 KiB blocks";
        return Err(layout(why));
    }
    let size = u64::from(get32(&superblock, 36)) * BLOCK;
    if size == 0 || size > card.shape.root_bytes() {
        return Err(layout("the system's length"));
    }
    Ok(size)
}

/// apply. `copying` is set while there are new programs on the drive that no system waits for yet.
fn prepare(o: &Options, file: &[u8], copying: &mut bool) -> Outcome {
    o.report("checking", 0);
    let last = check_shape(o, file)?;
    let mut card = OpenCard::open(o)?;
    let shape = card.shape;
    if !o.running_root_is(&shape) {
        let why = "the running system is not the card's system entry";
        return Err(layout(why));
    }
    let running = o.running_programs();
    let next = parse_list(&last)?;
    if last.manifest.root.size > shape.root_bytes() || last.manifest.boot.size > shape.half_bytes()
    {
        return Err(layout("the update is larger than the card's entries"));
    }

    // An update that is still open, by the card's own word: this start may well not be its trial.
    let records = Pair::read(&card.disk).map_err(io)?;
    if records.value.step == Step::Trial && o.on_trial() {
        return Err(busy("this start is the trial of an update"));
    }
    if start_systems_turn(&records.value, &card.gpt) {
        return Err(busy("an update is being written"));
    }
    o.first_start_at_work()?;
    if o.is_there("/storage/.factory-reset") {
        return Err(Failed::new("reset", "a reset waits for the next start"));
    }
    if Power::read(&o.root).too_low(APPLY_BATTERY) {
        let why = "the battery is under 30 % and no charger is there";
        return Err(Failed::new("battery", why));
    }
    let no_drive = || Failed::new("nodrive", "the card's games drive is not there to write to");
    let games = o.games_folder().ok_or_else(no_drive)?;

    // What the files say of themselves before anything is made: the bar's length needs it. The sizes of the programs are
    // the list's word alone here, so the sum may go round, and comes back when those that no file has are taken out.
    let root_at = shape.root_at();
    let old_size = running_size(&card)?;
    let meter = Meter {
        o,
        total: Cell::new(3 * old_size + 2 * last.manifest.root.size + 2 * last.manifest.boot.size),
        moved: Cell::new(0),
        last: Cell::new(None),
    };
    let twice = |program: &Program| program.size.wrapping_mul(2);
    let none = ProgramList::default();
    let known = running.as_ref().unwrap_or(&none);
    let wanted: Vec<&Program> = next
        .iter()
        .flat_map(|list| &list.programs)
        .filter(|program| wants_program(&games, known, program))
        .inspect(|program| {
            let total = meter.total.get().wrapping_add(twice(program));
            meter.total.set(total);
        })
        .collect();

    // The running system's SHA-256, and the files that lead from it to the update.
    let old_sha =
        hash_range(&card.disk, root_at, old_size, &meter.state("checking")).map_err(io)?;
    let newest = last.manifest.from.as_ref().map(|from| from.version.clone());
    let newest = newest.unwrap_or_default();
    let chain = chain_to(&old_sha, o, last).ok_or_else(|| {
        let why = format!("no way from the running system ({old_sha}) to the update");
        start(&newest, &why)
    })?;
    let to = &chain[chain.len() - 1].manifest;
    let from = chain[0].manifest.from.as_ref();
    if from.is_some_and(|from| from.root.size != old_size) {
        return Err(start(&newest, "the running system has another length"));
    }
    if to.root.sha == old_sha {
        o.say("the update is the running version: its files are written again");
    }
    if let Some(bad) = chain.iter().find(|update| !check_blocks(update)) {
        let why = "the blocks do not match their SHA-256";
        let why = format!("{}: {why}", show(&bad.path));
        return Err(Failed::new("damaged", why));
    }

    // Each program from the newest file that has it. One that none has is left out: the player can get it back.
    let find = |program| {
        let found = chain.iter().rev().find_map(|update| {
            let at = update.program(&Program::path(program), program.size)?;
            Some((&update.file, at))
        });
        if found.is_none() {
            let path = program.path();
            o.say(&format!("the update has no {path}: it is left out"));
            let total = meter.total.get().wrapping_sub(twice(program));
            meter.total.set(total);
        }
        found.map(|from| Copy { program, from })
    };
    let copies: Vec<Copy> = wanted.into_iter().filter_map(find).collect();

    // The boot half: the newest file that has one, else the running one, which then must be the one meant.
    let boot = chain.iter().rev().find_map(|u| Some((&u.file, u.boot_at?)));
    let not_the_one = || {
        let why = "the running boot half is not the one the update starts from";
        start(&newest, why)
    };
    let half = shape.running_half;
    if boot.is_none() && boot_image_bytes(&card.disk, &shape, half) != Some(to.boot.size) {
        return Err(not_the_one());
    }
    let boot_from = boot.unwrap_or((&card.disk, shape.bytes(half)));
    let boot_sha = hash_range(boot_from.0, boot_from.1, to.boot.size, QUIET);
    if !boot_sha.is_ok_and(|sha| sha == to.boot.sha) {
        return Err(match boot {
            Some(_) => Failed::new("damaged", "boot.img does not match its SHA-256"),
            None => not_the_one(),
        });
    }

    // The new system's map over the old one and the blocks of every file, renumbered.
    let origins = block_map::merge(chain.iter().map(|update| &update.map));
    let mut map: Vec<Run> = vec![];
    let mut own = 0;
    for origin in &origins {
        let is_own = origin.file.is_some();
        let block = if is_own { own } else { origin.block };
        own += u32::from(is_own);
        match map.last_mut() {
            Some(run) if run.own == is_own && run.first + run.count == block => run.count += 1,
            _ => map.push(Run {
                first: block,
                count: 1,
                own: is_own,
            }),
        }
    }
    let head = new_file_head(&map, own, to.root.size);
    let new_size = head.len() as u64 + u64::from(own) * BLOCK;
    let (backup, whole) = (!o.without_backup, from.is_none());
    if !backup && !whole {
        let why = "without a backup only a whole update can be installed";
        return Err(start(&newest, why));
    }

    // From here on the card is written. What an earlier update left goes first, so a power cut leaves a card that starts
    // its system, with nothing waiting.
    tidy(o, (&card.disk, &mut card.gpt), &records, next.as_ref())?;
    let folder = Folder::open(&games, folder::UPDATE, true).map_err(failed("nodrive"))?;
    let (room, cluster) = folder.room().map_err(|_| no_drive())?;
    let programs = copies.iter().map(|copy| copy.room(cluster));
    let least = programs.fold(new_size + DRIVE_SPARE, u64::saturating_add);
    let need = least.saturating_add(if backup { old_size } else { 0 });
    if room < need {
        // Room for the update alone: the user may do without the way back.
        if whole && backup && room >= least {
            let why = "room for the update and not for the old system";
            return Err(Failed::new("nobackup", why));
        }
        return Err(no_space(need, room));
    }

    // With the files begun and no more, a later settle has to delete them.
    let begun = Record {
        flags: FLAG_FILES_LEFT,
        ..Default::default()
    };
    begun.write(&card.disk).map_err(io)?;
    let mut buffer = vec![0; CHUNK];
    let writing = meter.state("writing");
    if backup {
        let file = folder.make(BACKUP, 0o600).map_err(io)?;
        let mut at = 0;
        while at < old_size {
            let part = part(&mut buffer, old_size - at);
            card.disk.read(root_at + at, part).map_err(io)?;
            file.write(at, part).map_err(io)?;
            at += part.len() as u64;
            writing(part.len() as u64);
        }
        file.flush().map_err(io)?;
    }
    let made = folder.make(NEW, 0o600).map_err(io)?;
    made.write(0, &head).map_err(io)?;
    let mut new_sha = Sha256::new();
    new_sha.update(&head);
    let mut at = head.len() as u64;
    let most = CHUNK / BLOCK as usize;
    let mut left = &origins[..];
    while let [first, ..] = left {
        let Some(number) = first.file else {
            left = &left[1..];
            continue;
        };
        // The blocks that lie one behind the other in one file, up to a chunk.
        let follows = |(n, origin): (u32, &block_map::Origin)| {
            origin.file == first.file && origin.block == first.block + n
        };
        let blocks = (0..)
            .zip(left)
            .take(most)
            .take_while(|o| follows(*o))
            .count();
        let part = &mut buffer[..blocks * BLOCK as usize];
        let update = &chain[number];
        let from = update.blocks_at + u64::from(first.block) * BLOCK;
        update.file.read(from, part).map_err(failed("damaged"))?;
        made.write(at, part).map_err(io)?;
        new_sha.update(part);
        at += part.len() as u64;
        left = &left[blocks..];
        writing(part.len() as u64);
    }
    made.flush().map_err(io)?;
    folder.sync().map_err(io)?;

    // Read both back from the card, and build the new system once without writing it.
    let verifying = meter.state("verifying");
    let read_back = |what: &str| Failed::new("readback", format!("{what} reads back different"));
    let mut backup_file = None;
    if backup {
        let file = folder.read(BACKUP).map_err(io)?;
        if hash_range(&file, 0, old_size, &verifying).map_err(io)? != old_sha {
            return Err(read_back(BACKUP));
        }
        backup_file = Some(file);
    }
    let new_file = folder.read(NEW).map_err(io)?;
    let new_sha = new_sha.hex();
    if hash_range(&new_file, 0, new_size, QUIET).map_err(io)? != new_sha {
        return Err(read_back(NEW));
    }
    let blocks_at = head.len() as u64;
    let built = SystemReader::new(
        map,
        backup_file.as_ref(),
        &new_file,
        blocks_at,
        to.root.size,
    );
    let mut all = Sha256::new();
    let mut at = 0;
    while at < to.root.size {
        let part = part(&mut buffer, to.root.size - at);
        built.read(at, part).map_err(io)?;
        all.update(part);
        at += part.len() as u64;
        verifying(part.len() as u64);
    }
    if all.hex() != to.root.sha {
        let why = "the new system is not the manifest's";
        return Err(Failed::new("damaged", why));
    }

    // The programs, beside the running system's. Where the two systems have them is written down first.
    if running.is_some() || next.is_some() {
        let lists = [&running, &next].into_iter().flatten();
        let folders: BTreeSet<String> = lists.flat_map(ProgramList::folders).collect();
        let text: String = folders.iter().map(|f| format!("{f}\n")).collect();
        let file = folder.make(FOLDERS, 0o600).map_err(io)?;
        file.write(0, text.as_bytes())
            .and_then(|()| file.flush())
            .and_then(|()| folder.sync())
            .map_err(io)?;
        *copying = true;
        for copy in &copies {
            copy.program.copy(&games, copy.from, &writing, &verifying)?;
        }
        folder.sync().map_err(io)?;
    }

    // The boot half that is not in use, and its name in the table as it is after these minutes.
    let half = shape.bytes(shape.other_half);
    copy_to_card(
        &card.disk,
        half,
        boot_from,
        to.boot.size,
        &to.boot.sha,
        &verifying,
    )
    .map_err(failed("readback"))?;
    o.first_start_at_work()?;
    change_table(&card.disk, &mut card.gpt, |gpt| {
        *gpt.entry_mut(BOOT_NEXT_ENTRY) = Entry {
            kind: gpt.entry(BOOT_ENTRY).kind,
            unique: random_guid(),
            first: shape.other_half,
            last: shape.other_half + shape.half_sectors - 1,
            name: BOOT_NEXT_NAME.into(),
            ..Default::default()
        };
    })?;

    let mut record = Record {
        nonce: random_word(),
        flags: if backup { FLAG_BACKUP } else { 0 } | if whole { FLAG_WHOLE } else { 0 },
        old_half: shape.running_half as u32,
        new_half: shape.other_half as u32,
        backup: Sum {
            size: old_size,
            sha: old_sha,
        },
        new_file: Sum {
            size: new_size,
            sha: new_sha,
        },
        root: to.root.clone(),
        boot: to.boot.clone(),
        from_version: o.version.clone(),
        version: to.version.clone(),
        language: o.language.clone(),
        boot_id: o.boot_id(),
        ..Default::default()
    };
    record.enter(Step::Ready);
    *copying = false; // a record that is written half may be the one the next start reads
    record.write(&card.disk).map_err(io)?;
    let version = show(&to.version);
    o.say(&format!(
        "update {version} is prepared: the next start installs it"
    ));
    o.report("ready", 100);
    Ok(Done::new("ready", &to.version))
}

pub fn apply(o: &Options, file: &[u8]) -> Outcome {
    let mut copying = false;
    prepare(o, file, &mut copying).inspect_err(|_| {
        // They take up the drive until the next start's settle otherwise.
        if copying
            && let Some(running) = o.running_programs()
            && let Some(games) = o.games_folder()
            && let Ok(folder) = Folder::open(&games, folder::UPDATE, false)
        {
            programs::clean(&games, &[&running], folders_of(&folder));
        }
    })
}

/// Copies each program of the group ("*": of all) that the running system's list names and the games drive does not have,
/// from any update file for this device that has it. "version" when the file has none of them.
pub fn get_programs(o: &Options, file: &[u8], group: &[u8]) -> Outcome {
    o.report("copying", 0);
    let no_card = |why: &str| Failed::new("nodrive", format!("no boot card: {why}"));
    let disk = o.disk_path().map_err(|_| no_card(""))?;
    let disk = Disk::open(&disk, false).map_err(|why| no_card(&why))?;
    if !disk.lock() {
        return Err(busy("another thimsy-update has the card"));
    }
    o.first_start_at_work()?;
    let running = o.running_programs().ok_or_else(|| {
        let why = "this system has its programs in itself";
        Failed::new("version", why)
    })?;
    let update = UpdateFile::open(file).map_err(|failed| Failed {
        reason: match &failed.reason[..] {
            b"nofile" | b"damaged" => failed.reason,
            // An update for the layout before this one has no programs.
            b"layout" => b"version".into(),
            // No update file this one can read.
            _ => b"format".into(),
        },
        ..failed
    })?;
    if update.manifest.device != o.device {
        let why = format!("the file is for {}", show(&update.manifest.device));
        return Err(Failed::new("device", why));
    }
    let games = o
        .games_folder()
        .ok_or_else(|| Failed::new("nodrive", "the card's games drive is not there to write to"))?;

    let mut copies = vec![];
    let mut absent = 0; // missing on the card and not in the file
    let mut total: u64 = 0;
    for program in &running.programs {
        if (group != b"*" && program.group.as_bytes() != group) || program.is_whole(&games) {
            continue;
        }
        match update.program(&program.path(), program.size) {
            Some(at) => {
                copies.push(Copy {
                    program,
                    from: (&update.file, at),
                });
                total += 2 * program.size;
            }
            None => {
                absent += 1;
                o.say(&format!("the file has no {}", program.path()));
            }
        }
    }
    if absent > 0 && copies.is_empty() {
        let why = "the file has none of the programs that are missing";
        return Err(Failed::new("version", why));
    }
    let folder = Folder::open(&games, programs::FOLDER, true).map_err(failed("nodrive"))?;
    let (room, cluster) = folder.room().map_err(|_| Failed::new("nodrive", ""))?;
    let rooms = copies.iter().map(|copy| copy.room(cluster));
    let need = rooms.fold(DRIVE_SPARE, u64::saturating_add);
    if !copies.is_empty() && room < need {
        return Err(no_space(need, room));
    }
    let meter = Meter {
        o,
        total: Cell::new(total),
        moved: Cell::new(0),
        last: Cell::new(Some(0)),
    };
    let step = meter.state("copying");
    for copy in &copies {
        copy.program
            .copy(&games, copy.from, &step, &step)
            .map_err(|failed| Failed {
                reason: match &failed.reason[..] {
                    b"damaged" => failed.reason,
                    _ => b"io".into(),
                },
                ..failed
            })?;
    }
    if !copies.is_empty() {
        folder.sync().map_err(io)?;
    }
    // Other versions' files of these programs go, unless they are those of an update that is not over.
    if Pair::read(&disk).is_ok_and(|records| records.value.step == Step::Idle) {
        programs::clean(&games, &[&running], BTreeSet::new());
    }
    if absent > 0 {
        let why = format!(
            "{} copied, the file has not the other {absent}",
            copies.len()
        );
        return Err(Failed::new("version", why));
    }
    Ok(Done::new("done", b""))
}

pub fn commit(o: &Options) -> Outcome {
    if !o.on_trial() {
        return Ok(Done::none());
    }
    let mut card = OpenCard::open(o)?;
    let records = Pair::read(&card.disk).map_err(io)?;
    let mut record = records.value.clone();
    if record.step != Step::Trial {
        return Ok(Done::none()); // already kept
    }
    if !o.running_root_is(&card.shape) {
        return Err(busy("the running system is not the card's"));
    }
    o.report("committing", 0);
    record.good = record.good.wrapping_add(1);
    if record.good < GOOD_STARTS {
        record.tries = TRIAL_BOOTS;
        record.write(&card.disk).map_err(io)?;
        return Ok(Done::new("none", &record.version));
    }
    // The table first: with boot_next gone the loader starts the card's system whatever the record says.
    if boot_next(&card.gpt).is_some() {
        change_table(&card.disk, &mut card.gpt, |gpt| {
            let next = gpt.entry(BOOT_NEXT_ENTRY);
            let (first, last) = (next.first, next.last);
            let boot = gpt.entry_mut(BOOT_ENTRY);
            (boot.first, boot.last) = (first, last);
            clear_boot_next(gpt);
        })?;
    }
    let files_left = tidy(o, (&card.disk, &mut card.gpt), &records, None)?;
    let version = show(&record.version);
    o.say(&format!("update {version} is now the card's system"));
    o.report("installed", 100);
    Ok(Done {
        files_left,
        ..Done::new("installed", &record.version)
    })
}

pub fn settle(o: &Options) -> Outcome {
    let mut card = match OpenCard::open(o) {
        Err(failed) if failed.reason == b"busy" => return Ok(Done::none()),
        card => card?,
    };
    let records = Pair::read(&card.disk).map_err(io)?;
    let record = &records.value;
    if record.step != Step::Idle && o.on_trial() {
        return Ok(Done::none()); // commit's work
    }
    let version = &record.version[..];
    // The start system goes on at the next start.
    let goes_on = start_systems_turn(record, &card.gpt);
    // An update prepared in this start waits for the restart that installs it.
    let this_start = !record.boot_id.is_empty() && record.boot_id == o.boot_id();
    if goes_on || (record.step == Step::Ready && this_start) {
        return Ok(Done::new("none", version));
    }
    let (what, version) = match (record.step, record.ended) {
        // Its three starts went by before the start system wrote anything. No version: Nano then says that it could not
        // start, not that its files were changed.
        (Step::Ready, _) => ("not-installed", &b""[..]),
        // Kept, and cut before the record.
        (Step::Trial, _) | (_, Ended::Installed) => ("installed", version),
        (_, Ended::RolledBack) => ("rolled-back", version),
        (_, Ended::NotInstalled) => ("not-installed", version),
        (_, Ended::None) => ("none", version),
    };
    let mut done = Done::new(what, version);
    done.files_left = tidy(o, (&card.disk, &mut card.gpt), &records, None)?;
    Ok(done)
}

/// Key=value lines about the card: the halves, the system, the record's two copies.
pub fn status(o: &Options) -> Vec<u8> {
    let error = |why: &[u8]| [b"error=", why, b"\n"].concat();
    let name = match o.disk_path() {
        Ok(name) => name,
        Err(failed) => return error(&failed.reason),
    };
    let loaded = Disk::open(&name, false).and_then(|disk| Ok((Gpt::load(&disk)?, disk)));
    let (gpt, disk) = match loaded {
        Ok(loaded) => loaded,
        Err(why) => return error(why.as_bytes()),
    };
    let mut lines = vec![];
    match Shape::read(&gpt) {
        Ok(shape) => {
            let half = if shape.running_half < shape.other_half {
                "a"
            } else {
                "b"
            };
            lines.push(format!("boot.half={half}"));
            lines.push(format!("boot.lba={}", shape.running_half));
            lines.push(format!("root.lba={}", shape.root));
            lines.push(format!("root.mib={}", shape.root_bytes() >> 20));
        }
        Err(why) => lines.push(format!("layout={why}")),
    }
    let next = u32::from(boot_next(&gpt).is_some());
    lines.push(format!("boot_next={next}"));
    let same = gpt.other_copy_same(&disk);
    let tables = if same { "same" } else { "differ" };
    lines.push(format!("tables={tables}"));
    let mut out = [b"disk=", &name[..], b"\n"].concat();
    if let Ok(records) = Pair::read(&disk) {
        let copies = match (records.same, records.good_a, records.good_b) {
            (true, ..) => "same",
            (_, true, true) => "differ",
            (_, false, false) => "none",
            _ => "one",
        };
        let record = &records.value;
        lines.push(format!("record.copies={copies}"));
        lines.push(format!("record.step={}", record.step.name()));
        lines.push(format!("record.go={}", record.go));
        lines.push(format!("record.tries={}", record.tries));
        lines.push(format!("record.version={}", show(&record.version)));
    }
    lines.push(format!("trial_boot={}", u32::from(o.on_trial())));
    for line in lines {
        out.extend(line.as_bytes());
        out.push(b'\n');
    }
    out
}
