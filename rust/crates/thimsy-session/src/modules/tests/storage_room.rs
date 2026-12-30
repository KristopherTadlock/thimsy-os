// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! StorageRoom: storage_low and storage_full, once each, not over a game.

use std::cell::{Cell, RefCell};
use std::fs::{Permissions, set_permissions};
use std::os::unix::fs::PermissionsExt;
use std::rc::Rc;

use thimsy_base::sys::effective_ids;

use crate::core::module::{Context, Module};
use crate::modules::battery::{TOAST_KEY, notice_json};
use crate::modules::storage_room::*;
use crate::testing::{FakeServices, Rig, text};

const MIB: u64 = 1024 * 1024;
const TOAST: &str = "/storage/.config/thimsy/data/system/nano_prompt/toast.json";

fn room(total: u64, available: u64) -> Room {
    Room { total, available }
}

/// A 4 GB card, and what is free of it.
struct Card {
    rig: Rig,
    available: Rc<Cell<u64>>,
}

impl std::ops::Deref for Card {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

impl Card {
    /// Not started; `more` runs beside it.
    fn with(available: u64, more: Option<Box<dyn Module>>) -> Self {
        let available = Rc::new(Cell::new(available));
        let now = Rc::clone(&available);
        let module = with_probe(Box::new(move |_| Some(room(4096 * MIB, now.get()))));
        let modules = more.into_iter().chain([module]).collect();
        Self {
            rig: Rig::new(modules, FakeServices::new("{}", "")),
            available,
        }
    }

    fn new(available: u64) -> Self {
        Self::with(available, None)
    }

    /// Something was written or deleted, and the next look comes.
    fn look(&self, available: u64) {
        self.available.set(available);
        self.advance(POLL);
    }

    #[track_caller]
    fn told(&self, generation: i64, notice: &str) {
        let json = text(notice_json(generation, notice, "", 10000));
        assert_eq!(self.read(TOAST), json);
    }
}

#[test]
fn the_limits() {
    assert_eq!(low_limit(244 * MIB), 16 * MIB); // a card in use: 5 % would be 12
    assert_eq!(low_limit(4000 * MIB), 200 * MIB);
    assert_eq!(low_limit(100_000 * MIB), 500 * MIB); // Android's most
    let of_244 = |available| state_of(room(244 * MIB, available));
    assert_eq!(of_244(16 * MIB), State::Ok);
    assert_eq!(of_244(16 * MIB - 1), State::Low);
    assert_eq!(of_244(MIB), State::Full);
    assert_eq!(of_244(0), State::Full);
}

#[test]
fn says_nothing_with_room() {
    let card = Card::new(2000 * MIB);
    card.start();
    assert!(card.running("StorageRoom"));
    card.advance(POLL);
    assert_eq!(card.value(TOAST_KEY), "");
}

#[test]
fn says_low_then_full_once_each() {
    let card = Card::new(2000 * MIB);
    card.start();
    card.look(100 * MIB);
    card.told(1, "storage_low");
    card.advance(POLL);
    assert_eq!(card.value(TOAST_KEY), "1");
    card.look(0);
    card.told(2, "storage_full");
    card.look(100 * MIB); // low again, on the way down from full: said already
    assert_eq!(card.value(TOAST_KEY), "2");
}

/// A few files deleted and written again at the limit do not repeat it; room in between does.
#[test]
fn says_it_again_only_after_there_was_room() {
    let card = Card::new(199 * MIB); // the limit is 204
    card.start();
    assert_eq!(card.value(TOAST_KEY), "1");
    for mib in [250, 199, 300, 199] {
        card.look(mib * MIB);
    }
    assert_eq!(card.value(TOAST_KEY), "1");
    card.look(310 * MIB);
    card.look(199 * MIB);
    assert_eq!(card.value(TOAST_KEY), "2");
}

#[test]
fn a_session_started_again_does_not_repeat_it() {
    let card = Card::new(0);
    card.write(TOLD_FILE, "full");
    card.start();
    assert_eq!(card.value(TOAST_KEY), "");
}

/// Holds Nano for a launch and ends it, as the Launch module does.
struct Launcher(Rc<RefCell<Option<Context>>>);

impl Module for Launcher {
    fn name(&self) -> &'static str {
        "Launch"
    }

    fn start(&mut self, ctx: &Context) -> bool {
        *self.0.borrow_mut() = Some(ctx.clone());
        true
    }
}

#[test]
fn waits_for_the_games_end() {
    let launch = Rc::<RefCell<_>>::default();
    let launcher = Box::new(Launcher(Rc::clone(&launch)));
    let card = Card::with(2000 * MIB, Some(launcher));
    card.start();
    let launch = launch.borrow().clone().expect("a started module");
    assert_eq!(launch.hold_nano_for_launch(), Ok(()));
    card.game_pgid.set(900);
    card.look(0);
    card.set_key(WRITE_FAILED_KEY, "1");
    assert_eq!(card.value(TOAST_KEY), "");
    card.game_pgid.set(0);
    launch.launch_ended();
    assert_eq!(card.value(TOAST_KEY), "");
    card.advance(AFTER_LAUNCH);
    card.told(1, "storage_full");
    assert_eq!(card.value(WRITE_FAILED_KEY), "");
}

/// A setting that could not be saved says so at once, also where root's reserve or an inode, not the free room, is what
/// ran out.
#[test]
fn a_failed_setting_says_full_at_once() {
    let card = Card::new(2000 * MIB);
    card.start();
    card.set_key(WRITE_FAILED_KEY, "1");
    card.told(1, "storage_full");
    assert_eq!(card.value(WRITE_FAILED_KEY), ""); // heard: the next failure is a change again
}

#[test]
fn nothing_on_a_tmpfs() {
    let card = Card::new(0);
    card.write("/proc/mounts", "tmpfs /storage tmpfs rw 0 0\n");
    card.start();
    card.set_key(WRITE_FAILED_KEY, "1");
    card.advance(POLL);
    assert_eq!(card.value(TOAST_KEY), "");
}

/// No room for a new file: the notice goes into the one that is there. The folder without write access stands for the
/// full disk.
#[test]
fn the_notice_is_written_on_a_full_disk() {
    if effective_ids().0 == 0 {
        return; // root writes anyway
    }
    let card = Card::new(0);
    card.write(TOAST, "x".repeat(300));
    let file = card.root().at(TOAST);
    let folder = thimsy_base::path(&file).parent().expect("a folder");
    let allow = |mode| set_permissions(folder, Permissions::from_mode(mode)).expect("chmod");
    allow(0o555);
    card.start();
    allow(0o755);
    card.told(1, "storage_full");
    assert_eq!(card.value(TOAST_KEY), "1");
}
