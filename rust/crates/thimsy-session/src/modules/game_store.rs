// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! GameStore (DECISIONS.md ROOT-ORDERS-3): the few settings a game's process reads, copied out of the store for it. A
//! game and an app are not nano and not in its group (ROOT-ORDERS-1), so they open neither /run/thimsy/props, whose
//! keys are also how the session is asked for things, nor persist.props, which holds the user's accounts. What runs
//! inside a game still reads settings there while it plays: the plane hook's shader, BFI and refresh rate, the
//! equalizer's and the speaker effects' switches, the ALSA plugin's card. This module keeps those keys, and no others,
//! in a second store of the same layout that everyone may read and only root may write:
//!
//!   /run/thimsy/game/props/<sys.* key>   and   /run/thimsy/game/persist.props
//!
//! and gives each launch THIMSY_RUN_DIR and THIMSY_PERSIST_FILE, which every reader of the store already follows. A key
//! is written again when it changes, and all are checked when a launch is prepared, so a game never starts on an older
//! value than Nano's last. Nothing written there comes back: the session reads only the real store.

use std::collections::BTreeMap;
use std::fs::{self, Permissions};
use std::io;
use std::os::unix::fs::PermissionsExt;

use thimsy_base::atomic_file::{self, WriteOptions, make_dirs};
use thimsy_base::config::escape_value;
use thimsy_base::{show, sys};

use crate::core::module::{Context, Declarations, Env, GameInfo, Module, key_pattern_matches};

pub fn make() -> Box<dyn Module> {
    Box::new(GameStore::default())
}

/// S00base makes the folder, before anything runs as nano (/run/thimsy is group nano's).
pub const DIR: &str = "/run/thimsy/game";
pub const RUN_DIR: &str = "/run/thimsy/game/props";
pub const PERSIST_FILE: &str = "/run/thimsy/game/persist.props";

/// What the programs inside a game read, and nothing that names an account, a network or a request. A prefix ends in
/// '.'.
const SHOWN: [&str; 12] = [
    // libthimsy-shade's store (ts_store_key_kept) and the plane hook's refresh rate
    "persist.gammaos.shader.",
    "sys.thimsy.shader.",
    "persist.gammaos.bfi.enable",
    "persist.gammaos.bfi.mode",
    "persist.gammaos.bfi.black_floor",
    "persist.gammaos.refresh.lock",
    "persist.gammaos.refresh.rate",
    "sys.thimsy.game.package",
    "sys.gammaos.nano.app_launched",
    // libthimsy-audioroute (the card, Bluetooth) and thimsy-eq (EqProps.h)
    "sys.thimsy.audio.card",
    "sys.thimsy.audio.a2dp",
    "sys.thimsy.audio.headphones",
];
/// thimsy-eq's families (EqProps.cpp): each of these and a '.', then the setting's own name.
const SHOWN_FAMILIES: [&str; 2] = ["persist.sys.gammaeq", "persist.sys.spk"];

const TIMER_PERSIST: i32 = 1;

fn patterns() -> impl Iterator<Item = String> {
    let families = SHOWN_FAMILIES.map(|family| format!("{family}."));
    SHOWN.map(String::from).into_iter().chain(families)
}

/// Whether a game may read a key.
pub fn shown(key: &str) -> bool {
    patterns().any(|pattern| key_pattern_matches(&pattern, key))
}

type Keys = BTreeMap<String, Vec<u8>>;

fn is_persist(key: &str) -> bool {
    key.starts_with("persist.")
}

/// The persist file's text for these keys (the persist.* ones; ConfigStore's own format).
fn persist_text(keys: &Keys) -> Vec<u8> {
    let lines = keys
        .iter()
        .filter(|(key, _)| is_persist(key))
        .map(|(key, value)| [key.as_bytes(), b"=", &escape_value(value), b"\n"].concat());
    lines.collect::<Vec<_>>().concat()
}

/// The store's keys that a game may read.
fn wanted(ctx: &Context) -> Keys {
    let all = ctx.store().list(b"").into_iter();
    all.filter_map(|(key, value)| Some((String::from_utf8(key).ok()?, value)))
        .filter(|(key, _)| shown(key))
        .collect()
}

/// Everyone may read it. False when it was not written, which is logged.
fn write(ctx: &Context, name: &str, text: &[u8]) -> bool {
    let options = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    let written = atomic_file::write(&ctx.path(name), text, &options);
    if let Err(why) = &written {
        ctx.log(format!("cannot write {name}: {why}"));
    }
    written.is_ok()
}

#[derive(Default)]
struct GameStore {
    /// What is in [`RUN_DIR`]
    run: Keys,
    /// What is in [`PERSIST_FILE`], once it was written
    persist: Option<Vec<u8>>,
}

impl GameStore {
    fn publish(&mut self, ctx: &Context) {
        let now = wanted(ctx);
        let gone: Vec<String> = self
            .run
            .keys()
            .filter(|key| !now.contains_key(*key))
            .cloned()
            .collect();
        for (key, value) in now.iter().filter(|(key, _)| !is_persist(key)) {
            self.put_run(ctx, key, value);
        }
        for key in gone {
            self.put_run(ctx, &key, b"");
        }
        self.publish_persist(ctx, &now);
    }

    fn publish_persist(&mut self, ctx: &Context, now: &Keys) {
        ctx.cancel_timer(TIMER_PERSIST);
        let text = persist_text(now);
        if self.persist.as_ref() != Some(&text) && write(ctx, PERSIST_FILE, &text) {
            self.persist = Some(text);
        }
    }

    fn put_run(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        let name = format!("{RUN_DIR}/{key}");
        if value.is_empty() {
            if self.run.remove(key).is_some() {
                let _ = fs::remove_file(thimsy_base::path(&ctx.path(name)));
            }
        } else if self.run.get(key).is_none_or(|old| old != value) && write(ctx, &name, value) {
            self.run.insert(key.to_owned(), value.to_vec());
        }
    }
}

impl Module for GameStore {
    fn name(&self) -> &'static str {
        "GameStore"
    }

    fn declare(&self, wants: &mut Declarations) {
        for pattern in patterns() {
            wants.watch(&pattern);
        }
    }

    fn start(&mut self, ctx: &Context) -> bool {
        // Readable by all whatever the session's umask; ro/ because ConfigStore::open makes a missing one, which a game
        // could not.
        for dir in [DIR, RUN_DIR, "/run/thimsy/game/props/ro"] {
            let path = ctx.path(dir);
            let open_to_all = |()| -> io::Result<()> {
                fs::set_permissions(thimsy_base::path(&path), Permissions::from_mode(0o755))
            };
            if let Err(e) = make_dirs(&path, 0o755).and_then(open_to_all) {
                let (path, why) = (show(&path), sys::strerror(sys::code(&e)));
                ctx.log(format!(
                    "cannot make {path}: {why}; games read the default settings"
                ));
                return false;
            }
        }
        self.publish(ctx);
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        if is_persist(key) {
            // One change of a preset is many keys: written once, after the last of them.
            ctx.set_timer(TIMER_PERSIST, ctx.now());
        } else {
            self.put_run(ctx, key, value);
        }
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        self.publish_persist(ctx, &wanted(ctx));
    }

    /// A launch is being prepared: its programs read these before any later change is told.
    fn game_environment(&mut self, ctx: &Context, _game: &GameInfo, env: &mut Env) {
        self.publish(ctx);
        env.set("THIMSY_RUN_DIR", ctx.path(RUN_DIR));
        env.set("THIMSY_PERSIST_FILE", ctx.path(PERSIST_FILE));
    }
}
