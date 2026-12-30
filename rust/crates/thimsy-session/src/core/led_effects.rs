// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The RGB LEDs' colours (RGB-LED; FEATURE-GAPS S-30a; DECISIONS.md CU-RGB-LED): what each LED shows for the rgb.*
//! settings, written fresh from their documented behaviour (I5: nothing from Nano or from Android's GammaRGB daemon).
//! Pure: no clock, no files. modules/leds.rs reads the keys, owns the timer and writes the frames to the hardware.
//!
//! The settings are Android's keys, read as Nano's rows read them (an unset key reads the row's default,
//! nano/NanoMenuPS3Menu.cpp's bindings):
//!
//! ```text
//! persist.gammaos.rgb.enable              "0" turns the LEDs off (unset: on)
//! persist.gammargb.control                "off" turns them off (unset: on)
//! persist.gammaos.rgb.effect              "follow" (unset), "none" (Solid Colour) or "1" to "5"
//! persist.gammaos.rgb.effect_speed        0-255, the effects' speed (unset 10)
//! persist.gammaos.rgb.led_brightness      0-255, the master level (unset 255)
//! persist.gammaos.rgb.scale_with_brightness "1" (unset): the level follows the screen's
//! persist.gammaos.rgb.min_led_brightness  0-255, the floor while it follows the screen (unset 3)
//! persist.gammaos.nano.brightness         1-255, the screen's level Nano sets (unset 128)
//! persist.gammaos.rgb.split               "1": the left and right zones are apart
//! persist.gammaos.rgb.color_split         "1" (with split): Left Colour and Right Colour
//! persist.gammaos.primary.rgb_hex_custom  LED Colour (Solid Colour and the effects' colour);
//! persist.gammaos.primary.rgb_hex         its mirror, read when the first is unset or no colour
//! persist.gammaos.rgb.left_hex_custom, right_hex_custom
//! persist.gammaos.rgb.fade.enable, fade.fps   colour changes fade (unset: on, 60)
//! persist.gammaos.rgb.fps                 the Follow Screen sample rate (unset 6): one sample period is the length of
//!                                         a Follow fade, as on Android
//! persist.gammaos.startselectled          "1": Start + Select flashes the LEDs
//! ```
//!
//! Follow Screen shows the colour the sampler publishes (sys.thimsy.leds.follow, RGB-FOLLOW): already boosted and
//! dimmed by the sampler, as Android's sampler publishes it (NanoMenuRgbFollow.cpp applies the brightness before it
//! writes primary.rgb_hex), so it is shown as it comes. Its rule is not [`apply_brightness`]'s: with
//! scale_with_brightness on it applies the screen's level and leaves led_brightness out, with it off led_brightness
//! alone (nano/GammaRgbProcess.h, on both builds).

use std::f64::consts::PI;
use std::ops::RangeInclusive;

use super::Ms;
use super::bytes::trimmed;
use crate::io::sys;

// ---- The keys -------------------------------------------------------------------------------------------------------

pub const KEY_ENABLE: &str = "persist.gammaos.rgb.enable";
pub const KEY_CONTROL: &str = "persist.gammargb.control";
pub const KEY_EFFECT: &str = "persist.gammaos.rgb.effect";
pub const KEY_SPEED: &str = "persist.gammaos.rgb.effect_speed";
pub const KEY_LED_BRIGHTNESS: &str = "persist.gammaos.rgb.led_brightness";
pub const KEY_MIN_LED: &str = "persist.gammaos.rgb.min_led_brightness";
pub const KEY_SCALE: &str = "persist.gammaos.rgb.scale_with_brightness";
pub const KEY_SPLIT: &str = "persist.gammaos.rgb.split";
pub const KEY_COLOR_SPLIT: &str = "persist.gammaos.rgb.color_split";
pub const KEY_PRIMARY_CUSTOM: &str = "persist.gammaos.primary.rgb_hex_custom";
pub const KEY_PRIMARY: &str = "persist.gammaos.primary.rgb_hex";
pub const KEY_LEFT: &str = "persist.gammaos.rgb.left_hex_custom";
pub const KEY_RIGHT: &str = "persist.gammaos.rgb.right_hex_custom";
pub const KEY_FADE: &str = "persist.gammaos.rgb.fade.enable";
pub const KEY_FADE_FPS: &str = "persist.gammaos.rgb.fade.fps";
pub const KEY_FOLLOW_FPS: &str = "persist.gammaos.rgb.fps";
pub const KEY_START_SELECT_LED: &str = "persist.gammaos.startselectled";
pub const KEY_PANEL_BRIGHTNESS: &str = "persist.gammaos.nano.brightness";

