// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Doze (CU-W40-D7-4, nano-144's DockWake): docked to a TV on outside power a sleep dozes and sys.thimsy.dock.idle says
//! so; undocking or unplugging lets the doze go; on battery or undocked nothing is held; the request "wake" ends a doze
//! with the screen on and does nothing awake; device.json power.dock_wake false turns it off.

use thimsy_base::padd::{DOCK_IDLE_KEY, DOCK_WAKE_VERB, POWER_STATE_KEY};

use crate::core::audio_route::KEY_DISPLAY_DOCKED;
use crate::core::display_route::KEY_DISPLAY_HDMI;
use crate::modules::doze::*;
use crate::modules::plug_wake;
use crate::testing::{FakeServices, Rig, uevent};

const HELD: &str = "Doze: docked on outside power: a controller's button wakes it";

fn power(r: &Rig, online: bool) {
    let (status, online) = if online {
        ("Charging", "1")
    } else {
        ("Discharging", "0")
    };
    r.supply(
        "battery",
        "Battery",
        &[("capacity", "60"), ("status", status)],
    );
    r.supply("ac", "Mains", &[("online", online)]);
}

/// The module, started docked by this key and on outside power or not.
fn rig(docked: Option<&str>, powered: bool) -> Rig {
    let r = Rig::of(make(), "{}");
    power(&r, powered);
    if let Some(key) = docked {
        r.set(key, "1");
    }
    r.start();
    r
}

fn idle(r: &Rig) -> String {
    r.value(DOCK_IDLE_KEY)
}

fn reason(r: &Rig) -> String {
    r.host.doze_reason().unwrap_or_default()
}

fn told(r: &Rig) {
    r.host.uevent(&uevent("change", "power_supply", &[]));
}

#[test]
fn the_rule() {
    let dock = |docked, powered, sleeping| Dock {
        docked,
        powered,
        sleeping,
    };
    assert!(dock(true, true, false).holds());
    assert!(!dock(true, false, false).holds()); // on battery: nano-144's dock does nothing
    assert!(!dock(false, true, false).holds()); // undocked
    assert!(dock(true, true, true).idle());
    assert!(!dock(true, true, false).idle());
    assert!(!dock(false, true, true).idle());
}

#[test]
fn docked_on_power_a_sleep_dozes_and_says_so() {
    let r = rig(Some(KEY_DISPLAY_HDMI), true);
    assert_eq!(idle(&r), "0"); // awake
    assert_eq!(reason(&r), HELD);
    r.set_key(POWER_STATE_KEY, "sleeping");
    assert_eq!(idle(&r), "1");
    assert_eq!(r.ask(DOCK_WAKE_VERB), "ok");
    assert_eq!(r.wakes.borrow().len(), 1);
    r.set_key(POWER_STATE_KEY, "awake");
    assert_eq!(idle(&r), "0");
}

#[test]
fn a_monitor_in_any_display_mode_counts_as_docked() {
    let r = rig(Some(KEY_DISPLAY_DOCKED), true);
    assert_ne!(reason(&r), "");
}

#[test]
fn on_battery_or_undocked_nothing_is_held() {
    let r = rig(Some(KEY_DISPLAY_HDMI), false);
    assert_eq!(reason(&r), "");
    r.set_key(POWER_STATE_KEY, "sleeping");
    assert_eq!(idle(&r), "0");
    assert_eq!(reason(&rig(None, true)), "");
}

#[test]
fn unplug_or_undock_while_dozing_lets_the_sleep_complete() {
    let r = rig(Some(KEY_DISPLAY_HDMI), true);
    r.set_key(POWER_STATE_KEY, "sleeping");
    let before = r.doze_changes.get();
    power(&r, false);
    told(&r);
    assert_eq!(reason(&r), "");
    assert_eq!(r.doze_changes.get(), before + 1);
    assert_eq!(idle(&r), "0"); // padd and Nano stop waking it on a button
    power(&r, true);
    told(&r);
    assert_eq!(idle(&r), "1");
    r.set_key(KEY_DISPLAY_HDMI, "0");
    assert_eq!(reason(&r), "");
    assert_eq!(idle(&r), "0");
}

/// RK817's driver tells of the pulled cable while the battery still reads "Charging", and of nothing after.
#[test]
fn an_unplug_with_a_stale_status_lets_the_doze_go() {
    let r = rig(Some(KEY_DISPLAY_HDMI), true);
    assert_ne!(reason(&r), "");
    r.supply("ac", "Mains", &[("online", "0")]);
    told(&r);
    assert_eq!(reason(&r), "");
}

#[test]
fn wake_awake_does_nothing() {
    let r = rig(Some(KEY_DISPLAY_HDMI), true);
    assert_eq!(r.ask(DOCK_WAKE_VERB), "ok");
    assert!(r.wakes.borrow().is_empty());
    let with_argument = format!("{DOCK_WAKE_VERB}:x");
    assert_eq!(r.ask(&with_argument), "error:wake takes no argument");
}

#[test]
fn device_json_turns_it_off() {
    let r = Rig::of(make(), r#"{"power": {"dock_wake": false}}"#);
    power(&r, true);
    r.set(KEY_DISPLAY_HDMI, "1");
    r.start();
    assert_eq!(reason(&r), "");
    r.set_key(POWER_STATE_KEY, "sleeping");
    assert_eq!(idle(&r), "0");
}

/// Doze hears an unplug before PlugWake (name order) and lets go; PlugWake then holds the doze for its look 10 s later.
/// The session asks who holds it once both have heard (the e2e DockedDozeUnplugged).
#[test]
fn an_unplug_while_dozing_is_plug_wakes_to_check() {
    let modules = vec![plug_wake::make(), make()];
    let r = Rig::new(modules, FakeServices::new("{}", ""));
    power(&r, true);
    r.set(KEY_DISPLAY_HDMI, "1");
    r.start();
    r.set_key(POWER_STATE_KEY, "sleeping");
    r.advance(30000);
    assert_eq!(reason(&r), HELD);
    power(&r, false);
    told(&r);
    assert_eq!(reason(&r), "PlugWake: an unplug is being checked");
    r.advance(9999);
    assert!(r.wakes.borrow().is_empty());
    r.advance(1);
    assert_eq!(r.wakes.borrow().len(), 1);
    assert_eq!(reason(&r), "");
}
