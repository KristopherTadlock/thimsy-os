// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Sleep and wake as an ordered list of steps (IMPLEMENTATION F.1, plan 5.2: the NextUI and FlipBase sequence). The
//! context says what the device has; the loop runs the steps in order. The Suspend step is the write to
//! /sys/power/state, which returns only after the device has woken; the wake steps follow it.
//!
//! Sleep: tell Nano (sys.thimsy.power.state=sleeping); backlight to 0, so the press is answered at once (the steps
//! after it take up to about 3 s); SIGSTOP the game's process group; stop Wi-Fi (the deferred D30net script, when
//! wpa_supplicant runs); sync; the family hook's sleep-pre; mem_sleep; state. A suspend the kernel refuses is tried
//! again ([`after_refusal`]).
//! Wake: backlight back first, so a slow or stuck hook never leaves the screen dark; the hook's sleep-post; SIGCONT the
//! game; Wi-Fi again; tell Nano (awake). Wi-Fi again is D30net's follow, not its start: start waits up to 5 s for an
//! interface, and a USB stick is off the bus for a moment after a wake (or was pulled meanwhile). The Wlan module asks
//! again when the stick is back.
//!
//! The doze (W37-screen): a sleep asked for while the scraper runs. On Android the scraper holds the nano_scrape
//! wakelock, so the screen goes off, the scrape goes on, and the device suspends once it ends. The doze is the sleep's
//! start (tell Nano, SIGSTOP the game, backlight to 0) without Wi-Fi stopped and without the suspend. It ends one of
//! two ways: the scraper exits, and the rest of the sleep runs ([`plan_sleep_after_doze`]); or the power key wakes it
//! ([`DozePlan::wake`], the reverse). Session modules can hold a doze too (a doze reason, core/module.rs); the doze
//! then ends when the scraper and every reason are gone.
//!
//! The sleep without a suspend (device.json's power.mem_sleep "none"): for a board that has not been seen to wake from
//! a suspend. Everything the sleep does happens (the screen off, the game frozen, the shares, the radios, the module
//! steps, sync), and in place of the hook's sleep-pre, mem_sleep and the suspend the hook caps the clocks
//! (perf-powersave, where it offers it). The session then waits in its loop as in a doze, until Power, the lid or a
//! module wakes it; the wake is the whole wake, and Perf's own step puts the user's clocks back. It draws more than a
//! suspend, but the kernel never leaves the programs that light the screen again. Nano runs on too:
//! sys.thimsy.power.held is "1" meanwhile, and Nano takes no input and draws nothing (NanoPlatform.h, Power::heldDark).
//!
//! Module steps (core/module.rs): a session module adds a step before the suspend ([`SleepPhase::PreSuspend`]) or after
//! the wake ([`SleepPhase::PostWake`]) at a rank. Every built-in step has a rank ([`rank`]); a module step runs after
//! the built-in steps of its rank or lower and before those of a higher rank, and module steps of one rank run in the
//! order that [`SleepContext`] lists them. A pre-suspend step never runs after the suspend (a rank of SUSPEND or more
//! runs just before it), and a post-wake step never runs after sys.thimsy.power.state=awake (a rank of WAKE_POWER_STATE
//! or more runs just before it). The doze runs no module step (the device does not suspend); a doze that ends in a
//! sleep runs them all. Without module steps the plans are exactly the built-in ones.

use super::Ms;

const SIGCONT: i32 = thimsy_base::process::SIGCONT;
const SIGSTOP: i32 = thimsy_base::process::SIGSTOP;

