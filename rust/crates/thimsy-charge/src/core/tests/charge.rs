// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The charge screen's rules (core/charge.rs) with a clock the test moves: the screen's time on, the 2 s Power hold,
//! the 10 s unplug, the "?" that gives way once to the level, the reads, suspend.

use crate::core::charge::{ChargeConfig, ChargeCore, Exit, Output, Reading};
use crate::core::{Ms, NEVER};

fn core() -> ChargeCore {
    ChargeCore::new(ChargeConfig::default())
}

fn charging(percent: u8) -> Reading {
    Reading {
        battery_found: true,
        percent: Some(percent),
        status: b"Charging".to_vec(),
        online: true,
    }
}

fn unplugged(percent: u8) -> Reading {
    Reading {
        status: b"Discharging".to_vec(),
        online: false,
        ..charging(percent)
    }
}

/// The charger's supply, no battery yet
fn no_battery() -> Reading {
    Reading {
        online: true,
        ..Reading::default()
    }
}

/// Moves the clock to `until`, ticking at each deadline; a reading asked for is `reading`. Returns the last output with
/// an exit, or the last one.
fn run_to(c: &mut ChargeCore, from: Ms, until: Ms, reading: &Reading) -> Output {
    let mut last = Output::default();
    let mut now = from;
    for _ in 0..10000 {
        let deadline = c.next_deadline();
        if deadline == NEVER || deadline > until {
            break;
        }
        now = now.max(deadline);
        let mut o = c.tick(now);
        if o.read_supplies {
            o = c.supply(now, reading.clone());
        }
        last = o;
        if o.exit.is_some() {
            return o;
        }
    }
    last
}

#[test]
fn the_screen_comes_on_at_the_start_and_goes_off_after_its_time() {
    let mut c = core();
    let o = c.start(1000, charging(57));
    assert!(o.screen_changed);
    assert!(o.screen_on);
    assert!(o.redraw);
    assert_eq!(c.next_deadline(), 1000 + c.config().screen_on);
    let o = c.tick(1000 + c.config().screen_on - 1);
    assert!(!o.screen_changed);
    let o = c.tick(1000 + c.config().screen_on);
    assert!(o.screen_changed);
    assert!(!o.screen_on);
    assert!(!c.screen_on());
    // Then only the 30 s read is left.
    assert_eq!(c.next_deadline(), 1000 + c.config().poll);
}

#[test]
fn a_short_press_lights_the_screen_again() {
    let mut c = core();
    c.start(0, charging(40));
    c.tick(8000);
    assert!(!c.screen_on());
    let o = c.power_key(20000, true);
    assert!(o.screen_changed);
    assert!(o.screen_on);
    let o = c.power_key(20300, false);
    assert_eq!(o.exit, None);
    assert!(c.screen_on());
    // Its time runs from the release.
    assert!(!c.tick(20300 + 7999).screen_changed);
    assert!(c.tick(20300 + 8000).screen_changed);
    assert_eq!(c.exited(), None);
}

#[test]
fn power_held_two_seconds_boots() {
    let mut c = core();
    c.start(0, charging(80));
    c.power_key(5000, true);
    assert_eq!(c.next_deadline(), 7000);
    assert_eq!(c.tick(6999).exit, None);
    assert_eq!(c.tick(7000).exit, Some(Exit::Boot));
    assert_eq!(c.exited(), Some(Exit::Boot));
    // Nothing more after the end.
    assert_eq!(c.next_deadline(), NEVER);
    assert_eq!(c.power_key(7100, false).exit, None);
}

/// Power went down while the system came up: screen.rs passes the press on right after the start.
#[test]
fn power_already_held_at_the_start_boots_two_seconds_later() {
    let mut c = core();
    c.start(3000, charging(80));
    c.power_key(3000, true);
    assert_eq!(run_to(&mut c, 3000, 4999, &charging(80)).exit, None);
    let o = run_to(&mut c, 4999, 5000, &charging(80));
    assert_eq!(o.exit, Some(Exit::Boot));

    // Let go in time: a tap, no boot.
    let mut tap = core();
    tap.start(3000, charging(80));
    tap.power_key(3000, true);
    tap.power_key(4500, false);
    assert_eq!(run_to(&mut tap, 4500, 60000, &charging(80)).exit, None);
}

/// The hold that shut the device down goes on into the charge screen. The kernel shows no press for it (io/keys.rs),
/// only its release: it never boots, and a new press needs its own two seconds.
#[test]
fn the_hold_that_shut_the_device_down_does_not_boot_it() {
    let mut c = core();
    c.start(0, charging(80));
    assert_eq!(run_to(&mut c, 0, 5000, &charging(80)).exit, None);
    c.power_key(5000, false);
    assert_eq!(run_to(&mut c, 5000, 6000, &charging(80)).exit, None);
    c.power_key(6000, true);
    assert_eq!(run_to(&mut c, 6000, 7999, &charging(80)).exit, None);
    let o = run_to(&mut c, 7999, 8000, &charging(80));
    assert_eq!(o.exit, Some(Exit::Boot));
}

#[test]
fn a_release_before_two_seconds_does_not_boot() {
    let mut c = core();
    c.start(0, charging(80));
    c.power_key(5000, true);
    c.power_key(6900, false);
    assert_eq!(c.tick(7000).exit, None);
    // A second press starts its own two seconds; a press repeated without a release does not.
    c.power_key(10000, true);
    c.power_key(11000, true);
    assert_eq!(c.tick(11999).exit, None);
    assert_eq!(c.tick(12000).exit, Some(Exit::Boot));
}

