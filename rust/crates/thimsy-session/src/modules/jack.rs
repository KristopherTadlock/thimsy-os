// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Jack (EQ; FEATURE-GAPS S-15; DECISIONS.md CU-EQ-3, CU-EQ-6): whether something is plugged into the headphone jack,
//! for the speaker EQ's Speaker Only switch (thimsy-eq) and AUDIO-BT's Multi-Volume; and which end of "default" the EQ
//! takes in each program the session starts.
//!
//! - [`HEADPHONES_KEY`]: "1" while a plug is in the 3.5 mm jack, else "0". Written only when it changes. Two kernel
//!   sources, either one counting:
//!   - extcon: a /sys/class/extcon/extcon<N>/state with a HEADPHONE= line (Android's source: the AAudio sink reads the
//!     same files): HEADPHONE=1 (a 3-pole plug) or MICROPHONE=1 (a 4-pole headset). A state without a HEADPHONE= line
//!     (a USB extcon) is not a jack. Re-read at each extcon uevent: no polling.
//!   - switch: an input node whose capabilities/sw has SW_HEADPHONE_INSERT or SW_MICROPHONE_INSERT (an ASoC jack, as
//!     the RK3566 codecs make): the state comes from EVIOCGSW. A switch change makes no uevent and the session reads no
//!     such node, so it is polled every [`POLL`], only while a reader needs the key ([`jack_needed`]: Enable EQ with
//!     Speaker Only, or Multi-Volume), and re-read at each input uevent (a node added or removed).
//!
//!   The first look is the session loop's first round, after Nano's start: until then the key is unset, which every
//!   reader takes for "0". On fake hardware a switch node is a plain file of "SW_HEADPHONE_INSERT 1" lines (the last
//!   line for a switch wins); a FIFO is never read.
//! - [`AUDIO_EQ_ENV`] in Nano's and each game's environment: "plugin" when thimsy-eq's alsa-lib plugin for the
//!   program's ABI is on the image, else "plain" (/etc/alsa/conf.d/30-eq.conf then skips it, so a program whose ABI has
//!   no plugin still plays).
//!
//! No device has been checked yet (Phase 0, TODO.md EQ): which source the ARC's rk817 jack has, and whether the H700
//! kernel's jack is an extcon as on Android.

use std::fs::{self, OpenOptions};
use std::os::fd::AsRawFd;
use std::os::unix::fs::OpenOptionsExt;

use thimsy_base::show;
use thimsy_base::sys::O_NONBLOCK;
use thimsy_base::uevent::Uevent;

use crate::core::bytes::trimmed;
use crate::core::Ms;
use crate::core::audio_route::{KEY_MULTI_VOLUME_SWITCH, android_bool};
use crate::core::input_codes::bit_set;
use crate::core::input_nodes::InputNode;
use crate::core::module::{Context, Declarations, Env, GameInfo, Module};
use crate::io::sys::node_switches;
use crate::io::sysfs::text;

pub fn make() -> Box<dyn Module> {
    Box::new(Jack::default())
}

pub const HEADPHONES_KEY: &str = "sys.thimsy.audio.headphones";
// The keys that decide whether that one must be kept current. The last is AUDIO-BT's: a volume per output, the
// speaker's and the headphones' apart.
pub const EQ_ENABLE_KEY: &str = "persist.sys.gammaeq.enable";
pub const EQ_SPEAKER_ONLY_KEY: &str = "persist.sys.gammaeq.spk_only";
pub const EQ_FORCE_KEY: &str = "persist.sys.gammaeq.force";
pub const MULTI_VOLUME_KEY: &str = KEY_MULTI_VOLUME_SWITCH;

/// The variable /etc/alsa/conf.d/30-eq.conf reads
pub const AUDIO_EQ_ENV: &str = "THIMSY_AUDIO_EQ";
/// thimsy-eq's plugin, where each alsa-lib looks for it. The armhf path is a guess until the 32-bit userland builds a
/// copy (as AUDIO-ROUTE's routing plugin's): an armhf game gets "plain" meanwhile.
pub const EQ_PLUGIN_64: &str = "/usr/lib/alsa-lib/libasound_module_pcm_thimsyeq.so";
pub const EQ_PLUGIN_32: &str = "/usr/lib32/alsa-lib/libasound_module_pcm_thimsyeq.so";

/// How often a switch node is read while a reader needs the key: the AAudio sink's gate on Android reads the jack every
/// half second. An exception to the modules' rate of seconds, for Android's gate; its idle cost on the H700 is a Phase
/// 0 check (DECISIONS.md CU-EQ-9).
pub const POLL: Ms = 500;

const SW_HEADPHONE_INSERT: i32 = 2;
const SW_MICROPHONE_INSERT: i32 = 4;

const TIMER_POLL: i32 = 1;
const TIMER_FIRST: i32 = 2;

