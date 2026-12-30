// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! device.json's leds block, the serial frame, and the Leds module on a fake sysfs (a multicolor device with a power
//! node) and a fake UART (a regular file standing in for /dev/ttyS*): the keys Nano writes, the effect timer that runs
//! only while an effect runs, the screen going off, the sleep steps and the verb.

use thimsy_base::json::{self, Value};

use crate::core::led_effects::*;
use crate::core::module::SleepPhase;
use crate::core::{Ms, NEVER};
use crate::io::sys::Baud;
use crate::modules::leds::*;
use crate::testing::Rig;

/// Two sticks, one multicolor LED each (green first in its multi_index), and the MCU's power node.
const MULTICOLOR: &str = r#"{"leds": {
    "backend": "multicolor", "power": "/sys/class/leds/rgb:kbd_backlight",
    "zones": [{"name": "left", "nodes": ["/sys/class/leds/l"]},
              {"name": "right", "nodes": ["/sys/class/leds/r"]}]}}"#;

/// Two zones of two LEDs on a UART: header AA 55, colours in g r b order, a sum8 over the colours.
const SERIAL: &str = r#"{"leds": {
    "backend": "serial", "color_order": "grb",
    "serial": {"device": "/dev/ttyS9", "baud": 115200, "header": [170, 85], "trailer": [13],
               "checksum": "sum8", "checksum_from": 2},
    "zones": [{"name": "left", "count": 2}, {"name": "right", "count": 2}]}}"#;

fn value(text: &str) -> Value {
    json::parse(text.as_bytes(), Default::default()).expect(text)
}

// ---- device.json ----------------------------------------------------------------------------------------------------

#[test]
fn the_backends_and_what_is_refused() {
    let device = parse_led_device(&value(MULTICOLOR)["leds"]).expect("multicolor");
    let nodes = ["/sys/class/leds/l", "/sys/class/leds/r"].map(String::from);
    assert_eq!(device.backend, Backend::Multicolor(nodes.to_vec()));
    assert_eq!(
        device.power.as_deref(),
        Some("/sys/class/leds/rgb:kbd_backlight")
    );
    assert_eq!(device.layout.total(), 2);

    let device = parse_led_device(&value(SERIAL)["leds"]).expect("serial");
    let Backend::Serial(serial) = device.backend else {
        panic!("not serial")
    };
    assert_eq!(serial.device, "/dev/ttyS9");
    assert_eq!(Some(serial.baud), Baud::new(115_200));
    assert_eq!(serial.header, [0xAA, 0x55]);
    assert_eq!(device.layout.0, [(Zone::Left, 2), (Zone::Right, 2)]);

    let device = value(
        r#"{"backend": "rgb-nodes", "zones": [{"name": "all", "leds": [
            {"red": "/sys/class/leds/r0", "green": "/sys/class/leds/g0", "blue": "/sys/class/leds/b0"}]}]}"#,
    );
    let device = parse_led_device(&device).expect("rgb-nodes");
    assert!(matches!(device.backend, Backend::RgbNodes(leds) if leds.len() == 1));

    for refused in [
        "null",
        // The importer's plain LEDs
        r#"[{"name": "power", "path": "/sys/class/leds/power"}]"#,
        r#"{"backend": "pending", "power": "/sys/class/leds/rgb:kbd_backlight"}"#,
        r#"{"backend": "laser", "zones": [{"name": "all", "count": 1}]}"#,
        r#"{"backend": "serial", "zones": [{"name": "all", "count": 1}],
            "serial": {"device": "/dev/ttyS5", "baud": 12345, "header": []}}"#,
        r#"{"backend": "serial", "zones": [{"name": "all", "count": 0}],
            "serial": {"device": "/dev/ttyS5", "baud": 115200}}"#,
        r#"{"backend": "serial", "zones": [{"name": "all", "count": 1}],
            "serial": {"device": "/tmp/x", "baud": 115200}}"#,
        r#"{"backend": "serial", "zones": [{"name": "all", "count": 1}],
            "serial": {"device": "/dev/ttyS5", "baud": 115200, "header": [256]}}"#,
        r#"{"backend": "multicolor", "zones": [{"name": "left", "nodes": ["/sys/a"]}, {"name": "left", "nodes": ["/sys/b"]}]}"#,
        r#"{"backend": "multicolor", "zones": [{"name": "all", "nodes": ["/sys/a"]}, {"name": "left", "nodes": ["/sys/b"]}]}"#,
        r#"{"backend": "multicolor", "zones": [{"name": "all", "nodes": ["/proc/a"]}]}"#,
        r#"{"backend": "multicolor", "color_order": "rgr", "zones": [{"name": "all", "nodes": ["/sys/a"]}]}"#,
    ] {
        let why = parse_led_device(&value(refused)).expect_err(refused);
        assert!(!why.is_empty(), "{refused}");
    }
}

