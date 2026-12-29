// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The power supplies (core/supply.rs) from a fake /sys/class/power_supply under a temporary root.

use std::fs;
use std::os::unix::ffi::OsStrExt;
use std::path::PathBuf;
use std::sync::atomic::{AtomicU32, Ordering};

use crate::core::charge::Reading;
use crate::core::supply::read_supply;

struct Root(PathBuf);

impl Root {
    fn new() -> Self {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let number = NEXT.fetch_add(1, Ordering::Relaxed);
        let name = format!("thimsy-charge-test-{}-{number}", std::process::id());
        let path = std::env::temp_dir().join(name);
        fs::create_dir(&path).unwrap();
        Self(path)
    }

    fn supply(&self, name: &str, kind: &str, attributes: &[(&str, &str)]) {
        let dir = self.0.join("sys/class/power_supply").join(name);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("type"), format!("{kind}\n")).unwrap();
        for (attribute, value) in attributes {
            fs::write(dir.join(attribute), format!("{value}\n")).unwrap();
        }
    }

    fn read(&self) -> Reading {
        read_supply(self.0.as_os_str().as_bytes())
    }
}

impl Drop for Root {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[test]
fn the_battery_and_the_charger() {
    let r = Root::new();
    let battery = [("capacity", "57"), ("status", "Charging"), ("present", "1")];
    r.supply("battery", "Battery", &battery);
    r.supply("ac", "Mains", &[("online", "1")]);
    let s = r.read();
    assert!(s.battery_found);
    assert_eq!(s.percent, Some(57));
    assert_eq!(s.status, b"Charging");
    assert!(s.online);
    assert!(s.known());
}

#[test]
fn no_battery_yet_is_unknown_but_the_power_is_seen() {
    let r = Root::new();
    r.supply("usb", "USB", &[("online", "2")]); // a PD source on some drivers
    let s = r.read();
    assert!(!s.battery_found);
    assert!(!s.known());
    assert!(s.online);
    // Nothing at all: no power_supply folder.
    let e = Root::new().read();
    assert!(!e.battery_found);
    assert!(!e.online);
}

#[test]
fn the_pads_battery_and_an_absent_one_are_not_the_consoles() {
    let r = Root::new();
    let pad = [
        ("capacity", "90"),
        ("scope", "Device"),
        ("status", "Charging"),
    ];
    r.supply("a-pad", "Battery", &pad);
    r.supply("b-empty", "Battery", &[("present", "0"), ("capacity", "0")]);
    let battery = [("capacity", "12"), ("status", "Discharging")];
    r.supply("c-battery", "Battery", &battery);
    r.supply("usb", "USB", &[("online", "0")]);
    let s = r.read();
    assert_eq!(s.percent, Some(12));
    assert_eq!(s.status, b"Discharging");
    assert!(!s.online);
}

/// RK817's driver tells of the pulled cable before it reads the battery's new status, and of nothing after: the 10 s to
/// the power-off count from here, not from the next 30 s read.
#[test]
fn a_pulled_charger_is_out_whatever_the_battery_still_says() {
    for status in ["Charging", "Full"] {
        let r = Root::new();
        r.supply(
            "battery",
            "Battery",
            &[("capacity", "60"), ("status", status)],
        );
        r.supply("rk817-charger", "USB", &[("online", "0")]);
        assert!(!r.read().online, "{status}");
        r.supply("usb2", "USB", &[("online", "1")]); // another one is in
        assert!(r.read().online, "{status}");
    }
    // A charger whose online cannot be read says nothing: the battery's word counts.
    let r = Root::new();
    let battery = [("capacity", "60"), ("status", "Charging")];
    r.supply("battery", "Battery", &battery);
    r.supply("ac", "Mains", &[]);
    assert!(r.read().online);
}

#[test]
fn the_level_from_charge_or_energy_when_no_capacity() {
    let r = Root::new();
    let battery = [
        ("charge_now", "1500000"),
        ("charge_full", "3000000"),
        ("status", "Full"),
    ];
    r.supply("battery", "Battery", &battery);
    let s = r.read();
    assert_eq!(s.percent, Some(50));
    assert!(s.online); // Full: on outside power
    let r2 = Root::new();
    r2.supply(
        "BAT0",
        "Battery",
        &[("energy_now", "9"), ("energy_full", "10")],
    );
    let s = r2.read();
    assert_eq!(s.percent, Some(90));
    let r3 = Root::new();
    r3.supply("battery", "Battery", &[("capacity", "130")]);
    assert_eq!(r3.read().percent, Some(100));
    let r4 = Root::new();
    r4.supply("battery", "Battery", &[("capacity", "x")]);
    assert_eq!(r4.read().percent, None);
    assert!(!r4.read().known());
}
