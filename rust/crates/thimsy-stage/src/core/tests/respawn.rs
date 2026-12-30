// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use crate::core::respawn::{RespawnConfig, Respawner};
use crate::core::{Ms, NEVER};

fn respawner() -> Respawner {
    Respawner::new(RespawnConfig::default())
}

/// Starts r at now as pid.
fn run(r: &mut Respawner, now: Ms, pid: i32) {
    r.starting();
    r.started(now, Some(pid));
}

#[test]
fn crashes_wait_one_two_then_four_seconds() {
    let mut r = respawner();
    run(&mut r, 0, 10);
    assert!(r.exited(1000, false));
    assert_eq!(r.restart_at(), 2000);
    assert!(!r.due(1999));
    assert!(r.due(2000));
    run(&mut r, 2000, 11);
    assert!(r.exited(3000, false));
    assert_eq!(r.restart_at(), 5000);
    run(&mut r, 5000, 12);
    assert!(r.exited(6000, false));
    assert_eq!(r.restart_at(), 10000);
    run(&mut r, 10000, 13);
    assert!(r.exited(11000, false));
    assert_eq!(r.restart_at(), 15000); // the last delay repeats
}

#[test]
fn the_fifth_crash_in_a_minute_gives_up() {
    let mut r = respawner();
    let mut t = 0;
    for i in 0..4 {
        run(&mut r, t, 10 + i);
        assert!(r.exited(t + 100, false), "{i}");
        t = r.restart_at();
    }
    run(&mut r, t, 20);
    assert!(!r.exited(t + 100, false));
    assert!(r.gave_up());
    assert_eq!(r.next_deadline(), NEVER);
    assert!(!r.due(t + 100000));
}

#[test]
fn crashes_older_than_a_minute_no_longer_count() {
    let mut r = respawner();
    for i in 0..4 {
        run(&mut r, Ms::from(i) * 10000, 10 + i);
        assert!(r.exited(Ms::from(i) * 10000 + 100, false));
    }
    // The last of them was at 30.1 s: at 100.1 s the window holds only the new crash, so it waits 1 s again and
    // does not give up.
    run(&mut r, 100000, 30);
    assert!(r.exited(100100, false));
    assert_eq!(r.restart_at(), 101100);
    assert_eq!(r.crashes_in_window(100100), 1);
}

#[test]
fn a_kill_for_a_restart_restarts_at_once_but_counts() {
    let mut r = respawner();
    run(&mut r, 0, 10);
    assert!(r.exited(500, true));
    assert_eq!(r.restart_at(), 500);
    assert!(r.due(500));
    for i in 0..3 {
        run(&mut r, 600 + Ms::from(i), 11 + i);
        assert!(r.exited(700 + Ms::from(i), true));
    }
    run(&mut r, 800, 20);
    assert!(!r.exited(900, true)); // five in a minute
    assert!(r.gave_up());
}

#[test]
fn a_failed_start_counts_as_a_crash() {
    let mut r = respawner();
    r.starting();
    r.started(0, None);
    assert!(!r.running());
    assert_eq!(r.restart_at(), 1000);
    assert_eq!(r.crashes_in_window(0), 1);
}

#[test]
fn nothing_restarts_after_stop() {
    let mut r = respawner();
    run(&mut r, 0, 10);
    r.stop();
    assert!(!r.exited(100, false));
    assert!(!r.gave_up());
    assert!(!r.due(100000));
}

#[test]
fn a_hold_keeps_a_due_restart_waiting() {
    let mut r = respawner();
    run(&mut r, 0, 10);
    r.exited(0, false);
    r.hold(true);
    assert!(!r.due(5000));
    assert_eq!(r.next_deadline(), NEVER);
    r.hold(false);
    assert!(r.due(5000));
}

#[test]
fn start_now_ends_a_wait_and_keeps_the_count() {
    let mut r = respawner();
    run(&mut r, 0, 10);
    assert!(r.exited(100, false));
    r.start_now(200);
    assert!(r.due(200));
    assert_eq!(r.crashes_in_window(200), 1);
}

#[test]
fn start_now_takes_a_give_up_back_with_a_fresh_count() {
    let mut r = respawner();
    for i in 0..5 {
        run(&mut r, Ms::from(i) * 10, 10 + i);
        r.exited(Ms::from(i) * 10 + 5, true);
    }
    assert!(r.gave_up());
    r.start_now(100);
    assert!(!r.gave_up());
    assert!(r.due(100));
    run(&mut r, 100, 20);
    assert!(r.exited(200, false));
    assert_eq!(r.restart_at(), 1200); // the first crash again
}

#[test]
fn start_now_leaves_a_running_a_parked_and_a_stopped_child_alone() {
    let mut running = respawner();
    run(&mut running, 0, 10);
    running.start_now(100);
    assert_eq!(running.next_deadline(), NEVER);
    let mut parked = respawner();
    run(&mut parked, 0, 10);
    parked.park(true);
    parked.exited(50, false);
    parked.start_now(100);
    parked.park(false);
    assert!(!parked.due(100));
    let mut stopped = respawner();
    run(&mut stopped, 0, 10);
    stopped.stop();
    stopped.exited(50, false);
    stopped.start_now(100);
    assert!(!stopped.due(100));
}
