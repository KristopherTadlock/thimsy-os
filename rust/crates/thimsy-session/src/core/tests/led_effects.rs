// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The RGB LEDs' colours: what each setting gives, the effects over time, fades and the Start+Select flash.
//! modules/tests/leds.rs has the module's tests.

use crate::core::led_effects::*;

fn rgb(r: u8, g: u8, b: u8) -> Rgb {
    Rgb([r, g, b])
}

const BLACK: Rgb = Rgb([0; 3]);

fn two_sides(per_side: usize) -> Layout {
    Layout(vec![(Zone::Left, per_side), (Zone::Right, per_side)])
}

/// Settings from these keys, the others unset.
fn settings(keys: &[(&str, &str)]) -> Settings {
    Settings::read(|key| {
        let set = keys.iter().find(|(k, _)| *k == key);
        set.map_or(Vec::new(), |(_, value)| value.as_bytes().to_vec())
    })
}

// ---- Colours and settings -------------------------------------------------------------------------------------------

#[test]
fn hex_both_ways() {
    assert_eq!(Rgb::parse(b"#3AA0FF"), Some(rgb(0x3A, 0xA0, 0xFF)));
    assert_eq!(Rgb::parse(b" ff0080 "), Some(rgb(255, 0, 128)));
    assert_eq!(Rgb::parse(b"#FFF"), None);
    assert_eq!(Rgb::parse(b"#GG0000"), None);
    assert_eq!(Rgb::parse(b""), None);
    assert_eq!(rgb(1, 0xAB, 255).to_string(), "#01ABFF");
    assert_eq!(Rgb::from_hsv(0.0, 1.0, 1.0), rgb(255, 0, 0));
    assert_eq!(Rgb::from_hsv(120.0, 1.0, 1.0), rgb(0, 255, 0));
    // Wrapped.
    assert_eq!(Rgb::from_hsv(-120.0, 1.0, 1.0), rgb(0, 0, 255));
    assert_eq!(rgb(200, 100, 0).scaled(0.5), rgb(100, 50, 0));
}

#[test]
fn unset_keys_read_nanos_row_defaults() {
    let s = settings(&[]);
    assert!(s.enabled);
    assert!(!s.control_off);
    assert_eq!(s.mode, Mode::Follow);
    assert_eq!(s.speed, 10);
    assert_eq!(s.led_brightness, 255);
    assert_eq!(s.min_led, 3);
    assert!(s.scale_with_brightness);
    assert_eq!(s.panel_brightness, 128);
    assert!(!s.split);
    assert_eq!(s.primary, DEFAULT_COLOUR);
    assert!(s.fade);
    assert_eq!(s.fade_fps, 60);
    assert_eq!(s.follow_fps, 6);
    assert!(!s.start_select_led);
    assert!(s.lit());
    assert_eq!(s.running_effect(), None);
}

#[test]
fn keys_as_nano_writes_them() {
    let s = settings(&[
        (KEY_EFFECT, "3"),
        (KEY_SPEED, "300"),
        (KEY_LED_BRIGHTNESS, "-4"),
        (KEY_SCALE, "0"),
        (KEY_PRIMARY_CUSTOM, ""),
        (KEY_PRIMARY, "#00FF00"),
        (KEY_LEFT, "#FF0000"),
        (KEY_FADE_FPS, "5"),
        (KEY_START_SELECT_LED, "1"),
        (KEY_PANEL_BRIGHTNESS, "0"),
    ]);
    assert_eq!(s.mode, Mode::Effect(Effect::RainbowWave));
    // Clamped.
    assert_eq!(s.speed, 255);
    assert_eq!(s.led_brightness, 0);
    assert!(!s.scale_with_brightness);
    // The mirror, while the custom key is unset.
    assert_eq!(s.primary, rgb(0, 255, 0));
    assert!(s.left.is_some());
    assert_eq!(s.right, None);
    assert_eq!(s.fade_fps, 10);
    assert_eq!(s.panel_brightness, 1);
    assert!(s.start_select_led);
    assert_eq!(s.running_effect(), Some(Effect::RainbowWave));

    assert_eq!(settings(&[(KEY_EFFECT, "none")]).mode, Mode::Solid);
    // As Nano's row shows it.
    assert_eq!(settings(&[(KEY_EFFECT, "6")]).mode, Mode::Follow);
    assert!(!settings(&[(KEY_ENABLE, "0")]).lit());
    assert!(!settings(&[(KEY_ENABLE, "false")]).lit());
    assert!(!settings(&[(KEY_CONTROL, "off")]).lit());
    assert!(settings(&[(KEY_CONTROL, "on")]).lit());
}

