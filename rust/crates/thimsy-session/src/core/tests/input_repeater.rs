// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Input devices that join or leave, told to the running programs (CU-ARCD-PAD-MENUS-4). The group they are sent to is
//! in io/tests/netlink.rs.

use thimsy_base::uevent::{self, Uevent};

use crate::core::input_repeater::*;
use crate::testing::text;

fn env(entries: &[(&str, &str)]) -> DeviceEnv {
    let entry = |(key, value): &(&str, &str)| ((*key).into(), (*value).into());
    entries.iter().map(entry).collect()
}

// The uevent files the kernel writes for these devices (EV, KEY, REL and ABS as hexadecimal longs).

pub fn padd_mouse() -> DeviceEnv {
    env(&[
        ("PRODUCT", "6/5448/4/1"),
        ("NAME", "\"Thimsy Mouse\""),
        ("PROP", "0"),
        ("EV", "7"),
        ("KEY", "70000 0 0 0 0"),
        ("REL", "103"),
    ])
}

fn keyboard() -> DeviceEnv {
    let keys = "1000000000007 ff9f207ac14057ff febeffdfffefffff fffffffffffffffe";
    env(&[("PROP", "0"), ("EV", "120013"), ("KEY", keys)])
}

fn touch() -> DeviceEnv {
    env(&[
        ("PROP", "2"),
        ("EV", "b"),
        ("KEY", "400 0 0 0 0 0"),
        ("ABS", "260800000000003"),
    ])
}

/// BTN_SOUTH to BTN_THUMBR with two sticks: a controller's own node, or padd's.
fn pad() -> DeviceEnv {
    env(&[
        ("PROP", "0"),
        ("EV", "20000b"),
        ("KEY", "7fff000000000000 0 0 0 0"),
        ("ABS", "3003f"),
    ])
}

fn event_of(action: &str, node: &str, parent: &str, more: &str) -> Uevent {
    let devpath = format!("/devices/virtual/input/{parent}/{node}");
    let message = format!(
        "{action}@{devpath}\0ACTION={action}\0DEVPATH={devpath}\0DEVNAME=input/{node}\0MAJOR=13\0MINOR=71\0{more}"
    );
    uevent::parse(message.as_bytes()).expect("a uevent")
}

pub fn event(action: &str) -> Uevent {
    event_of(
        action,
        "event7",
        "input12",
        "SUBSYSTEM=input\0SEQNUM=4711\0",
    )
}

fn parsed(message: Option<Vec<u8>>) -> Uevent {
    uevent::parse(&message.expect("a message")).expect("a uevent")
}

const NODE: &[u8] = b"input/event7";

#[test]
fn a_mouse_is_told_once_its_node_may_be_opened() {
    let mut r = InputRepeater::default();
    r.added(&event("add"), &padd_mouse());
    assert_eq!(r.ready(b"input/event8"), None); // another node
    let message = r.ready(NODE).expect("a message");
    let header = message.split(|c| *c == 0).next();
    let want = "add@/devices/virtual/input/input12/event7";
    assert_eq!(header.map(text).as_deref(), Some(want));
    assert_eq!(message.last(), Some(&0));
    let e = parsed(Some(message));
    assert_eq!(e.action, b"add");
    assert_eq!(e.get("SUBSYSTEM"), b"input");
    assert_eq!(e.get("DEVNAME"), NODE);
    assert_eq!(e.seqnum, 4711);
    assert_eq!(e.get("EV"), b"7");
    assert_eq!(e.get("KEY"), b"70000 0 0 0 0");
    assert_eq!(e.get("REL"), b"103");
    assert_eq!(e.get("NAME"), b""); // the capabilities alone
    assert_eq!(r.ready(NODE), None); // once
}

/// The removed device is no longer in sysfs, so the message brings what was read as it came.
#[test]
fn a_removal_brings_the_capabilities_too() {
    let mut r = InputRepeater::default();
    r.added(&event("add"), &padd_mouse());
    r.ready(NODE);
    let e = parsed(r.removed(&event("remove")));
    assert_eq!(e.action, b"remove");
    assert_eq!(e.get("KEY"), b"70000 0 0 0 0");
    assert_eq!(r.removed(&event("remove")), None);
}

