// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The power key's long hold (OA-17) with a clock and a key state of the test's: the 7 s orderly shutdown, the 12 s
//! forced one, the 60 s emergency, a hold let go early, a release the session missed, a shutdown Nano started, and a
//! hold across a suspend.

use crate::core::power_watch::*;
use crate::core::{Ms, NEVER};

/// Ticks the watch at each deadline up to `until` (as the session's loop does) and gathers the steps. `underway` stands
/// in for the store, `physical` for EVIOCGKEY.
fn run(
    watch: &mut PowerWatch,
    until: Ms,
    underway: impl Fn(Ms) -> bool,
    physical: KeyState,
) -> Vec<(Ms, PowerStep)> {
    let mut out = Vec::new();
    for _ in 0..10000 {
        let at = watch.next_deadline();
        if at == NEVER || at > until {
            break;
        }
        let steps = watch.on_tick(at, physical, underway(at));
        out.extend(steps.into_iter().map(|step| (at, step)));
    }
    out
}

const UNKNOWN: KeyState = KeyState::Unknown;

fn held() -> PowerWatch {
    let mut w = PowerWatch::default();
    w.on_key(true, 0);
    w
}

#[test]
fn nothing_is_read_while_the_key_is_up() {
    let mut w = PowerWatch::default();
    assert_eq!(w.next_deadline(), NEVER);
    w.on_key(true, 1000);
    w.on_key(false, 1500);
    assert_eq!(w.next_deadline(), NEVER);
}

#[test]
fn seven_seconds_start_the_orderly_shutdown_then_the_guard() {
    let mut w = PowerWatch::default();
    w.on_key(true, 1000);
    assert_eq!(w.next_deadline(), 8000);
    let steps = run(&mut w, 8000, |_| false, UNKNOWN);
    assert_eq!(steps, [(8000, PowerStep::Orderly)]);
    assert!(w.triggered());
    // The session sets its flag: the next poll (250 ms) starts the guard; nothing forced at 12 s.
    let steps = run(&mut w, 30000, |_| true, UNKNOWN);
    assert_eq!(steps, [(8250, PowerStep::Guard)]);
    assert_eq!(w.underway_since(), Some(8250));
    // 60 s later, still running: the emergency, once.
    assert_eq!(w.next_deadline(), 68250);
    let steps = run(&mut w, 200000, |_| true, UNKNOWN);
    assert_eq!(steps, [(68250, PowerStep::Emergency)]);
    assert_eq!(w.next_deadline(), NEVER);
    assert_eq!(PowerStep::Emergency.name(), "emergency");
}

#[test]
fn let_go_before_seven_seconds_does_nothing() {
    let mut w = held();
    assert_eq!(w.on_tick(6999, UNKNOWN, false), []);
    w.on_key(false, 6990);
    assert_eq!(w.next_deadline(), NEVER);
    assert!(!w.triggered());
}

/// The release never came through the events.
#[test]
fn a_missed_release_is_caught_by_the_kernels_state() {
    let mut w = held();
    assert_eq!(run(&mut w, 20000, |_| false, KeyState::Up), []);
    assert!(!w.held());
    assert_eq!(w.next_deadline(), NEVER);
}

#[test]
fn the_key_still_down_in_the_kernel_keeps_the_hold() {
    let mut w = held();
    let steps = run(&mut w, 7000, |_| false, KeyState::Down);
    assert_eq!(steps, [(7000, PowerStep::Orderly)]);
}

/// The orderly shutdown never shows as under way (it could not start).
#[test]
fn twelve_seconds_with_nothing_under_way_force_one() {
    let mut w = held();
    let steps = run(&mut w, 13000, |_| false, UNKNOWN);
    let want = [
        (7000, PowerStep::Orderly),
        (12000, PowerStep::Forced),
        (12000, PowerStep::Guard),
    ];
    assert_eq!(steps, want);
    assert_eq!(w.underway_since(), Some(12000));
    assert_eq!(w.next_deadline(), 72000);
}

#[test]
fn let_go_after_seven_seconds_with_nothing_under_way_starts_over() {
    let mut w = held();
    assert_eq!(run(&mut w, 7000, |_| false, UNKNOWN).len(), 1);
    w.on_key(false, 9000);
    // No forced shutdown: the key was let go.
    assert_eq!(run(&mut w, 13000, |_| false, UNKNOWN), []);
    assert!(!w.triggered());
    assert_eq!(w.next_deadline(), NEVER);
    // A new hold counts from its own press.
    w.on_key(true, 20000);
    assert_eq!(w.next_deadline(), 27000);
}

/// Nano's power menu shut down at 5 s: under way before the 7 s mark.
#[test]
fn a_shutdown_nano_started_is_watched_not_started_again() {
    let mut w = held();
    let steps = run(&mut w, 80000, |t| t >= 5000, UNKNOWN);
    let want = [(7000, PowerStep::Guard), (67000, PowerStep::Emergency)];
    assert_eq!(steps, want);
}

#[test]
fn a_suspend_ends_a_hold_but_not_a_shutdown_under_way() {
    let mut w = held();
    w.note_resumed(3000); // the press slept the device: its hold is over
    assert_eq!(w.next_deadline(), NEVER);

    let mut u = held();
    run(&mut u, 8000, |t| t >= 7000, UNKNOWN);
    assert!(u.underway_since().is_some());
    u.note_resumed(9000);
    assert_ne!(u.next_deadline(), NEVER); // the 60 s guard goes on
}

/// rcK reads the times with /proc/uptime's two decimals.
#[test]
fn shutdown_line_has_uptimes_decimals() {
    let reboot = shutdown_line("reboot", 19735, 19740);
    assert_eq!(reboot, "reboot 19.73 19.74\n");
    let power_off = shutdown_line("poweroff", 5000, 3_605_019);
    assert_eq!(power_off, "poweroff 5.00 3605.01\n");
}

#[test]
fn every_press_starts_a_new_hold() {
    let mut w = held();
    w.on_key(true, 5000); // a release was missed between them
    assert_eq!(w.next_deadline(), 12000);
}