// The runtime keys (linux/docs/session.md, "LEDs").

/// The Follow Screen colour: "RRGGBB" for every LED, or "RRGGBB,RRGGBB" for the left and the right zone ('#' allowed).
/// Written by the sampler (RGB-FOLLOW), at the Sampling FPS; unset: none yet.
pub const KEY_FOLLOW: &str = "sys.thimsy.leds.follow";
/// "1" while Start and Select are held together on a pad, "0" otherwise; written on each change by thimsy-padd (the key
/// the Start+Select LED flashes on; TODO.md, RGB-LED).
pub const KEY_START_SELECT: &str = "sys.thimsy.padd.startselect";
/// "sleeping" or "awake" (the session, Sleep): the LEDs are dark while the screen is off.
pub const KEY_POWER_STATE: &str = "sys.thimsy.power.state";

// ---- Colours --------------------------------------------------------------------------------------------------------

/// Red, green and blue.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Rgb(pub [u8; 3]);

/// The LED Colour while neither primary key is set: white.
pub const DEFAULT_COLOUR: Rgb = Rgb([255; 3]);

impl Rgb {
    pub fn is_black(self) -> bool {
        self == Self::default()
    }

    fn max(self) -> u8 {
        self.0.into_iter().max().unwrap_or(0)
    }

    /// "#RRGGBB" or "RRGGBB", either case.
    pub fn parse(text: &[u8]) -> Option<Self> {
        let text = trimmed(text);
        let digits: &[u8; 6] = text.strip_prefix(b"#").unwrap_or(text).try_into().ok()?;
        let mut colour = Self::default();
        for (channel, pair) in colour.0.iter_mut().zip(digits.as_chunks::<2>().0) {
            let digit = |c: u8| char::from(c).to_digit(16);
            *channel = (digit(pair[0])? * 16 + digit(pair[1])?) as u8;
        }
        Some(colour)
    }

    /// The hue in degrees (any value; wrapped), saturation and value 0 to 1.
    pub fn from_hsv(hue: f64, saturation: f64, value: f64) -> Self {
        let mut h = hue % 360.0;
        if h < 0.0 {
            h += 360.0;
        }
        let value = value.clamp(0.0, 1.0);
        let c = value * saturation.clamp(0.0, 1.0);
        let x = c * (1.0 - ((h / 60.0) % 2.0 - 1.0).abs());
        let m = value - c;
        let channels = match h {
            _ if h < 60.0 => [c, x, 0.0],
            _ if h < 120.0 => [x, c, 0.0],
            _ if h < 180.0 => [0.0, c, x],
            _ if h < 240.0 => [0.0, x, c],
            _ if h < 300.0 => [x, 0.0, c],
            _ => [c, 0.0, x],
        };
        Self(channels.map(|v| to_byte((v + m) * 255.0)))
    }

    /// Scaled by 0 to 1, rounded.
    pub fn scaled(self, by: f64) -> Self {
        Self(self.0.map(|v| to_byte(f64::from(v) * by)))
    }
}

/// "#RRGGBB", upper case.
impl std::fmt::Display for Rgb {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let [r, g, b] = self.0;
        write!(f, "#{r:02X}{g:02X}{b:02X}")
    }
}

/// The nearest byte (a half goes up).
fn to_byte(value: f64) -> u8 {
    value.clamp(0.0, 255.0).round() as u8
}

// ---- The settings ---------------------------------------------------------------------------------------------------

