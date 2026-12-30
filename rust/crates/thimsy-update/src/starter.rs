// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the start system does (linux/docs/update.md, "The start system"): the card's system is not running, so it can be
//! written. The record says where the update is; this reads it, does the one thing that is next, writes what the start
//! after it does, and says how to go on. Every step can be cut by a power loss: the next start comes here again and does it
//! once more.
//!
//! ```text
//! ready               write the new system, then three starts on trial. A file that was changed: the update is dropped,
//!                     and the card was not touched
//! writing             the same again; what is no longer there or changed: put the old system back
//! trial (used up)     put the old system back
//! restoring           put the old system back
//! nothing usable      a whole update file of the old or the new version on the games drive; without one, a text that
//!                     names it. The card is as it was, and the next start looks again
//! ```
//!
//! Everything it touches is in [`Options`], so the tests run it on image files; crates/thimsy-start is the program.

use std::cell::Cell;

use thimsy_base::show;

use crate::block_map::SystemReader;
use crate::card::{
    CHUNK, LAYOUT_BASE, NotWritten, QUIET, Shape, boot_next, copy_to_card, hash_range, part,
    write_system,
};
use crate::disk::Disk;
use crate::folder::{self, BACKUP, Folder, NEW, NewFile};
use crate::gpt::Gpt;
use crate::hash::Sha256;
use crate::record::{
    Ended, FLAG_BACKUP, FLAG_RETRIED, FLAG_REWRITTEN, FLAG_WHOLE, Pair, Reason, Record, Step, Sum,
};
use crate::update_file::{UpdateFile, files_in};

/// Writing the new system may be cut short this often; then the old one goes back.
const MOST_ATTEMPTS: u32 = 5;

/// What the screen says (nano/bootscreen/NanoBootStatus.h has the words).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Say {
    Checking,
    Installing,
    Verifying,
    PuttingBack,
    LowBattery,
    CardBad,
    OtherCard,
    NeedFile,
}

pub struct Options<'a> {
    /// The card: its whole-disk node.
    pub disk: Vec<u8>,
    /// The games drive's folder, mounted read-only. None when it could not be mounted.
    pub games: Option<Vec<u8>>,
    /// The device's id and the layout's name (the start system's own).
    pub device: Vec<u8>,
    pub layout: Vec<u8>,
    /// Told what is done, and 0 to 100.
    pub say: Box<dyn Fn(Say, u32) + 'a>,
    /// Called before the first write: comes back when there is enough power.
    pub wait_for_power: Box<dyn Fn() + 'a>,
    pub log: Box<dyn Fn(&str) + 'a>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum End {
    Restart,
    CardBad,
    /// The name of the file that helps.
    NeedFile(String),
}

pub fn start_system(o: &Options) -> End {
    let opened = Disk::open(&o.disk, true).and_then(|card| {
        let gpt = Gpt::load(&card)?;
        let shape = Shape::read(&gpt)?;
        let record = Pair::read(&card)?.value;
        Ok(Starter {
            o,
            card,
            gpt,
            shape,
            record,
            rescues: 0,
        })
    });
    match opened {
        Ok(mut starter) => starter.run(),
        Err(why) => card_bad(o, &why),
    }
}

fn card_bad(o: &Options, why: &str) -> End {
    (o.log)(&format!("the card: {why}"));
    (o.say)(Say::CardBad, 0);
    End::CardBad
}

/// Progress over `total` bytes.
fn meter<'a>(o: &'a Options<'a>, what: Say, total: u64) -> impl Fn(u64) + 'a {
    let done = Cell::new(0u64);
    move |bytes| {
        done.set(done.get() + bytes);
        let percent = done.get().saturating_mul(100).checked_div(total);
        (o.say)(what, percent.map_or(100, |percent| percent.min(100) as u32));
    }
}

/// system.bak and system.new, each only when it is exactly what the record says.
#[derive(Default)]
struct Files {
    backup: Option<Disk>,
    backup_size: u64,
    new: Option<(Disk, NewFile)>,
}

