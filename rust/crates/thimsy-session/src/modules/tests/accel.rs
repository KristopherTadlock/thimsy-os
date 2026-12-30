// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Accel (IIO-ACCEL) on a fake IIO bus, with the fake clock: device.json's sensors.accel block (the name, the mount
//! matrix and what it refuses), finding the sensor by name among other IIO devices, a sample's raw/scale/offset
//! arithmetic, the turn for each pose with its flat and diagonal refusals, the stability run, and the module itself:
//! present/turn published, the poll only in Auto, a stable new turn asking for restart-nano only while the home shows
//! on the panel awake with no game, the cooldown, a sensor that probes late, stops reading or goes away, a scale that
//! is not a positive factor, and a device without one.

use thimsy_base::json;

use crate::core::NEVER;
use crate::core::module::Services;
use crate::modules::accel::*;
use crate::testing::{FakeServices, Rig, uevent};

const DIR: &str = "/sys/bus/iio/devices/iio:device1";
const DEVICE: &str = r#"{"id": "test-accel", "sensors": {"accel": {"name": "mxc4005"}}}"#;

/// One of the sensor's files, by what follows "in_accel_".
fn channel(s: &FakeServices, what: &str, text: &str) {
    s.write(&format!("{DIR}/in_accel_{what}"), format!("{text}\n"));
}

fn remove_channel(s: &FakeServices, what: &str) {
    let path = s.root().at(format!("{DIR}/in_accel_{what}"));
    std::fs::remove_file(thimsy_base::path(&path)).expect("the file was there");
}

/// The raw counts of a pose: x right, y up in landscape, z out of the screen.
fn pose(s: &FakeServices, x: i32, y: i32, z: i32) {
    for (axis, value) in [("x_raw", x), ("y_raw", y), ("z_raw", z)] {
        channel(s, axis, &value.to_string());
    }
}

/// A SARADC (the board check's) and a trigger beside the accelerometer, as on a real bus.
fn fake_hardware(s: &FakeServices) {
    s.write("/sys/bus/iio/devices/iio:device0/name", "saradc\n");
    s.write("/sys/bus/iio/devices/iio:device0/in_voltage0_raw", "512\n");
    s.write("/sys/bus/iio/devices/trigger0/name", "mxc4005-dev1\n");
    s.write(&format!("{DIR}/name"), "mxc4005\n");
    channel(s, "scale", "0.00981"); // raw 1000 is 1 g
    pose(s, 0, 1000, 0); // landscape upright
}

/// A device with the sensor and these keys, not started.
fn rig(keys: &[(&str, &str)]) -> Rig {
    let rig = Rig::of(make(), DEVICE);
    fake_hardware(&rig);
    for (key, value) in keys {
        rig.set(key, value);
    }
    rig
}

fn parse(device: &str) -> Result<Config, &'static str> {
    parse_config(&json::parse(device.as_bytes(), Default::default()).expect("device.json"))
}

fn near(value: f64, want: f64) -> bool {
    (value - want).abs() <= 1e-9
}

#[test]
fn rules_parse_the_block() {
    let c = parse(DEVICE).expect("a sensor");
    assert_eq!(c.name.as_deref(), Some(&b"mxc4005"[..]));
    // The identity until a device says otherwise
    assert_eq!(c.mount, Config::default().mount);
    assert_eq!([c.mount[0][0], c.mount[1][1], c.mount[2][2]], [1.0; 3]);

    // No name, and a mount matrix that swaps x and y and flips z.
    let swapped = r#"{"sensors": {"accel": {"mount_matrix": [0,1,0, 1,0,0, 0,0,-1]}}}"#;
    let c = parse(swapped).expect("a sensor");
    assert_eq!(c.name, None);
    assert_eq!(
        [c.mount[0][1], c.mount[1][0], c.mount[2][2]],
        [1.0, 1.0, -1.0]
    );

    for bad in [
        r#"{"id": "none"}"#,                    // no block
        r#"{"sensors": {}}"#,                   // no accel
        r#"{"sensors": {"accel": "mxc4005"}}"#, // not an object
        r#"{"sensors": {"accel": {"name": ""}}}"#,
        r#"{"sensors": {"accel": {"name": "a/b"}}}"#,
        r#"{"sensors": {"accel": {"name": "a b"}}}"#,
        r#"{"sensors": {"accel": {"mount_matrix": [1,0,0]}}}"#, // not 9
        r#"{"sensors": {"accel": {"mount_matrix": [2,0,0, 0,1,0, 0,0,1]}}}"#,
        r#"{"sensors": {"accel": {"mount_matrix": [1,1,0, 0,0,1, 0,0,0]}}}"#, // no permutation
        r#"{"sensors": {"accel": {"mount_matrix": [1,0,0, 1,0,0, 0,0,1]}}}"#, // a column twice
    ] {
        assert!(parse(bad).is_err_and(|why| !why.is_empty()), "{bad}");
    }
}

