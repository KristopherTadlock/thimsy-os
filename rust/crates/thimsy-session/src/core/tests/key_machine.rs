// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The key machine with a clock of the test's: every event carries its own time and ticks pass "now". Also the
//! brightness chord (C-9b), the volume mirror (Y-2b) and the input codes' names.

use crate::core::input_codes::*;
use crate::core::key_machine::*;
use crate::core::{Ms, NEVER};

pub fn key(code: i32, value: i32, time: Ms) -> KeyEvent {
    KeyEvent {
        kind: EV_KEY,
        code,
        value,
        time,
    }
}

pub fn lid(value: i32, time: Ms) -> KeyEvent {
    KeyEvent {
        kind: EV_SW,
        ..key(SW_LID, value, time)
    }
}

pub fn ctx(nano_running: bool, game_running: bool) -> KeyContext {
    KeyContext {
        nano_running,
        game_running,
        ..KeyContext::default()
    }
}

/// Feeds a press at 0, ticks every 100 ms up to the release time, then the release; every action seen, in order.
fn press_for(keys: &mut KeyMachine, hold: Ms, c: &KeyContext) -> Vec<KeyAction> {
    let mut all = Vec::new();
    all.extend(keys.on_event(&key(KEY_POWER, 1, 0), c));
    for t in (100..hold).step_by(100) {
        all.extend(keys.on_tick(t, c));
    }
    all.extend(keys.on_tick(hold, c));
    all.extend(keys.on_event(&key(KEY_POWER, 0, hold), c));
    all
}

/// Parity plan item 5: the long press is PhoneWindowManager's 0.5 s, at the home and over a game.
#[test]
fn press_of_499ms_is_short_and_sleeps() {
    let mut keys = KeyMachine::default();
    let actions = press_for(&mut keys, 499, &ctx(true, false));
    assert_eq!(actions, [KeyAction::Sleep]);
}

/// OA-17: no power-off here; a 7 s hold is power_watch.rs's orderly shutdown.
#[test]
fn press_of_600ms_does_nothing_when_neither_nano_nor_a_game_runs() {
    let mut keys = KeyMachine::default();
    assert_eq!(press_for(&mut keys, 600, &ctx(false, false)), []);
    assert!(!keys.power_held());
}

#[test]
fn press_of_600ms_goes_to_nano_when_it_runs() {
    let mut keys = KeyMachine::default();
    let actions = press_for(&mut keys, 600, &ctx(true, false));
    assert_eq!(actions, [KeyAction::PowerLongPress]);
}

/// Over a game the home Nano has exited for the launch: the overlay answers, so a game running alone is enough.
#[test]
fn press_of_600ms_goes_to_nano_over_a_game() {
    let mut keys = KeyMachine::default();
    let actions = press_for(&mut keys, 600, &ctx(false, true));
    assert_eq!(actions, [KeyAction::PowerLongPress]);
}

#[test]
fn long_press_fires_at_500ms_while_still_held() {
    let mut keys = KeyMachine::default();
    let c = ctx(true, false);
    assert_eq!(keys.on_event(&key(KEY_POWER, 1, 1000), &c), None);
    assert_eq!(keys.next_deadline(), 1500);
    assert_eq!(keys.on_tick(1499, &c), None);
    assert_eq!(keys.on_tick(1500, &c), Some(KeyAction::PowerLongPress));
    assert_eq!(keys.next_deadline(), NEVER);
    assert_eq!(keys.on_tick(9000, &c), None);
    // The release does nothing more.
    assert_eq!(keys.on_event(&key(KEY_POWER, 0, 9500), &c), None);
}

/// Stamped events read in one batch: the loop never ticked between them.
#[test]
fn a_late_release_stamped_past_500ms_is_still_long() {
    let c = ctx(false, true);
    for (release, action) in [(600, KeyAction::PowerLongPress), (499, KeyAction::Sleep)] {
        let mut keys = KeyMachine::default();
        assert_eq!(keys.on_event(&key(KEY_POWER, 1, 0), &c), None);
        let end = keys.on_event(&key(KEY_POWER, 0, release), &c);
        assert_eq!(end, Some(action));
    }
}

