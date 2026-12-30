// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Battery with a fake clock and a fake /sys/class/power_supply: the supplies read, the 20 % and 10 % warnings once
//! each while discharging (re-armed by outside power or the level back over 25 %), the notice in toast.json and
//! sys.gammaos.prompt.toast, the empty battery (0 %, or under device.json's power.shutdown_mv) read again 10 s later,
//! then the notice and the orderly power-off 3 s after it, outside power or a level put right in a sleep stopping it,
//! and a charger too weak to.

use crate::core::module::{Services, SleepPhase};
use crate::modules::battery::*;
use crate::testing::{Rig, text, uevent, with_write_hook};

fn rig_on(device: &str) -> Rig {
    Rig::of(make(), device)
}

fn rig() -> Rig {
    rig_on("{}")
}

fn battery_at(r: &Rig, percent: i32, status: &str, uv: &str) {
    let percent = percent.to_string();
    let attributes = [
        ("present", "1"),
        ("capacity", &percent),
        ("status", status),
        ("voltage_now", uv),
    ];
    r.supply("battery", "Battery", &attributes);
}

fn battery(r: &Rig, percent: i32, status: &str) {
    battery_at(r, percent, status, "3800000");
}

fn charger(r: &Rig, online: bool) {
    r.supply("ac", "Mains", &[("online", if online { "1" } else { "0" })]);
}

fn supplies_change(r: &Rig) {
    r.host.uevent(&uevent("change", "power_supply", &[]));
}

fn toast(r: &Rig) -> String {
    r.read(&format!("{PROMPT_DIR}/toast.json"))
}

fn generation(r: &Rig) -> String {
    r.value(TOAST_KEY)
}

fn asked(r: &Rig) -> Vec<String> {
    r.requests.borrow().clone()
}

#[test]
fn supplies_reads_the_battery_and_the_chargers() {
    let r = rig();
    battery_at(&r, 57, "Discharging", "3712000");
    charger(&r, false);
    r.supply("usb", "USB", &[("online", "0")]);
    // A pad's own battery is not the console's.
    let pad = [("scope", "Device"), ("capacity", "3")];
    r.supply("ps-controller-battery-aa", "Battery", &pad);
    let s = read_supplies(r.sysfs());
    assert_eq!(s.battery.as_deref(), Some(&b"battery"[..]));
    assert_eq!(s.percent, Some(57));
    assert_eq!(s.voltage_uv, Some(3712000));
    assert_eq!(s.status, b"Discharging");
    assert!(!s.external_power);
    assert_eq!(s.chargers, [b"ac".to_vec(), b"usb".to_vec()]);
    r.supply("usb", "USB", &[("online", "1")]);
    assert!(read_supplies(r.sysfs()).external_power);
    // No capacity: charge_now / charge_full.
    let r = rig();
    let attributes = [
        ("charge_now", "1500000"),
        ("charge_full", "3000000"),
        ("status", "Full"),
    ];
    r.supply("BAT0", "Battery", &attributes);
    let s = read_supplies(r.sysfs());
    assert_eq!(s.percent, Some(50));
    assert!(s.external_power); // a full battery is on outside power
}

/// The charger's own word decides. RK817's driver tells of a pulled cable before it reads the battery's new status, so
/// "Charging" stands beside online 0 when the event is handled.
#[test]
fn supplies_a_pulled_charger_is_out_whatever_the_battery_still_says() {
    for status in ["Charging", "Full"] {
        let r = rig();
        battery(&r, 60, status);
        charger(&r, false);
        assert!(!read_supplies(r.sysfs()).external_power, "{status}");
        r.supply("usb", "USB", &[("online", "1")]); // another one is in
        assert!(read_supplies(r.sysfs()).external_power, "{status}");
    }
    // A charger whose online cannot be read says nothing: the battery's word counts.
    let r = rig();
    battery(&r, 60, "Charging");
    r.supply("ac", "Mains", &[]);
    assert!(read_supplies(r.sysfs()).external_power);
}

#[test]
fn warner_once_at_low_once_at_critical_rearmed_by_power_or_a_level_back_up() {
    let mut w = Warner::default();
    let steps = [
        (Some(50), false, None),
        (Some(20), false, Some(20)),
        (Some(19), false, None),
        (Some(21), false, None), // jitter at the threshold: no second warning
        (Some(20), false, None),
        (Some(10), false, Some(10)),
        (Some(4), false, None),
        (Some(4), true, None), // plugged in: re-armed
        (Some(18), false, Some(20)),
        (Some(25), false, None), // back to 25 %: re-armed
        (Some(15), false, Some(20)),
        (None, false, None), // unknown
    ];
    for (n, (level, plugged, want)) in steps.into_iter().enumerate() {
        assert_eq!(w.update(level, plugged), want, "step {n}");
    }
}