/// Numbers as C reads them: a fraction, an exponent, and what is no number.
#[test]
fn numbers_in_the_keys() {
    for (text, speed) in [
        ("255.0", 255),
        ("7.5", 8),
        ("1e2", 100),
        ("0x20", 32),
        (" 42\n", 42),
        ("+3", 3),
        ("inf", 10),
        ("nan", 10),
        ("1e999", 10),
        ("1e-999", 10),
        ("12 34", 10),
        ("12x", 10),
        (".", 10),
        ("-", 10),
        ("", 10),
    ] {
        assert_eq!(settings(&[(KEY_SPEED, text)]).speed, speed, "{text:?}");
    }
}

#[test]
fn brightness_master_screen_and_floor() {
    let s = settings(&[(KEY_SCALE, "0"), (KEY_LED_BRIGHTNESS, "128")]);
    assert_eq!(apply_brightness(rgb(255, 0, 100), &s), rgb(128, 0, 50));
    // Scale on: 255 * 51/255.
    let s = settings(&[(KEY_PANEL_BRIGHTNESS, "51")]);
    assert_eq!(apply_brightness(rgb(255, 0, 0), &s), rgb(51, 0, 0));
    let s = settings(&[(KEY_PANEL_BRIGHTNESS, "1"), (KEY_MIN_LED, "20")]);
    // The floor, and the hue kept.
    assert_eq!(apply_brightness(rgb(255, 0, 0), &s), rgb(20, 0, 0));
    assert_eq!(apply_brightness(rgb(255, 128, 0), &s), rgb(20, 10, 0));
    let s = settings(&[
        (KEY_PANEL_BRIGHTNESS, "1"),
        (KEY_MIN_LED, "20"),
        (KEY_LED_BRIGHTNESS, "10"),
    ]);
    // Never over the master.
    assert_eq!(apply_brightness(rgb(255, 0, 0), &s), rgb(10, 0, 0));
    assert_eq!(apply_brightness(BLACK, &s), BLACK);
    let s = settings(&[(KEY_LED_BRIGHTNESS, "0")]);
    assert_eq!(apply_brightness(rgb(255, 255, 255), &s), BLACK);
}

// ---- Layouts, zones and Follow Screen -------------------------------------------------------------------------------

#[test]
fn zones_and_effects_offered() {
    let layout = two_sides(3);
    assert_eq!(layout.total(), 6);
    let zone_of = |led| layout.leds().nth(led);
    assert_eq!(zone_of(0), Some(Zone::Left));
    assert_eq!(zone_of(2), Some(Zone::Left));
    assert_eq!(zone_of(3), Some(Zone::Right));
    assert_eq!(zone_of(6), None);
    assert!(layout.has_sides());
    let offered = |layout: &Layout| {
        let mut effects = Effect::ALL.to_vec();
        effects.retain(|effect| effect.runs_on(layout));
        effects
    };
    assert_eq!(offered(&layout), Effect::ALL);
    // No chase, no wave.
    let one = Layout(vec![(Zone::All, 1)]);
    assert_eq!(
        offered(&one),
        [Effect::Breathe, Effect::Rainbow, Effect::Blink]
    );
    assert_eq!(offered(&Layout::default()), []);
    assert_eq!(
        Effect::Chase.supported_key(),
        "persist.gammaos.rgb.effect4.supported"
    );
}

#[test]
fn solid_colour_split_colours() {
    let layout = two_sides(1);
    let mut s = settings(&[
        (KEY_EFFECT, "none"),
        (KEY_SCALE, "0"),
        (KEY_PRIMARY_CUSTOM, "#0000FF"),
        (KEY_LEFT, "#FF0000"),
        (KEY_COLOR_SPLIT, "1"),
    ]);
    // Split Colours does nothing without Split LEDs.
    assert_eq!(steady_frame(&s, &layout, None), [rgb(0, 0, 255); 2]);
    s.split = true;
    // Left Colour on the left, LED Colour where Right Colour is unset.
    assert_eq!(
        steady_frame(&s, &layout, None),
        [rgb(255, 0, 0), rgb(0, 0, 255)]
    );
    s.enabled = false;
    assert_eq!(steady_frame(&s, &layout, None), [BLACK; 2]);
}

