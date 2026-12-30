// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! SystemName: System Settings > System Name on Linux (W40-C9, the owner's Linux settings split of 2026-12-11;
//! FEATURE-GAPS S-11; linux/docs/session.md "SystemName"). Nano stores the name the user typed in [`NAME_KEY`] (shared
//! code, as on Android) and shows it, else the device's model (ro.product.model), else "Thimsy". On Android nothing
//! else reads the key; on Linux the name is the device's name on the network and over Bluetooth:
//!
//! - At the session's start and at each change, the module publishes the name it resolved in [`RESOLVED_KEY`] and sets
//!   the kernel's host name from it ([`hostname_for`]: "Kris's RG35XX" is kris-s-rg35xx). D30net's `hostname -F
//!   /etc/hostname` runs later (rcD) and only while the kernel's name is still unset, so it no longer puts "thimsy"
//!   back. Under --fake-hw the host name goes to <root>/run/fake-hw/hostname instead.
//! - While Bluetooth runs (device.json has it, persist.thimsy.bluetooth.enabled is 1 and bluetoothd is alive by its
//!   pidfile and /proc comm, as D35bluetooth and BtSleep check), it runs `bluetoothctl --timeout 5 system-alias
//!   <name>`: at the start, at each change of the name, when the switch turns on and when the pairing agent becomes
//!   ready (bluetoothd is then on the bus). BlueZ keeps the alias with the adapter's state on the data partition. A
//!   controller that is not there yet (bluetoothctl fails) is asked again every [`RETRY`], [`TRIES`] times at most; one
//!   run at a time, and a change during a run runs once more with the newest name. Without bluetoothctl (exit 127) it
//!   stops asking until the next change.
//! - Syncthing takes the host name as its device name when it makes a fresh config; an existing config keeps the name
//!   set in Nano's Syncthing menu (TODO.md W40-C9).
//!
//! Nothing per frame, and no timer while nothing is asked for.

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::process::Status;
use thimsy_base::{show, sys};

use super::bt_sleep::bluetooth_runs;
use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module, SpawnSpec};
use crate::io::proc::exit_code;
use crate::io::sys::set_host_name;

pub fn make() -> Box<dyn Module> {
    Box::new(SystemName::default())
}

/// Nano's key (Android's name)
pub const NAME_KEY: &str = "persist.gammaos.nano.system_name";
/// The model it falls back to
pub const MODEL_KEY: &str = "ro.product.model";
/// This module's: the name it resolved
pub const RESOLVED_KEY: &str = "sys.thimsy.system.name";
/// D35bluetooth's
pub const BT_ENABLED_KEY: &str = "persist.thimsy.bluetooth.enabled";
/// The pairing agent's
pub const AGENT_READY_KEY: &str = "sys.thimsy.btagent.ready";
/// Where the host name goes under --fake-hw
pub const FAKE_HOSTNAME: &str = "/run/fake-hw/hostname";
const TOOLS_LOG: &str = "/run/thimsy/log/session-tools.log";

pub const RETRY: Ms = 1000;
pub const TRIES: u32 = 10;

const TIMER_RETRY: i32 = 1;

/// The name the device goes by: stored, else model, else "Thimsy". A value of spaces only counts as unset.
pub fn display_name<'a>(stored: &'a [u8], model: &'a [u8]) -> &'a [u8] {
    let named = |name: &&[u8]| name.iter().any(|c| !matches!(c, b' ' | b'\t'));
    [stored, model].into_iter().find(named).unwrap_or(b"Thimsy")
}

/// The most characters of a label in a host name (RFC 1123)
const LABEL_MAX: usize = 63;

/// The host name for a name (RFC 1123, one label): ASCII letters and digits, lowercased; every other run of characters
/// becomes one '-'; no '-' at either end; at most 63 characters; "thimsy" when nothing is left ("Kris's RG-35XX Plus"
/// is kris-s-rg-35xx-plus).
pub fn hostname_for(name: &[u8]) -> String {
    let mut out = String::new();
    for word in name.split(|c| !c.is_ascii_alphanumeric()) {
        let dash = usize::from(!out.is_empty());
        // Room for the '-' and a character
        let room = LABEL_MAX.saturating_sub(out.len() + dash);
        if word.is_empty() || room == 0 {
            continue;
        }
        if dash == 1 {
            out.push('-');
        }
        let word = &word[..word.len().min(room)];
        out.extend(word.iter().map(|c| char::from(c.to_ascii_lowercase())));
    }
    if out.is_empty() {
        out.push_str("thimsy");
    }
    out
}