#[test]
fn a_release_without_its_press_is_ignored() {
    let mut c = core();
    c.start(0, charging(80));
    let o = c.power_key(100, false);
    assert!(!o.screen_changed);
    assert!(!c.key_down());
}

#[test]
fn the_charger_out_ten_seconds_powers_off() {
    let mut c = core();
    c.start(0, charging(60));
    c.tick(8000); // screen off
    let o = c.supply(20000, unplugged(60));
    assert!(o.screen_changed); // the unplug shows
    assert!(o.screen_on);
    assert_eq!(o.exit, None);
    let o = run_to(&mut c, 20000, 29999, &unplugged(60));
    assert_eq!(o.exit, None);
    let o = run_to(&mut c, 29999, 30000, &unplugged(60));
    assert_eq!(o.exit, Some(Exit::PowerOff));
}

#[test]
fn the_plug_back_in_time_keeps_charging() {
    let mut c = core();
    c.start(0, charging(60));
    c.supply(20000, unplugged(60));
    let o = c.supply(25000, charging(60));
    assert!(o.screen_on);
    assert_eq!(run_to(&mut c, 25000, 100000, &charging(60)).exit, None);
    assert_eq!(c.exited(), None);
}

#[test]
fn started_without_the_charger_powers_off_ten_seconds_later() {
    let mut c = core();
    c.start(0, unplugged(30));
    assert_eq!(run_to(&mut c, 0, 9999, &unplugged(30)).exit, None);
    let o = run_to(&mut c, 9999, 10000, &unplugged(30));
    assert_eq!(o.exit, Some(Exit::PowerOff));
}

#[test]
fn the_unplug_deadline_reads_the_supplies_first() {
    let mut c = core();
    c.start(0, charging(60));
    c.supply(1000, unplugged(60));
    let o = c.tick(11000);
    assert!(o.read_supplies);
    assert_eq!(o.exit, None);
    // The uevent of the plug-in was missed, but the read sees the charger: no power-off.
    let o = c.supply(11000, charging(60));
    assert_eq!(o.exit, None);
    assert_eq!(c.exited(), None);
}

#[test]
fn the_battery_found_late_replaces_the_question_mark_once() {
    let mut c = core();
    c.start(0, no_battery());
    // Read every second while the battery is not found.
    assert_eq!(c.next_deadline(), 1000);
    c.tick(8000); // the screen goes off
    assert!(!c.screen_on());
    let o = c.supply(9000, charging(33));
    assert!(o.screen_changed);
    assert!(o.screen_on);
    c.tick(17000);
    assert!(!c.screen_on());
    // A read that fails now and then must not light it each time it recovers.
    let flaky = Reading {
        percent: None,
        ..charging(33)
    };
    assert!(!c.supply(18000, flaky).screen_changed);
    assert!(!c.supply(19000, charging(33)).screen_changed);
    assert!(!c.screen_on());
    // Found: back to the 30 s read.
    assert_eq!(c.next_deadline(), 19000 + c.config().poll);
}

#[test]
fn the_fast_read_stops_after_a_minute() {
    let mut c = core();
    c.start(0, no_battery());
    run_to(&mut c, 0, 60000, &no_battery());
    assert_eq!(c.next_deadline(), 60000 + c.config().poll);
}

#[test]
fn a_level_change_redraws_only_while_the_screen_is_on() {
    let mut c = core();
    c.start(0, charging(50));
    let o = c.supply(1000, charging(51));
    assert!(o.redraw);
    assert!(!o.screen_changed);
    let o = c.supply(1500, charging(51));
    assert!(!o.redraw);
    c.tick(9000);
    let o = c.supply(10000, charging(52));
    assert!(!o.redraw);
    assert!(!o.screen_changed);
    assert_eq!(c.reading().percent, Some(52));
}

#[test]
fn the_read_every_thirty_seconds() {
    let mut c = core();
    c.start(0, charging(50));
    c.tick(8000);
    assert!(!c.tick(29999).read_supplies);
    assert!(c.tick(30000).read_supplies);
    assert_eq!(c.next_deadline(), 60000);
    // A uevent's read moves the next one.
    c.supply(45000, charging(51));
    assert_eq!(c.next_deadline(), 75000);
}

#[test]
fn suspend_only_when_asked_with_the_screen_off_and_on_power() {
    let mut off = core();
    off.start(0, charging(50));
    off.tick(8000);
    assert!(!off.should_suspend());

    let mut c = ChargeCore::new(ChargeConfig {
        suspend: true,
        ..ChargeConfig::default()
    });
    c.start(0, charging(50));
    assert!(!c.should_suspend()); // the screen is on
    c.tick(8000);
    assert!(c.should_suspend());
    c.power_key(9000, true);
    assert!(!c.should_suspend());
    c.power_key(9100, false);
    c.tick(17100);
    assert!(c.should_suspend());
    c.supply(20000, unplugged(50));
    assert!(!c.should_suspend()); // the unplug's 10 s
    c.disable_suspend();
    c.supply(21000, charging(50));
    c.tick(29000);
    assert!(!c.should_suspend());
}

#[test]
fn nothing_before_the_start() {
    let mut c = core();
    assert_eq!(c.next_deadline(), NEVER);
    assert_eq!(c.power_key(0, true).exit, None);
    assert!(!c.key_down());
    assert_eq!(Exit::Boot.to_string(), "boot");
    assert_eq!(Exit::PowerOff.to_string(), "poweroff");
}