#[test]
fn rules_find_and_read_the_sensor() {
    let s = &FakeServices::new("{}", "");
    fake_hardware(s);
    let named = |name: Option<&str>| Config {
        name: name.map(Into::into),
        ..Config::default()
    };
    let found = |name| find_device(s.sysfs(), &named(name));
    assert_eq!(found(Some("mxc4005")).as_deref(), Some(DIR.as_bytes()));
    assert_eq!(found(Some("lis2dh")), None);
    // The first with accel channels: the SARADC has none.
    assert_eq!(found(None).as_deref(), Some(DIR.as_bytes()));

    let mut c = Config::default();
    let read = |c: &Config| read_sample(s.sysfs(), DIR.as_bytes(), c);
    let v = read(&c).expect("a sample");
    assert!(v.scaled);
    assert!(near(v.x, 0.0) && near(v.y, 9.81) && near(v.z, 0.0), "{v:?}");

    // A per-axis scale and an offset win over the shared scale: (100 + 900) * 0.00981.
    channel(s, "x_raw", "100");
    channel(s, "x_offset", "900");
    assert!(near(read(&c).expect("a sample").x, 9.81));
    channel(s, "x_scale", "0.001");
    assert!(near(read(&c).expect("a sample").x, 1.0));

    // The mount matrix: sensor y is the device's x, sensor x its y, z flipped.
    c.mount = [[0.0, 1.0, 0.0], [1.0, 0.0, 0.0], [0.0, 0.0, -1.0]];
    let v = read(&c).expect("a sample");
    assert!(near(v.x, 9.81) && near(v.y, 1.0), "{v:?}");

    // What does not read: a raw channel's garbage, a scale that is there and bad, and a scale that is not a positive
    // factor (zero would read present over a dead sensor).
    channel(s, "y_raw", "garbage");
    assert_eq!(read(&c), None);
    pose(s, 0, 1000, 0);
    for bad in ["fast", "0", "-0.00981"] {
        channel(s, "scale", bad);
        assert_eq!(read(&c), None, "{bad}");
    }
    channel(s, "scale", "0.00981");
    channel(s, "x_scale", "0");
    assert_eq!(read(&c), None);

    // The IIO ABI's normal case: a shared scale with one per-axis override is scaled.
    channel(s, "x_scale", "0.001");
    assert!(read(&c).expect("a sample").scaled);

    // Some axes scaled and no shared scale: m/s^2 beside raw counts, where neither the magnitude nor the ratios mean
    // anything (a wrong turn, not just none), so refused.
    remove_channel(s, "scale");
    assert_eq!(read(&c), None); // one of three: mixed units refused
    channel(s, "y_scale", "0.001");
    assert_eq!(read(&c), None); // two of three: mixed units refused
    channel(s, "z_scale", "0.001");
    assert!(read(&c).expect("a sample").scaled); // every axis scaled, per-axis

    // No scale file at all: raw counts on every axis, read for their ratios alone.
    for axis in ["x_scale", "y_scale", "z_scale"] {
        remove_channel(s, axis);
    }
    assert!(!read(&c).expect("a sample").scaled);
}

