// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Perf: Quick Menu > Device > Performance Mode, the fixed performance mode and Battery Saver (FEATURE-GAPS S-4, S-22;
//! linux/docs/session.md "Performance and Battery Saver"; DECISIONS.md CU-SESSION-SYS). Root runs the family hook's
//! actions, which Nano (user nano) cannot:
//!
//!   perf:stock|max|powersave   the user's mode: the hook's perf-<mode>, and the mode is kept
//!   perf:fixed-on|off          a game's fixed performance mode (sys.gammaos.nano.fixedperf, G9-13): fixedperf-on; off
//!                              runs fixedperf-off, then the kept mode again. It ends with the program too: the menu
//!                              that asked for it may be gone by then
//!
//! While Battery Saver is on (persist.thimsy.power.saver=1, Android's global low_power through SEAM-SYS's alias) the
//! hook runs perf-powersave whatever the mode, and the mode comes back when it goes off. As on Android, Battery Saver
//! turns off when a charger comes online (a power_supply uevent) and cannot be turned on while one is
//! (PowerManagerService refuses low power mode while powered). The fixed mode wins over both while it is on.
//!
//! While a launched program starts (its process is there, its first frame is not, [`START_BOOST`] at most) the everyday
//! mode "stock" runs perf-max: a start is seconds of work on one core after another, which schedutil answers late.
//! "powersave", Battery Saver and the fixed mode are kept as they are (CU-ARCD-JOEY64-4).
//!
//! The action in force is published as sys.thimsy.perf.action, the mode as sys.thimsy.perf.mode and the fixed mode as
//! sys.thimsy.perf.fixed. The boot keeps the hook's "boot" clocks until the menu's first frame is on the screen
//! (sys.thimsy.nano.menu_shown=1, which Nano's display raises), and no longer than 30 s after Nano first started; then
//! the mode applies. A request or Battery Saver before that applies at once, and so does a session that starts again
//! after the menu showed. The charge screen keeps the boot clocks: Nano has not started. Each wake applies the mode
//! again (a post-wake sleep step), as Android's nanoRestorePerfClock does.
//!
//! Hook runs are children, one at a time, in order; a newer profile replaces a profile still waiting. Nothing runs per
//! frame: the module acts on a request, a key change, a power_supply uevent or a wake.

use std::collections::{BTreeSet, VecDeque};

use thimsy_base::show;
use thimsy_base::uevent::Uevent;

use crate::core::Ms;
use crate::core::module::{
    Answer, Context, Declarations, Module, Request, SleepPhase, SpawnSpec, ok, rank, refuse,
};
use crate::io::proc::exit_code;
use crate::io::sysfs::{Sysfs, text};

pub fn make() -> Box<dyn Module> {
    Box::new(Perf::default())
}

/// stock, max or powersave
pub const MODE_KEY: &str = "sys.thimsy.perf.mode";
/// The hook action in force
pub const ACTION_KEY: &str = "sys.thimsy.perf.action";
/// "1" while the fixed mode is on
pub const FIXED_KEY: &str = "sys.thimsy.perf.fixed";
/// Battery Saver ("1" on)
pub const SAVER_KEY: &str = "persist.thimsy.power.saver";
/// The user's mode as Nano keeps it on both builds; the mode a fresh boot starts from.
pub const USER_MODE_KEY: &str = "persist.gammaos.performance_mode";
/// Nano's display: "1", once a boot
pub const MENU_SHOWN_KEY: &str = "sys.thimsy.nano.menu_shown";
/// "0" as the session starts Nano
pub const FIRST_FRAME_KEY: &str = "sys.thimsy.nano.first_frame";
/// Launch: the program's process
pub const GAME_PID_KEY: &str = "sys.thimsy.game.pid";
/// The stage: set at its first frame
pub const GAME_DRAWN_KEY: &str = "sys.thimsy.game.drawn";
/// The longest the boot's clocks last once Nano has started
pub const START_OVER: Ms = 30_000;
/// A program whose first frame nobody reports gets the full clocks no longer than this.
pub const START_BOOST: Ms = 30_000;

