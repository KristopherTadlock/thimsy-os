// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The way back from a deep sleep that does not wake (CU-ARCD-SLEEP-12), on every image. In a suspend to RAM ("deep")
//! the firmware has the device: when it does not come back, no watchdog runs, and a person holds Power until it is off.
//! Without a note the next start would sleep in deep again, and hang again.
//!
//! So a note goes to the card before each deep suspend and is taken away once the whole wake has run. A start that
//! finds one knows that the last deep sleep did not end: the device sleeps in s2idle from then on, until another image
//! is installed, the settings are erased, or the note is removed by hand ([`DEEP_SLEEP_NOTE`], then a restart). When
//! the note cannot be written (a full or dead card, a /storage that is a tmpfs), nothing could tell the next start, and
//! the sleep is s2idle.
//!
//! A battery that ran out during a sleep that was fine leaves the same note. When the battery was low before the sleep
//! or is low at the start, or the hardware clock went back or on by more than a day, the first such note is only a
//! doubt: deep is tried again, and a second one in a row counts whatever the battery says. A deep sleep that wakes
//! clears the doubt. Only a device that has woken from deep with this image gets the doubt ([`DEEP_SLEEP_PROOF`],
//! written once, at the first such wake): one that never wakes hangs until its battery is empty, and would go dark a
//! second time.
//!
//! The note is one line in root's own folder, written by a child the session waits for only so long. One small write
//! and one removal for each deep sleep, none for an s2idle.

use std::fs::{self, File, OpenOptions};
use std::io::{self, Write};
use std::os::unix::fs::{MetadataExt, OpenOptionsExt};

use thimsy_base::process::{SIGKILL, Status, send_signal};
use thimsy_base::sys::{self as base, ENOENT, ENOTDIR, O_DIRECTORY, O_NOFOLLOW};
use thimsy_base::{atomic_file, path as as_path};

use super::proc::{self, Waited};
use super::sysfs::{Sysfs, parse_int, text};
use crate::core::bytes::parent;
use crate::modules::battery::read_supplies;
use crate::modules::factory_reset::mount_type;

pub const DEEP_SLEEP_NOTE: &str = "/storage/.config/thimsy/root/deep-sleep";
/// The image's name
pub const DEEP_SLEEP_PROOF: &str = "/storage/.config/thimsy/root/deep-sleep-woke";
/// The longest a sleep waits for the card
pub const NOTE_WAIT_MS: i64 = 3000;

const LOW_PERCENT: i32 = 10;
const LONG_SLEEP_S: i64 = 24 * 3600;
const NOTE_MAX: u64 = 1024;

/// The device as it is at one moment.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Moment {
    pub image: Vec<u8>,
    /// The kernel's boot id; empty when unknown
    pub boot: Vec<u8>,
    /// The battery
    pub percent: Option<i32>,
    /// The hardware clock in seconds
    pub rtc: Option<i64>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub enum DeepNote {
    /// No note: nothing against deep
    #[default]
    None,
    /// Written before a deep suspend, and not taken away since
    Asleep {
        at: Moment,
        /// A doubt was open when the sleep began.
        doubted: bool,
    },
    /// The last deep sleep may have ended with an empty battery; the image that wrote it
    Doubt(Vec<u8>),
    /// A deep sleep did not wake: s2idle; the image that wrote it
    Off(Vec<u8>),
    /// A note nobody can read
    Damaged,
}

fn one_line(s: &[u8]) -> Vec<u8> {
    s.iter()
        .map(|c| if *c < 0x20 { b' ' } else { *c })
        .collect()
}

/// The text up to the next `end`, which goes with it: none when nothing is left.
fn next_field<'a>(rest: &mut &'a [u8], end: u8) -> Option<&'a [u8]> {
    if rest.is_empty() {
        return None;
    }
    let (field, after) = match rest.iter().position(|c| *c == end) {
        Some(at) => (&rest[..at], &rest[at + 1..]),
        None => (*rest, &[][..]),
    };
    *rest = after;
    Some(field)
}