#[test]
fn rules_the_turn_for_each_pose() {
    let sample = |x, y, z| Sample {
        x,
        y,
        z,
        scaled: true,
    };
    let turn = |x, y, z, current| turn_for(&sample(x, y, z), current);
    assert_eq!(turn(0.0, 9.81, 0.0, None), Some(0)); // landscape
    assert_eq!(turn(9.81, 0.0, 0.0, None), Some(90)); // Portrait (reverse)
    assert_eq!(turn(0.0, -9.81, 0.0, None), Some(180)); // Landscape (reverse)
    assert_eq!(turn(-9.81, 0.0, 0.0, None), Some(270)); // Portrait
    assert_eq!(turn(0.0, 0.0, 9.81, None), None); // flat, face up
    assert_eq!(turn(0.0, 0.0, -9.81, Some(90)), None); // flat, face down
    assert_eq!(turn(0.0, 0.0, 0.0, None), None);
    // Shaken, or a scale that is not m/s^2: no decision while scaled, ratios alone without.
    assert_eq!(turn(0.0, 30.0, 0.0, None), None);
    assert_eq!(turn(0.0, 2.0, 0.0, None), None);
    let raw = Sample {
        scaled: false,
        ..sample(0.0, 1000.0, 0.0)
    };
    assert_eq!(turn_for(&raw, None), Some(0));
    // Near a diagonal a new turn must win by half again; the current turn holds its side.
    let d = 9.81 / 2f64.sqrt();
    assert_eq!(turn(d, d, 0.0, None), None);
    assert_eq!(turn(d, d, 0.0, Some(0)), Some(0));
    assert_eq!(turn(8.0, 5.6, 0.0, Some(0)), None); // winning, but not by half again
    assert_eq!(turn(8.5, 4.9, 0.0, Some(0)), Some(90));
    assert_eq!(parse_turn(b"270"), Some(270));
    assert_eq!(parse_turn(b""), None);
    assert_eq!(parse_turn(b"45"), None);
}

#[test]
fn rules_a_new_turn_needs_stable_reads() {
    let mut t = StableTurn::default();
    assert_eq!(t.stable(), None);
    t.seed(Some(0));
    assert_eq!(t.stable(), Some(0));
    assert!(!t.feed(Some(270)));
    assert!(!t.feed(Some(270)));
    assert!(!t.feed(None)); // flat breaks the run
    assert!(!t.feed(Some(270)));
    assert!(!t.feed(Some(90))); // another candidate restarts it
    assert!(!t.feed(Some(90)));
    assert!(t.feed(Some(90)));
    assert_eq!(t.stable(), Some(90));
    assert!(!t.feed(Some(90))); // the stable turn itself is no change
}

#[test]
fn present_and_turn_are_published_and_auto_polls() {
    let rig = rig(&[(ORIENTATION_KEY, "landscape")]);
    rig.start();
    assert!(rig.running("Accel"));
    assert_eq!(rig.value(PRESENT_KEY), "1");
    assert_eq!(rig.value(TURN_KEY), "0"); // seeded by the first reading
    assert_eq!(rig.host.next_deadline(), NEVER); // a fixed row does not poll

    // Auto: the poll starts, and a stable Portrait asks for a new Nano over the landscape home.
    rig.set(SHOWN_KEY, "panel");
    rig.set(HOME_TURN_KEY, "0");
    rig.set_key(ORIENTATION_KEY, "auto");
    assert_eq!(rig.host.next_deadline(), rig.clock.get() + POLL);
    pose(&rig, -1000, 0, 0); // turned a quarter clockwise: Portrait, 270
    rig.advance(POLL);
    rig.advance(POLL);
    assert_eq!(rig.value(TURN_KEY), "0"); // not stable yet
    assert!(rig.requests.borrow().is_empty());
    rig.advance(POLL);
    assert_eq!(rig.value(TURN_KEY), "270");
    assert_eq!(*rig.requests.borrow(), ["restart-nano"]);

    // The new Nano shows 270: no more asks. Back to a fixed row: the poll stops.
    rig.set(HOME_TURN_KEY, "270");
    rig.advance(POLL * 4);
    assert_eq!(rig.requests.borrow().len(), 1);
    rig.set_key(ORIENTATION_KEY, "portrait");
    assert_eq!(rig.host.next_deadline(), NEVER);
}

