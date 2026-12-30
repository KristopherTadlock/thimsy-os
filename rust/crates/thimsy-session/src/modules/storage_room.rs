// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! StorageRoom: tells the player when internal storage (/storage, the card's data partition) runs out of room
//! (CU-DATA-ROOM-6). Until now it filled silently: settings were no longer saved, and nothing said so.
//!
//! - storage_low: less free than 5 % of it, at most 500 MB (Android's rule) and at least 16 MiB; in Nano, Android's
//!   words for its own low-storage notification.
//! - storage_full: 1 MiB or less free, or a program could not save a setting: Nano's property layer sets
//!   [`WRITE_FAILED_KEY`] then (nano/compat/src/properties.cpp), and the old settings file stays whole.
//!
//! Free is what games and apps can still take (statvfs's f_bavail): on a card with a reserve (CU-DATA-ROOM-4) Nano can
//! still save for a while after that. Looked at as the session starts and every 60 s, as Battery does.
//!
//! Each is said once, through the shared banner (battery.rs), and again only after there was room (one and a half times
//! the low limit) in between; what was said is kept in /run/thimsy/session, so a session started again does not repeat
//! it. Not over a game: it waits until the player is back in Nano. The home also shows it when it finds it at its first
//! look (nanoprompt::startNotice). Nothing is said when /storage is S00base's tmpfs: VolatileStorage has said what
//! matters there.

use thimsy_base::atomic_file::{self, WriteOptions};

use super::battery::write_notice;
use super::volatile_storage::storage_is_tmpfs;
use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module};
use crate::io::sys;

pub fn make() -> Box<dyn Module> {
    with_probe(Box::new(|path| {
        let (total, available) = sys::space(path).ok()?;
        Some(Room { total, available })
    }))
}

/// The file system of a path; None when it cannot be read.
pub type Probe = Box<dyn Fn(&[u8]) -> Option<Room>>;

/// With another view of the file system: the tests' own.
pub fn with_probe(probe: Probe) -> Box<dyn Module> {
    Box::new(StorageRoom {
        probe,
        teller: Teller::default(),
        off: false,
    })
}

/// "1": a program could not save a setting. nanocompat's.
pub const WRITE_FAILED_KEY: &str = "sys.thimsy.storage.write_failed";
/// What was said already: "low", "full" or nothing
pub const TOLD_FILE: &str = "/run/thimsy/session/storage-room-told";
pub const POLL: Ms = 60_000;
/// The home is up again, and its own launch_failed has been shown.
pub const AFTER_LAUNCH: Ms = 5000;
/// The longest Nano shows a banner
const SHOWN: Ms = 10_000;

const TIMER_LOOK: i32 = 1;
const MIB: u64 = 1024 * 1024;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, PartialOrd, Ord)]
pub enum State {
    #[default]
    Ok,
    Low,
    Full,
}

impl State {
    /// As kept in [`TOLD_FILE`].
    fn text(self) -> &'static str {
        match self {
            Self::Ok => "",
            Self::Low => "low",
            Self::Full => "full",
        }
    }

    /// Nano's kStorageLowKey and kStorageFullKey (nano/NanoPrompt.h); None when there is nothing to say.
    fn notice(self) -> Option<&'static str> {
        match self {
            Self::Ok => None,
            Self::Low => Some("storage_low"),
            Self::Full => Some("storage_full"),
        }
    }
}

/// Both in bytes.
#[derive(Clone, Copy, Debug, Default)]
pub struct Room {
    /// Of the file system
    pub total: u64,
    /// That a game or app can still write
    pub available: u64,
}

/// Free bytes under which storage is low.
pub fn low_limit(total: u64) -> u64 {
    (total / 20).clamp(16 * MIB, 500 * MIB)
}

pub fn state_of(room: Room) -> State {
    if room.available <= MIB {
        State::Full
    } else if room.available < low_limit(room.total) {
        State::Low
    } else {
        State::Ok
    }
}

/// What to say, once each. It holds what was said last.
#[derive(Default)]
struct Teller(State);

impl Teller {
    /// The state to give a notice of now (Full also when a write failed), or Ok for none. It counts as given only with
    /// [`Self::told`].
    fn update(&mut self, room: Room, write_failed: bool) -> State {
        if !write_failed && room.available >= low_limit(room.total) / 2 * 3 {
            self.0 = State::Ok;
        }
        let state = if write_failed {
            State::Full
        } else {
            state_of(room)
        };
        if state > self.0 { state } else { State::Ok }
    }

    fn told(&mut self, state: State) {
        self.0 = self.0.max(state);
    }

    fn restore(&mut self, text: &[u8]) {
        self.0 = match text {
            b"full" => State::Full,
            b"low" => State::Low,
            _ => State::Ok,
        };
    }
}

struct StorageRoom {
    probe: Probe,
    teller: Teller,
    /// /storage is a tmpfs.
    off: bool,
}

impl StorageRoom {
    fn look(&mut self, ctx: &Context) {
        ctx.set_timer_in(TIMER_LOOK, POLL);
        // A key that says a write failed stays set over a game, and is taken back once it has counted.
        if ctx.game_pgid() > 0 {
            return;
        }
        let failed = ctx.is_on(WRITE_FAILED_KEY);
        let room = (self.probe)(&ctx.path("/storage"));
        let Some(room) = room.filter(|room| room.total != 0) else {
            return;
        };
        let before = self.teller.0;
        let say = self.teller.update(room, failed);
        if let Some(notice) = say.notice() {
            let why = if failed {
                ", a setting was not saved"
            } else {
                ""
            };
            let (available, total) = (room.available / 1024, room.total / 1024);
            ctx.log(format!(
                "internal storage: {available} kB of {total} kB free{why}"
            ));
            if !write_notice(ctx, notice, "", SHOWN) {
                return;
            }
            self.teller.told(say);
        }
        if failed {
            ctx.set(WRITE_FAILED_KEY, "");
        }
        let now = self.teller.0;
        if now == before {
            return;
        }
        let options = WriteOptions {
            durable: false,
            ..WriteOptions::default()
        };
        let kept = atomic_file::write(&ctx.path(TOLD_FILE), now.text().as_bytes(), &options);
        if let Err(why) = kept {
            ctx.log(format!("cannot keep what was told: {why}"));
        }
    }
}

impl Module for StorageRoom {
    fn name(&self) -> &'static str {
        "StorageRoom"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.watch(WRITE_FAILED_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.off = storage_is_tmpfs(ctx);
        if self.off {
            return true;
        }
        if let Ok(text) = atomic_file::read(&ctx.path(TOLD_FILE)) {
            self.teller.restore(&text);
        }
        self.look(ctx);
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, value: &[u8]) {
        if !self.off && value == b"1" {
            self.look(ctx);
        }
    }

    fn on_launch_ended(&mut self, ctx: &Context) {
        if !self.off {
            ctx.set_timer_in(TIMER_LOOK, AFTER_LAUNCH);
        }
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        self.look(ctx);
    }
}