/// The effects, "1" to "5" in the key.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Effect {
    /// The colour rises and falls once per cycle (a raised cosine)
    Breathe,
    /// Every LED walks the hue circle once per cycle; with split on and two sides, the right side half a circle on
    Rainbow,
    /// The hue circle spread over the LEDs, turning once per cycle
    RainbowWave,
    /// One LED at a time in the colour, stepping through every LED once per cycle
    Chase,
    /// The colour on and off, four times per cycle
    Blink,
}

impl Effect {
    pub const ALL: [Self; 5] = [
        Self::Breathe,
        Self::Rainbow,
        Self::RainbowWave,
        Self::Chase,
        Self::Blink,
    ];

    /// The key that says "1" when the device can show this effect: Nano's Effect chooser offers it only then
    /// (ps3RgbEffectList). The Leds module writes them. Written out, so the settings inventory (tools/nano-tree prefs
    /// scan) sees each key.
    pub fn supported_key(self) -> &'static str {
        match self {
            Self::Breathe => "persist.gammaos.rgb.effect1.supported",
            Self::Rainbow => "persist.gammaos.rgb.effect2.supported",
            Self::RainbowWave => "persist.gammaos.rgb.effect3.supported",
            Self::Chase => "persist.gammaos.rgb.effect4.supported",
            Self::Blink => "persist.gammaos.rgb.effect5.supported",
        }
    }

    /// Whether the device can show it. Chase and the rainbow wave need two LEDs or more; the others run on any LED.
    pub fn runs_on(self, layout: &Layout) -> bool {
        let least = match self {
            Self::RainbowWave | Self::Chase => 2,
            _ => 1,
        };
        layout.total() >= least
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Mode {
    Off,
    Follow,
    Solid,
    Effect(Effect),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Settings {
    /// rgb.enable is not "0" or "false"
    pub enabled: bool,
    /// gammargb.control is "off"
    pub control_off: bool,
    /// rgb.effect
    pub mode: Mode,
    /// 0-255
    pub speed: i32,
    /// 0-255
    pub led_brightness: i32,
    /// 0-255
    pub min_led: i32,
    pub scale_with_brightness: bool,
    /// 1-255 (0 reads as 1: a lit screen)
    pub panel_brightness: i32,
    pub split: bool,
    pub color_split: bool,
    pub primary: Rgb,
    pub left: Option<Rgb>,
    pub right: Option<Rgb>,
    pub fade: bool,
    /// 10-240
    pub fade_fps: i32,
    /// 1-60
    pub follow_fps: i32,
    pub start_select_led: bool,
}

/// A whole decimal number clamped to the range; `default` when unset or not a number. Android's rows store sliders with
/// a scale of 0 as whole numbers; a fraction is rounded ("255.0" is 255).
fn int_of(text: &[u8], default: i32, range: RangeInclusive<i32>) -> i32 {
    match sys::number_and_rest(trimmed(text)) {
        Some((value, b"")) if value.is_finite() => {
            let (least, most) = (f64::from(*range.start()), f64::from(*range.end()));
            value.clamp(least, most).round() as i32
        }
        _ => default,
    }
}

/// "1" or "true" (any case) is true, "0" or "false" false; anything else, unset included, is `default`.
fn bool_of(text: &[u8], default: bool) -> bool {
    match &*trimmed(text).to_ascii_lowercase() {
        b"1" | b"true" => true,
        b"0" | b"false" => false,
        _ => default,
    }
}

impl Settings {
    /// From the keys above; `get` gives nothing for an unset key. Out-of-range numbers are clamped, unreadable ones
    /// read as the default.
    pub fn read(get: impl Fn(&str) -> Vec<u8>) -> Self {
        let int = |key, default, range| int_of(&get(key), default, range);
        let on = |key, default| bool_of(&get(key), default);
        let colour = |key| Rgb::parse(&get(key));
        Self {
            enabled: on(KEY_ENABLE, true),
            control_off: trimmed(&get(KEY_CONTROL)) == b"off",
            mode: match trimmed(&get(KEY_EFFECT)) {
                b"none" => Mode::Solid,
                b"off" => Mode::Off,
                [n @ b'1'..=b'5'] => Mode::Effect(Effect::ALL[usize::from(n - b'1')]),
                // "follow", unset, and what Nano's Effect row shows for a value it does not know.
                _ => Mode::Follow,
            },
            speed: int(KEY_SPEED, 10, 0..=255),
            led_brightness: int(KEY_LED_BRIGHTNESS, 255, 0..=255),
            min_led: int(KEY_MIN_LED, 3, 0..=255),
            scale_with_brightness: on(KEY_SCALE, true),
            panel_brightness: int(KEY_PANEL_BRIGHTNESS, 128, 1..=255),
            split: on(KEY_SPLIT, false),
            color_split: on(KEY_COLOR_SPLIT, false),
            primary: colour(KEY_PRIMARY_CUSTOM)
                .or_else(|| colour(KEY_PRIMARY))
                .unwrap_or(DEFAULT_COLOUR),
            left: colour(KEY_LEFT),
            right: colour(KEY_RIGHT),
            fade: on(KEY_FADE, true),
            fade_fps: int(KEY_FADE_FPS, 60, 10..=240),
            follow_fps: int(KEY_FOLLOW_FPS, 6, 1..=60),
            start_select_led: on(KEY_START_SELECT_LED, false),
        }
    }

    /// Whether the LEDs show anything: enabled, the control not off, and an effect other than Off.
    pub fn lit(&self) -> bool {
        self.enabled && !self.control_off && self.mode != Mode::Off
    }

    /// The effect that runs: the frame changes by itself over time, and only then is a timer needed.
    pub fn running_effect(&self) -> Option<Effect> {
        match self.mode {
            Mode::Effect(effect) if self.lit() => Some(effect),
            _ => None,
        }
    }

    /// The colour a zone shows in Solid Colour and as the effects' colour, before the brightness: Left Colour and Right
    /// Colour for the left and right zones with split and color_split on (each falling back to LED Colour when unset),
    /// else LED Colour.
    fn zone_colour(&self, zone: Zone) -> Rgb {
        let own = match zone {
            _ if !(self.split && self.color_split) => None,
            Zone::All => None,
            Zone::Left => self.left,
            Zone::Right => self.right,
        };
        own.unwrap_or(self.primary)
    }
}

// ---- The LEDs -------------------------------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Zone {
    All,
    Left,
    Right,
}

/// The device's LEDs: zones in device.json's order, each with its LED count. The frame has one colour per LED, the
/// zones one after the other.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Layout(pub Vec<(Zone, usize)>);

impl Layout {
    pub fn total(&self) -> usize {
        self.0.iter().map(|(_, count)| count).sum()
    }

    /// Each LED's zone, in the frame's order.
    pub fn leds(&self) -> impl Iterator<Item = Zone> {
        let zones = self.0.iter();
        zones.flat_map(|(zone, count)| std::iter::repeat_n(*zone, *count))
    }

    pub fn has(&self, zone: Zone) -> bool {
        self.0.iter().any(|(z, _)| *z == zone)
    }

    /// A left and a right zone both exist.
    pub fn has_sides(&self) -> bool {
        self.has(Zone::Left) && self.has(Zone::Right)
    }

    /// Every LED dark.
    pub fn blank(&self) -> Frame {
        vec![Rgb::default(); self.total()]
    }
}

pub type Frame = Vec<Rgb>;

/// The master level and the screen's level applied to a colour (Solid Colour and the effects): scaled by
/// led_brightness/255 and, with scale_with_brightness, by the screen's level/255, but never under min_led_brightness
/// (on the brightest channel, the hue kept) while it follows the screen and the colour is lit. Follow Screen's colours
/// are not passed through it (the sampler applied it).
pub fn apply_brightness(colour: Rgb, s: &Settings) -> Rgb {
    if colour.is_black() || s.led_brightness <= 0 {
        return Rgb::default();
    }
    let master = f64::from(s.led_brightness) / 255.0;
    if !s.scale_with_brightness {
        return colour.scaled(master);
    }
    let out = colour.scaled(master * (f64::from(s.panel_brightness) / 255.0));
    let brightest = f64::from(colour.max());
    // The floor never lifts a colour above what the master level alone gives it.
    let floor = s.min_led.min((brightest * master).round() as i32);
    if i32::from(out.max()) < floor {
        colour.scaled(f64::from(floor) / brightest)
    } else {
        out
    }
}

// ---- Follow Screen --------------------------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct FollowColours {
    /// One colour, or the mean of the two
    pub all: Rgb,
    /// Two colours: left, right
    pub sides: Option<(Rgb, Rgb)>,
}

