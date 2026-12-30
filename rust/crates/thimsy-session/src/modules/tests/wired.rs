// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Wired (DECISIONS.md CU-FIRST-BOOT-9 to 12): which interfaces are a wired network, when it starts, and the runs a
//! cable, an adapter and a wake give, over a fake /sys/class/net.

use crate::core::module::SleepPhase;
use crate::modules::radios::FIRST_FRAME_KEY as FRAME;
use crate::modules::wired::*;
use crate::testing::{Rig, text, uevent};

const DONE: &str = "sys.thimsy.boot.deferred_done";

fn rig() -> Rig {
    Rig::of(make(), "{}")
}

fn adapter(rig: &Rig, name: &str, ifindex: i32, carrier: &str, changes: i32) {
    adapter_of(rig, name, ifindex, carrier, changes, "");
}

fn adapter_of(rig: &Rig, name: &str, ifindex: i32, carrier: &str, changes: i32, kind: &str) {
    let write = |file: &str, line: String| {
        rig.write(&format!("/sys/class/net/{name}/{file}"), line + "\n");
    };
    write("ifindex", ifindex.to_string());
    write("carrier", carrier.into());
    write("carrier_changes", changes.to_string());
    let kind = match kind {
        "" => String::new(),
        kind => format!("DEVTYPE={kind}\n"),
    };
    write("uevent", format!("{kind}INTERFACE={name}"));
}

/// The kernel says something changed; the look follows once it has settled.
fn changed(rig: &Rig) {
    rig.host.uevent(&uevent("change", "net", &[]));
    rig.advance(SETTLE);
}

/// "eth0 link", ...
fn runs(rig: &Rig) -> Vec<String> {
    rig.spawned_args(1)
}

/// Ends every program as it is started; the runs so far.
fn settle(rig: &Rig) -> Vec<String> {
    let mut n = 0;
    while n < rig.spawned().len() {
        rig.finish(n, 0);
        n += 1;
    }
    runs(rig)
}

fn finish_last(rig: &Rig, code: i32) {
    rig.finish(rig.spawned().len() - 1, code);
}

fn start_up(rig: &Rig) {
    rig.start();
    assert!(rig.running("Wired"));
    rig.set_key(FRAME, "1");
}

fn wake(rig: &Rig) {
    rig.sleep_steps(SleepPhase::PostWake);
}

#[test]
fn names_as_androids() {
    assert!(is_wired_name(b"eth0"));
    assert!(is_wired_name(b"eth9"));
    for other in [
        "eth10", "eth", "ethx", "usb0", "rndis0", "ncm0", "wlan0", "lo", "veth0", "",
    ] {
        assert!(!is_wired_name(other.as_bytes()), "{other}");
    }
}

#[test]
fn a_cable_at_start_asks_for_an_address_at_nanos_first_frame() {
    let rig = rig();
    adapter(&rig, "eth0", 2, "1", 2);
    rig.start();
    changed(&rig);
    assert!(rig.spawned().is_empty()); // before Nano's first frame nothing runs
    rig.set_key(FRAME, "0");
    assert!(rig.spawned().is_empty());
    rig.set_key(FRAME, "1"); // rcD, which starts now too, is not waited for
    // The program itself, without a shell
    let program = text(rig.root().at("/usr/share/thimsy/net/wired-action"));
    assert_eq!(rig.spawned_args(0), [program + " eth0 link"]);
    assert_eq!(settle(&rig), ["eth0 link", "eth0 up"]);
    changed(&rig); // nothing is different
    assert_eq!(settle(&rig).len(), 2);
    rig.set_key(DONE, "1");
    rig.set_key(FRAME, "0"); // Nano starts again
    rig.set_key(FRAME, "1");
    assert_eq!(settle(&rig).len(), 2);
}

#[test]
fn with_no_first_frame_it_starts_at_rcds_end() {
    let rig = rig();
    adapter(&rig, "eth0", 2, "1", 2);
    rig.start();
    rig.set_key(DONE, "1");
    assert_eq!(settle(&rig), ["eth0 link", "eth0 up"]);
}

#[test]
fn a_respawned_session_starts_at_once_and_takes_down_what_is_left() {
    let rig = rig();
    rig.set(DONE, "1");
    for name in ["eth0", "eth1", "wifi"] {
        let file = format!("/run/thimsy/net/resolv.{name}");
        rig.write(&file, "nameserver 192.168.1.1\n");
    }
    adapter(&rig, "eth0", 2, "1", 2);
    rig.start();
    // eth1's adapter went while no session ran.
    let want = ["eth0 down", "eth0 link", "eth0 up", "eth1 down"];
    assert_eq!(settle(&rig), want);
}