#[test]
fn no_restart_over_a_game_a_monitor_or_sleep_and_the_cooldown() {
    let rig = rig(&[
        (ORIENTATION_KEY, "auto"),
        (SHOWN_KEY, "panel"),
        (HOME_TURN_KEY, "0"),
    ]);
    rig.start();
    let asked = || rig.requests.borrow().len();
    pose(&rig, -1000, 0, 0);
    rig.game_pgid.set(4242); // a game holds the card
    for _ in 0..4 {
        rig.advance(POLL);
    }
    assert_eq!(rig.value(TURN_KEY), "270"); // the turn still stands
    assert_eq!(asked(), 0);
    rig.game_pgid.set(0);
    rig.set(SHOWN_KEY, "HDMI-A-1"); // docked: never turned
    rig.advance(POLL);
    assert_eq!(asked(), 0);
    rig.set(SHOWN_KEY, "panel");
    rig.set(POWER_STATE_KEY, "sleeping");
    rig.advance(POLL);
    assert_eq!(asked(), 0);
    rig.set(POWER_STATE_KEY, "awake");
    rig.advance(POLL);
    assert_eq!(asked(), 1);
    // The home still shows the old turn (the restart has not landed): the cooldown holds the next ask, then it asks
    // again.
    rig.advance(POLL * 4);
    assert_eq!(asked(), 1);
    rig.advance(RESTART_COOLDOWN);
    assert_eq!(asked(), 2);
}

#[test]
fn a_sensor_that_probes_late_or_stops_reading() {
    let rig = Rig::of(make(), DEVICE); // declared, but no IIO bus yet
    rig.set(ORIENTATION_KEY, "auto");
    rig.set(TURN_KEY, "90"); // an earlier session's, cleared
    rig.start();
    assert_eq!(rig.value(PRESENT_KEY), "0");
    assert_eq!(rig.value(TURN_KEY), "");
    assert!(rig.logged("Auto stays hidden"));
    fake_hardware(&rig);
    rig.advance(REDISCOVER);
    assert_eq!(rig.value(PRESENT_KEY), "1");
    assert_eq!(rig.value(TURN_KEY), "0");

    // Three failed readings in Auto: present falls, and discovery starts again.
    channel(&rig, "x_raw", "gone");
    for _ in 0..STABLE_READS {
        rig.advance(POLL);
    }
    assert_eq!(rig.value(PRESENT_KEY), "0");
    assert_eq!(rig.value(TURN_KEY), "");
    pose(&rig, 0, 1000, 0);
    rig.advance(REDISCOVER);
    assert_eq!(rig.value(PRESENT_KEY), "1");
}

#[test]
fn a_sensor_that_goes_away_under_a_fixed_row() {
    let rig = rig(&[(ORIENTATION_KEY, "landscape")]); // nothing polls
    rig.start();
    assert_eq!(rig.value(PRESENT_KEY), "1");
    let tell = |action: &str| rig.host.uevent(&uevent(action, "iio", &[]));
    tell("remove"); // still there: nothing changes, no re-seed
    assert_eq!(rig.value(PRESENT_KEY), "1");
    assert_eq!(rig.value(TURN_KEY), "0");
    rig.write(&format!("{DIR}/name"), "gone\n"); // the device went away
    tell("remove");
    assert_eq!(rig.value(PRESENT_KEY), "0");
    assert_eq!(rig.value(TURN_KEY), "");
    rig.write(&format!("{DIR}/name"), "mxc4005\n"); // and it probes again
    tell("add");
    assert_eq!(rig.value(PRESENT_KEY), "1");
    assert_eq!(rig.value(TURN_KEY), "0");
}

#[test]
fn no_accelerometer_no_work() {
    let rig = Rig::of(make(), r#"{"id": "no-accel"}"#);
    fake_hardware(&rig); // a sensor the device does not declare is not read
    rig.start();
    assert!(rig.running("Accel"));
    assert_eq!(rig.value(PRESENT_KEY), "0");
    assert!(rig.logged("no accelerometer to read"));
    rig.set_key(ORIENTATION_KEY, "auto");
    assert_eq!(rig.host.next_deadline(), NEVER);
    assert!(rig.requests.borrow().is_empty());
}