impl FollowColours {
    /// sys.thimsy.leds.follow's value; None when it is empty or malformed.
    pub fn parse(value: &[u8]) -> Option<Self> {
        let mut parts = value.split(|c| *c == b',');
        let first = Rgb::parse(parts.next()?)?;
        let Some(second) = parts.next() else {
            return Some(Self {
                all: first,
                sides: None,
            });
        };
        let second = Rgb::parse(second)?;
        if parts.next().is_some() {
            return None;
        }
        let mean = |i: usize| (u16::from(first.0[i]) + u16::from(second.0[i])).div_ceil(2) as u8;
        Some(Self {
            all: Rgb(std::array::from_fn(mean)),
            sides: Some((first, second)),
        })
    }
}

/// The frame Solid Colour or Follow Screen shows (black when not lit, or Follow Screen with no colour yet; an effect's
/// frame at time 0 for an effect).
pub fn steady_frame(s: &Settings, layout: &Layout, follow: Option<&FollowColours>) -> Frame {
    match (s.mode, follow) {
        (Mode::Effect(_), _) => effect_frame(s, layout, 0),
        (Mode::Solid, _) if s.lit() => solid_frame(s, layout),
        (Mode::Follow, Some(follow)) if s.lit() => {
            let sides = follow.sides.filter(|_| s.split && layout.has_sides());
            let colour = |zone| match (zone, sides) {
                (Zone::Left, Some((left, _))) => left,
                (Zone::Right, Some((_, right))) => right,
                _ => follow.all,
            };
            layout.leds().map(colour).collect()
        }
        _ => layout.blank(),
    }
}