impl Files {
    fn open(o: &Options, record: &Record, root_bytes: u64) -> Self {
        let mut files = Self {
            backup_size: record.backup.size,
            ..Default::default()
        };
        let folder = match &o.games {
            None => Err("no games drive".to_owned()),
            Some(games) => Folder::open(games, folder::UPDATE, false),
        };
        let folder = match folder {
            Ok(folder) => folder,
            Err(why) => {
                (o.log)(&format!("no update folder: {why}"));
                return files;
            }
        };
        let both = record.backup.size.saturating_add(record.new_file.size);
        let seen = meter(o, Say::Checking, both);
        let good = |name: &str, want: &Sum| {
            let opened = folder.read(name).and_then(|file| {
                let same =
                    file.size() == want.size && hash_range(&file, 0, want.size, &seen)? == want.sha;
                Ok(same.then_some(file))
            });
            match opened {
                Ok(Some(file)) => return Some(file),
                Ok(None) => (o.log)(&format!("{name}: not what was prepared")),
                Err(why) => (o.log)(&format!("{name}: {why}")),
            }
            None
        };
        // Never longer than its entry, whatever the record says: the settings and the games lie behind it.
        if record.has(FLAG_BACKUP) && record.backup.size <= root_bytes {
            files.backup = good(BACKUP, &record.backup);
        }
        let new = good(NEW, &record.new_file);
        if let Some(file) = new
            && (files.backup.is_some() || record.has(FLAG_WHOLE))
        {
            let old = files.backup.as_ref().map_or(0, |_| record.backup.size);
            match NewFile::read(&file, old) {
                Ok(head) if head.root_size == record.root.size => files.new = Some((file, head)),
                Ok(_) => (o.log)("system.new: another size"),
                Err(why) => (o.log)(&format!("system.new: {why}")),
            }
        }
        files
    }

    /// The old system.
    fn backup(&self) -> Option<SystemReader<'_>> {
        let file = self.backup.as_ref()?;
        Some(SystemReader::whole(file, self.backup_size))
    }

    /// The new system.
    fn new_system(&self) -> Option<SystemReader<'_>> {
        let (file, head) = self.new.as_ref()?;
        let old = self.backup.as_ref();
        let map = head.map.clone();
        Some(SystemReader::new(
            map,
            old,
            file,
            head.blocks_at,
            head.root_size,
        ))
    }
}

/// Which files the last way out looks for.
#[derive(Clone, Copy)]
struct Round {
    /// This round's are the old version's.
    old: bool,
    /// The old version is looked for first.
    want_old: bool,
    /// The new kernel stays: only the new system fits it.
    leave: bool,
}

struct Starter<'a> {
    o: &'a Options<'a>,
    card: Disk,
    gpt: Gpt,
    shape: Shape,
    record: Record,
    rescues: u32,
}

