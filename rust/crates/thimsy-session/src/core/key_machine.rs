// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The system keys (IMPLEMENTATION F.1, plan 5.2): the power key, the volume keys, the lid switch and nothing else.
//! Events and "now" come in, actions go out; time is the events' own CLOCK_MONOTONIC stamps and the loop's clock.
//!
//!   power  short press (released before [`LONG_PRESS`]): sleep.
//!          long press (held for it): goes to Nano when Nano or a game is in front (at the home its power menu; over a
//!          game the overlay's Quick Menu, toggled); nothing when neither is. The action comes when the time is
//!          reached, while the key is still held; the release then does nothing. Longer holds are power_watch.rs's
//!          (OA-17, 7 s orderly shutdown).
//!          After a resume, power events stamped within [`RESUME_IGNORE`] of it are dropped, and a release whose press
//!          was not seen is ignored: the press that woke the device must not put it back to sleep.
//!   volume a press or autorepeat of KEY_VOLUMEUP/DOWN is one step. With the function button held (padd's
//!          sys.thimsy.padd.fn, [`KeyContext::fn_held`]) it is a brightness step instead (C-9b, OA-69 Q14), or nothing
//!          when Nano's own menu is in front and steps the brightness itself ([`KeyContext::nano_handles_fn`]): never a
//!          volume step.
//!   sleep  a press of KEY_SLEEP is SleepKey: a sleep, never a wake (Android's KEYCODE_SLEEP).
//!   bright a press or autorepeat of KEY_BRIGHTNESSUP/DOWN is a brightness step, Nano's menu in front or not (Nano
//!          reads no brightness keys). These two come from a button action's key on padd's Thimsy Keys (CU-W40-D5-7) or
//!          a keyboard that has them.
//!   lid    SW_LID closing is a sleep. Opening is LidOpen: after a suspend the kernel has already woken the device, so
//!          the session acts on it only while it dozes (the scraper keeps the device up, so nothing else would light
//!          the screen).
//!
//! There is no quit combo here (STAGE-2, W40-D1; OA-69 Q3): thimsy-padd's 3 s hold of the function button runs the
//! profile's quit, the stage's close.
//!
//! The brightness chord's step and the volume mirror (Nano's shared bar, Y-2b) are small rules kept here with the keys
//! that use them.

use super::input_codes::{
    EV_KEY, EV_SW, KEY_BRIGHTNESSDOWN, KEY_BRIGHTNESSUP, KEY_POWER, KEY_SLEEP, KEY_VOLUMEDOWN,
    KEY_VOLUMEUP, SW_LID,
};
use super::{Ms, NEVER};

/// PhoneWindowManager's power long press on Android (AOSP's config_globalActionsKeyTimeout, about 0.5 s; nano-144 does
/// not change it): the session owns the power key on Linux as PhoneWindowManager does on a standard Android home, so
/// the hold is Android's, at the home and over a game alike. The grabbing home's 1.5 s hold is its own, not this one's
/// (parity plan item 5, DECISIONS.md CU-POWERHOLD-1).
pub const LONG_PRESS: Ms = 500;
pub const RESUME_IGNORE: Ms = 1000;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct KeyEvent {
    pub kind: i32,
    pub code: i32,
    /// 0 release, 1 press, 2 autorepeat; for EV_SW 1 closed, 0 open
    pub value: i32,
    pub time: Ms,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum KeyAction {
    Sleep,
    /// Nano or a game is in front: a long press for Nano (power menu / Quick Menu)
    PowerLongPress,
    VolumeUp,
    VolumeDown,
    /// Function + Volume Up (C-9b), or KEY_BRIGHTNESSUP
    BrightnessUp,
    /// Function + Volume Down, or KEY_BRIGHTNESSDOWN
    BrightnessDown,
    /// KEY_SLEEP: a sleep, never a wake
    SleepKey,
    /// SW_LID went from closed to open
    LidOpen,
}

impl KeyAction {
    pub fn name(self) -> &'static str {
        match self {
            Self::Sleep => "sleep",
            Self::PowerLongPress => "power-long-press",
            Self::VolumeUp => "volume-up",
            Self::VolumeDown => "volume-down",
            Self::BrightnessUp => "brightness-up",
            Self::BrightnessDown => "brightness-down",
            Self::SleepKey => "sleep-key",
            Self::LidOpen => "lid-open",
        }
    }
}