fn solid_frame(s: &Settings, layout: &Layout) -> Frame {
    let leds = layout.leds();
    leds.map(|zone| apply_brightness(s.zone_colour(zone), s))
        .collect()
}

// ---- The effects ----------------------------------------------------------------------------------------------------

/// One cycle of an effect at a speed: 8 s at speed 0, about 4.9 s at the default 10, about 0.5 s at 255.
pub fn effect_period(speed: i32) -> Ms {
    const SLOWEST: Ms = 8000;
    const KNEE: Ms = 16;
    SLOWEST * KNEE / (KNEE + Ms::from(speed.clamp(0, 255)))
}

/// The time's place in a cycle, 0 to just under 1 (`t` may be negative).
fn phase_of(t: Ms, period: Ms) -> f64 {
    t.rem_euclid(period) as f64 / period as f64
}

/// The frame of the running effect at `t` ms after it started, brightness applied; dark when none runs.
pub fn effect_frame(s: &Settings, layout: &Layout, t: Ms) -> Frame {
    let Some(effect) = s.running_effect() else {
        return layout.blank();
    };
    let count = layout.total() as f64;
    let period = effect_period(s.speed);
    let phase = phase_of(t, period);
    let hue = |degrees| apply_brightness(Rgb::from_hsv(degrees, 1.0, 1.0), s);
    match effect {
        Effect::Breathe => {
            let level = 0.5 - 0.5 * (2.0 * PI * phase).cos();
            let full = solid_frame(s, layout).into_iter();
            full.map(|colour| colour.scaled(level)).collect()
        }
        Effect::Rainbow => {
            let apart = s.split && layout.has_sides();
            let on = |zone| match zone {
                Zone::Right if apart => 180.0,
                _ => 0.0,
            };
            let leds = layout.leds();
            leds.map(|zone| hue(360.0 * phase + on(zone))).collect()
        }
        Effect::RainbowWave => (0..layout.total())
            .map(|i| hue(360.0 * (phase + i as f64 / count)))
            .collect(),
        Effect::Chase => {
            let on = (phase * count) as usize;
            let colours = solid_frame(s, layout).into_iter().enumerate();
            let one = colours.map(|(i, colour)| if i == on { colour } else { Rgb::default() });
            one.collect()
        }
        Effect::Blink if phase_of(t, period / 4) < 0.5 => solid_frame(s, layout),
        Effect::Blink => layout.blank(),
    }
}

