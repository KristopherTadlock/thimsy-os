// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Charge (CU-CHARGE-SCREEN) through a ModuleHost whose Nano has not started, as at the session's start, so the launch
//! is ready at once. A test ends the charge screen as thimsy-charge would: Power held (exit 0), the charger out 10 s
//! (exit 3), a crash. Also its command line from device.json.

use thimsy_base::json::{self, Value};
use thimsy_base::process::{SIGKILL, Status};

use crate::core::NEVER;
use crate::core::module::Services;
use crate::modules::charge::*;
use crate::testing::{Rig, text};

const DEVICE: &str = r#"{"panel":{"width":480,"height":640,"rotation":90},
    "power":{"key":{"match":{"name":"rk805 pwrkey"},"code":"KEY_POWER"}}}"#;
const SIGSEGV: i32 = 11;

/// The module, not started, on a boot for this reason.
fn boot(reason: &str) -> Rig {
    let r = Rig::of(make(), DEVICE);
    r.nano_gone.set(true);
    r.set(BOOT_REASON_KEY, reason);
    r
}

fn charger_boot() -> Rig {
    boot("charger")
}

/// The charge screen is up.
fn charging() -> Rig {
    let r = charger_boot();
    r.start();
    r
}

fn state(r: &Rig) -> String {
    r.value(STATE_KEY)
}

/// The module asked for nothing.
fn idle(r: &Rig) -> bool {
    r.holds.get() == 0 && r.spawned().is_empty()
}

#[test]
fn any_other_boot_does_nothing() {
    let r = boot("");
    r.start();
    assert!(idle(&r));
    assert_eq!(state(&r), "");
    assert_eq!(r.host.next_deadline(), NEVER); // no timer: nothing more runs
    let r = boot("alarm");
    r.start();
    assert!(idle(&r));
}

#[test]
fn a_charger_boot_holds_nano_and_starts_the_screen() {
    let r = charging();
    assert_eq!(r.holds.get(), 1);
    assert!(r.nano_held.get());
    let spawned = r.spawned();
    assert_eq!(spawned.len(), 1);
    let argv: Vec<_> = spawned[0].argv.iter().map(text).collect();
    let tool = text(r.tool(TOOL));
    let want = [&tool, "--rotation", "90", "--power-key", "rk805 pwrkey"];
    assert_eq!(argv, want);
    let log = r.root().at("/run/thimsy/log/charge.log");
    assert_eq!(spawned[0].log_file, log);
    assert_eq!(state(&r), "charging");
    assert_eq!(r.read(PID_FILE), "700\n");
    assert_eq!(r.launches_ended.get(), 0);
    assert!(r.logged("charge screen started (700)"));
}

#[test]
fn power_held_starts_nano() {
    let r = charging();
    assert!(r.finish(0, EXIT_BOOT));
    assert_eq!(r.launches_ended.get(), 1);
    assert!(!r.nano_held.get());
    assert_eq!(state(&r), "boot");
    assert!(!r.exists(PID_FILE));
    assert!(r.requests.borrow().is_empty());
    assert!(r.logged("charge screen over (Power held): starting Nano"));
}

#[test]
fn the_charger_out_powers_off_with_nano_still_held() {
    let r = charging();
    assert!(r.finish(0, EXIT_POWER_OFF));
    assert_eq!(*r.requests.borrow(), ["poweroff"]);
    assert_eq!(r.launches_ended.get(), 0);
    assert!(r.nano_held.get());
    assert_eq!(state(&r), "poweroff");
    assert!(!r.exists(PID_FILE));
}

#[test]
fn a_screen_that_fails_or_dies_boots_on() {
    let r = charging();
    assert!(r.finish(0, 1)); // no display, no power key
    assert_eq!(r.launches_ended.get(), 1);
    assert_eq!(state(&r), "boot");
    assert!(r.logged("thimsy-charge exited 1"));

    let r = charging();
    assert!(r.end(0, Status::Signaled(SIGSEGV)));
    assert_eq!(r.launches_ended.get(), 1);
    assert!(r.requests.borrow().is_empty());
    assert!(r.logged("thimsy-charge died"));
}

#[test]
fn a_screen_that_cannot_start_boots_on() {
    let r = charger_boot();
    r.fail_spawn.set(true);
    r.start();
    assert_eq!(r.holds.get(), 1);
    // Not inside the start: the session's supervisor has not started yet (it would spawn Nano too early, and then a
    // second one). The launch ends from the loop's first tick.
    assert_eq!(r.launches_ended.get(), 0);
    assert!(r.nano_held.get());
    r.host.tick();
    assert_eq!(r.launches_ended.get(), 1);
    assert!(!r.nano_held.get());
    assert_eq!(state(&r), "boot");
    assert!(r.logged("thimsy-charge did not start"));
}

#[test]
fn a_refused_hold_boots_on() {
    let r = charger_boot();
    r.refuse_hold.set(Some("shutting down"));
    r.start();
    assert!(r.spawned().is_empty());
    assert_eq!(state(&r), "boot");
    assert!(r.logged("cannot hold Nano for the charge screen (shutting down): booting on"));
}

#[test]
fn a_session_started_again_after_the_screen_ended_does_not_show_it_again() {
    for ended in ["boot", "poweroff"] {
        let r = charger_boot();
        r.set(STATE_KEY, ended);
        r.start();
        assert!(idle(&r), "{ended}");
    }
}

#[test]
fn a_session_started_again_while_charging_starts_the_screen_again() {
    let r = charger_boot();
    r.set(STATE_KEY, "charging");
    // An earlier session's pid file naming a process that is not thimsy-charge any more (and, under the test's root, no
    // such process at all): nothing is signalled.
    r.write(PID_FILE, "4242\n");
    r.write("/proc/4242/comm", "sh\n");
    r.start();
    assert!(!r.logged("stopping the charge screen"));
    assert_eq!(r.spawned().len(), 1);
    assert_eq!(r.read(PID_FILE), "700\n");
}

#[test]
fn an_exit_of_another_child_is_ignored() {
    let r = charging();
    // The module hears only its own child; a stale callback for an old pid changes nothing.
    assert!(r.end_as(0, 699, Status::Exited(0)));
    assert_eq!(r.launches_ended.get(), 0);
    assert_eq!(state(&r), "charging");
}

fn argv(tool: &str, device: &str, suspend: bool) -> Vec<String> {
    let device = json::parse(device.as_bytes(), Default::default()).expect("device.json");
    let argv = command_line(tool.into(), &device, suspend);
    argv.iter().map(text).collect()
}

#[test]
fn argv_from_the_device_facts() {
    let want = [
        "/usr/bin/thimsy-charge",
        "--rotation",
        "90",
        "--power-key",
        "rk805 pwrkey",
        "--suspend",
    ];
    assert_eq!(argv("/usr/bin/thimsy-charge", DEVICE, true), want);
    let none = command_line(b"t".to_vec(), &Value::Null, false);
    assert_eq!(none, [b"t"]);
    let odd = r#"{"panel":{"rotation":45},"power":{"key":{"match":{"name":""}}}}"#;
    assert_eq!(argv("t", odd, false), ["t"]);
}

#[test]
fn argv_the_end_from_the_wait_status() {
    assert_eq!(End::of(Status::Exited(0)), End::Boot);
    assert_eq!(End::of(Status::Exited(3)), End::PowerOff);
    assert_eq!(End::of(Status::Exited(1)), End::Boot);
    assert_eq!(End::of(Status::Signaled(SIGKILL)), End::Boot);
}