/// The lines "<name><separator><value>" of a text.
fn pairs(text: &[u8], separator: u8) -> impl Iterator<Item = (&[u8], &[u8])> {
    let lines = text.split(|c| *c == b'\n').map(trimmed);
    lines.filter_map(move |line| {
        let at = line.iter().position(|c| *c == separator)?;
        Some((&line[..at], trimmed(&line[at + 1..])))
    })
}

/// Whether a plug is in, by an extcon's state file: HEADPHONE=1 or MICROPHONE=1. None when it has no HEADPHONE= line
/// (not a jack).
pub fn extcon_jack(state: &[u8]) -> Option<bool> {
    let (mut jack, mut plugged) = (false, false);
    for (name, value) in pairs(state, b'=') {
        let name = trimmed(name);
        jack |= name == b"HEADPHONE";
        plugged |= matches!(name, b"HEADPHONE" | b"MICROPHONE") && value == b"1";
    }
    jack.then_some(plugged)
}

/// An input node's two jack switches.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Switches {
    pub headphone: bool,
    pub microphone: bool,
}

/// The fake-hardware switch file: "SW_HEADPHONE_INSERT 1", "SW_MICROPHONE_INSERT 0" lines (also "5:2 1", type:code).
/// None when it names neither switch.
pub fn parse_fake_switches(text: &[u8]) -> Option<Switches> {
    let mut switches = None::<Switches>;
    for (name, value) in pairs(text, b' ') {
        let on = value == b"1";
        match name {
            b"SW_HEADPHONE_INSERT" | b"5:2" => switches.get_or_insert_default().headphone = on,
            b"SW_MICROPHONE_INSERT" | b"5:4" => switches.get_or_insert_default().microphone = on,
            _ => {}
        }
    }
    switches
}

/// Whether something reads the key now, by the four keys' values (Android's boolean rule): Enable EQ on, not forced
/// onto every output, with Speaker Only on (its default); or Multi-Volume on.
pub fn jack_needed(enable: &[u8], speaker_only: &[u8], force: &[u8], multi_volume: &[u8]) -> bool {
    let eq_reads = android_bool(enable, false)
        && !android_bool(force, false)
        && android_bool(speaker_only, true);
    eq_reads || android_bool(multi_volume, false)
}

/// The plugin's path for a program's ABI ("armhf"; anything else is aarch64).
pub fn eq_plugin_for(abi: &[u8]) -> &'static str {
    if abi == b"armhf" {
        EQ_PLUGIN_32
    } else {
        EQ_PLUGIN_64
    }
}

fn eq_end(ctx: &Context, abi: &[u8]) -> &'static str {
    if ctx.sysfs().exists(eq_plugin_for(abi)) {
        "plugin"
    } else {
        "plain"
    }
}

fn extcon_state(ctx: &Context, name: &[u8]) -> Option<bool> {
    let state = text([b"/sys/class/extcon/", name, b"/state"]);
    extcon_jack(&ctx.sysfs().read_all(state)?)
}

/// None when the node cannot be read.
fn read_switches(ctx: &Context, node: &[u8]) -> Option<Switches> {
    let path = ctx.path(text([b"/dev/input/", node]));
    let path = thimsy_base::path(&path);
    if ctx.fake_hw() {
        // A plain file of switch lines; never a FIFO (the key E2E's nodes), which would block.
        let plain = fs::metadata(path).is_ok_and(|about| about.is_file());
        return parse_fake_switches(&plain.then(|| fs::read(path).ok())??);
    }
    let mut options = OpenOptions::new();
    let node = options.read(true).custom_flags(O_NONBLOCK).open(path).ok()?;
    let bits = node_switches(node.as_raw_fd())?;
    let on = |switch: i32| bits >> switch & 1 != 0;
    Some(Switches {
        headphone: on(SW_HEADPHONE_INSERT),
        microphone: on(SW_MICROPHONE_INSERT),
    })
}

#[derive(Default)]
struct Jack {
    /// The extcon devices with a HEADPHONE= line
    extcon: Vec<Vec<u8>>,
    /// The input nodes with a jack switch ("event5")
    switches: Vec<Vec<u8>>,
    polling: bool,
}

impl Jack {
    fn scan_extcon(&mut self, ctx: &Context) {
        self.extcon = ctx.sysfs().list("/sys/class/extcon");
        self.extcon.retain(|name| extcon_state(ctx, name).is_some());
    }

    fn scan_switches(&mut self, ctx: &Context) {
        let sysfs = ctx.sysfs();
        let has_a_jack = |node: &Vec<u8>| {
            // A jack is hardware: a switch a port made for itself is none (core/input_nodes.rs).
            if !node.starts_with(b"event") || InputNode::read(sysfs, node).is_virtual {
                return false;
            }
            let path = text([b"/sys/class/input/", node, b"/device/capabilities/sw"]);
            let switches = sysfs.read_line(path).unwrap_or_default();
            bit_set(&switches, SW_HEADPHONE_INSERT) || bit_set(&switches, SW_MICROPHONE_INSERT)
        };
        self.switches = sysfs.list("/sys/class/input");
        self.switches.retain(has_a_jack);
    }

