// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The file between the one that fetches and the one that plays. It has every byte of the stream at its place, and gives
//! the room of what was played back to the drive, so that hours of a channel do not fill it.
//!
//! One thread writes. Any number may read.

use std::fs::{File, OpenOptions};
use std::io::{self, ErrorKind, Write};
use std::os::fd::AsFd;
use std::os::unix::fs::{FileExt, OpenOptionsExt};
use std::sync::Once;
use std::sync::atomic::{AtomicBool, AtomicI64, AtomicU32, Ordering::SeqCst};
use std::time::{Duration, Instant};

use nano_sys::space;

const KIB: i64 = 1024;
const MIB: i64 = 1024 * KIB;
const GIB: i64 = 1024 * MIB;

/// A session ends at so many bytes: never, as the room is given back.
const MOST_BYTES: i64 = 48 * GIB;
const MOST_RADIO_BYTES: i64 = 64 * GIB;
/// The open fails when no byte came by then.
const FIRST_BYTE: Duration = Duration::from_secs(25);
/// What a reader of sound with some bytes at hand waits for the rest.
const WHOLE_READ: Duration = Duration::from_millis(1500);
const READ_AGAIN: Duration = Duration::from_millis(5);
/// How often one that waits looks.
pub const LOOK_AGAIN: Duration = Duration::from_millis(20);

/// Never given back: a player looks at the beginning again.
const KEPT_HEAD: i64 = MIB;
/// Kept behind the reader, and what a channel's reader has where there is room: the system's extractor and NanoTsDemux
/// can look back a little for the pieces they put together.
const KEPT_BEHIND: i64 = 4 * MIB;
const KEPT_BEHIND_CHANNEL: i64 = 64 * MIB;
/// Given back in steps of so much.
const STEP: i64 = 8 * MIB;
/// A film whose index stands farther behind than this cannot be played as it comes in: its beginning would have to stay
/// on the drive until the index is there, twice (picture and sound).
pub const INDEX_FARTHEST: i64 = KEPT_BEHIND_CHANNEL;

/// How far the stream runs ahead of the reader: a film comes far faster than it plays, a paused channel goes on, and all
/// of it would land on the drive that holds the settings (256 MiB on Linux). Less on a drive that is short of room.
const MOST_AHEAD: i64 = 32 * MIB;
const LEAST_AHEAD: i64 = 4 * MIB;
/// Less free than this is short of room.
const SHORT_ROOM: i64 = 64 * MIB;
/// Never taken: the settings are saved there too.
const LEAST_ROOM: i64 = 16 * MIB;

#[derive(Debug)]
pub struct Ring {
    file: File,
    is_radio: bool,
    /// Bytes that were written, which a reader may have.
    produced: AtomicI64,
    /// Where the farthest read ended, and where the farthest one would.
    read_to: AtomicI64,
    wanted: AtomicI64,
    /// Given back up to here, from [`KEPT_HEAD`] on.
    given_back: AtomicI64,
    is_over: AtomicBool,
    no_room: AtomicBool,
    missed: AtomicBool,
}

/// The names of the files. They are taken away at once.
const PREFIX: &str = "nano_hls_";

/// Removes what a run that ended while a stream played (a crash, the power) left there: its file had a name then.
fn remove_leftovers(folder: &[u8]) {
    for entry in std::fs::read_dir(crate::path(folder))
        .into_iter()
        .flatten()
        .flatten()
    {
        if entry
            .file_name()
            .as_encoded_bytes()
            .starts_with(PREFIX.as_bytes())
        {
            let _ = std::fs::remove_file(entry.path());
        }
    }
}

impl Ring {
    /// Its file is in `folder`. An error comes with the file's path.
    pub fn new(folder: &[u8], is_radio: bool) -> Result<Self, Vec<u8>> {
        static COUNTER: AtomicU32 = AtomicU32::new(0);
        static SWEPT: Once = Once::new();
        let number = COUNTER.fetch_add(1, SeqCst);
        // Before any stream of this run has a file there.
        SWEPT.call_once(|| remove_leftovers(folder));
        let name = format!("/{PREFIX}{}_{number}.ts", std::process::id());
        let path = [folder, name.as_bytes()].concat();
        let mut options = OpenOptions::new();
        options
            .read(true)
            .write(true)
            .create(true)
            .truncate(true)
            .mode(0o644);
        let file = options.open(crate::path(&path)).map_err(|_| path.clone())?;
        // Without its name from here on: it goes with the descriptor, however this process ends.
        let _ = std::fs::remove_file(crate::path(&path));
        Ok(Self::over(file, is_radio))
    }

    fn over(file: File, is_radio: bool) -> Self {
        Self {
            file,
            is_radio,
            produced: AtomicI64::new(0),
            read_to: AtomicI64::new(0),
            wanted: AtomicI64::new(0),
            given_back: AtomicI64::new(0),
            is_over: AtomicBool::new(false),
            no_room: AtomicBool::new(false),
            missed: AtomicBool::new(false),
        }
    }

    pub fn produced(&self) -> i64 {
        self.produced.load(SeqCst)
    }

    /// Nothing more will come: the end, or a dead address.
    pub fn is_over(&self) -> bool {
        self.is_over.load(SeqCst)
    }

    pub fn end(&self) {
        self.is_over.store(true, SeqCst);
    }