/// The ranks of the built-in steps. They leave gaps: modules place their steps between them.
pub mod rank {
    // Before the suspend, in this order.
    /// sys.thimsy.power.state=sleeping
    pub const POWER_STATE: i32 = 100;
    /// Backlight off
    pub const BACKLIGHT: i32 = 110;
    /// SIGSTOP to the game's group
    pub const STOP_GAME: i32 = 200;
    /// D30net stop
    pub const WIFI: i32 = 300;
    pub const SYNC: i32 = 500;
    /// The hook's sleep-pre
    pub const FAMILY_HOOK: i32 = 600;
    /// /sys/power/mem_sleep
    pub const MEM_SLEEP: i32 = 700;
    /// /sys/power/state; always the last step
    pub const SUSPEND: i32 = 800;
    // After the wake, in this order.
    /// Backlight restore; only PlugWake's dark-wake check is before it
    pub const WAKE_BACKLIGHT: i32 = 200;
    /// The hook's sleep-post
    pub const WAKE_FAMILY_HOOK: i32 = 210;
    /// SIGCONT to the game's group
    pub const WAKE_GAME: i32 = 300;
    /// D30net follow
    pub const WAKE_WIFI: i32 = 400;
    /// sys.thimsy.power.state=awake; always the last step
    pub const WAKE_POWER_STATE: i32 = 900;
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum SleepPhase {
    #[default]
    PreSuspend,
    PostWake,
}

/// One module's step, as the module host lists them (core/module.rs).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ModuleStep {
    pub phase: SleepPhase,
    pub rank: i32,
    /// The host's number of the step, handed back when it runs
    pub hook: usize,
    /// The module's name, for the log
    pub module: String,
    /// The module's name for the step, for the log
    pub id: String,
}

#[derive(Clone, Debug, Default)]
pub struct SleepContext {
    /// The running game's process group; 0 for none
    pub game_pgid: i32,
    /// /run/wpa_supplicant.pid names a live process
    pub wifi_running: bool,
    /// /usr/share/thimsy/family/<family>/hook exists
    pub has_family_hook: bool,
    /// Its actions line lists perf-powersave
    pub hook_saves_power: bool,
    /// A /sys/class/backlight device exists
    pub has_backlight: bool,
    /// /sys/power/mem_sleep, such as "s2idle [deep]"; empty if absent
    pub mem_sleep_offered: String,
    /// /sys/power/state, such as "freeze mem"; empty if absent
    pub state_offered: String,
    /// device.json's power.mem_sleep; empty means "deep", [`NO_SUSPEND`] none
    pub preferred_mem_sleep: String,
    /// The modules' steps, in the host's order
    pub module_steps: Vec<ModuleStep>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Step {
    SetProp(&'static str, &'static str),
    SignalGroup {
        pgid: i32,
        signal: i32,
    },
    /// A deferred script under /etc/init.d/deferred, and what it is asked for
    Script(&'static str, &'static str),
    /// The family hook's action
    Hook(&'static str),
    BacklightOff,
    BacklightRestore,
    Sync,
    /// A path under /sys, and the value
    WriteSysfs(&'static str, String),
    /// "mem" or "freeze" to /sys/power/state; blocks until the wake
    Suspend(&'static str),
    Module(ModuleStep),
}

impl std::fmt::Display for Step {
    /// One line for the log, such as "signal group 1234 STOP", "write /sys/power/state mem", "module Perf restore".
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::SetProp(key, value) => write!(f, "set {key}={value}"),
            Self::SignalGroup { pgid, signal } => match *signal {
                SIGSTOP => write!(f, "signal group {pgid} STOP"),
                SIGCONT => write!(f, "signal group {pgid} CONT"),
                other => write!(f, "signal group {pgid} {other}"),
            },
            Self::Script(name, what) => write!(f, "script {name} {what}"),
            Self::Hook(action) => write!(f, "hook {action}"),
            Self::BacklightOff => f.write_str("backlight off"),
            Self::BacklightRestore => f.write_str("backlight restore"),
            Self::Sync => f.write_str("sync"),
            Self::WriteSysfs(path, value) => write!(f, "write {path} {value}"),
            Self::Suspend(state) => write!(f, "suspend {STATE_FILE} {state}"),
            Self::Module(step) => write!(f, "module {} {}", step.module, step.id),
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct SleepPlan {
    pub sleep: Vec<Step>,
    pub wake: Vec<Step>,
}

/// The doze's steps, and the wake that undoes them.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct DozePlan {
    pub doze: Vec<Step>,
    pub wake: Vec<Step>,
}

pub const MEM_SLEEP_FILE: &str = "/sys/power/mem_sleep";
pub const STATE_FILE: &str = "/sys/power/state";
/// device.json's power.mem_sleep for a board that must not suspend.
pub const NO_SUSPEND: &str = "none";
/// A mode to try on a development image ([`preferred_mem_sleep`]).
pub const KEY_TEST_MEM_SLEEP: &str = "persist.thimsy.power.mem_sleep";

const POWER_STATE: &str = "sys.thimsy.power.state";
const SLEEPING: Step = Step::SetProp(POWER_STATE, "sleeping");
const AWAKE: Step = Step::SetProp(POWER_STATE, "awake");

/// Whether a sysfs choice file such as "s2idle [deep]" has the word.
fn offers(text: &str, word: &str) -> bool {
    text.split_ascii_whitespace().any(|w| {
        let plain = w.strip_prefix('[').and_then(|w| w.strip_suffix(']'));
        plain.unwrap_or(w) == word
    })
}

/// The mem_sleep mode to write: the preferred one ("deep" by default) if the kernel offers it, else "s2idle" if
/// offered, else none (leave the file alone).
pub fn choose_mem_sleep<'a>(offered: &str, preferred: &'a str) -> Option<&'a str> {
    let want = if preferred.is_empty() {
        "deep"
    } else {
        preferred
    };
    [want, "s2idle"].into_iter().find(|m| offers(offered, m))
}

/// The preferred mode: device.json's power.mem_sleep, or on a development image [`KEY_TEST_MEM_SLEEP`]'s when it names
/// a mode (or [`NO_SUSPEND`]), so a sleep state can be tried on a device without a new image. A release image never
/// reads the key: a mode the device does not wake from must not be one setting away.
pub fn preferred_mem_sleep<'a>(device: &'a str, test: &'a str, dev_image: bool) -> &'a str {
    if dev_image && ["deep", "s2idle", "shallow", NO_SUSPEND].contains(&test) {
        test
    } else {
        device
    }
}

/// The preferred mode once a deep sleep did not wake (io/deep_sleep_guard.rs): "s2idle" where it would have been deep,
/// else the mode as it is.
pub fn without_deep<'a>(offered: &str, preferred: &'a str) -> &'a str {
    match choose_mem_sleep(offered, preferred) {
        Some("deep") => "s2idle",
        _ => preferred,
    }
}

