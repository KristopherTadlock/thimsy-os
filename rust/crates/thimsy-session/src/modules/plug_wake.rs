// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! PlugWake (SESSION-POWER; FEATURE-GAPS Y-1e; DECISIONS.md CU-SESSION-POWER): plugging in or pulling outside power
//! wakes the screen, with Android's debounce (OWNER_DECISIONS_43 fix-plugwake-1 and fix-plugwake-2, written again from
//! their text, not from GammaosPlugWake.java):
//!
//!   - the charger is a wakeup source while the device sleeps: before the suspend the module turns on power/wakeup of
//!     each charger supply (device.json power.charger_wakeup names the nodes, else every supply that is not a battery),
//!     and puts each back after the wake;
//!   - a plug-in wakes the screen only after the power was out for 20 s or more, or when it is the first plug-in since
//!     boot;
//!   - at 95 % or more, a plug-in does not wake it when the unplug before it was also at 95 % or more, less than 5
//!     minutes before, and a plug-in since boot already woke it (fix-review2-3: a power bank or dock that switches
//!     itself off and on at a full battery's small current);
//!   - an unplug wakes it only after the power was in for 20 s or more, never at 95 % or more, and with the screen off
//!     only if the power is still out 10 s later (the device dozes meanwhile: the screen off, a doze reason holding it
//!     up); a blip, the power back within 10 s, never wakes it, and a screen lit meanwhile (Power, the lid) ends the
//!     check: the player has seen the unplug, and a sleep after that is theirs;
//!   - the times count deep sleep (CLOCK_BOOTTIME), so a device that slept unplugged for hours wakes when it is plugged
//!     in.
//!
//! On Linux the session lights the screen at every wake, so a plug change that must not wake it is a wake kept dark
//! (Services::keep_screen_off): the backlight stays off and the device sleeps again. Whether the charger woke the
//! device is read from the charger's wakeup_active_count (it rose while the device slept; wakeup_count beside it stands
//! still, since the session does not write /sys/power/wakeup_count). Only that positive sign keeps a wake dark, and
//! only while Power was not pressed (Services::power_pressed): with no readable count, or a count that did not rise,
//! something else woke the device (or it cannot be told), and the wake lights as usual, so the power key always lights
//! the screen. A press during a dark wake, or in the sleep after it, lights it too (session.rs). The count and whether
//! the charger can wake the SoC at all are Phase 0 checks per device (TODO.md, SESSION-POWER). While the screen is on a
//! plug change does nothing here (Android's "user activity" has no Linux reader: Nano's idle timer is its own).

use std::collections::BTreeMap;

use thimsy_base::uevent::Uevent;
use thimsy_base::{show, sys};

use crate::core::bytes::parent;
use super::battery::read_supplies;
use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module, SleepPhase};
use crate::io::sysfs::{parse_int, text};

pub fn make() -> Box<dyn Module> {
    Box::new(PlugWake::default())
}

// ---- The debounce, pure. Times are CLOCK_BOOTTIME milliseconds. -----------------------------------------------------

#[derive(Clone, Copy, Debug)]
pub struct Config {
    /// fix-plugwake-1's window
    pub window: Ms,
    /// fix-plugwake-2's wait (below the window)
    pub unplug_wait: Ms,
    /// fix-plugwake-2's full battery
    pub full_percent: i32,
    /// fix-review2-3's FULL_REPLUG_MS; 0 turns that rule off.
    pub full_replug: Ms,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            window: 20_000,
            unplug_wait: 10_000,
            full_percent: 95,
            full_replug: 300_000,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Verdict {
    /// The screen is on, or nothing changed: nothing to do
    Nothing,
    /// Light the screen.
    Wake,
    /// Leave it off.
    StayOff,
    /// An unplug: look again at [`Rule::check_at`].
    CheckLater,
}

impl std::fmt::Display for Verdict {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Self::Nothing => "nothing",
            Self::Wake => "wake",
            Self::StayOff => "stay off",
            Self::CheckLater => "check later",
        })
    }
}

#[derive(Clone, Debug, Default)]
pub struct Rule {
    config: Config,
    online: bool,
    changed_at: Ms,
    seen_plug_in: bool,
    /// A plug-in since the start met the wake rule (fix-review2-3).
    plug_woke: bool,
    /// The last unplug came at `full_percent` or more.
    unplug_full: bool,
    /// When the unplug that is being checked came
    checking: Option<Ms>,
}

