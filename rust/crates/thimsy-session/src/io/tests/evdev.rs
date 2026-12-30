// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The capability bitmaps, which nodes are read, and the events of the key FIFOs and of the kernel.

use std::io::Write;

use thimsy_base::atomic_file::make_dirs;

use crate::core::input_codes::*;
use crate::core::key_machine::KeyEvent;
use crate::io::evdev::*;
use crate::io::sys::make_fifo;
use crate::io::sysfs::Sysfs;
use crate::testing::TempDir;

const POWER: &str = "10000000000000 0\n";

/// Fake nodes with these names and key bitmaps, "event0" on.
fn nodes(devices: &[(&str, &str)]) -> (TempDir, Evdev) {
    let t = TempDir::new();
    make_dirs(&t.at("/dev/input"), 0o755).expect("a folder");
    for (i, (name, keys)) in devices.iter().enumerate() {
        let device = format!("/sys/class/input/event{i}/device");
        t.write(&format!("{device}/name"), format!("{name}\n"));
        t.write(&format!("{device}/capabilities/key"), keys);
        make_fifo(&t.at(format!("/dev/input/event{i}")), 0o600).expect("a FIFO");
    }
    let sysfs = Sysfs::new(t.path());
    (t, Evdev::new(sysfs, true))
}

#[test]
fn capability_bitmaps() {
    // A gpio-keys power button: KEY_POWER (116) in the lowest word but one.
    assert!(bit_set(b"10000000000000 0", KEY_POWER));
    assert!(!bit_set(b"10000000000000 0", KEY_VOLUMEUP));
    assert!(bit_set(b"1", SW_LID));
    assert!(!bit_set(b"", SW_LID));
    // BTN_SOUTH (0x130 = 304) is in the fifth 64-bit word from the end.
    assert!(bit_set(b"1000000000000 0 0 0 0", BTN_GAMEPAD));
    assert!(!bit_set(b"10000 0 0 0 0", BTN_GAMEPAD));
}

#[test]
fn fake_nodes_carry_text_events() {
    let (t, mut input) = nodes(&[
        ("rk805 pwrkey", POWER),
        ("Thimsy Gamepad", "7fff000000000000 0 0 0 0\n"),
        ("Goodix Capacitive TouchScreen", "400 0 0 0 0 0\n"),
        (
            "gpio-keys-control",
            "ffff000000000000 0 0 1c000000000000 0\n",
        ),
    ]);
    assert!(input.scan(|_| true));
    // The power key only: not touch, not the pad's source, and not the Thimsy pad (padd's; the session's quit combo
    // there went with STAGE-2, W40-D1).
    let [fd] = input.fds()[..] else {
        panic!("{:?}", input.fds());
    };
    assert!(!input.scan(|_| true));
    assert_eq!(input.name_of(fd), "event0 (rk805 pwrkey)");
    assert!(input.has_power(fd));

    let node = t.at("/dev/input/event0");
    let mut writer = std::fs::OpenOptions::new()
        .write(true)
        .open(thimsy_base::path(&node))
        .expect("the FIFO");
    writer
        .write_all(b"KEY_POWER 1 0\nKEY_POWER 0 3100\nbogus line\nKEY_VOLUMEUP 1\n")
        .expect("a write");
    drop(writer);
    let event = |code, value, time| KeyEvent {
        kind: EV_KEY,
        code,
        value,
        time,
    };
    let read = input.read(fd, 50000);
    assert!(!read.gone);
    let want = [
        event(KEY_POWER, 1, 50000),
        event(KEY_POWER, 0, 53100),
        event(KEY_VOLUMEUP, 1, 50000),
    ];
    assert_eq!(read.list, want);

    std::fs::remove_file(thimsy_base::path(&node)).expect("the FIFO");
    assert!(input.scan(|_| true));
    assert!(input.fds().is_empty());
}

/// A port's device with a power key (core/input_nodes.rs): not opened, dropped if it becomes one, and Thimsy Keys
/// beside it stays.
#[test]
fn a_device_that_may_not_be_read_is_not_opened() {
    let (_t, mut input) = nodes(&[("keys", POWER), ("keys", POWER)]);
    assert!(input.scan(|node| node != b"event1"));
    assert_eq!(input.fds().len(), 1);
    assert!(input.scan(|_| true));
    assert_eq!(input.fds().len(), 2);
    assert!(input.scan(|node| node != b"event0"));
    assert_eq!(input.fds().len(), 1);
}

/// struct input_event as the kernel writes it; a part of one says nothing.
#[test]
fn the_kernels_events() {
    let raw = |kind: u16, code: u16, value: i32| {
        [
            &7i64.to_ne_bytes()[..],
            &250_999i64.to_ne_bytes(),
            &kind.to_ne_bytes(),
            &code.to_ne_bytes(),
            &value.to_ne_bytes(),
        ]
        .concat()
    };
    let bytes = [raw(1, 116, 1), raw(0, 0, 0), raw(5, 0, 1), raw(1, 116, 0)].concat();
    let events: Vec<_> = key_events(&bytes[..bytes.len() - 1]).collect();
    let event = |kind, code| KeyEvent {
        kind,
        code,
        value: 1,
        time: 7250,
    };
    assert_eq!(events, [event(EV_KEY, KEY_POWER), event(EV_SW, SW_LID)]);
}