/// A suspend the kernel refused: a driver was busy for a moment (the GPU with a frozen game's last job, a battery
/// reading). Tried again with the screen dark, else one busy driver lights it again, maybe in a bag. The last try is in
/// s2idle, which asks less of the firmware than deep. Never after a sleep that happened, and not once somebody wants
/// the device up (Session::wanted_up). Given up, the screen stays off all the same (Session::stay_dark).
pub const SUSPEND_TRIES: i32 = 5;
/// Between two tries
pub const SUSPEND_RETRY: Ms = 1000;
/// A try that took this long (tasks that do not freeze: 20 s) is the last.
pub const SUSPEND_GIVE_UP: Ms = 10_000;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AfterRefusal {
    TryAgain,
    TryS2idle,
    GiveUp,
}

/// `refused`: the tries so far; `since`: ms from the first one; `deep`: they were in deep.
pub fn after_refusal(refused: i32, since: Ms, deep: bool) -> AfterRefusal {
    if refused >= SUSPEND_TRIES || since >= SUSPEND_GIVE_UP {
        AfterRefusal::GiveUp
    } else if deep && refused == SUSPEND_TRIES - 1 {
        AfterRefusal::TryS2idle
    } else {
        AfterRefusal::TryAgain
    }
}

/// "mem" if /sys/power/state offers it, else "freeze", else none (the device can't sleep).
pub fn choose_state(offered: &str) -> Option<&'static str> {
    ["mem", "freeze"].into_iter().find(|s| offers(offered, s))
}

/// The built-in steps, in ascending ranks, with the phase's module steps put in by rank. `last`: the rank of the step
/// that nothing may follow.
fn with_modules(
    built_in: Vec<(i32, Step)>,
    steps: &[ModuleStep],
    phase: SleepPhase,
    last: i32,
) -> Vec<Step> {
    // By rank, then (module steps only) by the rank the module asked for.
    let mut list: Vec<(i32, i32, Step)> = built_in
        .into_iter()
        .map(|(rank, step)| (rank, i32::MIN, step))
        .collect();
    for m in steps.iter().filter(|m| m.phase == phase) {
        list.push((m.rank.min(last - 1), m.rank, Step::Module(m.clone())));
    }
    list.sort_by_key(|(rank, asked, _)| (*rank, *asked));
    list.into_iter().map(|(_, _, step)| step).collect()
}

fn signal(ctx: &SleepContext, signal: i32) -> Option<Step> {
    let pgid = ctx.game_pgid;
    (pgid > 0).then_some(Step::SignalGroup { pgid, signal })
}