    /// A live channel went on without the reader: what comes after the bytes at hand is from later on.
    pub fn missed(&self) -> bool {
        self.missed.load(SeqCst)
    }

    /// The stream ends here: the drive is full, or the session is too long.
    pub fn is_full(&self) -> bool {
        self.no_room.load(SeqCst)
            || self.produced()
                > if self.is_radio {
                    MOST_RADIO_BYTES
                } else {
                    MOST_BYTES
                }
    }

    /// Like pread, but it waits for bytes that are still to come: how many there are, -1 at the end. Once `stopped` says
    /// so it answers at once.
    ///
    /// Of a station it waits for all of them, for a while: what looks for a piece of sound with a part of it at hand
    /// gives up. What reads a channel's packets goes on with one byte.
    pub fn read(&self, at: i64, to: &mut [u8], stopped: impl Fn() -> bool) -> i64 {
        if to.is_empty() {
            return 0;
        }
        let end = at.saturating_add(to.len() as i64);
        self.wanted.fetch_max(end, SeqCst);
        let mut waited = Duration::ZERO;
        let produced = loop {
            if stopped() {
                return -1;
            }
            // First, so that what came before the end is seen.
            let is_over = self.is_over();
            let produced = self.produced();
            let some = at < produced;
            let enough = if self.is_radio { produced >= end } else { some };
            if enough || (some && (is_over || (self.is_radio && waited >= WHOLE_READ))) {
                break produced;
            }
            if is_over {
                return -1;
            }
            std::thread::sleep(READ_AGAIN);
            waited += READ_AGAIN;
            if produced == 0 && waited >= FIRST_BYTE {
                return -1; // never connected
            }
        };
        let count = usize::try_from(produced.saturating_sub(at))
            .unwrap_or(0)
            .min(to.len());
        let Ok(got @ 1..) =
            u64::try_from(at).map_or(Ok(0), |at| self.file.read_at(&mut to[..count], at))
        else {
            return if self.is_over() { -1 } else { 0 };
        };
        let mut end = at + got as i64;
        if at < self.given_back.load(SeqCst) && end > KEPT_HEAD {
            if at >= KEPT_HEAD {
                return -1; // given back to the drive: the end, not zeros
            }
            end = KEPT_HEAD;
        }
        self.read_to.fetch_max(end, SeqCst);
        end - at
    }

    /// Puts a piece of the stream behind the others. False when the stream ends here. The room that is always left may be
    /// gone by then, which is no error.
    pub fn write(&self, piece: &[u8]) -> io::Result<bool> {
        let mut left = piece;
        let no_room = self.no_room.load(SeqCst) || self.free() < LEAST_ROOM;
        let result = if no_room {
            Err(ErrorKind::StorageFull.into())
        } else {
            self.put(&mut left)
        };
        if result.is_err() {
            self.no_room.store(true, SeqCst);
        }
        self.produced
            .fetch_add((piece.len() - left.len()) as i64, SeqCst);
        self.give_back();
        result.map(|()| !self.is_full())
    }

    fn put(&self, left: &mut &[u8]) -> io::Result<()> {
        while !left.is_empty() {
            match (&self.file).write(left) {
                Ok(0) => return Err(ErrorKind::WriteZero.into()),
                Ok(count) => *left = &left[count..],
                Err(e) if e.kind() == ErrorKind::Interrupted => {}
                Err(e) => return Err(e),
            }
        }
        Ok(())
    }

    /// Free on the file's drive.
    fn free(&self) -> i64 {
        // Not known: the write says when it is full.
        space::of_file(self.file.as_fd()).map_or(i64::MAX, |space| {
            i64::try_from(space.available_bytes()).unwrap_or(i64::MAX)
        })
    }

    /// Waits while there is plenty that the reader has not come to yet (a film, a paused channel). `gone_at`: when the
    /// server will have dropped what is fetched next ([`Ring::missed`]).
    pub fn wait_for_reader(&self, gone_at: Option<Instant>, stopped: impl Fn() -> bool) {
        while !stopped() {
            let ahead = self.produced() - self.wanted.load(SeqCst);
            if ahead <= LEAST_AHEAD || (ahead <= MOST_AHEAD && self.free() >= SHORT_ROOM) {
                return;
            }
            if gone_at.is_some_and(|at| Instant::now() > at) {
                self.missed.store(true, SeqCst);
            }
            std::thread::sleep(LOOK_AGAIN);
            // The reader goes on: what it leaves behind makes room.
            self.give_back();
        }
    }

    /// Gives the room of what the reader has left behind back to the drive.
    fn give_back(&self) {
        let before = self.given_back.load(SeqCst);
        let from = before.max(KEPT_HEAD);
        let is_far = |kept: i64| {
            let to = self.read_to.load(SeqCst) - kept;
            (to - from >= STEP).then_some(to)
        };
        let Some(mut to) = is_far(KEPT_BEHIND) else {
            return;
        };
        if !self.is_radio && self.free() >= SHORT_ROOM {
            match is_far(KEPT_BEHIND_CHANNEL) {
                Some(less) => to = less,
                None => return,
            }
        }
        // First: a reader looks here after its read.
        self.given_back.store(to, SeqCst);
        if space::give_back(self.file.as_fd(), from, to - from).is_err() {
            self.given_back.store(before, SeqCst);
        }
    }
}

#[cfg(test)]
mod tests;
