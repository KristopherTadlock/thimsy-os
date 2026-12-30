// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! BtSleep: Bluetooth across a sleep (BT-AGENT; linux/docs/session.md "BtSleep", linux/docs/bluetooth.md). Android's
//! stack turns the controller off for a suspend and back on after it, and the pads the user registered come back. On
//! Linux nothing did: the controller stayed powered through the suspend (its UART link may not survive it, and a
//! powered controller can wake the device), and nothing reconnected a pad that waits for the host.
//!
//! Before the suspend (after Wi-Fi stops): when Bluetooth runs (device.json has it, persist.thimsy.bluetooth.enabled is
//! 1 and bluetoothd is alive by its pidfile and /proc comm, as D35bluetooth checks), the module notes it and runs
//! `bluetoothctl power off`, waiting at most [`POWER_OFF_TIMEOUT`] (the rule: a sleep step stays under a second). With
//! Bluetooth off it does nothing at all: no process is started.
//! After the wake (after Wi-Fi): only when it powered the controller off, it asks the pairing agent
//! (sys.thimsy.btagent.ready=1 and alive by /run/thimsy-btagent.pid and its comm) to power it on and connect the
//! paired, trusted input devices (sys.thimsy.bt.resume; the agent bounds it: 4 devices, 8 s each, 40 s in all), or,
//! with no live agent, starts `bluetoothctl power on` without waiting.
//!
//! The doze runs no sleep step (core/sleep_plan.rs), so Bluetooth stays on while the screen is off for a scrape, as on
//! Android.

use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module, SleepPhase, SpawnSpec, rank};
use crate::io::proc::{exit_code, read_pid_file, run_wait};

pub fn make() -> Box<dyn Module> {
    with_runner(Box::new(|spec, timeout| run_wait(spec, timeout).0))
}

/// Starts a program and waits for its end, up to a time: io/proc.rs's run_wait, and the tests' own.
pub type Runner = Box<dyn Fn(&SpawnSpec, Ms) -> i32>;

pub fn with_runner(run: Runner) -> Box<dyn Module> {
    Box::new(BtSleep { run, off: false })
}

pub const POWER_OFF_TIMEOUT: Ms = 900;
const ENABLED_KEY: &str = "persist.thimsy.bluetooth.enabled";
const TOOLS_LOG: &str = "/run/thimsy/log/session-tools.log";

struct BtSleep {
    run: Runner,
    /// Between a sleep that powered the controller off and the wake that powers it on
    off: bool,
}

fn says(ctx: &Context, key: &str, value: &str) -> bool {
    ctx.value(key) == value.as_bytes()
}

/// The pidfile names a live process with this comm, as D35bluetooth's pid_of checks.
fn alive_as(ctx: &Context, pid_file: &str, comm: &str) -> bool {
    let pid = read_pid_file(&ctx.path(pid_file));
    let line = || ctx.sysfs().read_line(format!("/proc/{pid}/comm"));
    pid > 0 && line().is_some_and(|line| line == comm.as_bytes())
}

/// As D35bluetooth's own test: the device has Bluetooth, the switch is on, and bluetoothd runs. Files and keys only:
/// nothing is started.
pub fn bluetooth_runs(ctx: &Context) -> bool {
    says(ctx, "ro.thimsy.device.bluetooth", "true")
        && says(ctx, ENABLED_KEY, "1")
        && alive_as(ctx, "/run/bluetoothd.pid", "bluetoothd")
}

/// The agent clears its ready key only on a clean exit; killed (D35bluetooth's stop sends KILL after 2 s) or crashed,
/// the key stays 1. So the agent must also be alive by its pidfile (D35bluetooth's).
fn agent_runs(ctx: &Context) -> bool {
    says(ctx, "sys.thimsy.btagent.ready", "1")
        && alive_as(ctx, "/run/thimsy-btagent.pid", "thimsy-btagent")
}

fn bluetoothctl_power(ctx: &Context, to: &str) -> SpawnSpec {
    let mut spec = SpawnSpec::new([ctx.tool("bluetoothctl"), b"power".to_vec(), to.into()]);
    // As the session's other children: the root for --fake-hw runs.
    let root = ctx.sysfs().root();
    if !root.is_empty() {
        spec.env.push([b"THIMSY_ROOT=", root].concat());
    }
    spec.log_file = ctx.path(TOOLS_LOG);
    spec
}

impl BtSleep {
    fn power_off(&mut self, ctx: &Context) {
        self.off = bluetooth_runs(ctx);
        if !self.off {
            return;
        }
        // Even when it fails, the wake powers on. Bounded: the device waits for this step.
        let code = (self.run)(&bluetoothctl_power(ctx, "off"), POWER_OFF_TIMEOUT);
        ctx.log(if code == 0 {
            "Bluetooth controller off for the sleep".into()
        } else {
            format!("bluetoothctl power off: exit {code}; sleeping anyway")
        });
    }

    fn power_on(&mut self, ctx: &Context) {
        if !std::mem::take(&mut self.off) || !says(ctx, ENABLED_KEY, "1") {
            return; // not ours to power on, or turned off meanwhile
        }
        if agent_runs(ctx) {
            // The agent powers on and reconnects on its own time; the value only has to change.
            let now = ctx.now().to_string();
            ctx.set("sys.thimsy.bt.resume", now);
            ctx.log("Bluetooth: the pairing agent powers the controller on and reconnects the pads");
            return;
        }
        let spec = bluetoothctl_power(ctx, "on");
        let started = ctx.spawn_then::<Self>(spec, |_, ctx, _, status| {
            let code = exit_code(status);
            if code != 0 {
                ctx.log(format!("bluetoothctl power on: exit {code}"));
            }
        });
        ctx.log(if started.is_some() {
            "Bluetooth controller on (no pairing agent: no reconnect)"
        } else {
            "Bluetooth controller: bluetoothctl power on could not start"
        });
    }
}

impl Module for BtSleep {
    fn name(&self) -> &'static str {
        "BtSleep"
    }

    fn declare(&self, wants: &mut Declarations) {
        // After Wi-Fi, and after Wi-Fi comes back
        wants
            .sleep_step(SleepPhase::PreSuspend, rank::WIFI + 50, "bt-off")
            .sleep_step(SleepPhase::PostWake, rank::WAKE_WIFI + 50, "bt-on");
    }

    fn on_sleep_step(&mut self, ctx: &Context, phase: SleepPhase, _id: &str) {
        match phase {
            SleepPhase::PreSuspend => self.power_off(ctx),
            SleepPhase::PostWake => self.power_on(ctx),
        }
    }
}