impl DeepNote {
    /// The note's line, empty for None.
    pub fn text(&self) -> Vec<u8> {
        match self {
            Self::None => Vec::new(),
            Self::Asleep { at, doubted } => {
                let numbers = format!(
                    "asleep {} {} {} ",
                    at.percent.unwrap_or(-1),
                    at.rtc.unwrap_or(-1),
                    *doubted as i32
                );
                let boot = if at.boot.is_empty() {
                    b"-"
                } else {
                    &at.boot[..]
                };
                text([numbers.as_bytes(), boot, b" ", &one_line(&at.image), b"\n"])
            }
            Self::Doubt(image) => text([b"doubt ", &one_line(image), b"\n"]),
            Self::Off(image) => text([b"off ", &one_line(image), b"\n"]),
            Self::Damaged => b"off \n".to_vec(),
        }
    }

    /// Back from its text as read; empty when there is no file.
    pub fn parse(text: &[u8]) -> Self {
        match text {
            [] => Self::None,
            // Without its newline it was cut short.
            [line @ .., b'\n'] => Self::parse_line(line).unwrap_or(Self::Damaged),
            _ => Self::Damaged,
        }
    }

    fn parse_line(mut rest: &[u8]) -> Option<Self> {
        let rest = &mut rest;
        let image = |rest: &mut _| next_field(rest, b'\n').unwrap_or_default().to_vec();
        match next_field(rest, b' ')? {
            b"asleep" => {
                let percent = parse_int(next_field(rest, b' ')?)?;
                let rtc = parse_int(next_field(rest, b' ')?)?;
                let doubted = match next_field(rest, b' ')? {
                    b"0" => false,
                    b"1" => true,
                    _ => return None,
                };
                let boot = next_field(rest, b' ')?;
                let known = percent != -1;
                let percent = i32::try_from(percent).ok()?;
                (-1..=100).contains(&percent).then(|| Self::Asleep {
                    at: Moment {
                        boot: if boot == b"-" { &[][..] } else { boot }.into(),
                        percent: known.then_some(percent),
                        rtc: Some(rtc).filter(|rtc| *rtc >= 0),
                        image: image(rest),
                    },
                    doubted,
                })
            }
            b"doubt" => Some(Self::Doubt(image(rest))),
            b"off" => Some(Self::Off(image(rest))),
            _ => None,
        }
    }
}

/// Whether the battery may have run out in the sleep that wrote the note.
fn may_have_run_out(then: &Moment, now: &Moment) -> bool {
    let low = |percent: Option<i32>| percent.is_some_and(|p| p <= LOW_PERCENT);
    let clock = then.rtc.zip(now.rtc);
    low(then.percent)
        || low(now.percent)
        // Back: the clock lost its power too.
        || clock.is_some_and(|(then, now)| !(0..=LONG_SLEEP_S).contains(&(now - then)))
}

/// What a start makes of the note it finds. `now`: this start's image, boot id, battery and clock. `proven`: this image
/// has woken the device from deep before.
pub fn judge(found: &DeepNote, now: &Moment, proven: bool) -> DeepNote {
    let off = || DeepNote::Off(now.image.clone());
    match found {
        DeepNote::None => DeepNote::None,
        // Written for a deep sleep, so one is in doubt.
        DeepNote::Damaged => off(),
        // Another image: its kernel gets its own try.
        DeepNote::Asleep {
            at: Moment { image, .. },
            ..
        }
        | DeepNote::Doubt(image)
        | DeepNote::Off(image)
            if *image != now.image =>
        {
            DeepNote::None
        }
        DeepNote::Asleep { at, doubted } => {
            let doubt = if !at.boot.is_empty() && at.boot == now.boot {
                // The device woke, and the session ended before it took the note away.
                if !doubted {
                    return DeepNote::None;
                }
                true
            } else {
                proven && !doubted && may_have_run_out(at, now)
            };
            if doubt {
                DeepNote::Doubt(now.image.clone())
            } else {
                off()
            }
        }
        kept => kept.clone(),
    }
}