#[test]
fn autorepeat_of_the_power_key_is_ignored() {
    let mut keys = KeyMachine::default();
    let c = ctx(true, false);
    keys.on_event(&key(KEY_POWER, 1, 0), &c);
    assert_eq!(keys.on_event(&key(KEY_POWER, 2, 200), &c), None);
    let end = keys.on_event(&key(KEY_POWER, 0, 400), &c);
    assert_eq!(end, Some(KeyAction::Sleep));
}

#[test]
fn the_wake_press_does_not_sleep_again() {
    let mut keys = KeyMachine::default();
    let c = ctx(true, false);
    keys.note_resumed(50000);
    // The press that woke the device, stamped just before and after the resume.
    for (value, time) in [(1, 49990), (0, 50200), (1, 50300), (0, 50400)] {
        assert_eq!(keys.on_event(&key(KEY_POWER, value, time), &c), None);
    }
    assert_eq!(keys.next_deadline(), NEVER);
    // A deliberate press later sleeps again.
    keys.on_event(&key(KEY_POWER, 1, 53000), &c);
    let end = keys.on_event(&key(KEY_POWER, 0, 53200), &c);
    assert_eq!(end, Some(KeyAction::Sleep));
}

#[test]
fn a_release_without_a_press_is_ignored() {
    let mut keys = KeyMachine::default();
    let end = keys.on_event(&key(KEY_POWER, 0, 100), &ctx(false, false));
    assert_eq!(end, None);
}

#[test]
fn volume_keys_step_on_press_and_repeat() {
    let mut keys = KeyMachine::default();
    let c = ctx(true, false);
    for (code, value, action) in [
        (KEY_VOLUMEUP, 1, Some(KeyAction::VolumeUp)),
        (KEY_VOLUMEUP, 2, Some(KeyAction::VolumeUp)),
        (KEY_VOLUMEUP, 0, None),
        (KEY_VOLUMEDOWN, 1, Some(KeyAction::VolumeDown)),
    ] {
        assert_eq!(keys.on_event(&key(code, value, 0), &c), action);
    }
}

/// A button action's Sleep and Brightness keys on padd's Thimsy Keys (CU-W40-D5-7).
#[test]
fn the_sleep_key_sleeps_and_the_brightness_keys_step() {
    let mut keys = KeyMachine::default();
    let mut c = ctx(true, false);
    for (code, value, action) in [
        (KEY_SLEEP, 1, Some(KeyAction::SleepKey)),
        (KEY_SLEEP, 0, None),
        (KEY_BRIGHTNESSUP, 1, Some(KeyAction::BrightnessUp)),
        (KEY_BRIGHTNESSUP, 2, Some(KeyAction::BrightnessUp)), // autorepeat: another step
        (KEY_BRIGHTNESSUP, 0, None),
    ] {
        assert_eq!(keys.on_event(&key(code, value, 0), &c), action);
    }
    // Nano's menu in front: still the session's (Nano reads no brightness keys).
    c.nano_handles_fn = true;
    let down = keys.on_event(&key(KEY_BRIGHTNESSDOWN, 1, 700), &c);
    assert_eq!(down, Some(KeyAction::BrightnessDown));
    assert_eq!(KeyAction::SleepKey.name(), "sleep-key");
}

#[test]
fn closing_the_lid_sleeps_once_per_close() {
    let mut keys = KeyMachine::default();
    let c = ctx(true, true);
    assert_eq!(keys.on_event(&lid(1, 0), &c), Some(KeyAction::Sleep));
    assert!(keys.lid_closed());
    assert_eq!(keys.on_event(&lid(1, 10), &c), None);
    // The session wakes a doze on it.
    assert_eq!(keys.on_event(&lid(0, 20), &c), Some(KeyAction::LidOpen));
    assert!(!keys.lid_closed());
    assert_eq!(keys.on_event(&lid(0, 25), &c), None); // already open: nothing
    assert_eq!(keys.on_event(&lid(1, 30), &c), Some(KeyAction::Sleep));
}

#[test]
fn opening_a_lid_never_seen_closed_does_nothing() {
    let mut keys = KeyMachine::default();
    assert_eq!(keys.on_event(&lid(0, 0), &ctx(true, false)), None);
    assert_eq!(KeyAction::LidOpen.name(), "lid-open");
}