#[test]
fn notice_toast_json_and_generation() {
    assert_eq!(
        text(notice_json(7, "battery_low", "19", 4000)),
        r#"{"v":1,"gen":7,"kind":"notice","key":"battery_low","arg":"19","duration_ms":4000}"#
    );
    assert_eq!(
        text(toast_json(8, "Cursor mode ON", 2000)),
        r#"{"v":1,"gen":8,"kind":"toast","text":"Cursor mode ON","duration_ms":2000}"#
    );
    // Nano's range
    assert!(text(notice_json(1, "k", "", 50000)).contains("\"duration_ms\":10000}"));
    assert!(text(notice_json(1, "k", "", 1)).contains("\"duration_ms\":500}"));
    assert!(text(notice_json(1, "x\"y", "", 1)).contains("x\\\"y"));
    assert_eq!(next_toast_generation(b""), 1);
    assert_eq!(next_toast_generation(b"41"), 42);
    assert_eq!(next_toast_generation(b"41|hide"), 42);
}

/// A full disk: the new file cannot be made (here its temporary file goes before the rename), and the last banner's
/// takes the text, whatever it held.
#[test]
fn notice_on_a_full_disk_goes_into_the_last_banners_file() {
    let r = rig();
    battery(&r, 9, "Discharging");
    let on_a_full_disk = |f: &dyn Fn()| {
        let gone = |temp: &[u8]| drop(std::fs::remove_file(thimsy_base::path(temp)));
        with_write_hook(r.root(), gone, f);
    };
    on_a_full_disk(&|| r.start());
    assert_eq!(toast(&r), "");
    assert_eq!(generation(&r), "");
    assert!(r.logged("Battery: cannot write the notice battery_low 9: rename to "));
    r.write(&format!("{PROMPT_DIR}/toast.json"), "x".repeat(200));
    battery(&r, 30, "Discharging");
    supplies_change(&r);
    battery(&r, 8, "Discharging");
    on_a_full_disk(&|| supplies_change(&r));
    assert_eq!(toast(&r), text(notice_json(1, "battery_low", "8", 4000)));
}