#[test]
fn serial_frame_and_channel_orders() {
    let order = |order: &str| channel_order(order.as_bytes());
    let encode = |serial: &Serial, by: &str, frame: &[Rgb]| {
        encode_serial_frame(serial, order(by).expect(by), frame)
    };
    let mut serial = Serial {
        device: "/dev/ttyS9".into(),
        baud: Baud::new(115_200).expect("a rate"),
        header: vec![0xAA, 0x55],
        trailer: vec![0x0D],
        checksum: Checksum::Sum8,
        checksum_from: 2,
    };
    let sum = ((2 + 1 + 3 + 0x10 + 0xF0 + 0x20) & 0xFF) as u8;
    let frame = [Rgb([1, 2, 3]), Rgb([0xF0, 0x10, 0x20])];
    assert_eq!(
        encode(&serial, "grb", &frame),
        [0xAA, 0x55, 2, 1, 3, 0x10, 0xF0, 0x20, sum, 0x0D]
    );
    serial.checksum = Checksum::Xor8;
    serial.checksum_from = 0;
    serial.trailer.clear();
    let xor = 0xAA ^ 0x55 ^ 1 ^ 2 ^ 3;
    assert_eq!(
        encode(&serial, "rgb", &frame[..1]),
        [0xAA, 0x55, 1, 2, 3, xor]
    );
    serial.checksum = Checksum::None;
    assert_eq!(encode(&serial, "bgr", &frame[..1]), [0xAA, 0x55, 3, 2, 1]);

    assert_eq!(
        parse_multi_index(b"red green blue\n"),
        [Some(0), Some(1), Some(2)]
    );
    assert_eq!(
        parse_multi_index(b"green  red white blue"),
        [Some(1), Some(0), None, Some(2)]
    );
    assert_eq!(order("grb"), Some([1, 0, 2]));
    assert_eq!(order("rgbw"), None);
    assert_eq!(order("rrb"), None);
}

// ---- The module -----------------------------------------------------------------------------------------------------

/// Started with these keys set.
fn start(device: &str, preset: &[(&str, &str)]) -> Rig {
    let rig = Rig::of(make(), device);
    for led in ["/sys/class/leds/l", "/sys/class/leds/r"] {
        rig.write(&format!("{led}/max_brightness"), "255\n");
        rig.write(&format!("{led}/multi_index"), "green red blue\n");
        rig.write(&format!("{led}/multi_intensity"), "0 0 0\n");
        rig.write(&format!("{led}/brightness"), "0\n");
    }
    rig.write("/sys/class/leds/rgb:kbd_backlight/max_brightness", "1\n");
    rig.write("/sys/class/leds/rgb:kbd_backlight/brightness", "0\n");
    rig.write("/dev/ttyS9", "");
    for (key, value) in preset {
        rig.set(key, value);
    }
    rig.start();
    rig
}

/// Solid Colour, whatever the screen's level, without fades.
const RED: [(&str, &str); 4] = [
    (KEY_EFFECT, "none"),
    (KEY_SCALE, "0"),
    (KEY_PRIMARY_CUSTOM, "#FF0000"),
    (KEY_FADE, "0"),
];

fn colour(rig: &Rig, led: &str) -> String {
    rig.read(&format!("/sys/class/leds/{led}/multi_intensity"))
}

fn level(rig: &Rig, led: &str) -> String {
    rig.read(&format!("/sys/class/leds/{led}/brightness"))
}

fn power(rig: &Rig) -> String {
    level(rig, "rgb:kbd_backlight")
}