impl Rule {
    /// The state at the start (boot, or the session starting again).
    pub fn new(config: Config, online: bool, now: Ms) -> Self {
        Self {
            config,
            online,
            changed_at: now,
            // Booted on outside power: the next plug-in is not the first.
            seen_plug_in: online,
            ..Self::default()
        }
    }

    /// Outside power is now `online` (a change from what the rule holds; the same value is ignored). `screen_off`: the
    /// device sleeps or dozes; `level`: the battery's, None when unknown.
    pub fn change(
        &mut self,
        online: bool,
        now: Ms,
        screen_off: bool,
        level: Option<i32>,
    ) -> Verdict {
        if online == self.online {
            return Verdict::Nothing;
        }
        // How long the power was as it was
        let steady = now - self.changed_at;
        let full = level.is_some_and(|level| level >= self.config.full_percent);
        self.online = online;
        self.changed_at = now;
        // An unplug being checked was a blip: it never wakes.
        self.checking = None;
        if online {
            let first = !self.seen_plug_in;
            self.seen_plug_in = true;
            // fix-review2-3: full at the unplug and now, back within full_replug, and a plug-in woke the screen before:
            // the same source switching itself on again. Never the first plug-in (no plug-in woke it yet).
            let full_replug =
                full && self.unplug_full && self.plug_woke && steady < self.config.full_replug;
            let wake = (first || steady >= self.config.window) && !full_replug;
            // As on Android, a plug-in that meets the rule counts with the screen on too.
            self.plug_woke |= wake;
            return match (screen_off, wake) {
                (false, _) => Verdict::Nothing,
                (true, true) => Verdict::Wake,
                (true, false) => Verdict::StayOff,
            };
        }
        self.unplug_full = full;
        if !screen_off {
            return Verdict::Nothing;
        }
        if full || steady < self.config.window {
            return Verdict::StayOff;
        }
        self.checking = Some(now);
        Verdict::CheckLater
    }

    /// At [`Self::check_at`]: Wake when the power is still out, else StayOff. Nothing when nothing waits.
    pub fn check(&mut self, online: bool, now: Ms) -> Verdict {
        if self.check_at().is_none_or(|at| now < at) {
            return Verdict::Nothing;
        }
        self.checking = None;
        if online {
            Verdict::StayOff
        } else {
            Verdict::Wake
        }
    }

    /// The screen came on before that: the unplug has been seen, nothing waits any more.
    pub fn cancel_check(&mut self) {
        self.checking = None;
    }

    pub fn check_at(&self) -> Option<Ms> {
        Some(self.checking? + self.config.unplug_wait)
    }
}

// ---- The module -----------------------------------------------------------------------------------------------------

const TIMER_CHECK: i32 = 1;
const POWER_STATE_KEY: &str = "sys.thimsy.power.state";

/// A charger's power/wakeup node before the sleep
struct Armed {
    was: Vec<u8>,
    /// Its wakeup_active_count
    count: Option<i64>,
}

struct PlugWake {
    enabled: bool,
    rule: Rule,
    /// [`POWER_STATE_KEY`] says "sleeping".
    sleeping: bool,
    armed: BTreeMap<Vec<u8>, Armed>,
    /// The doze reason while an unplug is checked
    holding: bool,
}

impl Default for PlugWake {
    fn default() -> Self {
        Self {
            enabled: true,
            rule: Rule::default(),
            sleeping: false,
            armed: BTreeMap::new(),
            holding: false,
        }
    }
}

fn boot_now(ctx: &Context) -> Ms {
    if ctx.fake_hw() {
        ctx.now() // the tests' and the E2E's clock
    } else {
        (sys::seconds_up() * 1000.0) as Ms
    }
}

