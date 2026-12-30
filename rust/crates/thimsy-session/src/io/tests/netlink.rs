// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The uevents' text form and filter, and where the session repeats the input devices' (core/input_repeater.rs).

use crate::core::input_repeater::InputRepeater;
use crate::core::tests::input_repeater::{event, padd_mouse};
use crate::io::netlink::*;
use crate::testing::{TempDir, text};

#[test]
fn text_uevents() {
    let mut buffer = b"add@/devices/platform/mmc1/block/mmcblk1/mmcblk1p5\nACTION=add\nSUBSYSTEM=block\nDEVNAME=mmcblk1p5\n\
        DEVTYPE=partition\nPARTN=5\nPARTNAME=games\n\n\
        change@/devices/x\nSUBSYSTEM=block\n\n\
        garbage without header\n\n\
        remove@/devices/platform/mmc1/block/mmcblk1/mmcblk1p5\nSUBSYSTEM=block\nDEVNAME=mmcblk1p5"
        .to_vec();
    let out = parse_text_uevents(&mut buffer, false);
    assert_eq!(out.len(), 2);
    assert_eq!(out[0].action, b"add");
    assert_eq!(out[0].get("DEVNAME"), b"mmcblk1p5");
    assert_eq!(out[0].get("PARTNAME"), b"games");
    assert_eq!(out[1].action, b"change");
    assert!(buffer.starts_with(b"remove@")); // the unfinished one waits for its blank line
    let out = parse_text_uevents(&mut buffer, true);
    assert_eq!(out.len(), 1);
    assert_eq!(out[0].action, b"remove");
    assert!(buffer.is_empty());
}

#[test]
fn the_filter_drops_what_nobody_wants() {
    assert!(SubsystemFilter::default().wants(b"anything"));
    let mut f = SubsystemFilter::new(["block", "input"]);
    f.add("power_supply");
    assert!(f.wants(b"block"));
    assert!(f.wants(b"power_supply"));
    assert!(!f.wants(b"drm"));
    assert!(!f.wants(b""));

    let subsystem = |message: &str| text(raw_subsystem(message.as_bytes()));
    let battery = "change@/devices/platform/axp/power_supply/battery\0ACTION=change\0\
        DEVPATH=/devices/platform/axp/power_supply/battery\0SUBSYSTEM=power_supply\0POWER_SUPPLY_CAPACITY=55\0";
    assert_eq!(subsystem(battery), "power_supply");
    assert_eq!(subsystem("add@/devices/x\0ACTION=add\0"), "");
    // A value that only contains the key is not the key.
    let tricky = "add@/devices/x\0X=SUBSYSTEM=drm\0SUBSYSTEM=block";
    assert_eq!(subsystem(tricky), "block");
}

/// The FIFO of fake hardware is made, read as it is written, and filtered.
#[test]
fn a_fifo_carries_records() {
    let t = TempDir::new();
    let mut source = UeventSource::fifo(&t.at("/uevents")).expect("a FIFO");
    source.filter.add("block");
    let writer = UeventSink::Text(t.at("/uevents"));
    writer.send(b"add@/x\0SUBSYSTEM=block\0").expect("a write");
    writer.send(b"add@/y\0SUBSYSTEM=net\0").expect("a write");
    let read = source.read();
    assert!(!read.ended);
    let devpaths: Vec<_> = read.list.iter().map(|e| text(&e.devpath)).collect();
    assert_eq!(devpaths, ["/x"]);
    assert!(source.read().list.is_empty());
    assert!(source.fd() > 2);
}

#[test]
fn fake_hardware_writes_a_record() {
    let t = TempDir::new();
    let mut r = InputRepeater::default();
    r.added(&event("add"), &padd_mouse());
    let sink = UeventSink::Text(t.at("/udev"));
    sink.send(&r.ready(b"input/event7").expect("a message"))
        .expect("a record");
    sink.send(&r.removed(&event("remove")).expect("a message"))
        .expect("a record");
    let out = parse_text_uevents(&mut t.read("/udev"), false);
    assert_eq!(out.len(), 2);
    assert_eq!(out[0].action, b"add");
    assert_eq!(out[1].get("REL"), b"103");
}

/// The real group, in a network namespace of the test's own: a listener as libudev-zero's gets the message as it was
/// sent, from a sender it does not refuse (udev_monitor.c's nl_groups test). The child exits with 77 where this system
/// gives no such namespace.
#[test]
#[allow(unsafe_code)]
fn a_listener_of_udevs_group_hears_it() {
    use std::ffi::{c_int, c_void};
    use std::os::fd::AsRawFd;

    use thimsy_base::process::{Status, exit_now};
    use thimsy_base::socket::{Netlink, join_groups, netlink};

    use crate::io::proc::{Waited, in_child, wait_child};

    unsafe extern "C" {
        fn unshare(what: c_int) -> c_int;
        fn recvfrom(
            fd: c_int,
            buffer: *mut c_void,
            size: usize,
            flags: c_int,
            from: *mut [u32; 3],
            length: *mut u32,
        ) -> isize;
    }
    const NEW_USER_AND_NET: c_int = 0x1000_0000 | 0x4000_0000;
    let child = in_child(|| {
        let step = |number, done: bool| {
            if !done {
                exit_now(number);
            }
        };
        // SAFETY: a number.
        step(77, unsafe { unshare(NEW_USER_AND_NET) } == 0);
        let Ok(sink) = UeventSink::udev() else {
            exit_now(77)
        };
        let body = b"add@/devices/x\0ACTION=add\0";
        step(2, sink.send(body).is_ok()); // nobody listens: not a failure
        let Ok(fd) = netlink(Netlink::Uevents) else {
            exit_now(3)
        };
        step(3, join_groups(&fd, UDEV_GROUP).is_ok());
        step(4, sink.send(body).is_ok());
        let mut buffer = [0u8; 256];
        // struct sockaddr_nl: the family and a pad, the sender's id, its groups
        let (mut from, mut length) = ([0; 3], 12);
        // SAFETY: the buffer and the address with their sizes, which the kernel writes into.
        let n = unsafe {
            recvfrom(
                fd.as_raw_fd(),
                buffer.as_mut_ptr().cast(),
                buffer.len(),
                0,
                &mut from,
                &mut length,
            )
        };
        step(5, n == body.len() as isize && buffer.starts_with(body));
        let [_, id, groups] = from;
        step(6, groups != 0 && (groups != 1 || id == 0));
        true
    });
    let end = wait_child(child.expect("a child"), 20_000);
    if end == Waited::Ended(Status::Exited(77)) {
        println!("no network namespace here: not tried");
        return;
    }
    assert_eq!(end, Waited::Ended(Status::Exited(0)));
}