#[derive(Debug, Default)]
pub struct DeepSleepGuard {
    sysfs: Sysfs,
    /// One line
    image: Vec<u8>,
    wait_ms: i64,
    /// /storage outlives a restart.
    kept: bool,
    turned_off: bool,
    /// This image has woken from deep.
    proven: bool,
    /// The card may have an Asleep note.
    open: bool,
    /// And it was written for sure.
    armed: bool,
    /// What the card says while no deep sleep is under way
    rest: DeepNote,
    /// One that may still be writing
    pub(super) child: Option<i32>,
}

impl DeepSleepGuard {
    /// Reads the note and settles it. With it the line for the log, when there is something to say. `wait_ms`:
    /// [`NOTE_WAIT_MS`] (the tests, on a busy PC's disk, wait longer).
    pub fn start(sysfs: Sysfs, image: &[u8], wait_ms: i64) -> (Self, Option<String>) {
        let mounts = sysfs.read_all("/proc/mounts").unwrap_or_default();
        let mut guard = Self {
            image: one_line(image),
            wait_ms,
            kept: mount_type(&mounts, b"/storage") != Some(b"tmpfs"),
            sysfs,
            ..Self::default()
        };
        let said = guard.settle();
        (guard, said)
    }

    fn settle(&mut self) -> Option<String> {
        if !self.kept {
            let said = "deep sleep: not on this start, whose /storage is not kept: s2idle";
            return Some(said.into());
        }
        let read = |file: &str| atomic_file::read_regular(&self.sysfs.path(file), NOTE_MAX);
        self.proven = read(DEEP_SLEEP_PROOF).is_ok_and(|text| text == self.proof());
        let (note, found) = match read(DEEP_SLEEP_NOTE) {
            Ok(note) if !note.is_empty() => {
                let found = DeepNote::parse(&note);
                (note, found)
            }
            // As nearly every start: nothing more is read.
            Err(e) if matches!(base::code(&e), ENOENT | ENOTDIR) => return None,
            _ => (Vec::new(), DeepNote::Damaged),
        };
        self.rest = judge(&found, &self.here(), self.proven);
        if found == DeepNote::Damaged || self.rest.text() != note {
            // Not on the card in time, or not at all: this start still keeps to it, and the next one finds the old note
            // and comes to the same end.
            let writer = self.store(&self.rest, false);
            self.child = writer
                .ok()
                .filter(|pid| proc::wait_child(*pid, self.wait_ms) == Waited::TimedOut);
        }
        let was_off = matches!(found, DeepNote::Off(_));
        match self.rest {
            DeepNote::Off(_) => {
                self.turned_off = !was_off;
                let why = if was_off {
                    "off since one did not wake on this image"
                } else {
                    "the last one did not end in a wake"
                };
                Some(format!(
                    "deep sleep: {why}: s2idle until another image is installed or {DEEP_SLEEP_NOTE} is removed"
                ))
            }
            DeepNote::Doubt(_) => Some(
                "deep sleep: the last one did not end in a wake, but the battery may have run out: tried once more"
                    .into(),
            ),
            _ => None,
        }
    }

    pub fn allowed(&self) -> bool {
        self.kept && !matches!(self.rest, DeepNote::Off(_))
    }

    /// This start is the one that turned deep off: the player is told (modules/sleep_notice.rs).
    pub fn turned_off(&self) -> bool {
        self.turned_off
    }