/// The power/wakeup nodes of the chargers: device.json's list, else each charger supply's device's node (or the
/// supply's own).
fn wakeup_nodes(ctx: &Context, chargers: &[Vec<u8>]) -> Vec<Vec<u8>> {
    let named = ctx.device()["power"]["charger_wakeup"].elements().iter();
    let named: Vec<_> = named
        .filter_map(|node| node.as_bytes())
        .filter(|node| node.starts_with(b"/sys/"))
        .map(<[u8]>::to_vec)
        .collect();
    if !named.is_empty() {
        return named;
    }
    let node = |charger: &Vec<u8>| {
        [&b"/device/power/wakeup"[..], b"/power/wakeup"]
            .into_iter()
            .map(|node| text([b"/sys/class/power_supply/", charger, node]))
            .find(|node| ctx.sysfs().exists(node))
    };
    chargers.iter().filter_map(node).collect()
}

/// How often the kernel took the node's device for a wakeup source. Not wakeup_count: the kernel raises that one only
/// for a suspend asked for through /sys/power/wakeup_count, and the session writes /sys/power/state alone.
fn wakeups(ctx: &Context, node: &[u8]) -> Option<i64> {
    let count = text([parent(node), b"/wakeup_active_count"]);
    parse_int(&ctx.sysfs().read_line(count)?)
}

impl PlugWake {
    /// Before the suspend: the chargers become wakeup sources; their counts are noted.
    fn arm(&mut self, ctx: &Context) {
        self.armed.clear();
        let s = read_supplies(ctx.sysfs());
        self.rule
            .change(s.external_power, boot_now(ctx), false, s.percent);
        for node in wakeup_nodes(ctx, &s.chargers) {
            let Some(was) = ctx.sysfs().read_line(&node) else {
                continue;
            };
            if was != b"enabled"
                && let Err(why) = ctx.sysfs().write(&node, "enabled")
            {
                let node = show(&node);
                ctx.log(format!("cannot make {node} a wakeup source: {why}"));
            }
            let count = wakeups(ctx, &node);
            self.armed.insert(node, Armed { was, count });
        }
    }

    /// After the wake: the nodes back as they were; a plug change while asleep decides the screen.
    fn after_wake(&mut self, ctx: &Context) {
        // Whether each charger that has a count woke the device
        let woke = |(node, armed): (&Vec<u8>, &Armed)| Some(wakeups(ctx, node)? > armed.count?);
        let woke: Vec<bool> = self.armed.iter().filter_map(woke).collect();
        let charger_woke = woke.contains(&true);
        for (node, armed) in std::mem::take(&mut self.armed) {
            if armed.was != b"enabled" {
                let _ = ctx.sysfs().write(node, armed.was);
            }
        }
        // After the counts: a press that came with the charger's interrupt is there by now.
        let power_key = charger_woke && ctx.power_pressed();
        // Only a charger's count that rose, with Power not pressed, keeps a wake dark.
        let may_stay_dark = charger_woke && !power_key;
        let s = read_supplies(ctx.sysfs());
        let online = s.external_power;
        if online == self.rule.online {
            // No plug change while asleep, or out and back before the device was up: both changes then, and a blip
            // never wakes (fix-plugwake-2).
            if online && may_stay_dark {
                self.rule.change(false, boot_now(ctx), true, s.percent);
                let verdict = self.rule.change(true, boot_now(ctx), true, s.percent);
                self.act(ctx, verdict, true, true);
            }
            return;
        }
        let verdict = self
            .rule
            .change(online, boot_now(ctx), may_stay_dark, s.percent);
        if may_stay_dark {
            self.act(ctx, verdict, online, true);
            return;
        }
        // Something else woke the device (the power key, the lid), or no count tells: the screen comes on as usual.
        let how = if online { "plugged in" } else { "unplugged" };
        let why = if power_key {
            "Power was pressed too"
        } else if !woke.is_empty() {
            "the device woke for something else"
        } else {
            "the device woke for a reason no wakeup_active_count tells"
        };
        ctx.log(format!("{how} while asleep; {why}"));
    }

