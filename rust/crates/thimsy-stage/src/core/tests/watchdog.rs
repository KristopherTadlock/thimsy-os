// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use crate::core::output::{UnplugWatch, is_external_connector};
use crate::core::watchdog::Watchdog;
use crate::core::{Ms, NEVER};

/// How long the stage waits, for a heartbeat and after an unplug.
const TWO_SECONDS: Ms = 2000;

#[test]
fn unarmed_until_the_first_heartbeat() {
    let w = Watchdog::new(TWO_SECONDS);
    assert!(!w.armed());
    assert!(!w.due(100000));
    assert_eq!(w.next_deadline(), NEVER);
}

#[test]
fn fires_after_two_seconds_without_a_heartbeat() {
    let mut w = Watchdog::new(TWO_SECONDS);
    w.beat(1000);
    w.beat(1500);
    assert_eq!(w.next_deadline(), 3500);
    assert!(!w.due(3499));
    assert!(w.due(3500));
}

#[test]
fn heartbeat_off_disarms() {
    let mut w = Watchdog::new(TWO_SECONDS);
    w.beat(0);
    w.disarm();
    assert!(!w.due(10000));
}

#[test]
fn a_sleep_never_fires_it_and_the_wake_starts_from_zero() {
    let mut w = Watchdog::new(TWO_SECONDS);
    w.beat(0);
    w.set_asleep(true, 100);
    assert!(!w.due(60000));
    assert_eq!(w.next_deadline(), NEVER);
    w.set_asleep(false, 60000); // thaw sleep
    assert!(!w.due(61999));
    assert!(w.due(62000));
}

#[test]
fn external_connectors() {
    assert!(is_external_connector(b"HDMI-A-1"));
    assert!(is_external_connector(b"DP-2"));
    assert!(!is_external_connector(b"eDP-1"));
    assert!(!is_external_connector(b"DSI-1"));
    assert!(!is_external_connector(b"LVDS-1"));
    assert!(!is_external_connector(b"DPI-1"));
    assert!(!is_external_connector(b""));
    assert!(!is_external_connector(b"HDMI-A-"));
}

#[test]
fn an_unplug_closes_after_two_seconds_unless_it_comes_back() {
    let mut u = UnplugWatch::new(true, TWO_SECONDS);
    u.changed(0, true);
    assert_eq!(u.next_deadline(), NEVER);
    u.changed(1000, false);
    assert_eq!(u.next_deadline(), 3000);
    u.changed(1500, false); // a second uevent does not move it
    assert_eq!(u.next_deadline(), 3000);
    u.changed(2000, true); // back in time
    assert!(!u.fire(5000));
    u.changed(6000, false);
    assert!(!u.fire(7999));
    assert!(u.fire(8000));
    assert!(!u.fire(9000)); // once
}

#[test]
fn a_panel_launch_is_not_watched() {
    let mut u = UnplugWatch::new(false, TWO_SECONDS);
    u.changed(0, false);
    assert_eq!(u.next_deadline(), NEVER);
    assert!(!u.fire(100000));
}