/// The boot: Nano's menu never showed.
const TIMER_START_OVER: i32 = 1;
/// A launched program whose first frame nobody reported
const TIMER_PROGRAM_START: i32 = 2;
const TOOLS_LOG: &str = "/run/thimsy/log/session-tools.log";

/// The user's modes, by the names of Android's setclock_<mode>.sh.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Mode {
    #[default]
    Stock,
    Max,
    Powersave,
}

impl Mode {
    pub fn of(name: &[u8]) -> Option<Self> {
        [Self::Stock, Self::Max, Self::Powersave]
            .into_iter()
            .find(|mode| mode.name().as_bytes() == name)
    }

    fn action(self) -> &'static str {
        match self {
            Self::Stock => "perf-stock",
            Self::Max => "perf-max",
            Self::Powersave => "perf-powersave",
        }
    }

    pub fn name(self) -> &'static str {
        &self.action()["perf-".len()..]
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct State {
    pub mode: Mode,
    pub fixed: bool,
    pub saver: bool,
    /// A program was started and has not drawn yet.
    pub starting: bool,
}

impl State {
    /// The hook action it calls for.
    pub fn action(&self) -> &'static str {
        if self.fixed {
            "fixedperf-on"
        } else if self.saver {
            "perf-powersave"
        } else if self.starting && self.mode == Mode::Stock {
            "perf-max"
        } else {
            self.mode.action()
        }
    }
}

/// The actions a hook lists on its "# thimsy-hook-actions:" header line (linux/docs/init.md), in its first 64 lines;
/// none when it has no such line.
pub fn hook_actions(hook: &[u8]) -> BTreeSet<Vec<u8>> {
    let mut header = hook.split(|c| *c == b'\n').take(64);
    let list = header.find_map(|line| line.strip_prefix(b"# thimsy-hook-actions:"));
    list.unwrap_or_default()
        .split(|c| matches!(c, b' ' | b'\t' | b'\r'))
        .filter(|word| !word.is_empty())
        .map(<[u8]>::to_vec)
        .collect()
}

/// Whether a supply under /sys/class/power_supply that is not a battery reads online=1 (Mains, USB, USB-C ...): outside
/// power, as Android's "powered".
pub fn charger_online(sysfs: &Sysfs) -> bool {
    const DIR: &[u8] = b"/sys/class/power_supply/";
    sysfs.list(DIR).iter().any(|name| {
        let word = |attribute: &[u8]| sysfs.read_line(text([DIR, name, b"/", attribute]));
        word(b"type").is_some_and(|kind| kind != b"Battery")
            && word(b"online").as_deref() == Some(b"1")
    })
}

#[derive(Default)]
struct Perf {
    /// The family hook's path; None when there is none
    hook: Option<String>,
    /// What its actions line lists
    actions: BTreeSet<Vec<u8>>,
    state: State,
    /// The hook's boot clocks hold: nothing has been applied yet.
    boot_clocks: bool,
    charger: bool,
    /// A hook run is under way.
    running: bool,
    pending: VecDeque<&'static str>,
}

fn is_profile(action: &str) -> bool {
    action.starts_with("perf-") || action == "fixedperf-on"
}

impl Perf {
    fn set_fixed(&mut self, ctx: &Context, on: bool) {
        self.state.fixed = on;
        self.publish(ctx);
        if on {
            self.queue(ctx, "fixedperf-on");
        } else {
            self.queue(ctx, "fixedperf-off");
            self.apply(ctx); // the kept mode (or the saver) again
        }
    }

    /// A program starts, or it has drawn, ended or taken too long. The hook runs only when that changes the action: not
    /// in max, powersave, Battery Saver or the fixed mode.
    fn set_starting(&mut self, ctx: &Context, on: bool) {
        if on {
            if !self.actions.contains(&b"perf-max"[..]) {
                return;
            }
            ctx.set_timer_in(TIMER_PROGRAM_START, START_BOOST);
        }
        if on == self.state.starting {
            return;
        }
        if !on {
            ctx.cancel_timer(TIMER_PROGRAM_START);
        }
        let before = self.state.action();
        self.state.starting = on;
        if self.state.action() != before {
            self.publish(ctx);
            self.apply(ctx);
        }
    }