    fn act(&mut self, ctx: &Context, verdict: Verdict, online: bool, in_wake: bool) {
        let what = if online { "plug-in" } else { "unplug" };
        match verdict {
            Verdict::Nothing => {}
            Verdict::Wake => {
                ctx.log(format!("{what}: the screen comes on"));
                if !in_wake {
                    ctx.wake_screen(what); // a wake lights it by itself
                }
            }
            Verdict::StayOff => {
                let why = if online {
                    "the power was out less than 20 s, or a full battery's source came back"
                } else {
                    "a full battery, or the power was in less than 20 s"
                };
                ctx.log(format!("{what}: the screen stays off ({why})"));
                if in_wake {
                    ctx.keep_screen_off(&format!("{what} inside the window"));
                }
            }
            Verdict::CheckLater => {
                ctx.log(format!(
                    "{what}: the screen comes on if the power is still out in 10 s"
                ));
                if in_wake {
                    ctx.keep_screen_off(&format!("{what}, checked again in 10 s"));
                }
                self.holding = true;
                ctx.set_timer_in(TIMER_CHECK, self.rule.config.unplug_wait);
                ctx.doze_reason_changed();
                return;
            }
        }
        // Nothing waits any more: a doze held for an earlier unplug ends (a blip came back).
        if self.rule.checking.is_none() {
            self.release_doze(ctx);
        }
    }

    fn release_doze(&mut self, ctx: &Context) {
        ctx.cancel_timer(TIMER_CHECK);
        if std::mem::take(&mut self.holding) {
            ctx.doze_reason_changed();
        }
    }
}

impl Module for PlugWake {
    fn name(&self) -> &'static str {
        "PlugWake"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .uevents("power_supply")
            .watch(POWER_STATE_KEY)
            // After the family hook's sleep-pre (which may set its own wake sources), before mem_sleep.
            .sleep_step(SleepPhase::PreSuspend, 650, "charger-wakeup")
            // The wake's first step, before the backlight comes back (rank::WAKE_BACKLIGHT): a wake that must stay dark
            // is decided here. It reads sysfs only, so it does not hold the screen.
            .sleep_step(SleepPhase::PostWake, 150, "plug-check");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.enabled = ctx.device()["power"]["plug_wake"].as_bool(true);
        let online = read_supplies(ctx.sysfs()).external_power;
        self.rule = Rule::new(Config::default(), online, boot_now(ctx));
        self.sleeping = ctx.value(POWER_STATE_KEY) == b"sleeping";
        if !self.enabled {
            ctx.log("off (device.json power.plug_wake is false)");
        }
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, value: &[u8]) {
        self.sleeping = value == b"sleeping";
        // Lit before the 10 s were over (Power, the lid): the player has seen the unplug, and a sleep after that must
        // not be ended by it. A wake kept dark says "awake" too: nobody saw that one.
        if value == b"awake" && !ctx.screen_kept_off() && self.rule.checking.is_some() {
            ctx.log("the screen came on: the unplug is not checked any more");
            self.rule.cancel_check();
            self.release_doze(ctx);
        }
    }

    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        if !self.enabled {
            return;
        }
        let s = read_supplies(ctx.sysfs());
        let online = s.external_power;
        if online == self.rule.online {
            return;
        }
        let screen_off = self.sleeping || ctx.screen_kept_off();
        let verdict = self
            .rule
            .change(online, boot_now(ctx), screen_off, s.percent);
        self.act(ctx, verdict, online, false);
    }

    fn on_sleep_step(&mut self, ctx: &Context, phase: SleepPhase, _id: &str) {
        match (self.enabled, phase) {
            (false, _) => {}
            (true, SleepPhase::PreSuspend) => self.arm(ctx),
            (true, SleepPhase::PostWake) => self.after_wake(ctx),
        }
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        let s = read_supplies(ctx.sysfs());
        let online = s.external_power;
        // A change the uevents did not bring (the check reads the state itself).
        if online != self.rule.online {
            let verdict = self.rule.change(online, boot_now(ctx), true, s.percent);
            self.act(ctx, verdict, online, false);
            return;
        }
        match self.rule.check(online, boot_now(ctx)) {
            Verdict::Nothing if self.rule.checking.is_some() => {
                ctx.set_timer_in(TIMER_CHECK, 200); // the boot clock is a little behind: look again shortly
                return;
            }
            Verdict::Wake => {
                ctx.log("the power is still out 10 s after the unplug: the screen comes on");
                ctx.wake_screen("unplugged");
            }
            Verdict::StayOff => {
                ctx.log("the power came back within 10 s: the screen stays off");
            }
            Verdict::Nothing | Verdict::CheckLater => {}
        }
        self.release_doze(ctx);
    }

    fn doze_reason(&mut self, _ctx: &Context) -> Option<String> {
        self.holding.then(|| "an unplug is being checked".into())
    }
}