    fn sources(&self) -> String {
        if self.extcon.is_empty() && self.switches.is_empty() {
            return format!("no headphone jack found: {HEADPHONES_KEY} stays 0");
        }
        let extcon = self.extcon.iter().map(|n| format!(" extcon {}", show(n)));
        let switches = self.switches.iter();
        let switches =
            switches.map(|n| format!(" input {} (switch, polled while needed)", show(n)));
        let all: String = extcon.chain(switches).collect();
        format!("headphone jack from{all}")
    }

    /// The source that says that a plug is in; None when none does.
    fn plugged(&self, ctx: &Context) -> Option<String> {
        let extcon = self.extcon.iter();
        let mut extcon = extcon.filter(|name| extcon_state(ctx, name) == Some(true));
        if let Some(name) = extcon.next() {
            return Some(format!("extcon {}", show(name)));
        }
        let mut switches = self.switches.iter().filter(|node| {
            read_switches(ctx, node).is_some_and(|now| now.headphone || now.microphone)
        });
        let node = switches.next()?;
        Some(format!("input {}", show(node)))
    }

    /// Brings the key up to date.
    fn publish(&self, ctx: &Context, trigger: &str) {
        let from = self.plugged(ctx);
        let value = if from.is_some() { "1" } else { "0" };
        if ctx.value(HEADPHONES_KEY) == value.as_bytes() {
            return;
        }
        let set = ctx.store().set(HEADPHONES_KEY.as_bytes(), value.as_bytes());
        ctx.log(match from {
            _ if set.is_err() => format!("cannot write {HEADPHONES_KEY}"),
            Some(from) => format!("headphones in ({from}), after {trigger}"),
            None => format!("headphones out, after {trigger}"),
        });
    }

    /// Polls the switch nodes while a reader needs the key, and only then.
    fn schedule(&mut self, ctx: &Context) {
        let value = |key| ctx.value(key);
        let needed = jack_needed(
            &value(EQ_ENABLE_KEY),
            &value(EQ_SPEAKER_ONLY_KEY),
            &value(EQ_FORCE_KEY),
            &value(MULTI_VOLUME_KEY),
        );
        self.polling = needed && !self.switches.is_empty();
        if !self.polling {
            ctx.cancel_timer(TIMER_POLL);
        } else if !ctx.timer_set(TIMER_POLL) {
            ctx.set_timer_in(TIMER_POLL, POLL);
        }
    }
}

impl Module for Jack {
    fn name(&self) -> &'static str {
        "Jack"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .uevents("extcon")
            .uevents("input")
            .watch(EQ_ENABLE_KEY)
            .watch(EQ_SPEAKER_ONLY_KEY)
            .watch(EQ_FORCE_KEY)
            .watch(MULTI_VOLUME_KEY);
    }

    /// The modules start before Nano, and the look at every input node takes a while (BOOT-1S 1.5: about 25 ms on an
    /// ARC-D) for a key nothing reads before there is sound: the loop's first round does it, with Nano running.
    fn start(&mut self, ctx: &Context) -> bool {
        ctx.set_timer_in(TIMER_FIRST, 0);
        true
    }

    fn stop(&mut self, ctx: &Context) {
        ctx.cancel_timer(TIMER_FIRST);
        ctx.cancel_timer(TIMER_POLL);
    }

    fn on_uevent(&mut self, ctx: &Context, event: &Uevent) {
        if ctx.timer_set(TIMER_FIRST) {
            return; // the first look sees it
        }
        if event.get("SUBSYSTEM") == b"input" {
            // A node added or removed (a headset's own input device, a pad): look again.
            if event.action == b"change" {
                return;
            }
            let before = self.switches.len();
            self.scan_switches(ctx);
            if self.switches.len() != before {
                ctx.log(self.sources());
            }
        } else {
            // An extcon change: its STATE is in the file now. The set of extcon devices is fixed at boot, but a late
            // driver may add one.
            self.scan_extcon(ctx);
        }
        self.publish(ctx, &format!("an {} uevent", show(event.get("SUBSYSTEM"))));
        self.schedule(ctx);
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, _value: &[u8]) {
        let before = self.polling;
        self.schedule(ctx);
        // A reader just started needing it: bring the key up to date at once.
        if self.polling && !before {
            self.publish(ctx, "a reader needs it");
        }
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        if id == TIMER_FIRST {
            self.scan_extcon(ctx);
            self.scan_switches(ctx);
            ctx.log(self.sources());
            self.publish(ctx, "the session started");
        } else {
            self.publish(ctx, "the poll");
        }
        self.schedule(ctx);
    }

    fn nano_environment(&mut self, ctx: &Context, env: &mut Env) {
        env.set(AUDIO_EQ_ENV, eq_end(ctx, b"aarch64"));
    }

    fn game_environment(&mut self, ctx: &Context, game: &GameInfo, env: &mut Env) {
        env.set(AUDIO_EQ_ENV, eq_end(ctx, &game.abi));
    }
}