    /// Battery Saver off, as Android's PowerManagerService does while powered. The key's change comes back through the
    /// watch and finds the state already off.
    fn refuse_saver(&mut self, ctx: &Context, why: &str) {
        self.state.saver = false;
        ctx.log(format!("Battery Saver off: {why} (as on Android)"));
        if ctx.store().set(SAVER_KEY.as_bytes(), b"0").is_err() {
            ctx.log(format!("could not write {SAVER_KEY}"));
        }
    }

    fn offers(&self, action: &str) -> bool {
        // fixedperf-on/off predate the actions line (G9-13): every hook that has a fixed mode runs them.
        self.hook.is_some()
            && (action == "fixedperf-on" || self.actions.contains(action.as_bytes()))
    }

    fn publish(&self, ctx: &Context) {
        let action = Some(self.state.action()).filter(|action| self.offers(action));
        ctx.set(MODE_KEY, self.state.mode.name());
        ctx.set(ACTION_KEY, action.unwrap_or_default());
        ctx.set(FIXED_KEY, if self.state.fixed { "1" } else { "" });
    }

    /// Runs the action the state calls for. False when the hook does not offer it.
    fn apply(&mut self, ctx: &Context) -> bool {
        self.boot_clocks = false;
        ctx.cancel_timer(TIMER_START_OVER);
        let action = self.state.action();
        if self.offers(action) {
            self.queue(ctx, action);
            return true;
        }
        if self.hook.is_some() {
            ctx.log(format!("the family hook has no {action}"));
        }
        false
    }

    fn queue(&mut self, ctx: &Context, action: &'static str) {
        if !self.running {
            self.run(ctx, action);
            return;
        }
        match self.pending.back_mut() {
            // Only the newest profile matters: one still waiting is replaced.
            Some(last) if *last == action || is_profile(last) && is_profile(action) => {
                *last = action;
            }
            _ => self.pending.push_back(action),
        }
    }

    fn run(&mut self, ctx: &Context, action: &'static str) {
        let hook = self.hook.as_deref().unwrap_or_default();
        let spec = SpawnSpec {
            log_file: ctx.path(TOOLS_LOG),
            ..SpawnSpec::new([b"sh".to_vec(), ctx.path(hook), action.into()])
        };
        self.running = true;
        let started = ctx.spawn_then::<Self>(spec, move |me, ctx, _, status| {
            let code = exit_code(status);
            if code != 0 {
                ctx.log(format!("hook {action} exited {code}"));
            }
            me.next(ctx);
        });
        if started.is_some() {
            ctx.log(format!("hook {action}"));
        } else {
            ctx.log(format!("could not run the hook's {action}"));
            self.next(ctx);
        }
    }

    fn next(&mut self, ctx: &Context) {
        self.running = false;
        if let Some(action) = self.pending.pop_front() {
            self.run(ctx, action);
        }
    }

    fn find_hook(&mut self, ctx: &Context) {
        let family = ctx.family();
        let path = format!("/usr/share/thimsy/family/{family}/hook");
        let hook = (!family.is_empty()).then_some(&path);
        let Some(hook) = hook.and_then(|path| ctx.sysfs().read_all(path)) else {
            let whose = if family.is_empty() {
                String::new()
            } else {
                format!(" for {family}")
            };
            ctx.log(format!(
                "no family hook{whose}: the performance modes do nothing here"
            ));
            return;
        };
        self.actions = hook_actions(&hook);
        self.hook = Some(path);
        if !self.actions.contains(&b"perf-max"[..]) {
            ctx.log(
                "the family hook lists no perf-<mode> actions: Performance Mode stays hidden (Cap::CpuProfiles)",
            );
        }
    }
}