impl Starter<'_> {
    fn run(&mut self) -> End {
        let r = &self.record;
        let (from, to) = (show(&r.from_version), show(&r.version));
        self.log(&format!("step {}, {from} to {to}", r.step.name()));
        if r.step == Step::Idle {
            return self.finish(r.ended, r.reason); // both copies say the same again
        }
        (self.o.say)(Say::Checking, 0);
        if self.shape.running_half != u64::from(r.old_half) {
            // The new kernel is the card's already, so the update was kept: a system is never written here.
            return if self.root_is(&r.root) {
                self.finish(Ended::Installed, Reason::None)
            } else {
                self.rescue(None)
            };
        }
        let files = Files::open(self.o, &self.record, self.shape.root_bytes());
        let backup = files.backup();
        let backup = backup.as_ref();
        // The new system, when it can be installed.
        let new = files
            .new_system()
            .filter(|_| matches!(self.record.step, Step::Ready | Step::Writing))
            .filter(|new| new.size() <= self.shape.root_bytes() && self.new_half_good());
        let r = &self.record;
        match (r.step, new, backup) {
            (Step::Ready, Some(new), _) if backup.is_some() || !r.has(FLAG_BACKUP) => {
                return self.install(&new, backup);
            }
            (Step::Ready, ..) => return self.finish(Ended::NotInstalled, Reason::FilesChanged),
            (Step::Writing, _, Some(old)) if r.attempts >= MOST_ATTEMPTS => {
                return self.restore(old, backup, Ended::NotInstalled, Reason::WriteFailed);
            }
            (Step::Writing, Some(new), _) => return self.install(&new, backup),
            (Step::Writing, None, Some(old)) => {
                return self.restore(old, backup, Ended::NotInstalled, Reason::FilesChanged);
            }
            (Step::Writing, None, None) => {
                if self.root_is(&r.root) && self.new_half_good() {
                    return self.trial();
                }
            }
            (Step::Trial, _, Some(old)) => {
                return self.restore(old, backup, Ended::RolledBack, Reason::TrialFailed);
            }
            (Step::Trial, _, None) => {
                if !r.has(FLAG_RETRIED) && self.root_is(&r.root) {
                    self.record.flags |= FLAG_RETRIED;
                    return self.trial();
                }
            }
            (Step::Restoring, _, Some(old)) => {
                return self.restore(old, backup, r.ended, r.reason);
            }
            (Step::Restoring, _, None) | (Step::Idle, ..) => {}
        }
        let r = &self.record;
        if self.root_is(&r.backup) {
            // Restoring says why the old system went back.
            return match r.ended {
                Ended::None => self.finish(Ended::NotInstalled, Reason::FilesChanged),
                ended => self.finish(ended, r.reason),
            };
        }
        self.rescue(backup)
    }

    fn log(&self, line: &str) {
        (self.o.log)(line);
    }

    fn card_bad(&self, why: &str) -> End {
        card_bad(self.o, why)
    }

    /// Writes the record; an error is how the start then ends.
    fn save(&self) -> Result<(), End> {
        self.record.write(&self.card).map_err(|why| {
            self.log(&why);
            self.card_bad("the record cannot be written")
        })
    }

    fn save_and_restart(&self) -> End {
        self.save().err().unwrap_or(End::Restart)
    }

    /// The card's system is this one.
    fn root_is(&self, want: &Sum) -> bool {
        let seen = meter(self.o, Say::Checking, want.size);
        !want.sha.is_empty()
            && want.size > 0
            && want.size <= self.shape.root_bytes()
            && hash_range(&self.card, self.shape.root_at(), want.size, &seen)
                .is_ok_and(|sha| sha == want.sha)
    }

    fn new_half_good(&self) -> bool {
        let (half, boot) = (u64::from(self.record.new_half), &self.record.boot);
        boot_next(&self.gpt).is_some_and(|next| next.first == half)
            && boot.size > 0
            && boot.size <= self.shape.half_bytes()
            && hash_range(&self.card, self.shape.bytes(half), boot.size, QUIET)
                .is_ok_and(|sha| sha == boot.sha)
    }

    /// The record for the step that begins, with one more attempt when it was this step already.
    fn begin(&mut self, step: Step) -> Result<(), End> {
        (self.o.wait_for_power)();
        let r = &mut self.record;
        let attempts = if r.step == step { r.attempts } else { 0 };
        r.enter(step);
        r.attempts = attempts.wrapping_add(1);
        if step == Step::Writing {
            r.ended = Ended::None;
        }
        self.save()
    }

    fn write(&self, from: &SystemReader, want: &str, what: Say) -> Result<(), NotWritten> {
        let writing = meter(self.o, what, from.size());
        let reading = meter(self.o, Say::Verifying, from.size());
        let at = self.shape.root_at();
        write_system(&self.card, at, from, want, &writing, &reading)
    }

    fn install(&mut self, from: &SystemReader, backup: Option<&SystemReader>) -> End {
        if let Err(end) = self.begin(Step::Writing) {
            return end;
        }
        match self.write(from, &self.record.root.sha, Say::Installing) {
            Ok(()) => self.trial(),
            Err(NotWritten::Card(why)) => {
                self.log(&why);
                self.card_bad("the system was not written")
            }
            // The files were good a moment ago: what they give now is not.
            Err(NotWritten::Source(why)) => {
                self.log(&why);
                match backup {
                    Some(old) => {
                        self.restore(old, backup, Ended::NotInstalled, Reason::FilesChanged)
                    }
                    None => self.rescue(None),
                }
            }
        }
    }

    fn restore(
        &mut self,
        from: &SystemReader,
        backup: Option<&SystemReader>,
        ended: Ended,
        reason: Reason,
    ) -> End {
        (self.record.ended, self.record.reason) = (ended, reason);
        if let Err(end) = self.begin(Step::Restoring) {
            return end;
        }
        match self.write(from, &self.record.backup.sha, Say::PuttingBack) {
            Ok(()) => self.finish(ended, reason),
            Err(NotWritten::Card(why)) => {
                self.log(&why);
                self.card_bad("the old system was not written")
            }
            Err(NotWritten::Source(why)) => {
                self.log(&why);
                self.rescue(backup)
            }
        }
    }

    fn trial(&mut self) -> End {
        self.record.enter(Step::Trial);
        self.record.good = 0;
        self.save_and_restart()
    }

    fn finish(&mut self, ended: Ended, reason: Reason) -> End {
        self.record.enter(Step::Idle);
        (self.record.ended, self.record.reason) = (ended, reason);
        self.save_and_restart()
    }

    /// The last way out. A whole update file is taken only when the system its blocks give is, by its SHA-256, the record's
    /// old or new one: the drive is anyone's. After a trial that failed the old one is looked for first and the new one
    /// written once more at most: the file it was installed from usually lies there still, and would be tried for ever while
    /// the old version's lies beside it.
    fn rescue(&mut self, backup: Option<&SystemReader>) -> End {
        self.rescues += 1;
        let want_old = matches!(self.record.step, Step::Trial | Step::Restoring);
        let leave = self.shape.running_half != u64::from(self.record.old_half);
        let mut files = vec![];
        // Once: a file that reads well once and not again would be taken for ever.
        if let Some(games) = self.o.games.as_ref().filter(|_| self.rescues == 1) {
            for sub in ["", "/Download", "/Linux/var/update"] {
                let folder = [games, sub.as_bytes()].concat();
                let mut names = files_in(&folder);
                names.sort();
                files.extend(names.iter().map(|name| [&folder, &b"/"[..], name].concat()));
            }
        }
        for old in [want_old, !want_old] {
            if !old && want_old && !leave && self.record.has(FLAG_REWRITTEN) {
                break;
            }
            for path in &files {
                let round = Round {
                    old,
                    want_old,
                    leave,
                };
                if let Some(end) = self.rescue_from(path, backup, round) {
                    return end;
                }
            }
        }
        let version = if want_old && !leave {
            &self.record.from_version
        } else {
            &self.record.version
        };
        let (version, device) = (show(version), show(&self.o.device));
        let file = format!("thimsy-linux-{version}-full-{device}.update.tar");
        self.log(&format!("needs {file}"));
        (self.o.say)(Say::NeedFile, 0);
        End::NeedFile(file)
    }

    /// None when this file does not help, or is the other round's.
    fn rescue_from(
        &mut self,
        path: &[u8],
        backup: Option<&SystemReader>,
        round: Round,
    ) -> Option<End> {
        let name = show(path);
        let update = match UpdateFile::open(path) {
            Ok(update) => update,
            Err(failed) => {
                self.log(&format!("{name}: {}", failed.detail));
                return None;
            }
        };
        let (m, r) = (&update.manifest, &self.record);
        let is_old = m.root.sha == r.backup.sha && !round.leave;
        let is_new = m.root.sha == r.root.sha;
        if !m.is_whole()
            || !(is_old || is_new)
            || m.device != self.o.device
            || m.layout != self.o.layout
            || m.root.size > self.shape.root_bytes()
        {
            self.log(&format!("{name}: not one that helps"));
            return None;
        }
        if is_old != round.old {
            return None;
        }
        let map = update.map.clone();
        let from = SystemReader::new(map, None, &update.file, update.blocks_at, m.root.size);
        if !self.gives(&from, &m.root.sha) {
            self.log(&format!("{name}: damaged"));
            return None;
        }
        self.log(&format!("from {name}"));
        if is_old {
            let ended = match r.ended {
                Ended::None => Ended::RolledBack,
                ended => ended,
            };
            return Some(self.restore(&from, backup, ended, r.reason));
        }
        if round.leave {
            return Some(match self.write(&from, &r.root.sha, Say::Installing) {
                Ok(()) => self.finish(Ended::Installed, Reason::None),
                Err(NotWritten::Source(why) | NotWritten::Card(why)) => self.card_bad(&why),
            });
        }
        if !self.new_half_good() && !self.fill_new_half(&update) {
            return None;
        }
        self.record.flags |= FLAG_RETRIED;
        if round.want_old {
            self.record.flags |= FLAG_REWRITTEN;
        }
        Some(self.install(&from, backup))
    }

    /// The whole of the system that this makes is `sha`.
    fn gives(&self, from: &SystemReader, want: &str) -> bool {
        let seen = meter(self.o, Say::Checking, from.size());
        let mut sha = Sha256::new();
        let mut buffer = vec![0; CHUNK];
        let mut at = 0;
        while at < from.size() {
            let part = part(&mut buffer, from.size() - at);
            if from.read(at, part).is_err() {
                return false;
            }
            sha.update(part);
            at += part.len() as u64;
            seen(part.len() as u64);
        }
        sha.hex() == want
    }

    fn fill_new_half(&self, update: &UpdateFile) -> bool {
        let (boot, half) = (&update.manifest.boot, self.shape.other_half);
        let Some(at) = update.boot_at else {
            return false;
        };
        boot_next(&self.gpt).is_some()
            && boot.sha == self.record.boot.sha
            && boot.size <= self.shape.half_bytes()
            && copy_to_card(
                &self.card,
                self.shape.bytes(half),
                (&update.file, at),
                boot.size,
                &boot.sha,
                QUIET,
            )
            .is_ok()
    }
}

/// Of these disks, those whose record is this start's, an update that is not idle with this nonce; and the language that
/// the last of them has.
pub fn cards_of(paths: &[Vec<u8>], nonce: u32) -> (Vec<Vec<u8>>, Option<Vec<u8>>) {
    let mut language = None;
    let mine = paths.iter().filter(|path| {
        let record = Disk::open(path, false)
            .ok()
            .filter(|disk| disk.size() >= LAYOUT_BASE)
            .and_then(|disk| Pair::read(&disk).ok())
            .filter(Pair::any)
            .map(|pair| pair.value)
            .filter(|record| record.step != Step::Idle && record.nonce == nonce);
        let found = record.is_some();
        language = record.map(|record| record.language).or(language.take());
        found
    });
    (mine.cloned().collect(), language)
}