#[test]
fn sampled_colours_as_they_come() {
    let layout = two_sides(1);
    assert_eq!(FollowColours::parse(b""), None);
    assert_eq!(FollowColours::parse(b"zz"), None);
    assert_eq!(FollowColours::parse(b"FF0000,00FF00,0000FF"), None);
    let one = FollowColours::parse(b"#102030").expect("one colour");
    assert_eq!(one.sides, None);
    let two = FollowColours::parse(b"FF0000, #0000FF").expect("two colours");
    assert!(two.sides.is_some());
    assert_eq!(two.all, rgb(128, 0, 128));

    // Follow (unset effect).
    let mut s = settings(&[(KEY_LED_BRIGHTNESS, "10")]);
    // Not dimmed again: the sampler applied the brightness, as Android's does.
    assert_eq!(
        steady_frame(&s, &layout, Some(&one)),
        [rgb(0x10, 0x20, 0x30); 2]
    );
    assert_eq!(steady_frame(&s, &layout, Some(&two)), [rgb(128, 0, 128); 2]);
    s.split = true;
    assert_eq!(
        steady_frame(&s, &layout, Some(&two)),
        [rgb(255, 0, 0), rgb(0, 0, 255)]
    );
    // No sample yet: dark.
    assert_eq!(steady_frame(&s, &layout, None), [BLACK; 2]);
}

// ---- The effects ----------------------------------------------------------------------------------------------------

#[test]
fn speed_to_period() {
    assert_eq!(effect_period(0), 8000);
    assert_eq!(effect_period(10), 4923);
    assert_eq!(effect_period(255), 472);
    assert_eq!(effect_period(999), 472);
    assert!(effect_period(255) >= 2 * TICK_MS);
}

#[test]
fn each_effect_over_a_cycle() {
    let layout = two_sides(2);
    let with = |effect: &str| {
        settings(&[
            (KEY_EFFECT, effect),
            (KEY_SCALE, "0"),
            (KEY_SPEED, "0"),
            (KEY_PRIMARY_CUSTOM, "#FF8000"),
        ])
    };
    let orange = rgb(255, 128, 0);
    let cyan = rgb(0, 255, 255);
    let at = |s: &Settings, t| effect_frame(s, &layout, t);
    // 1 Breathe: dark at the cycle's start, full at its middle.
    let s = with("1");
    assert_eq!(at(&s, 0)[0], BLACK);
    assert_eq!(at(&s, 4000)[3], orange);
    // 2 Rainbow: red at the start, cyan half a cycle on; the right side half a circle on with split.
    let mut s = with("2");
    assert_eq!(at(&s, 0)[0], rgb(255, 0, 0));
    assert_eq!(at(&s, 4000)[0], cyan);
    assert_eq!(at(&s, 0)[3], rgb(255, 0, 0));
    s.split = true;
    assert_eq!(at(&s, 0)[3], cyan);
    // 3 Rainbow Wave: the circle spread over the four LEDs.
    let wave = at(&with("3"), 0);
    assert_eq!(wave[0], rgb(255, 0, 0));
    assert_eq!(wave[2], cyan);
    // 4 Chase: one LED at a time, stepping through all four.
    let s = with("4");
    for step in 0..4 {
        let mut one = [BLACK; 4];
        one[step] = orange;
        assert_eq!(at(&s, step as i64 * 2000 + 10), one, "{step}");
    }
    // 5 Blink: four times a cycle, on for the first half of each.
    let s = with("5");
    assert_eq!(at(&s, 100)[1], orange);
    assert_eq!(at(&s, 1100)[1], BLACK);
    assert_eq!(at(&s, 2100)[1], orange);
    // Not an effect, or off: dark.
    assert_eq!(at(&with("none"), 100)[1], BLACK);
    let mut s = with("2");
    s.control_off = true;
    assert_eq!(at(&s, 100)[1], BLACK);
}

#[test]
fn fades_and_the_flash() {
    let mut fade = Fade::default();
    let a = || vec![BLACK];
    let b = || vec![rgb(200, 100, 50)];
    fade.start(a(), b(), 1000, 300);
    assert!(fade.active(1000));
    assert_eq!(fade.at(1150), [rgb(100, 50, 25)]);
    assert!(!fade.active(1300));
    assert_eq!(fade.at(1300), b());
    // Over, not stopped: at() is still what the LEDs should show.
    assert!(fade.started());
    fade.stop();
    assert!(!fade.started());
    // Nothing to fade.
    fade.start(b(), b(), 2000, 300);
    assert!(!fade.active(2000));
    // Fade off.
    fade.start(a(), b(), 3000, 0);
    assert_eq!(fade.at(3000), b());

    let mut s = settings(&[]);
    // Follow: one sample period at 6 per second.
    assert_eq!(fade_length(&s), 166);
    s.mode = Mode::Solid;
    assert_eq!(fade_length(&s), SOLID_FADE_MS);
    // 60 per second, capped at the tick.
    assert_eq!(fade_step(&s), TICK_MS);
    s.fade_fps = 10;
    assert_eq!(fade_step(&s), 100);
    s.fade = false;
    assert_eq!(fade_length(&s), 0);

    assert!(flash_on(0));
    assert!(!flash_on(150));
    assert!(flash_on(250));
    assert!(!flash_on(FLASH_TOTAL_MS));
    assert!(!flash_on(-1));
}