#[test]
fn one_that_leaves_before_it_was_opened_is_not_told_as_new() {
    let mut r = InputRepeater::default();
    r.added(&event("add"), &padd_mouse());
    assert!(r.removed(&event("remove")).is_some()); // nobody has it: the programs ignore this one
    assert_eq!(r.ready(NODE), None);
}

#[test]
fn keyboards_and_touch_screens_are_told_too() {
    for device in [keyboard(), touch()] {
        let mut r = InputRepeater::default();
        r.added(&event("add"), &device);
        assert_eq!(parsed(r.ready(NODE)).get("EV"), device[&b"EV"[..]]);
    }
}

#[test]
fn a_controller_is_left_out() {
    assert!(is_joystick(&pad()));
    for other in [padd_mouse(), keyboard(), touch(), DeviceEnv::new()] {
        assert!(!is_joystick(&other), "{other:?}");
    }
    // Buttons without an axis are not a joystick to libudev-zero, nor is a touch screen with Select.
    let buttons = [("EV", "3"), ("KEY", "7fff000000000000 0 0 0 0")];
    assert!(!is_joystick(&env(&buttons)));
    let touch = [("EV", "b"), ("KEY", "400 400000000000000 0 0 0 0")];
    assert!(!is_joystick(&env(&touch)));
    let mut r = InputRepeater::default();
    r.added(&event("add"), &pad());
    assert_eq!(r.ready(NODE), None);
    assert_eq!(r.removed(&event("remove")), None);
    r.present(NODE, &pad());
    assert_eq!(r.removed(&event("remove")), None);
}

#[test]
fn a_device_from_before_is_told_only_as_it_leaves() {
    let mut r = InputRepeater::default();
    r.present(NODE, &padd_mouse());
    assert_eq!(r.ready(NODE), None);
    assert!(r.removed(&event("remove")).is_some());
}

#[test]
fn only_event_nodes_with_a_device() {
    for no in [
        "input/mouse0",
        "input/js0",
        "input/event",
        "input/event7x",
        "event7",
        "",
        "uinput",
    ] {
        assert!(!is_event_node(no.as_bytes()), "{no}");
    }
    assert!(is_event_node(b"input/event0"));
    let mut r = InputRepeater::default();
    let input = "SUBSYSTEM=input\0";
    r.added(&event_of("add", "mouse0", "input12", input), &padd_mouse());
    assert_eq!(r.ready(b"input/mouse0"), None);
    r.added(&event("add"), &DeviceEnv::new()); // gone again before its file was read
    assert_eq!(r.ready(NODE), None);
    let block = event_of("add", "event7", "input12", "SUBSYSTEM=block\0");
    r.added(&block, &padd_mouse());
    assert_eq!(r.ready(NODE), None);
}

/// The number of a device that left, without its removal having been read, belongs to the new one.
#[test]
fn a_node_number_used_again_is_the_new_device() {
    let input = |action, parent| event_of(action, "event7", parent, "SUBSYSTEM=input\0");
    let mut r = InputRepeater::default();
    r.added(&event("add"), &padd_mouse());
    r.ready(NODE);
    r.added(&input("add", "input13"), &keyboard());
    assert_eq!(parsed(r.ready(NODE)).get("EV"), b"120013");
    r.added(&input("add", "input14"), &pad());
    assert_eq!(r.removed(&input("remove", "input14")), None);
}

#[test]
fn a_message_without_a_number_still_has_one() {
    let mut r = InputRepeater::default();
    let without = event_of("add", "event7", "input12", "SUBSYSTEM=input\0");
    r.added(&without, &padd_mouse());
    let message = r.ready(NODE).expect("a message");
    assert!(message.windows(10).any(|part| part == b"\0SEQNUM=0\0"));
}