#[test]
fn no_rgb_block_leaves_it_out() {
    let rig = start(
        r#"{"leds": [{"name": "power", "path": "/sys/class/leds/power"}]}"#,
        &[],
    );
    assert!(rig.host.names().is_empty());
    assert!(rig.logged("no RGB LEDs to drive"));
    // Nothing written.
    assert_eq!(rig.value(Effect::Breathe.supported_key()), "");
}

#[test]
fn solid_colour_on_multicolor_nodes() {
    let rig = start(MULTICOLOR, &RED);
    assert_eq!(rig.host.names(), ["Leds"]);
    // multi_index is green red blue: red goes second.
    assert_eq!(colour(&rig, "l"), "0 255 0");
    assert_eq!(level(&rig, "l"), "255");
    assert_eq!(colour(&rig, "r"), "0 255 0");
    assert_eq!(power(&rig), "1");
    for effect in Effect::ALL {
        assert_eq!(rig.value(effect.supported_key()), "1", "{effect:?}");
    }
    // Nothing moves: no timer.
    assert_eq!(rig.host.next_deadline(), NEVER);

    // LED Colour from the picker (Nano's applyRgbSolidColor writes both keys).
    rig.set_key(KEY_PRIMARY_CUSTOM, "#0000FF");
    assert_eq!(colour(&rig, "l"), "0 0 255");
    // Split LEDs and Split Colours with a Right Colour.
    rig.set_key(KEY_SPLIT, "1");
    rig.set_key(KEY_COLOR_SPLIT, "1");
    rig.set_key(KEY_RIGHT, "#00FF00");
    assert_eq!(colour(&rig, "l"), "0 0 255");
    assert_eq!(colour(&rig, "r"), "255 0 0");
    // Effect > Off (Nano writes control=off and enable=0): dark, and the MCU's power off.
    rig.set_key(KEY_CONTROL, "off");
    assert_eq!(level(&rig, "l"), "0");
    assert_eq!(level(&rig, "r"), "0");
    assert_eq!(power(&rig), "0");
    rig.set_key(KEY_CONTROL, "on");
    assert_eq!(level(&rig, "l"), "255");
    assert_eq!(power(&rig), "1");
}

#[test]
fn screen_brightness_and_the_screen_going_off() {
    let rig = start(
        MULTICOLOR,
        &[
            (KEY_EFFECT, "none"),
            (KEY_PRIMARY_CUSTOM, "#FFFFFF"),
            (KEY_FADE, "0"),
            (KEY_PANEL_BRIGHTNESS, "51"),
        ],
    );
    assert_eq!(colour(&rig, "l"), "51 51 51");
    rig.set_key(KEY_PANEL_BRIGHTNESS, "255");
    assert_eq!(colour(&rig, "l"), "255 255 255");
    // The screen off (a sleep or a doze): dark; back on: lit again.
    rig.set_key(KEY_POWER_STATE, "sleeping");
    assert_eq!(level(&rig, "l"), "0");
    assert_eq!(power(&rig), "0");
    rig.set_key(KEY_POWER_STATE, "awake");
    assert_eq!(level(&rig, "l"), "255");
}

#[test]
fn effect_timer_only_while_an_effect_runs() {
    let rig = start(
        MULTICOLOR,
        &[(KEY_EFFECT, "none"), (KEY_SCALE, "0"), (KEY_FADE, "0")],
    );
    assert_eq!(rig.host.next_deadline(), NEVER);
    // Rainbow: red, at the start.
    rig.set_key(KEY_EFFECT, "2");
    assert_eq!(rig.host.next_deadline(), rig.clock.get() + TICK_MS);
    assert_eq!(colour(&rig, "l"), "0 255 0");
    rig.pass(effect_period(10) / 2);
    assert_ne!(colour(&rig, "l"), "0 255 0");
    // The screen off stops the timer; on again restarts it.
    rig.set_key(KEY_POWER_STATE, "sleeping");
    assert_eq!(rig.host.next_deadline(), NEVER);
    rig.set_key(KEY_POWER_STATE, "awake");
    assert_ne!(rig.host.next_deadline(), NEVER);
    rig.set_key(KEY_EFFECT, "none");
    assert_eq!(rig.host.next_deadline(), NEVER);
}