#[derive(Clone, Copy, Debug, Default)]
pub struct KeyContext {
    pub nano_running: bool,
    pub game_running: bool,
    /// The function button is held (padd's sys.thimsy.padd.fn is "1"): the volume keys step the brightness. Read only
    /// for volume key events.
    pub fn_held: bool,
    /// Nano's own menu is in front (Nano runs, and no game does or the Quick Menu is shown over one): Nano reads the
    /// volume keys too and steps the brightness itself on function + Volume, as on Android, so the session does nothing
    /// with that chord.
    pub nano_handles_fn: bool,
}

impl KeyContext {
    /// With neither Nano nor a game in front a long press does nothing more: a hold of 7 s is power_watch.rs's orderly
    /// shutdown (OA-17). Over a game the home Nano has exited for the launch and the overlay is the stage's child, so
    /// `game_running` is what says Nano's overlay can answer (parity plan item 5).
    fn long_press(&self) -> Option<KeyAction> {
        (self.nano_running || self.game_running).then_some(KeyAction::PowerLongPress)
    }

    fn volume_key(&self, volume: KeyAction, brightness: KeyAction) -> Option<KeyAction> {
        match (self.fn_held, self.nano_handles_fn) {
            (false, _) => Some(volume),
            (true, false) => Some(brightness),
            (true, true) => None,
        }
    }
}

#[derive(Clone, Copy, Debug, Default)]
enum Power {
    #[default]
    Up,
    /// Since then
    Down(Ms),
    /// Down, and its long press is done.
    LongPressed,
}

#[derive(Debug, Default)]
pub struct KeyMachine {
    power: Power,
    resumed_at: Option<Ms>,
    screen_off_at: Option<Ms>,
    lid_closed: bool,
}

impl KeyMachine {
    pub fn on_event(&mut self, event: &KeyEvent, ctx: &KeyContext) -> Option<KeyAction> {
        let pressed = event.value == 1;
        let stepped = pressed || event.value == 2;
        match (event.kind, event.code) {
            (EV_SW, SW_LID) => {
                let closed = event.value != 0;
                match (std::mem::replace(&mut self.lid_closed, closed), closed) {
                    (false, true) => Some(KeyAction::Sleep),
                    (true, false) => Some(KeyAction::LidOpen),
                    _ => None,
                }
            }
            (EV_KEY, KEY_POWER) if pressed => {
                // Read late, the press that asked for the sleep; or the wake press. Its release is ignored too.
                let asked = self.screen_off_at.is_some_and(|at| event.time <= at);
                let woke = self.resumed_at;
                let woke = woke.is_some_and(|at| event.time <= at + RESUME_IGNORE);
                self.power = if asked || woke {
                    Power::Up
                } else {
                    Power::Down(event.time)
                };
                None
            }
            (EV_KEY, KEY_POWER) if event.value == 0 => match std::mem::take(&mut self.power) {
                // The loop did not reach the deadline before the release arrived (a busy loop, or stamped events
                // replayed at once): the press still was a long one.
                Power::Down(at) if event.time - at >= LONG_PRESS => ctx.long_press(),
                Power::Down(_) => Some(KeyAction::Sleep),
                Power::Up | Power::LongPressed => None,
            },
            (EV_KEY, KEY_VOLUMEUP) if stepped => {
                ctx.volume_key(KeyAction::VolumeUp, KeyAction::BrightnessUp)
            }
            (EV_KEY, KEY_VOLUMEDOWN) if stepped => {
                ctx.volume_key(KeyAction::VolumeDown, KeyAction::BrightnessDown)
            }
            (EV_KEY, KEY_SLEEP) if pressed => Some(KeyAction::SleepKey),
            (EV_KEY, KEY_BRIGHTNESSUP) if stepped => Some(KeyAction::BrightnessUp),
            (EV_KEY, KEY_BRIGHTNESSDOWN) if stepped => Some(KeyAction::BrightnessDown),
            _ => None,
        }
    }