/// C-9b: function + Volume steps the brightness over a game (or with no Nano), never the volume.
#[test]
fn function_and_volume_step_the_brightness() {
    let mut keys = KeyMachine::default();
    let held = |nano, game| KeyContext {
        fn_held: true,
        ..ctx(nano, game)
    };
    let c = held(true, true);
    for (code, value, action) in [
        (KEY_VOLUMEUP, 1, Some(KeyAction::BrightnessUp)),
        (KEY_VOLUMEUP, 2, Some(KeyAction::BrightnessUp)), // autorepeat: another step
        (KEY_VOLUMEUP, 0, None),
        (KEY_VOLUMEDOWN, 1, Some(KeyAction::BrightnessDown)),
    ] {
        assert_eq!(keys.on_event(&key(code, value, 0), &c), action);
    }
    // Nano not running at all: the session still steps it.
    let down = keys.on_event(&key(KEY_VOLUMEDOWN, 1, 600), &held(false, false));
    assert_eq!(down, Some(KeyAction::BrightnessDown));
    assert_eq!(KeyAction::BrightnessUp.name(), "brightness-up");
}

#[test]
fn nanos_menu_steps_the_brightness_itself_and_the_volume_stays() {
    let mut keys = KeyMachine::default();
    let mut c = KeyContext {
        fn_held: true,
        nano_handles_fn: true,
        ..ctx(true, false)
    };
    assert_eq!(keys.on_event(&key(KEY_VOLUMEUP, 1, 0), &c), None);
    assert_eq!(keys.on_event(&key(KEY_VOLUMEDOWN, 2, 100), &c), None);
    // Let go of the function button: the volume keys are the volume again.
    c.fn_held = false;
    let up = keys.on_event(&key(KEY_VOLUMEUP, 1, 200), &c);
    assert_eq!(up, Some(KeyAction::VolumeUp));
}

#[test]
fn brightness_chord_steps_like_android_and_stay_in_range() {
    assert_eq!(brightness_step_for(0), ANDROID_BRIGHTNESS_STEP);
    assert_eq!(brightness_step_for(-3), 26);
    assert_eq!(brightness_step_for(10), 26); // 255 / 10, rounded
    assert_eq!(brightness_step_for(16), 16);
    assert_eq!(brightness_step_for(1000), 1);
    assert_eq!(step_brightness(128, 1, 26), 154);
    assert_eq!(step_brightness(128, -1, 26), 102);
    assert_eq!(step_brightness(250, 1, 26), 255);
    assert_eq!(step_brightness(10, -1, 26), 1); // never off
    assert_eq!(step_brightness(0, 0, 26), 1); // out of range: clamped
    assert_eq!(step_brightness(400, -1, 0), 254); // a step under 1 is 1
    assert_eq!(brightness_percent(255), 100);
    assert_eq!(brightness_percent(1), 1);
    assert_eq!(brightness_percent(128), 50);
    assert_eq!(brightness_level_from_raw(100, 255), Some(100));
    assert_eq!(brightness_level_from_raw(0, 4095), Some(1));
    assert_eq!(brightness_level_from_raw(4095, 4095), Some(255));
    assert_eq!(brightness_level_from_raw(5, 0), None);
}

/// Y-2b: the index and range Nano's volume bar reads.
#[test]
fn volume_mirror_level_over_five_out_of_twenty() {
    assert_eq!(volume_mirror(0), 0);
    assert_eq!(volume_mirror(65), 13);
    assert_eq!(volume_mirror(100), 20);
    assert_eq!(VOLUME_MIRROR_MAX, 20);
    assert_eq!(volume_mirror(63), 13); // not a step of 5: the nearest
    assert_eq!(volume_mirror(-5), 0);
    assert_eq!(volume_mirror(150), 20);
}

#[test]
fn input_codes_names_and_numbers() {
    let code = |kind, code| Some(InputCode { kind, code });
    assert_eq!(code_by_name(b"BTN_MODE"), code(EV_KEY, 0x13c));
    assert_eq!(code_by_name(b"SW_LID"), code(EV_SW, SW_LID));
    assert_eq!(code_by_name(b"1:116"), code(EV_KEY, KEY_POWER));
    assert_eq!(code_by_name(b"KEY_NOPE"), None);
    assert_eq!(code_name(EV_KEY, KEY_POWER), "KEY_POWER");
    assert_eq!(code_name(EV_KEY, 999), "1:999");
}
