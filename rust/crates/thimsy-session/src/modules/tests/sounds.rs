// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Sounds: Charging Sounds plays charging.wav when outside power comes (never on the charge screen), Screen Lock Sounds
//! plays unlock.wav after a wake (each on unless its key is "0"), each only with its feature marker and its file; a
//! wake kept dark plays no unlock, and the sleep again after it no lock; the sound goes to Nano's card. The lock sound
//! before the suspend waits for aplay (run_wait) and is left to the E2E and the device: here it would start a real
//! process, so the tests below ship no lock.wav and read the module's "nothing played" line instead.

use crate::core::module::{Env, SleepPhase};
use crate::modules::charge;
use crate::modules::sounds::*;
use crate::testing::{Rig, uevent};

const CHARGING: &str = "/usr/share/thimsy/sounds/charging.wav";

fn rig() -> Rig {
    Rig::of(make(), "{}")
}

fn outside(r: &Rig, online: bool) {
    r.supply("usb", "USB", &[("online", if online { "1" } else { "0" })]);
}

/// Outside power goes or comes, and the kernel says so.
fn plug(r: &Rig, online: bool) {
    outside(r, online);
    changed(r);
}

fn changed(r: &Rig) {
    r.host.uevent(&uevent("change", "power_supply", &[]));
}

fn ship(r: &Rig, marker: Option<&str>, file: Option<&str>) {
    if let Some(marker) = marker {
        r.write(&format!("{FEATURES_DIR}/{marker}"), "");
    }
    if let Some(file) = file {
        r.write(&format!("{SOUNDS_DIR}/{file}"), "RIFF");
    }
}

fn with_charging_sound() -> Rig {
    let r = rig();
    ship(&r, Some("charging-sounds"), Some("charging.wav"));
    r
}

#[test]
fn rules_charging_is_on_unless_off_lock_only_when_on() {
    // One rule for both: as Nano's row reads an unset key, and without the marker (the Cube check) off, the lock
    // sounds' state today.
    assert!(sound_on(true, b""));
    assert!(sound_on(true, b"1"));
    assert!(!sound_on(true, b"0"));
    assert!(!sound_on(false, b"1"));
    assert!(!sound_on(false, b""));
}

#[test]
fn plugging_in_plays_the_charging_sound_on_nanos_card() {
    let r = Rig::of(make(), r#"{"audio": {"card_index": 1}}"#);
    ship(&r, Some("charging-sounds"), Some("charging.wav"));
    outside(&r, false);
    r.start();
    plug(&r, true);
    assert_eq!(r.spawned().len(), 1);
    let spec = &r.spawned()[0];
    assert_eq!(spec.argv.len(), 5);
    assert_eq!(spec.argv[0], b"/tools/aplay");
    assert_eq!(spec.argv[3], b"default");
    assert_eq!(spec.argv[4], r.root().at(CHARGING));
    assert_eq!(spec.env, [b"ALSA_CARD=1"]);
    changed(&r); // still in: no second sound
    assert_eq!(r.spawned().len(), 1);

    // Nano now plays on the HDMI card: so does the next sound.
    let mut env = Env::default();
    env.set("ALSA_CARD", "0");
    r.host.nano_environment(&mut env);
    plug(&r, false);
    plug(&r, true);
    assert_eq!(r.spawned().len(), 2);
    assert_eq!(r.spawned()[1].env[0], b"ALSA_CARD=0");
}

/// RK817's driver tells of the pulled cable while the battery still reads "Charging", and of nothing after.
#[test]
fn the_next_plug_in_sounds_after_an_unplug_with_a_stale_status() {
    let r = with_charging_sound();
    let charging = [("capacity", "60"), ("status", "Charging")];
    r.supply("battery", "Battery", &charging);
    outside(&r, true);
    r.start();
    plug(&r, false);
    assert!(r.spawned().is_empty());
    r.supply("battery", "Battery", &[("status", "Discharging")]); // no event for this
    plug(&r, true);
    assert_eq!(r.spawned().len(), 1);
}

#[test]
fn charging_sounds_off_or_not_shipped_plays_nothing() {
    let r = with_charging_sound();
    outside(&r, false);
    r.start();
    r.set(CHARGING_KEY, "0");
    plug(&r, true);
    assert!(r.spawned().is_empty());

    let no_marker = rig();
    ship(&no_marker, None, Some("charging.wav"));
    outside(&no_marker, false);
    no_marker.start();
    plug(&no_marker, true);
    assert!(no_marker.spawned().is_empty());

    let no_file = rig();
    ship(&no_file, Some("charging-sounds"), None);
    outside(&no_file, false);
    no_file.start();
    plug(&no_file, true);
    assert!(no_file.spawned().is_empty());
    assert!(no_file.logged("nothing played"));
}

#[test]
fn no_charging_sound_on_the_charge_screen() {
    let r = with_charging_sound();
    outside(&r, true); // a charger-mode boot: the charger switched the device on
    r.start();
    // Pulled out and plugged in again on the charge screen, and at the power-off after it: Android plays nothing.
    for state in ["charging", "poweroff"] {
        r.set(charge::STATE_KEY, state);
        plug(&r, false);
        plug(&r, true);
        assert!(r.spawned().is_empty(), "{state}");
    }
    r.set(charge::STATE_KEY, "boot"); // Power held: the device booted, as any boot
    plug(&r, false);
    plug(&r, true);
    assert_eq!(r.spawned().len(), 1);
    assert_eq!(r.spawned()[0].argv[4], r.root().at(CHARGING));
}

#[test]
fn unlock_after_a_wake_only_when_on_and_lit() {
    let r = rig();
    ship(&r, Some("lock-sounds"), Some("unlock.wav"));
    r.start();
    r.set(LOCK_KEY, "0");
    r.sleep_steps(SleepPhase::PostWake);
    assert!(r.spawned().is_empty()); // turned off
    r.set(LOCK_KEY, "1");
    r.sleep_steps(SleepPhase::PostWake);
    assert_eq!(r.spawned().len(), 1);
    let unlock = r.root().at("/usr/share/thimsy/sounds/unlock.wav");
    assert_eq!(r.spawned()[0].argv[4], unlock);
    r.dark.set(true); // PlugWake kept this wake dark
    r.sleep_steps(SleepPhase::PostWake);
    assert_eq!(r.spawned().len(), 1);
}

#[test]
fn a_dark_screen_plays_no_lock_sound() {
    let r = rig();
    ship(&r, Some("lock-sounds"), None); // no lock.wav: no run_wait
    r.start();
    r.set(LOCK_KEY, "1");
    r.dark.set(true); // the sleep again after a wake PlugWake kept dark
    r.sleep_steps(SleepPhase::PreSuspend);
    assert!(!r.logged("lock.wav"));
    assert!(r.spawned().is_empty());
    r.dark.set(false); // a lit screen going to sleep: the lock sound would play
    r.sleep_steps(SleepPhase::PreSuspend);
    assert!(r.logged("/sounds/lock.wav: nothing played"));
}

#[test]
fn no_lock_sound_without_its_marker() {
    let r = rig();
    ship(&r, None, Some("unlock.wav"));
    r.start();
    r.set(LOCK_KEY, "1");
    r.sleep_steps(SleepPhase::PostWake);
    r.sleep_steps(SleepPhase::PreSuspend); // no marker: no run_wait either
    assert!(r.spawned().is_empty());
}