#[test]
fn the_cable_plugged_later_and_pulled() {
    let rig = rig();
    start_up(&rig);
    assert!(rig.spawned().is_empty());
    let mut want = vec!["eth0 link"];
    adapter(&rig, "eth0", 5, "", 0); // plugged in, its link not up: carrier cannot be read
    changed(&rig);
    assert_eq!(settle(&rig), want);
    for (carrier, changes, run) in [
        ("0", 1, None),
        ("1", 2, Some("eth0 up")),
        ("0", 3, Some("eth0 down")),
        ("1", 4, Some("eth0 up")),
    ] {
        adapter(&rig, "eth0", 5, carrier, changes);
        changed(&rig);
        want.extend(run);
        assert_eq!(settle(&rig), want);
    }
}

#[test]
fn a_cable_is_seen_by_the_kernels_link_messages() {
    let rig = rig();
    rig.real_hw.set(true);
    start_up(&rig);
    let watched: Vec<_> = rig.watched.borrow().iter().copied().collect();
    let [fd] = watched[..] else {
        panic!("{watched:?}");
    };
    adapter(&rig, "eth0", 5, "0", 1);
    rig.host.fd_ready(fd);
    rig.advance(SETTLE - 100);
    rig.host.fd_ready(fd); // a second message does not put the look off
    assert!(rig.spawned().is_empty());
    rig.advance(100);
    assert_eq!(runs(&rig), ["eth0 link"]);
    rig.host.stop();
    assert!(rig.watched.borrow().is_empty());
}

#[test]
fn the_adapter_pulled() {
    let rig = rig();
    adapter(&rig, "eth0", 5, "1", 2);
    start_up(&rig);
    settle(&rig);
    let gone = rig.root().at("/sys/class/net/eth0");
    std::fs::remove_dir_all(thimsy_base::path(&gone)).expect("the adapter");
    changed(&rig);
    assert_eq!(settle(&rig), ["eth0 link", "eth0 up", "eth0 down"]);
    changed(&rig);
    assert_eq!(settle(&rig).len(), 3);
}

#[test]
fn a_cable_moved_between_two_looks_is_another_network() {
    let rig = rig();
    adapter(&rig, "eth0", 5, "1", 2);
    start_up(&rig);
    settle(&rig);
    adapter(&rig, "eth0", 5, "1", 4); // out and in again
    changed(&rig);
    let mut want = vec!["eth0 link", "eth0 up", "eth0 up"];
    assert_eq!(settle(&rig), want);
    adapter(&rig, "eth0", 6, "1", 1); // another adapter under the same name
    changed(&rig);
    want.extend(["eth0 down", "eth0 link", "eth0 up"]);
    assert_eq!(settle(&rig), want);
}

#[test]
fn the_gadget_wifi_and_other_links_are_left_alone() {
    let rig = rig();
    adapter_of(&rig, "usb0", 3, "1", 2, "gadget");
    adapter_of(&rig, "eth1", 4, "1", 2, "gadget");
    adapter_of(&rig, "eth2", 5, "1", 2, "wlan");
    adapter(&rig, "usb1", 6, "1", 2);
    adapter(&rig, "rndis0", 7, "1", 2);
    adapter_of(&rig, "wlan0", 8, "1", 2, "wlan");
    adapter(&rig, "lo", 1, "1", 0);
    start_up(&rig);
    changed(&rig);
    assert!(rig.spawned().is_empty());
}

#[test]
fn a_wake_asks_anew_only_where_a_cable_is() {
    let rig = rig();
    adapter(&rig, "eth0", 5, "1", 2);
    adapter(&rig, "eth1", 6, "0", 1);
    start_up(&rig);
    let mut want = vec!["eth0 link", "eth0 up", "eth1 link"];
    assert_eq!(settle(&rig), want);
    wake(&rig);
    rig.advance(SETTLE);
    want.push("eth0 up");
    assert_eq!(settle(&rig), want);
}

#[test]
fn airplane_mode_does_not_touch_it() {
    let rig = rig();
    rig.set("persist.thimsy.airplane", "1");
    adapter(&rig, "eth0", 5, "1", 2);
    start_up(&rig);
    assert_eq!(settle(&rig), ["eth0 link", "eth0 up"]);
}

#[test]
fn one_script_at_a_time_and_a_stuck_one_is_ended() {
    let rig = rig();
    adapter(&rig, "eth0", 5, "1", 2);
    start_up(&rig);
    changed(&rig);
    assert_eq!(runs(&rig), ["eth0 link"]);
    rig.advance(PROGRAM_TIME);
    assert!(rig.logged("eth0 link: still running after 30 s; ended"));
    assert_eq!(rig.spawned().len(), 1);
    rig.finish(0, 0); // its late end changes nothing
    rig.advance(RETRY);
    assert_eq!(settle(&rig), ["eth0 link", "eth0 link", "eth0 up"]);
}