#[test]
fn colour_changes_fade_then_stop() {
    let rig = start(
        MULTICOLOR,
        &[
            (KEY_EFFECT, "none"),
            (KEY_SCALE, "0"),
            (KEY_PRIMARY_CUSTOM, "#000000"),
        ],
    );
    rig.set_key(KEY_PRIMARY_CUSTOM, "#C8C8C8");
    assert_ne!(rig.host.next_deadline(), NEVER);
    rig.pass(SOLID_FADE_MS / 2);
    assert_ne!(colour(&rig, "l"), "200 200 200");
    rig.pass(SOLID_FADE_MS);
    assert_eq!(colour(&rig, "l"), "200 200 200");
    assert_eq!(rig.host.next_deadline(), NEVER);
}

#[test]
fn follow_screen_shows_the_samplers_colour() {
    // Follow Screen: the unset effect.
    let rig = start(MULTICOLOR, &[(KEY_FADE, "0")]);
    // No sample yet: dark.
    assert_eq!(level(&rig, "l"), "0");
    rig.set_key(KEY_FOLLOW, "#204060");
    assert_eq!(colour(&rig, "l"), "64 32 96");
    assert_eq!(colour(&rig, "r"), "64 32 96");
    rig.set_key(KEY_SPLIT, "1");
    rig.set_key(KEY_FOLLOW, "FF0000,0000FF");
    assert_eq!(colour(&rig, "l"), "0 255 0");
    assert_eq!(colour(&rig, "r"), "0 0 255");
}

/// Ten samples, each a new colour (a video, a scrolling game).
fn follow_ten(rig: &Rig, apart: Ms) {
    for i in 1..=10 {
        rig.set_key(KEY_FOLLOW, &Rgb([i * 20, 0, 0]).to_string());
        rig.pass(apart);
    }
}

/// Samples that come faster than the fade's tick: the LEDs show each one when the next arrives, and the last one after
/// the tick.
#[test]
fn follow_screen_keeps_up_at_a_high_sampling_fps() {
    // 16 ms apart, the tick is 40 ms.
    let rig = start(MULTICOLOR, &[(KEY_FOLLOW_FPS, "60")]);
    follow_ten(&rig, 16);
    assert_eq!(colour(&rig, "l"), "0 180 0");
    rig.pass(TICK_MS);
    assert_eq!(colour(&rig, "l"), "0 200 0");
    assert_eq!(rig.host.next_deadline(), NEVER);
}

#[test]
fn follow_screen_keeps_up_at_a_low_fade_fps() {
    // 50 ms apart, the tick is 100 ms.
    let rig = start(MULTICOLOR, &[(KEY_FOLLOW_FPS, "20"), (KEY_FADE_FPS, "10")]);
    follow_ten(&rig, 50);
    assert_eq!(colour(&rig, "l"), "0 180 0");
    rig.pass(100);
    assert_eq!(colour(&rig, "l"), "0 200 0");
    assert_eq!(rig.host.next_deadline(), NEVER);
}

#[test]
fn start_select_flash() {
    let rig = start(MULTICOLOR, &RED);
    // Off: the chord does nothing.
    rig.set_key(KEY_START_SELECT, "1");
    assert_eq!(colour(&rig, "l"), "0 255 0");
    rig.set_key(KEY_START_SELECT, "0");
    rig.set_key(KEY_START_SELECT_LED, "1");
    rig.set_key(KEY_START_SELECT, "1");
    assert_eq!(colour(&rig, "l"), "255 255 255");
    rig.pass(FLASH_ON_MS + 20);
    // The gap.
    assert_eq!(level(&rig, "l"), "0");
    rig.pass(FLASH_GAP_MS);
    assert_eq!(colour(&rig, "l"), "255 255 255");
    rig.pass(FLASH_TOTAL_MS);
    // Back to red.
    assert_eq!(colour(&rig, "l"), "0 255 0");
    assert_eq!(rig.host.next_deadline(), NEVER);
    // Held: one flash per press. Still "1": no change, no flash.
    rig.set_key(KEY_START_SELECT, "1");
    assert_eq!(colour(&rig, "l"), "0 255 0");
    // The verb flashes whatever the switch says.
    rig.set_key(KEY_START_SELECT_LED, "0");
    assert_eq!(rig.ask("leds:flash"), "ok");
    assert_eq!(colour(&rig, "l"), "255 255 255");
    assert_eq!(rig.ask("leds:refresh"), "ok");
    assert!(rig.ask("leds:dance").starts_with("error:"));
}