    pub fn on_tick(&mut self, now: Ms, ctx: &KeyContext) -> Option<KeyAction> {
        if now < self.next_deadline() {
            return None;
        }
        self.power = Power::LongPressed;
        ctx.long_press()
    }

    pub fn next_deadline(&self) -> Ms {
        match self.power {
            Power::Down(at) => at + LONG_PRESS,
            Power::Up | Power::LongPressed => NEVER,
        }
    }

    /// The device has just resumed (the write to /sys/power/state returned).
    pub fn note_resumed(&mut self, now: Ms) {
        self.resumed_at = Some(now);
        self.power = Power::Up;
    }

    /// The screen went off for a sleep without a suspend (sleep_plan.rs). A press from before it asked for that sleep:
    /// its release, or its long press, does not wake the device. Any later press is a new one.
    pub fn note_screen_off(&mut self, now: Ms) {
        self.screen_off_at = Some(now);
        self.power = Power::Up;
    }

    pub fn lid_closed(&self) -> bool {
        self.lid_closed
    }

    pub fn power_held(&self) -> bool {
        !matches!(self.power, Power::Up)
    }
}

// ---- Function + Volume: brightness (C-9b) ---------------------------------------------------------------------------

/// Nano's brightness level is 1-255 (persist.gammaos.nano.brightness, the record both Nano and the session keep);
/// Android's brightness keys step it by 26, about a tenth (NanoMenu::adjustBrightness).
pub const BRIGHTNESS_MIN: i32 = 1;
pub const BRIGHTNESS_MAX: i32 = 255;
pub const ANDROID_BRIGHTNESS_STEP: i32 = 26;

/// The step for device.json's power.brightness_steps (the number of steps from the lowest to the highest level): 255 /
/// steps rounded, at least 1. 0 or less (not given): Android's step.
pub fn brightness_step_for(steps: i32) -> i32 {
    if steps <= 0 {
        return ANDROID_BRIGHTNESS_STEP;
    }
    let levels = BRIGHTNESS_MAX - BRIGHTNESS_MIN + 1;
    ((levels + steps / 2) / steps).max(1)
}

/// The level moved one step up (`direction` above 0) or down, kept to 1-255. A level out of range is clamped first.
pub fn step_brightness(level: i32, direction: i32, step: i32) -> i32 {
    let level = level.clamp(BRIGHTNESS_MIN, BRIGHTNESS_MAX);
    let step = step.clamp(1, BRIGHTNESS_MAX);
    (level + direction.signum() * step).clamp(BRIGHTNESS_MIN, BRIGHTNESS_MAX)
}

/// The brightness verb's percentage for a level: rounded, at least 1 (the chord never turns the backlight off).
pub fn brightness_percent(level: i32) -> i32 {
    let level = level.clamp(BRIGHTNESS_MIN, BRIGHTNESS_MAX);
    ((level * 100 + BRIGHTNESS_MAX / 2) / BRIGHTNESS_MAX).max(1)
}

/// A level from the backlight's raw value and its max_brightness, as Nano scales them; None when `max` is not positive.
pub fn brightness_level_from_raw(raw: i64, max: i64) -> Option<i32> {
    if max <= 0 {
        return None;
    }
    let (raw, max) = (i128::from(raw.clamp(0, max)), i128::from(max));
    let level = (raw * i128::from(BRIGHTNESS_MAX) + max / 2) / max;
    Some((level as i32).max(BRIGHTNESS_MIN)) // 255 at most, as raw <= max
}

// ---- The volume mirror (Y-2b) ---------------------------------------------------------------------------------------

/// Nano's volume bar reads the index and range that Android's PhoneWindowManager publishes (persist.gammaos.nano.volume
/// and persist.gammaos.nano.volmax). The session's level is 0-100 in steps of 5, so the index is level / 5 out of 20.
pub const VOLUME_MIRROR_MAX: i32 = 20;

/// The index for a level: exact for the steps of 5, anything else to the nearest one.
pub fn volume_mirror(level: i32) -> i32 {
    (level.clamp(0, 100) + 2) / 5
}