/// The tick of the timer while an effect runs or a fade or a flash plays (25 Hz): the H700's budget, and no tick at all
/// otherwise.
pub const TICK_MS: Ms = 40;

/// A fade's step: 1000 / fade.fps, never shorter than [`TICK_MS`].
pub fn fade_step(s: &Settings) -> Ms {
    TICK_MS.max(1000 / Ms::from(s.fade_fps.max(1)))
}

pub const SOLID_FADE_MS: Ms = 300;

/// How long a change of the steady colour fades: one sample period in Follow Screen (as Android's sampler ramps),
/// [`SOLID_FADE_MS`] otherwise. 0 with fade off.
pub fn fade_length(s: &Settings) -> Ms {
    match s.mode {
        _ if !s.fade => 0,
        Mode::Follow => 1000 / Ms::from(s.follow_fps.max(1)),
        _ => SOLID_FADE_MS,
    }
}

/// A fade from one frame to another.
#[derive(Clone, Debug, Default)]
pub struct Fade {
    to: Frame,
    /// From where, since when and for how long: while a fade was started and not stopped (it may be over)
    running: Option<(Frame, Ms, Ms)>,
}

impl Fade {
    pub fn start(&mut self, from: Frame, to: Frame, now: Ms, length: Ms) {
        let fades = length > 0 && from.len() == to.len() && from != to;
        self.running = fades.then_some((from, now, length));
        self.to = to;
    }

    pub fn stop(&mut self) {
        self.running = None;
    }

    pub fn active(&self, now: Ms) -> bool {
        matches!(self.running, Some((_, start, length)) if now < start + length)
    }

    /// A fade was started and not stopped. [`Self::at`] then says where the LEDs should be.
    pub fn started(&self) -> bool {
        self.running.is_some()
    }

    /// The frame now (the target once the fade is over).
    pub fn at(&self, now: Ms) -> Frame {
        let Some((from, start, length)) = self.running.as_ref().filter(|_| self.active(now)) else {
            return self.to.clone();
        };
        let part = ((now - start) as f64 / *length as f64).clamp(0.0, 1.0);
        let between = |a: u8, b: u8| {
            let way = f64::from(i16::from(b) - i16::from(a));
            to_byte(f64::from(a) + way * part)
        };
        let leds = from.iter().zip(&self.to);
        leds.map(|(a, b)| Rgb(std::array::from_fn(|i| between(a.0[i], b.0[i]))))
            .collect()
    }
}

// ---- Start + Select -------------------------------------------------------------------------------------------------

/// The flash: every LED white at full level for 120 ms, dark for 100 ms, white for 120 ms, then back to what it showed
/// ([`FLASH_TOTAL_MS`] in all). It flashes whatever the RGB settings are (even with the LEDs off): it is its own
/// switch, as Toolbox > Start+Select LED is on Android.
pub const FLASH_ON_MS: Ms = 120;
pub const FLASH_GAP_MS: Ms = 100;
pub const FLASH_TOTAL_MS: Ms = FLASH_ON_MS * 2 + FLASH_GAP_MS;

/// Whether the flash is lit `t` ms after it began.
pub fn flash_on(t: Ms) -> bool {
    (0..FLASH_ON_MS).contains(&t) || (FLASH_ON_MS + FLASH_GAP_MS..FLASH_TOTAL_MS).contains(&t)
}