/// A USB driver that refuses to open just after the adapter was plugged in: without its link up the kernel never sees
/// the cable.
#[test]
fn a_failed_link_is_tried_again() {
    let rig = rig();
    adapter(&rig, "eth0", 5, "", 0);
    start_up(&rig);
    rig.finish(0, 1);
    assert!(rig.logged("eth0 link: exit 1"));
    changed(&rig); // other news in between does not hurry it
    assert_eq!(rig.spawned().len(), 1);
    rig.advance(RETRY);
    assert_eq!(rig.spawned().len(), 2);
    adapter(&rig, "eth0", 5, "1", 1);
    assert_eq!(settle(&rig), ["eth0 link", "eth0 link", "eth0 up"]);
}

#[test]
fn after_three_more_tries_a_failing_script_waits_for_a_change() {
    let rig = rig();
    adapter(&rig, "eth0", 5, "0", 1);
    start_up(&rig);
    for n in 0..10 {
        rig.finish(n, 1);
        rig.advance(RETRY);
    }
    assert_eq!(rig.spawned().len(), 1 + RETRIES as usize);
    assert!(rig.logged("eth0 link: given up until something changes"));
    adapter(&rig, "eth0", 6, "1", 1); // plugged in again
    changed(&rig);
    finish_last(&rig, 0);
    assert_eq!(runs(&rig).last().map(String::as_str), Some("eth0 up"));
}

/// eth0, whose link fails until it is given up: how many runs that took.
fn given_up(rig: &Rig) -> usize {
    adapter(rig, "eth0", 5, "", 0);
    start_up(rig);
    for _ in 0..=RETRIES {
        assert_eq!(runs(rig).last().map(String::as_str), Some("eth0 link"));
        finish_last(rig, 1);
        rig.advance(RETRY);
    }
    let n = rig.spawned().len();
    assert_eq!(n, 1 + RETRIES as usize);
    assert!(rig.logged("eth0 link: given up until something changes"));
    n
}

#[test]
fn a_link_given_up_is_tried_again_at_a_wake() {
    let rig = rig();
    let n = given_up(&rig);
    wake(&rig);
    rig.advance(SETTLE);
    assert_eq!(rig.spawned().len(), n + 1);
    adapter(&rig, "eth0", 5, "1", 1); // the same adapter, its link up now
    rig.finish(n, 0);
    rig.finish(n + 1, 0);
    assert_eq!(runs(&rig)[n..], ["eth0 link", "eth0 up"]);
    changed(&rig); // it is no longer one that was given up
    assert_eq!(rig.spawned().len(), n + 2);
}

#[test]
fn a_link_given_up_is_tried_again_when_an_interface_comes_and_may_be_given_up_again() {
    let rig = rig();
    let n = given_up(&rig);
    changed(&rig);
    let mut i = n;
    while i < rig.spawned().len() {
        rig.finish(i, 1);
        rig.advance(RETRY);
        i += 1;
    }
    assert_eq!(rig.spawned().len(), 2 * n);
    assert_eq!(runs(&rig).last().map(String::as_str), Some("eth0 link"));
}

/// A Wi-Fi scan gives them too: it would never end.
#[test]
fn a_link_given_up_is_not_tried_at_every_netlink_message() {
    let rig = rig();
    rig.real_hw.set(true);
    let n = given_up(&rig);
    let watched: Vec<_> = rig.watched.borrow().iter().copied().collect();
    assert_eq!(watched.len(), 1);
    rig.host.fd_ready(watched[0]);
    rig.advance(SETTLE);
    assert_eq!(rig.spawned().len(), n);
}

#[test]
fn a_link_given_up_and_plugged_in_again_is_an_adapter_like_any_other() {
    let rig = rig();
    let n = given_up(&rig);
    adapter(&rig, "eth0", 6, "1", 1);
    changed(&rig);
    rig.finish(n, 0);
    rig.finish(n + 1, 0);
    changed(&rig);
    assert_eq!(runs(&rig)[n..], ["eth0 link", "eth0 up"]);
}

#[test]
fn a_script_that_could_not_start_is_tried_again_and_holds_no_other_adapter_up() {
    let rig = rig();
    adapter(&rig, "eth0", 5, "0", 1);
    start_up(&rig);
    settle(&rig);
    adapter(&rig, "eth0", 5, "1", 2);
    rig.fail_spawn.set(true);
    changed(&rig);
    assert!(rig.logged("eth0 up: could not start the script"));
    rig.fail_spawn.set(false);
    adapter(&rig, "eth1", 6, "1", 1);
    changed(&rig);
    assert_eq!(settle(&rig), ["eth0 link", "eth1 link", "eth1 up"]);
    rig.advance(RETRY);
    assert_eq!(settle(&rig).last().map(String::as_str), Some("eth0 up"));
}

#[test]
fn a_failed_down_is_tried_again() {
    let rig = rig();
    adapter(&rig, "eth0", 5, "1", 2);
    start_up(&rig);
    settle(&rig);
    adapter(&rig, "eth0", 5, "0", 3);
    changed(&rig);
    rig.finish(2, 1);
    rig.advance(RETRY);
    let want = ["eth0 link", "eth0 up", "eth0 down", "eth0 down"];
    assert_eq!(settle(&rig), want);
}
