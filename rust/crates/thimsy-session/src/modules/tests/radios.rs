// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Radios: the programs run one at a time in order, the answers from how they end, Bluetooth's "none", a wired
//! interface refused, a program that runs too long, and a wlan interface that comes late. (The verbs are
//! core/tests/radio_verbs.rs's.)

use crate::modules::radios::*;
use crate::testing::{Rig, text, uevent};

const BT_SCRIPT: &str = "/etc/init.d/deferred/D35bluetooth";

fn rig() -> Rig {
    let rig = Rig::of(make(), "{}");
    rig.start();
    assert!(rig.running("Radios"));
    rig
}

fn answers(rig: &Rig) -> Vec<String> {
    rig.answers.borrow().clone()
}

/// The script of the n-th run
fn script(rig: &Rig, n: usize) -> String {
    text(&rig.spawned()[n].argv[1])
}

fn net_event(rig: &Rig, action: &str, name: &str) {
    let mut event = uevent(action, "net", &[]);
    event.devpath = format!("/devices/platform/fe000000.mmc/mmc_host/mmc3/net/{name}").into();
    rig.host.uevent(&event);
}

#[test]
fn runs_the_scripts_one_at_a_time_and_answers_when_each_ends() {
    let rig = rig();
    rig.write(BT_SCRIPT, "#!/bin/sh\n");
    assert_eq!(rig.ask("1:wifi:on"), "");
    assert_eq!(rig.ask("2:bt:on"), "");
    // The second waits for the first.
    assert_eq!(rig.spawned_args(2), ["start"]);
    assert!(script(&rig, 0).ends_with("/etc/init.d/deferred/D30net"));
    assert!(answers(&rig).is_empty());
    assert!(rig.finish(0, 0));
    assert_eq!(answers(&rig), ["1:ok"]);
    assert_eq!(rig.spawned().len(), 2);
    assert!(script(&rig, 1).ends_with("D35bluetooth"));
    assert!(rig.finish(1, 3));
    assert_eq!(answers(&rig), ["1:ok", "2:error:none"]);
}

#[test]
fn apply_only_on_a_wireless_interface() {
    let rig = rig();
    rig.write("/sys/class/net/wlan0/wireless/x", "");
    rig.write("/sys/class/net/eth0/address", "00:11:22:33:44:55\n");
    let refused = "error:not a wireless interface";
    assert_eq!(rig.ask("3:wifi:apply:eth0:6869"), refused);
    assert_eq!(rig.ask("4:wifi:apply:lo:6869"), refused);
    assert_eq!(rig.ask("5:wifi:apply:wlan0:6869"), "");
    // The program itself, without a shell
    let program = rig.root().at("/usr/share/thimsy/net/wpa-action");
    assert_eq!(rig.spawned_args(0), [text(program) + " wlan0 APPLY 6869"]);
    assert!(rig.finish(0, 1));
    assert_eq!(answers(&rig), ["5:error:exit 1"]);
    assert!(rig.logged("wifi:apply:wlan0:6869: exit 1"));
}

#[test]
fn refuses_bad_requests_at_once() {
    let rig = rig();
    for (request, answer) in [
        ("1:wifi:scan", "error:wifi takes on, off or apply"),
        ("2:wifi:apply:wlan0:ZZ", "error:bad network id"),
        ("3:bt:toggle", "error:bt takes on or off"),
    ] {
        assert_eq!(rig.ask(request), answer);
    }
    assert!(rig.spawned().is_empty());
}

#[test]
fn no_bluetooth_script_means_none() {
    let rig = rig();
    assert_eq!(rig.ask("1:bt:on"), "error:none");
    assert_eq!(rig.ask("2:bt:off"), "ok");
    assert!(rig.spawned().is_empty());
}

#[test]
fn a_script_that_runs_too_long_is_answered_and_the_next_runs() {
    let rig = rig();
    assert_eq!(rig.ask("1:wifi:on"), "");
    assert_eq!(rig.ask("2:wifi:off"), "");
    rig.advance(SCRIPT_TIME - 1);
    assert!(answers(&rig).is_empty());
    rig.advance(1);
    assert_eq!(answers(&rig), ["1:error:timed out"]);
    assert_eq!(rig.spawned_args(2), ["start", "stop"]);
    // The first one's late end changes nothing.
    assert!(rig.finish(0, 0));
    assert_eq!(answers(&rig).len(), 1);
    assert!(rig.finish(1, 0));
    assert_eq!(answers(&rig), ["1:error:timed out", "2:ok"]);
}

/// D30net gave up on the interface after 5 s; it came later.
#[test]
fn a_late_wlan_starts_wifi_when_the_switch_is_on() {
    let rig = rig();
    rig.set_key(FIRST_FRAME_KEY, "1");
    rig.set_key(WIFI_SWITCH_KEY, "1");
    net_event(&rig, "add", "wlan0");
    assert_eq!(rig.spawned_args(2), ["start"]);
    assert!(script(&rig, 0).ends_with("D30net"));
    // Nano's own request waits its turn, and only it is answered.
    assert_eq!(rig.ask("4:wifi:off"), "");
    assert!(rig.finish(0, 1));
    assert!(answers(&rig).is_empty());
    assert!(rig.logged("wifi:on: exit 1"));
    assert!(rig.finish(1, 0));
    assert_eq!(answers(&rig), ["4:ok"]);
}

#[test]
fn a_late_wlan_starts_nothing_while_the_switch_is_off() {
    let rig = rig();
    rig.set_key(FIRST_FRAME_KEY, "1");
    net_event(&rig, "add", "wlan0"); // never set, as on a new card
    rig.set_key(WIFI_SWITCH_KEY, "0");
    net_event(&rig, "add", "wlan0");
    assert!(rig.spawned().is_empty());
}

#[test]
fn only_a_wlan_interface_that_comes_counts() {
    let rig = rig();
    rig.set_key(WIFI_SWITCH_KEY, "1");
    net_event(&rig, "add", "wlan0"); // before Nano's first frame: rcD runs D30net itself
    assert!(rig.spawned().is_empty());
    rig.set_key(FIRST_FRAME_KEY, "1");
    net_event(&rig, "remove", "wlan0");
    net_event(&rig, "add", "eth0");
    assert!(rig.spawned().is_empty());
}

#[test]
fn a_script_that_cannot_start_is_answered() {
    let rig = rig();
    rig.fail_spawn.set(true);
    assert_eq!(rig.ask("1:wifi:on"), "");
    assert_eq!(answers(&rig), ["1:error:could not run"]);
}

/// What still waits is answered when the session stops; what runs is not.
#[test]
fn a_stop_answers_what_waits() {
    let rig = rig();
    rig.ask("1:wifi:on");
    rig.ask("2:wifi:off");
    rig.host.stop();
    assert_eq!(answers(&rig), ["2:error:the session is stopping"]);
}
