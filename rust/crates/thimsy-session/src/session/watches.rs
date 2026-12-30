// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What reaches the session through files: the config store's keys, padd's list of its devices, the kernel's uevents,
//! and the two keys that say how far the first drive scan has come.

use std::cell::{Cell, RefCell};
use std::collections::BTreeSet;
use std::io;

use thimsy_base::boot_marks;
use thimsy_base::sys::{code, monotonic_ms, strerror};
use thimsy_base::uevent::Uevent;
use thimsy_base::{padd, show};

use super::nano::KEY_FIRST_FRAME;
use super::requests::{KEY_DONE, KEY_PADD_REQUEST, KEY_REQUEST, KEY_TAKEN};
use super::volumes::PERSIST_FILE;
use super::{Session, last_name};
use crate::core::audio_route::{
    KEY_AUDIO_CARD, KEY_AUDIO_HEADPHONES, KEY_BT_AUDIO, KEY_VOLUME_RESTORE,
};
use crate::core::bytes::parent;
use crate::core::requests::{Request, parse_powerctl};
use crate::core::{Ms, NEVER};
use crate::io::netlink::UeventSource;
use crate::io::watch::{IN_CLOSE_WRITE, IN_DELETE, IN_MOVED_TO, Watch};

/// "1" once rcD has finished AND the session has read the uevents that were waiting when it did (children.rs,
/// Child::Deferred): D60firstboot's announcement of the games drive is among them, so a reader that waits for this key
/// (Nano's ROM seeding) never sees the empty list from before it. rcD's own deferred-done breadcrumb cannot say that:
/// it is written before the session's loop has read the event. "0" from the session's start until then
/// (linux/docs/session.md).
pub(super) const KEY_DEFERRED_DONE: &str = boot_marks::DEFERRED_DONE_KEY;
/// The two keys of the first drive scan (thimsy_base::boot_marks): D10cards', and the session's answer.
const KEY_CARDS_SENT: &str = boot_marks::CARDS_SENT_KEY;
pub(super) const KEY_DRIVES_SCANNED: &str = boot_marks::DRIVES_SCANNED_KEY;
const KEY_POWERCTL: &str = "sys.powerctl";
const KEY_SCRAPE_RUN: &str = "sys.gammaos.nano.scrape_run";

/// Between two looks for rcD's breadcrumb
pub(super) const DEFERRED_LOOK: Ms = 250;

/// A respawned session waits for an earlier session's rcD to finish, whose breadcrumb is written after its last script
/// (init/lib.sh's thimsy_mark).
#[derive(Clone, Copy)]
pub(super) struct Deferred {
    /// CLOCK_MONOTONIC, the loop's
    pub look_at: Ms,
    /// 300 s after deferred-start, as Nano's own give-up counts it (core/deferred_watch.rs), so past that the key must
    /// not hold its seeding up either. An instant of CLOCK_BOOTTIME, as Nano's is, so a suspend during the wait does
    /// not move it later.
    pub give_up: Ms,
}

pub(super) struct Watches {
    /// The store's run directory, and the two below
    pub changes: Watch,
    /// The persist file's directory, watched while a module needs it
    persist: Cell<Option<i32>>,
    /// The folder of padd's list
    input_list: Cell<Option<i32>>,
    pub uevents: RefCell<Option<UeventSource>>,
    pub deferred: Cell<Option<Deferred>>,
}

impl Watches {
    pub fn new(props: &[u8]) -> io::Result<Self> {
        let changes = Watch::new()?;
        changes.add(props, IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE)?;
        Ok(Self {
            changes,
            persist: Cell::new(None),
            input_list: Cell::new(None),
            uevents: RefCell::default(),
            deferred: Cell::new(None),
        })
    }

    /// A file replaced in the folder (its writer writes it in one step), or written in place.
    fn add_file_folder(&self, dir: &[u8]) -> io::Result<Option<i32>> {
        self.changes
            .add(dir, IN_MOVED_TO | IN_CLOSE_WRITE)
            .map(Some)
    }

    pub fn watch_input_list(&self, dir: &[u8]) -> io::Result<()> {
        self.input_list.set(self.add_file_folder(dir)?);
        Ok(())
    }
}

impl Session {
    // ---- The config store ----

    /// persist.* keys live in one file, not in the run directory the session watches. Only a module watching one makes
    /// the session watch that file's directory too.
    pub(super) fn watch_persist_file(&self) {
        if !self.modules.watches_persist_keys() {
            return;
        }
        let file = self.path(PERSIST_FILE);
        let dir = parent(&file);
        match self.watches.add_file_folder(dir) {
            Ok(watch) => self.watches.persist.set(watch),
            Err(e) => self.log(format!(
                "cannot watch {} for the modules' persist keys: {}",
                show(dir),
                strerror(code(&e))
            )),
        }
    }