    /// Before a deep suspend: the note is on the card. An error is the reason not to go deep.
    pub fn arm(&mut self) -> Result<(), &'static str> {
        const NO_ANSWER: &str = "the card does not answer";
        // The last removal
        if let Some(child) = self.child {
            if proc::wait_child(child, self.wait_ms) == Waited::TimedOut {
                return Err(NO_ANSWER);
            }
            self.child = None;
        }
        let note = DeepNote::Asleep {
            at: self.here(),
            doubted: matches!(self.rest, DeepNote::Doubt(_)),
        };
        self.open = true;
        let written = match self.store(&note, false) {
            Err(_) => Err("no process to write it"),
            Ok(pid) => match proc::wait_child(pid, self.wait_ms) {
                Waited::Ended(Status::Exited(0)) => Ok(()),
                Waited::TimedOut => {
                    let _ = send_signal(pid, SIGKILL);
                    self.child = Some(pid);
                    Err(NO_ANSWER)
                }
                _ => Err("the card does not take it"),
            },
        };
        self.armed |= written.is_ok();
        // One that is there from a try before still speaks for this sleep.
        if self.armed { Ok(()) } else { written }
    }

    /// The wake's last step has run. `slept`: the device was in deep; false when the suspend was given up or ended in
    /// s2idle, which says nothing against a doubt. Not waited for.
    pub fn woke(&mut self, slept: bool) {
        if !std::mem::take(&mut self.open) {
            return;
        }
        // A deep sleep that came back
        let back = std::mem::take(&mut self.armed) && slept;
        if back {
            self.rest = DeepNote::None;
        }
        if let Ok(pid) = self.store(&self.rest, back && !self.proven) {
            self.child = Some(pid);
            self.proven |= back;
        }
    }

    /// The session's loop collected a child that nobody else knows: its number may be another's soon.
    pub fn reaped(&mut self, pid: i32) {
        if self.child == Some(pid) {
            self.child = None;
        }
    }

    fn proof(&self) -> Vec<u8> {
        text([&self.image, b"\n"])
    }

    fn here(&self) -> Moment {
        let line = |path: &str| self.sysfs.read_line(path);
        Moment {
            image: self.image.clone(),
            boot: line("/proc/sys/kernel/random/boot_id").unwrap_or_default(),
            percent: read_supplies(&self.sysfs).percent,
            rtc: line("/sys/class/rtc/rtc0/since_epoch")
                .and_then(|s| parse_int(&s))
                .filter(|s| *s >= 0),
        }
    }

    /// The child that writes the note, or removes the file for None. `proof`: and writes DEEP_SLEEP_PROOF.
    fn store(&self, note: &DeepNote, proof: bool) -> io::Result<i32> {
        let file = self.sysfs.path(DEEP_SLEEP_NOTE);
        let proof = proof.then(|| (self.sysfs.path(DEEP_SLEEP_PROOF), self.proof()));
        let note = note.text();
        proc::in_child(|| write_note(&file, &note, proof.as_ref()).is_ok())
    }
}

/// In the child. The folder is root's own (S00base), where nano can make no name.
fn write_note(file: &[u8], note: &[u8], proof: Option<&(Vec<u8>, Vec<u8>)>) -> io::Result<()> {
    let dir = File::options()
        .read(true)
        .custom_flags(O_DIRECTORY | O_NOFOLLOW)
        .open(as_path(parent(file)))?;
    let about = dir.metadata()?;
    if about.uid() != base::effective_ids().0 || about.mode() & 0o022 != 0 {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    let temp = text([file, b".new"]);
    if !note.is_empty() {
        put_file(&temp, file, note)?;
    } else if let Err(e) = fs::remove_file(as_path(file))
        && base::code(&e) != ENOENT
    {
        return Err(e);
    }
    if let Some((file, text)) = proof {
        put_file(&temp, file, text)?;
    }
    dir.sync_all()
}

/// The text in `temp`, on the card, then under its name.
fn put_file(temp: &[u8], file: &[u8], text: &[u8]) -> io::Result<()> {
    let _ = fs::remove_file(as_path(temp));
    let mut out = OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(0o600)
        .custom_flags(O_NOFOLLOW)
        .open(as_path(temp))?;
    out.write_all(text)?;
    out.sync_all()?;
    fs::rename(as_path(temp), as_path(file))
}
