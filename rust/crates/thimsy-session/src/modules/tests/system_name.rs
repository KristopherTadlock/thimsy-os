// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! SystemName: the name's rules, the host name it sets (under --fake-hw, <root>/run/fake-hw/hostname), the resolved key
//! it publishes, and the Bluetooth name it asks bluetoothctl for while Bluetooth runs, with its retries.

use crate::modules::system_name::*;
use crate::testing::{Rig, text};

#[test]
fn display_name_falls_back_to_the_model_then_thimsy() {
    let name = |stored: &str, model: &str| text(display_name(stored.as_bytes(), model.as_bytes()));
    assert_eq!(name("Kris's RG35XX", "RG35XX Plus"), "Kris's RG35XX");
    assert_eq!(name("", "RG35XX Plus"), "RG35XX Plus");
    assert_eq!(name("   ", "RG35XX Plus"), "RG35XX Plus");
    assert_eq!(name("", ""), "Thimsy");
}

#[test]
fn hostname_is_one_lowercase_label() {
    let host = |name: &str| hostname_for(name.as_bytes());
    assert_eq!(host("Kris's RG-35XX Plus"), "kris-s-rg-35xx-plus");
    assert_eq!(host("  --Thimsy--  "), "thimsy");
    assert_eq!(host("Café Pad 2"), "caf-pad-2");
    assert_eq!(host("日本語"), "thimsy");
    assert_eq!(host(""), "thimsy");
    assert_eq!(host(&"a".repeat(100)), "a".repeat(63));
    // The 63rd character would be the '-' before "c": the cut leaves no '-' at the end.
    let long = "b".repeat(62);
    assert_eq!(host(&format!("{long} c")), long);
}

#[test]
fn bluetooth_alias_keeps_the_name_within_bluezs_limit() {
    let alias = |name: &str| bluetooth_alias(name.as_bytes());
    assert_eq!(alias("Kris's RG35XX"), b"Kris's RG35XX");
    assert_eq!(alias("a\tb\nc"), b"abc");
    // Two bytes each
    let many = |n| format!("x{}", "é".repeat(n));
    assert_eq!(alias(&many(100)).len(), 201); // within the limit: kept whole
    let cut = alias(&many(150)); // of 301 bytes
    assert_eq!(cut.len(), 247); // 248 would split an é
    assert!(cut.starts_with(b"x\xc3\xa9"));
}

const PID_FILE: &str = "/run/bluetoothd.pid";
const COMM: &str = "/proc/4242/comm";

/// Not started, with a name of the user's and Bluetooth as D35bluetooth leaves it running.
fn with_bluetooth(name: &str) -> Rig {
    let rig = Rig::of(make(), "{}");
    rig.set("ro.thimsy.device.bluetooth", "true");
    rig.set(BT_ENABLED_KEY, "1");
    rig.write(PID_FILE, "4242\n");
    rig.write(COMM, "bluetoothd\n");
    rig.set(NAME_KEY, name);
    rig
}

/// The names that bluetoothctl was asked to set.
#[track_caller]
fn asked(rig: &Rig) -> Vec<String> {
    let name = |spec: &crate::core::module::SpawnSpec| {
        let argv: Vec<_> = spec.argv.iter().map(text).collect();
        let (call, name) = argv.split_at(4);
        let expected = ["/tools/bluetoothctl", "--timeout", "5", "system-alias"];
        assert_eq!(call, expected);
        assert_eq!(name.len(), 1);
        name[0].clone()
    };
    rig.spawned().iter().map(name).collect()
}

#[test]
fn start_sets_the_host_name_from_the_model() {
    let rig = Rig::of(make(), "{}");
    rig.set(MODEL_KEY, "RG35XX Plus");
    rig.start();
    assert!(rig.running("SystemName"));
    assert_eq!(rig.read(FAKE_HOSTNAME), "rg35xx-plus\n");
    assert_eq!(rig.value(RESOLVED_KEY), "RG35XX Plus");
    assert!(rig.logged("host name rg35xx-plus"));
    assert!(rig.spawned().is_empty()); // no Bluetooth: nothing started
}

#[test]
fn a_change_sets_the_host_name_and_the_bluetooth_name() {
    let rig = with_bluetooth("Living Room");
    rig.start();
    assert_eq!(rig.read(FAKE_HOSTNAME), "living-room\n");
    assert_eq!(asked(&rig), ["Living Room"]);
    assert!(rig.finish(0, 0));
    assert!(rig.logged("Bluetooth name Living Room"));

    rig.set_key(NAME_KEY, "Kris's Pad");
    assert_eq!(rig.read(FAKE_HOSTNAME), "kris-s-pad\n");
    assert_eq!(rig.value(RESOLVED_KEY), "Kris's Pad");
    assert_eq!(asked(&rig), ["Living Room", "Kris's Pad"]);
}

#[test]
fn a_change_during_a_run_asks_once_more_with_the_newest_name() {
    let rig = with_bluetooth("");
    rig.start();
    assert_eq!(rig.spawned().len(), 1);
    rig.set_key(NAME_KEY, "One");
    rig.set_key(NAME_KEY, "Two");
    assert_eq!(rig.spawned().len(), 1);
    assert!(rig.finish(0, 0));
    assert_eq!(asked(&rig), ["Thimsy", "Two"]);
}

#[test]
fn a_controller_not_there_yet_is_asked_again_a_few_times() {
    let rig = with_bluetooth("Pad");
    rig.start();
    for n in 0..TRIES as usize {
        assert_eq!(rig.spawned().len(), n + 1);
        assert!(rig.finish(n, 1));
        rig.advance(RETRY);
    }
    assert_eq!(rig.spawned().len(), TRIES as usize);
    assert!(rig.logged("Bluetooth name not set: bluetoothctl exit 1"));
}

#[test]
fn no_bluetoothctl_stops_asking() {
    let rig = with_bluetooth("");
    rig.start();
    assert!(rig.finish(0, 127));
    rig.advance(RETRY * 5);
    assert_eq!(rig.spawned().len(), 1);
    assert!(rig.logged("no bluetoothctl"));
}

#[test]
fn bluetooth_turned_on_later_gets_the_name() {
    let rig = Rig::of(make(), "{}");
    rig.set(NAME_KEY, "Pad");
    rig.start();
    assert!(rig.spawned().is_empty());
    // The switch turns on, then bluetoothd comes up and the agent says it is ready.
    rig.set("ro.thimsy.device.bluetooth", "true");
    rig.set_key(BT_ENABLED_KEY, "1");
    assert!(rig.spawned().is_empty()); // bluetoothd is not up yet
    rig.write(PID_FILE, "4242\n");
    rig.write(COMM, "bluetoothd\n");
    rig.set_key(AGENT_READY_KEY, "1");
    assert_eq!(asked(&rig), ["Pad"]);
}

#[test]
fn a_reused_pid_is_not_bluetoothd() {
    let rig = with_bluetooth("");
    rig.write(COMM, "sh\n");
    rig.start();
    assert!(rig.spawned().is_empty());
}