/// The most bytes of a name in BlueZ
const ALIAS_MAX: usize = 248;

/// The Bluetooth name for a name: the name without control characters, cut to BlueZ's 248 bytes at a whole UTF-8
/// character.
pub fn bluetooth_alias(name: &[u8]) -> Vec<u8> {
    let mut out: Vec<u8> = name
        .iter()
        .copied()
        .filter(|c| !c.is_ascii_control())
        .collect();
    if out.len() > ALIAS_MAX {
        // Back to the first byte of a character (a continuation byte is 10xxxxxx).
        let starts = |at: &usize| out[*at] & 0xc0 != 0x80;
        let cut = (0..=ALIAS_MAX).rev().find(starts).unwrap_or(0);
        out.truncate(cut);
    }
    out
}

#[derive(Default)]
struct SystemName {
    name: Vec<u8>,
    /// The host name last set
    host: String,
    /// A bluetoothctl runs.
    running: bool,
    /// The name changed, or Bluetooth came up, while it ran.
    again: bool,
    tries: u32,
}

impl SystemName {
    fn apply(&mut self, ctx: &Context) {
        let (stored, model) = (ctx.value(NAME_KEY), ctx.value(MODEL_KEY));
        self.name = display_name(&stored, &model).to_vec();
        ctx.set(RESOLVED_KEY, &self.name);
        self.set_hostname(ctx, hostname_for(&self.name));
        self.ask_bluetooth(ctx);
    }

    fn set_hostname(&mut self, ctx: &Context, host: String) {
        if host == self.host {
            return;
        }
        let set = if ctx.fake_hw() {
            let _ = atomic_file::make_dirs(&ctx.path("/run/fake-hw"), 0o755);
            let options = WriteOptions {
                durable: false,
                ..WriteOptions::default()
            };
            let line = format!("{host}\n");
            atomic_file::write(&ctx.path(FAKE_HOSTNAME), line.as_bytes(), &options)
                .map_err(|e| e.to_string())
        } else {
            set_host_name(host.as_bytes()).map_err(|e| sys::strerror(sys::code(&e)))
        };
        match set {
            Ok(()) => {
                ctx.log(format!("host name {host}"));
                self.host = host;
            }
            Err(why) => ctx.log(format!("host name {host} not set: {why}")),
        }
    }

    /// A new round of tries for the newest name.
    fn ask_bluetooth(&mut self, ctx: &Context) {
        self.tries = 0;
        ctx.cancel_timer(TIMER_RETRY);
        if self.running {
            self.again = true;
        } else {
            self.run_alias(ctx);
        }
    }

    fn run_alias(&mut self, ctx: &Context) {
        if !bluetooth_runs(ctx) {
            return; // the next switch-on or agent start asks again
        }
        let alias = bluetooth_alias(&self.name);
        let words = ["--timeout", "5", "system-alias"].map(Vec::from);
        let argv = [vec![ctx.tool("bluetoothctl")], words.into(), vec![alias.clone()]].concat();
        let mut spec = SpawnSpec::new(argv);
        let root = ctx.sysfs().root();
        if !root.is_empty() {
            spec.env.push([b"THIMSY_ROOT=", root].concat());
        }
        spec.log_file = ctx.path(TOOLS_LOG);
        self.again = false;
        self.tries += 1;
        let started = ctx.spawn_then::<Self>(spec, move |module, ctx, _, status| {
            module.alias_ended(ctx, &alias, status);
        });
        self.running = started.is_some();
        if !self.running {
            ctx.log("could not run bluetoothctl");
        }
    }

    fn alias_ended(&mut self, ctx: &Context, alias: &[u8], status: Status) {
        self.running = false;
        match exit_code(status) {
            _ if self.again => self.ask_bluetooth(ctx),
            0 => ctx.log(format!("Bluetooth name {}", show(alias))),
            127 => ctx.log("Bluetooth name not set: no bluetoothctl"),
            _ if self.tries < TRIES => ctx.set_timer_in(TIMER_RETRY, RETRY),
            code => ctx.log(format!("Bluetooth name not set: bluetoothctl exit {code}")),
        }
    }
}

impl Module for SystemName {
    fn name(&self) -> &'static str {
        "SystemName"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .watch(NAME_KEY)
            .watch(BT_ENABLED_KEY)
            .watch(AGENT_READY_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.apply(ctx);
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        if key == NAME_KEY {
            self.apply(ctx);
        } else if value == b"1" {
            self.ask_bluetooth(ctx);
        }
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        self.run_alias(ctx);
    }
}