    /// Every change of the store that waits now.
    pub(super) fn drain_store(&self) {
        let mut keys = BTreeSet::new();
        let (mut persist, mut input_list) = (false, false);
        for (watch, name) in self.watches.changes.read() {
            if Some(watch) == self.watches.persist.get() {
                persist |= name == last_name(PERSIST_FILE.as_bytes());
            } else if Some(watch) == self.watches.input_list.get() {
                input_list |= name == padd::INPUT_DEVICES_FILE.as_bytes();
            } else if !name.starts_with(b".") {
                keys.extend(String::from_utf8(name)); // every key is plain ASCII
            }
        }
        // First: padd writes its list before Nano goes on, so the players' devices a launch waited for are the games'
        // to open before the request of that launch is taken (CU-BATCH-NEXT3-1).
        if input_list {
            self.update_input_nodes(false);
        }
        // By name, so padd's requests before Nano's: a game's quit before what Nano starts next, a wake before its next
        // sleep.
        for key in &keys {
            self.on_key_changed(key);
        }
        if persist {
            self.on_persist_changed();
        }
    }

    fn on_key_changed(&self, key: &str) {
        match key {
            KEY_FIRST_FRAME if self.is(key, "1") => {
                self.supervise(|s| s.first_frame(monotonic_ms()));
            }
            KEY_CARDS_SENT if self.is(key, "1") => self.drives_announced(),
            // The request, taken and done keys are the session's own and are not offered to the modules.
            KEY_REQUEST => return self.take_requests(),
            KEY_DONE | KEY_TAKEN => return,
            KEY_PADD_REQUEST => self.take_requests_of_padd(),
            KEY_POWERCTL => {
                if let Some(request) = parse_powerctl(&self.get(key)) {
                    self.carry_out(Request {
                        unanswered: true,
                        ..request
                    });
                }
            }
            KEY_SCRAPE_RUN if !self.get(key).is_empty() => {
                self.supervise(|s| s.scrape_requested());
            }
            // AUDIO-BT: the level of the output that plays now, on its mixer
            KEY_AUDIO_CARD | KEY_AUDIO_HEADPHONES => self.follow_volume_output(true),
            KEY_VOLUME_RESTORE => self.volume_after_restore(false),
            KEY_BT_AUDIO if self.is(key, "1") => self.bluetooth_sink_changed(),
            _ => {}
        }
        self.modules.key_changed(key); // a value change only (core/module.rs)
    }

    // ---- Uevents ----

    /// Every uevent waiting now, handled.
    pub(super) fn drain_uevents(&self) {
        let read = self
            .watches
            .uevents
            .borrow_mut()
            .as_mut()
            .map(UeventSource::read);
        let Some(read) = read else { return };
        if read.ended {
            self.log("reading uevents failed");
        }
        for event in &read.list {
            self.on_uevent(event);
        }
    }

    pub(super) fn on_uevent(&self, event: &Uevent) {
        self.apply_node_policy_to_new(event);
        match event.get("SUBSYSTEM") {
            b"block" => self.on_block_uevent(event),
            b"input" => self.on_input_uevent(event),
            _ => {}
        }
        self.modules.uevent(event); // the modules that declared its subsystem
    }

    // ---- The first drive scan ----

    /// The drives that were in at boot are all announced (D10cards has run, or this session scanned): with those
    /// uevents read, the list holds them. It is "the drives" for good only when the boot card's games drive is among
    /// them. On a first boot D60firstboot has yet to make it, and saying so before would have Nano look for games on a
    /// card that has none.
    pub(super) fn drives_announced(&self) {
        if self.is(KEY_DRIVES_SCANNED, "1") {
            return;
        }
        self.drain_uevents();
        if self.volumes.has_games_drive() {
            self.log("the drives that were in are listed, the games drive among them");
            self.set(KEY_DRIVES_SCANNED, "1");
        } else {
            self.log("no games drive on the boot card yet: the first drive scan ends with the deferred services");
        }
    }

    /// rcD's end, or no rcD to wait for: both keys.
    pub(super) fn set_deferred_done(&self) {
        self.volume_after_restore(true);
        self.set(KEY_DRIVES_SCANNED, "1");
        self.set(KEY_DEFERRED_DONE, "1");
    }

    pub(super) fn deferred_mark_is_there(&self) -> bool {
        let mark = format!("{}/{}", boot_marks::DIR, boot_marks::DEFERRED_DONE);
        self.sysfs.exists(mark)
    }

    pub(super) fn look_for_deferred_at(&self) -> Ms {
        self.watches.deferred.get().map_or(NEVER, |d| d.look_at)
    }

    pub(super) fn look_for_deferred(&self, now: Ms) {
        let Some(deferred) = self.watches.deferred.get().filter(|d| now >= d.look_at) else {
            return;
        };
        if self.deferred_mark_is_there() {
            self.log("deferred services finished before this session; reading their announcements");
        } else if thimsy_base::sys::boot_ms() >= deferred.give_up {
            self.log("deferred services did not finish; not holding the first drive scan up");
        } else {
            self.watches.deferred.set(Some(Deferred {
                look_at: now + DEFERRED_LOOK,
                ..deferred
            }));
            return;
        }
        self.watches.deferred.set(None);
        self.drain_uevents(); // D60firstboot's games drive among them, as at rcD's end
        self.set_deferred_done();
    }
}