impl Module for Perf {
    fn name(&self) -> &'static str {
        "Perf"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb("perf:")
            .uevents("power_supply")
            .watch(SAVER_KEY)
            .watch(MENU_SHOWN_KEY)
            .watch(FIRST_FRAME_KEY)
            .watch(GAME_PID_KEY)
            .watch(GAME_DRAWN_KEY)
            // Just after the hook's sleep-post: the clocks the user chose come back with the screen.
            .sleep_step(
                SleepPhase::PostWake,
                rank::WAKE_FAMILY_HOOK + 10,
                "reapply",
            );
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.find_hook(ctx);
        let value = |key| ctx.value(key);
        // A respawned session keeps the state it published; a fresh boot starts from Nano's key.
        let mode = Mode::of(&value(MODE_KEY)).or_else(|| Mode::of(&value(USER_MODE_KEY)));
        self.state.mode = mode.unwrap_or_default();
        self.state.fixed = value(FIXED_KEY) == b"1";
        self.state.saver = value(SAVER_KEY) == b"1";
        self.charger = charger_online(ctx.sysfs());
        if self.state.saver && self.charger {
            self.refuse_saver(ctx, "a charger is connected");
        }
        self.publish(ctx);
        if value(MENU_SHOWN_KEY) == b"1" {
            self.apply(ctx); // a session started again after the start was over
            return true;
        }
        self.boot_clocks = true;
        ctx.log(format!(
            "mode {}; {} applies once the menu shows",
            self.state.mode.name(),
            self.state.action()
        ));
        // Nano ran already when a session started again: its time counts from now.
        if !value(FIRST_FRAME_KEY).is_empty() {
            ctx.set_timer_in(TIMER_START_OVER, START_OVER);
        }
        true
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        if let Some(mode) = Mode::of(&request.arg) {
            self.state.mode = mode;
            self.publish(ctx);
            ctx.log(format!("mode {}", mode.name()));
            if self.hook.is_none() {
                return refuse("no family hook"); // the mode is kept all the same
            }
            if !self.apply(ctx) {
                return refuse(format!(
                    "the family hook has no {}",
                    self.state.action()
                ));
            }
            return ok();
        }
        let on = match &request.arg[..] {
            b"fixed-on" => true,
            b"fixed-off" => false,
            other => return refuse(format!("unknown performance mode '{}'", show(other))),
        };
        if self.hook.is_none() {
            return refuse("no family hook");
        }
        self.set_fixed(ctx, on);
        ok()
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        match key {
            MENU_SHOWN_KEY => {
                if self.boot_clocks && value == b"1" {
                    self.apply(ctx);
                }
            }
            FIRST_FRAME_KEY => {
                // The session writes 0 as it starts Nano: the longest the full clock may last.
                if self.boot_clocks && !ctx.timer_set(TIMER_START_OVER) {
                    ctx.set_timer_in(TIMER_START_OVER, START_OVER);
                }
            }
            GAME_PID_KEY => {
                // Nano's menu over a game asks for the fixed mode and goes with the game when Close Game ends it,
                // before it could let the mode go (CU-ARCD-SLEEP-9).
                if value.is_empty() && self.state.fixed {
                    ctx.log("the program ended: the fixed mode ends");
                    self.set_fixed(ctx, false);
                }
                let drawn = !ctx.value(GAME_DRAWN_KEY).is_empty();
                self.set_starting(ctx, !value.is_empty() && !drawn);
            }
            GAME_DRAWN_KEY => {
                if !value.is_empty() {
                    self.set_starting(ctx, false);
                }
            }
            SAVER_KEY => {
                let on = value == b"1";
                if on == self.state.saver {
                    return;
                }
                if on && self.charger {
                    self.refuse_saver(ctx, "a charger is connected");
                    return;
                }
                self.state.saver = on;
                ctx.log(format!("Battery Saver {}", if on { "on" } else { "off" }));
                self.publish(ctx);
                self.apply(ctx);
            }
            _ => {}
        }
    }

    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        // Every supply is read again: one event names one supply, and a battery's own events say nothing about the
        // charger. power_supply events come every few seconds at most.
        let online = charger_online(ctx.sysfs());
        let came = online && !self.charger;
        self.charger = online;
        if came && self.state.saver {
            self.refuse_saver(ctx, "a charger came online");
            self.publish(ctx);
            self.apply(ctx);
        }
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        if id == TIMER_PROGRAM_START {
            self.set_starting(ctx, false);
        } else if self.boot_clocks {
            ctx.log(format!(
                "no menu {} s after Nano started: the full clock ends",
                START_OVER / 1000
            ));
            self.apply(ctx);
        }
    }

    fn on_sleep_step(&mut self, ctx: &Context, _phase: SleepPhase, _id: &str) {
        self.apply(ctx);
    }
}