#[test]
fn warns_at_twenty_and_ten_while_discharging() {
    let r = rig();
    battery(&r, 35, "Discharging");
    charger(&r, false);
    r.start();
    assert_eq!(toast(&r), "");
    battery(&r, 20, "Discharging");
    supplies_change(&r);
    assert!(toast(&r).contains(r#""key":"battery_low","arg":"20""#));
    assert_eq!(generation(&r), "1");
    battery(&r, 19, "Discharging");
    r.pass(60000); // the 60 s read: no second warning
    assert_eq!(generation(&r), "1");
    battery(&r, 10, "Discharging");
    r.pass(60000); // a driver that sends no uevent: the 60 s read finds it
    assert!(toast(&r).contains(r#""arg":"10""#));
    assert_eq!(generation(&r), "2");
    assert!(asked(&r).is_empty());
}

#[test]
fn a_low_battery_at_start_warns_at_once() {
    let r = rig();
    battery(&r, 12, "Discharging");
    r.start();
    assert!(toast(&r).contains(r#""arg":"12""#));
}

#[test]
fn on_outside_power_nothing_is_said() {
    let r = rig();
    battery(&r, 5, "Charging");
    charger(&r, true);
    r.start();
    r.pass(120000);
    assert_eq!(toast(&r), "");
    assert!(asked(&r).is_empty());
}

#[test]
fn an_empty_battery_powers_off_after_the_notice() {
    let r = rig();
    battery(&r, 3, "Discharging");
    r.start();
    battery(&r, 0, "Discharging");
    supplies_change(&r);
    assert!(asked(&r).is_empty());
    r.pass(9999);
    assert!(asked(&r).is_empty()); // read again at 10 s first
    r.pass(1);
    assert!(toast(&r).contains(r#""arg":"0""#));
    assert!(asked(&r).is_empty()); // the notice shows for 3 s
    r.pass(3000);
    assert_eq!(asked(&r), ["poweroff"]);
    r.pass(120000);
    assert_eq!(asked(&r).len(), 1); // once
}

#[test]
fn a_reading_that_recovers_is_not_empty() {
    let r = rig();
    battery(&r, 0, "Discharging");
    r.start();
    battery(&r, 4, "Discharging"); // the gauge settled
    r.pass(20000);
    assert!(asked(&r).is_empty());
    assert!(r.logged("not empty after all"));
}

/// Power tapped while the notice shows. The timers stand still in the sleep; RK817's driver puts the drifted level
/// right at the wake, and the rest of the 3 s runs out after it.
#[test]
fn a_level_put_right_in_a_sleep_during_the_notice_is_not_empty() {
    let r = rig();
    battery(&r, 0, "Discharging");
    r.start();
    r.pass(11000); // confirmed at 10 s; power-off due at 13 s
    assert!(r.logged("powering off in 3 s"));
    battery(&r, 12, "Discharging");
    r.sleep_steps(SleepPhase::PostWake);
    r.pass(5000);
    assert!(asked(&r).is_empty());
    assert!(r.logged("not empty after all"));
    // Empty later: the 10 s and the notice's 3 s from the start, then the power-off.
    battery(&r, 0, "Discharging");
    supplies_change(&r);
    r.pass(12999);
    assert!(asked(&r).is_empty());
    r.pass(1);
    assert_eq!(asked(&r), ["poweroff"]);
}

#[test]
fn a_battery_still_empty_after_a_sleep_during_the_notice_powers_off() {
    let r = rig();
    battery(&r, 0, "Discharging");
    r.start();
    r.pass(11000);
    r.sleep_steps(SleepPhase::PostWake);
    r.pass(1999);
    assert!(asked(&r).is_empty());
    r.pass(1);
    assert_eq!(asked(&r), ["poweroff"]);
}

#[test]
fn outside_power_stops_the_empty_shutdown() {
    let r = rig();
    battery(&r, 0, "Discharging");
    r.start();
    r.pass(10000); // confirmed: the notice; power-off in 3 s
    charger(&r, true);
    supplies_change(&r);
    r.pass(10000);
    assert!(asked(&r).is_empty());
    assert!(r.logged("outside power came"));
}

/// An RG ARC in a game on a computer's port: the charger is online, yet RK817's driver says "Discharging" (the
/// battery's current is under 0) and the level reaches 0 %. The game is closed in order.
#[test]
fn a_charger_too_weak_for_the_game_still_powers_off_when_empty() {
    let r = rig();
    battery(&r, 3, "Discharging");
    charger(&r, true);
    r.start();
    r.pass(60000);
    assert_eq!(toast(&r), ""); // plugged in: no low-battery warning, as on Android
    battery(&r, 0, "Discharging");
    supplies_change(&r);
    r.pass(10000);
    assert!(toast(&r).contains(r#""arg":"0""#));
    supplies_change(&r); // another read of the same: the power-off stays
    r.pass(3000);
    assert_eq!(asked(&r), ["poweroff"]);
}

/// 0 % on a charger that does charge it, or holds it: nothing to do.
#[test]
fn an_empty_battery_that_charges_stays_on() {
    for status in ["Charging", "Not charging"] {
        let r = rig();
        battery(&r, 0, status);
        charger(&r, true);
        r.start();
        r.pass(120000);
        assert!(asked(&r).is_empty(), "{status}");
        assert_eq!(toast(&r), "", "{status}");
    }
}

/// A battery that charges is never powered off or warned about, not even beside a charger that says offline: after an
/// unplug the status is a few seconds old, and the next read finds it gone.
#[test]
fn a_battery_that_charges_is_not_empty_beside_an_offline_charger() {
    let r = rig();
    battery(&r, 0, "Charging");
    charger(&r, false);
    r.start();
    r.pass(30000);
    assert!(asked(&r).is_empty());
    assert_eq!(toast(&r), "");
    battery(&r, 0, "Discharging"); // the cable is out indeed: the 60 s read
    r.pass(30000 + 10000 + 3000);
    assert_eq!(asked(&r), ["poweroff"]);
}

/// Plugged in during the notice. RK817's driver still says "Discharging" for up to 8 s: the 10 s start again, and by
/// then the battery charges.
#[test]
fn a_plug_in_whose_status_comes_late_stops_the_empty_shutdown() {
    let r = rig();
    battery(&r, 0, "Discharging");
    charger(&r, false);
    r.start();
    r.pass(12000); // confirmed at 10 s; power-off due at 13 s
    charger(&r, true);
    supplies_change(&r);
    assert!(r.logged("outside power came"));
    r.pass(8000);
    battery(&r, 0, "Charging");
    supplies_change(&r);
    r.pass(120000);
    assert!(asked(&r).is_empty());
}

#[test]
fn under_shutdown_mv_is_empty() {
    let r = rig_on(r#"{"power": {"shutdown_mv": 3400}}"#);
    battery_at(&r, 6, "Discharging", "3390000");
    r.start();
    r.pass(13000);
    assert_eq!(asked(&r), ["poweroff"]);
    // Without the field the voltage alone is no reason.
    let without = rig();
    battery_at(&without, 6, "Discharging", "3390000");
    without.start();
    without.pass(13000);
    assert!(asked(&without).is_empty());
    let s = read_supplies(r.sysfs());
    assert!(s.empty(3400));
    assert!(!s.empty(0));
}

#[test]
fn no_battery_no_work() {
    let r = rig();
    charger(&r, true);
    r.start();
    r.pass(200000);
    assert_eq!(toast(&r), "");
    assert!(asked(&r).is_empty());
}