pub fn plan_sleep(ctx: &SleepContext) -> SleepPlan {
    let when = |there: bool, step: Step| there.then_some(step);
    let sleep = [
        (rank::POWER_STATE, Some(SLEEPING)),
        (rank::BACKLIGHT, when(ctx.has_backlight, Step::BacklightOff)),
        (rank::STOP_GAME, signal(ctx, SIGSTOP)),
        (
            rank::WIFI,
            when(ctx.wifi_running, Step::Script("D30net", "stop")),
        ),
        (rank::SYNC, Some(Step::Sync)),
        (
            rank::FAMILY_HOOK,
            when(ctx.has_family_hook, Step::Hook("sleep-pre")),
        ),
        (
            rank::MEM_SLEEP,
            choose_mem_sleep(&ctx.mem_sleep_offered, &ctx.preferred_mem_sleep)
                .map(|mode| Step::WriteSysfs(MEM_SLEEP_FILE, mode.into())),
        ),
        (
            rank::SUSPEND,
            choose_state(&ctx.state_offered).map(Step::Suspend),
        ),
    ];
    let wake = [
        (
            rank::WAKE_BACKLIGHT,
            when(ctx.has_backlight, Step::BacklightRestore),
        ),
        (
            rank::WAKE_FAMILY_HOOK,
            when(ctx.has_family_hook, Step::Hook("sleep-post")),
        ),
        (rank::WAKE_GAME, signal(ctx, SIGCONT)),
        (
            rank::WAKE_WIFI,
            when(ctx.wifi_running, Step::Script("D30net", "follow")),
        ),
        (rank::WAKE_POWER_STATE, Some(AWAKE)),
    ];
    let there = |list: Vec<(i32, Option<Step>)>| -> Vec<(i32, Step)> {
        list.into_iter()
            .filter_map(|(rank, step)| Some((rank, step?)))
            .collect()
    };
    let steps = &ctx.module_steps;
    SleepPlan {
        sleep: with_modules(
            there(sleep.into()),
            steps,
            SleepPhase::PreSuspend,
            rank::SUSPEND,
        ),
        wake: with_modules(
            there(wake.into()),
            steps,
            SleepPhase::PostWake,
            rank::WAKE_POWER_STATE,
        ),
    }
}

pub fn plan_doze(ctx: &SleepContext) -> DozePlan {
    let light = |step: Step| ctx.has_backlight.then_some(step);
    let there = |list: [Option<Step>; 3]| list.into_iter().flatten().collect();
    DozePlan {
        doze: there([
            Some(SLEEPING),
            light(Step::BacklightOff),
            signal(ctx, SIGSTOP),
        ]),
        wake: there([
            light(Step::BacklightRestore),
            signal(ctx, SIGCONT),
            Some(AWAKE),
        ]),
    }
}

/// Without the steps that the doze already ran.
fn without_the_doze(mut plan: SleepPlan) -> SleepPlan {
    plan.sleep.retain(|step| {
        !matches!(
            step,
            Step::SetProp(POWER_STATE, _)
                | Step::SignalGroup {
                    signal: SIGSTOP,
                    ..
                }
                | Step::BacklightOff
        )
    });
    plan
}

/// [`plan_sleep`] for a device that is dozing: its sleep without the steps the doze already ran (the power state, the
/// game's STOP, the backlight off), and its full wake, so the backlight level the doze saved comes back.
pub fn plan_sleep_after_doze(ctx: &SleepContext) -> SleepPlan {
    without_the_doze(plan_sleep(ctx))
}

/// Whether this sleep is the one without a suspend.
pub fn sleeps_without_suspend(ctx: &SleepContext) -> bool {
    ctx.preferred_mem_sleep == NO_SUSPEND
}

/// [`plan_sleep`] without the suspend.
pub fn plan_screen_off(ctx: &SleepContext) -> SleepPlan {
    let mut plan = plan_sleep(ctx);
    plan.sleep.retain_mut(|step| match step {
        Step::Suspend(_) | Step::WriteSysfs(MEM_SLEEP_FILE, _) => false,
        Step::Hook(action) => {
            // sleep-pre only readies the suspend.
            *action = "perf-powersave";
            ctx.hook_saves_power
        }
        _ => true,
    });
    plan
}

/// The same for a device that is dozing already, as [`plan_sleep_after_doze`].
pub fn plan_screen_off_after_doze(ctx: &SleepContext) -> SleepPlan {
    without_the_doze(plan_screen_off(ctx))
}