#[test]
fn sleep_steps_darken_and_relight() {
    let rig = start(MULTICOLOR, &RED);
    let steps = rig.host.sleep_steps();
    assert!(steps.iter().any(|step| step.id == "leds-off"));
    assert!(steps.iter().any(|step| step.id == "leds-on"));
    rig.sleep_steps(SleepPhase::PreSuspend);
    assert_eq!(level(&rig, "l"), "0");
    assert_eq!(power(&rig), "0");
    // The MCU may lose its state while suspended: the wake writes every LED again.
    rig.write("/sys/class/leds/l/multi_intensity", "0 0 0\n");
    rig.sleep_steps(SleepPhase::PostWake);
    assert_eq!(colour(&rig, "l"), "0 255 0");
    assert_eq!(level(&rig, "l"), "255");
}

/// A charger pulled or put back wakes the device with the screen off, and it sleeps again (PlugWake,
/// Services::keep_screen_off): the LEDs stay dark until a wake lights the screen.
#[test]
fn a_wake_kept_dark_leaves_the_leds_dark() {
    let rig = start(MULTICOLOR, &RED);
    assert_eq!(level(&rig, "l"), "255");
    // Asleep, a dark wake, asleep again, then a wake with the screen on.
    rig.sleep_steps(SleepPhase::PreSuspend);
    rig.dark.set(true);
    rig.sleep_steps(SleepPhase::PostWake);
    assert_eq!(level(&rig, "l"), "0");
    assert_eq!(power(&rig), "0");
    rig.sleep_steps(SleepPhase::PreSuspend);
    rig.dark.set(false);
    rig.sleep_steps(SleepPhase::PostWake);
    assert_eq!(level(&rig, "l"), "255");
    // A sleep that began as a doze: the module last saw "sleeping", so it hears the dark wake's "awake". Then a doze
    // (the 10 s look at the charger), ended by the power key: no sleep step.
    rig.set_key(KEY_POWER_STATE, "sleeping");
    rig.sleep_steps(SleepPhase::PreSuspend);
    rig.dark.set(true);
    rig.sleep_steps(SleepPhase::PostWake);
    rig.set_key(KEY_POWER_STATE, "awake");
    assert_eq!(level(&rig, "l"), "0");
    rig.set_key(KEY_POWER_STATE, "sleeping");
    rig.dark.set(false);
    rig.set_key(KEY_POWER_STATE, "awake");
    assert_eq!(level(&rig, "l"), "255");
    assert_eq!(power(&rig), "1");
}

/// The session started again (after a crash) while the screen is off: the run keys are still there.
#[test]
fn started_with_the_screen_off_stays_dark() {
    let preset = [&RED[..], &[(KEY_POWER_STATE, "sleeping")]].concat();
    let rig = start(MULTICOLOR, &preset);
    assert_eq!(level(&rig, "l"), "0");
    assert_eq!(power(&rig), "0");
    rig.set_key(KEY_POWER_STATE, "awake");
    assert_eq!(level(&rig, "l"), "255");
}

#[test]
fn serial_frames_on_a_change_only() {
    let rig = start(
        SERIAL,
        &[
            (KEY_EFFECT, "none"),
            (KEY_SCALE, "0"),
            (KEY_PRIMARY_CUSTOM, "#010203"),
            (KEY_FADE, "0"),
        ],
    );
    assert_eq!(rig.host.names(), ["Leds"]);
    let sent = || rig.root().read("/dev/ttyS9");
    let sum = (2 + 1 + 3) * 4;
    let first = [&[0xAA, 0x55][..], &[2, 1, 3].repeat(4), &[sum, b'\r']].concat();
    assert_eq!(sent(), first);
    // The same colour again: nothing sent.
    rig.set_key(KEY_PRIMARY, "#010203");
    assert_eq!(sent(), first);
    // Off: one all-dark frame.
    rig.set_key(KEY_ENABLE, "0");
    let dark = [&[0xAA, 0x55][..], &[0; 12], &[0, b'\r']].concat();
    assert_eq!(sent(), [first, dark].concat());
}
