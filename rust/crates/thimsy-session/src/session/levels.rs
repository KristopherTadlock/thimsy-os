// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The volume and the brightness: a step of a key, a level that Nano asks for, and the level of the output that plays
//! now (AUDIO-BT's Multi-Volume, core/audio_route.rs).

use std::cell::{Cell, RefCell};

use thimsy_base::config::ConfigStore;
use thimsy_base::json::Value;
use thimsy_base::sys::monotonic_ms;

use super::children::Child;
use super::{Session, TOOLS_LOG};
use crate::core::audio_route::*;
use crate::core::key_machine::{
    ANDROID_BRIGHTNESS_STEP, BRIGHTNESS_MAX, BRIGHTNESS_MIN, VOLUME_MIRROR_MAX,
    brightness_level_from_raw, brightness_percent, brightness_step_for, step_brightness,
    volume_mirror,
};
use crate::core::module::SpawnSpec;
use crate::core::{Ms, NEVER};
use crate::io::sysfs::{parse_int, text};

const KEY_HUD_VOLUME: &str = "sys.thimsy.hud.volume";
/// The brightness twin (parity-08): the new level (1-255, Nano's scale) after a brightness step, for the parked
/// overlay's bar over a game.
const KEY_HUD_BRIGHTNESS: &str = "sys.thimsy.hud.brightness";
/// Each kind's step count, written after its level at every step (parity-08): a step at a limit rewrites the same
/// level, which the store does not count as a change in another process, so the count is what tells Nano a step
/// happened (Nano's platform/linux/HudKeys.h reads it).
const KEY_HUD_VOLUME_STEPS: &str = "sys.thimsy.hud.volume.n";
const KEY_HUD_BRIGHTNESS_STEPS: &str = "sys.thimsy.hud.brightness.n";
/// Written with a new value at each Volume press the session uses as brightness: padd then counts the function button
/// as used in a chord (no Quick Menu on release, no hold to quit; PADD-CHORDS' chords.inc, CU-PADD-CHORDS-4). A running
/// count, carried on from the key's last value.
const KEY_PADD_FN_USED: &str = "sys.thimsy.padd.fn_used";
/// Nano's brightness record (1-255), which its own brightness bar reads and writes.
const KEY_NANO_BRIGHTNESS: &str = "persist.gammaos.nano.brightness";
/// The index and range Nano's volume bar reads (Y-2b), as PhoneWindowManager publishes them.
const KEY_NANO_VOLUME: &str = "persist.gammaos.nano.volume";
const KEY_NANO_VOLMAX: &str = "persist.gammaos.nano.volmax";
const KEY_VOLUME_CONTROL: &str = "ro.thimsy.audio.volume_control";
/// The volume and brightness keys persist this long after the last press or repeat ([`Session::flush_levels`]).
const PERSIST_REST: Ms = 1000;
/// Without a level of its own
const START_VOLUME: i32 = 60;

/// The volume, and what it is the volume of.
#[derive(Clone, Copy)]
struct Volume {
    level: i32,
    /// When the level is persisted; NEVER once it is
    persist_at: Ms,
    /// The output the level belongs to, and the key it is kept in: persist.thimsy.audio.volume, or .<output> while
    /// Multi-Volume is on
    output: VolumeOutput,
    key: &'static str,
    /// Multi-Volume as drain_store last read it, before the modules saw the same change. Never read anew: a switch that
    /// Jack has not heard of yet would take the headphones' own level for a new output's.
    multi: bool,
}

pub(super) struct Levels {
    volume: RefCell<Volume>,
    /// Function + Volume's level (C-9b), kept until the keys rest
    pending_brightness: Cell<Option<i32>>,
    persist_brightness_at: Cell<Ms>,
    /// Function + Volume (C-9b): the brightness step (device.json power.brightness_steps)
    brightness_step: i32,
}

impl Levels {
    /// The level of the output that plays now (Multi-Volume: its own, else the shared one), and Function + Volume's
    /// step: device.json's step count, else Android's step.
    pub fn new(store: &ConfigStore, cards: &AudioCards, brightness_steps: &Value) -> Self {
        let get = |key: &str| store.get(key.as_bytes()).unwrap_or_default();
        let multi = android_bool(&get(KEY_MULTI_VOLUME_SWITCH), false);
        let output = output_now(store, cards);
        let key = volume_key_for(output, multi);
        let steps = brightness_steps.as_int();
        Self {
            volume: RefCell::new(Volume {
                level: volume_level_from(&get(key), &get(KEY_SHARED_VOLUME), START_VOLUME),
                persist_at: NEVER,
                output,
                key,
                multi,
            }),
            pending_brightness: Cell::new(None),
            persist_brightness_at: Cell::new(NEVER),
            brightness_step: steps
                .map_or(ANDROID_BRIGHTNESS_STEP, |n| brightness_step_for(n as i32)),
        }
    }

    pub fn volume(&self) -> i32 {
        self.volume.borrow().level
    }

    pub fn multi_volume(&self) -> bool {
        self.volume.borrow().multi
    }

    pub fn next_deadline(&self) -> Ms {
        let volume = self.volume.borrow().persist_at;
        volume.min(self.persist_brightness_at.get())
    }
}

/// The output that plays now (core/audio_route.rs): the card the AudioCard module published and the headphone jack
/// (EQ's Jack module publishes it while Multi-Volume is on).
fn output_now(store: &ConfigStore, cards: &AudioCards) -> VolumeOutput {
    let get = |key: &str| store.get(key.as_bytes()).unwrap_or_default();
    volume_output_for(&get(KEY_AUDIO_CARD), cards, &get(KEY_AUDIO_HEADPHONES))
}

/// Nano's volume bar reads the index and range Android's PhoneWindowManager publishes at each volume key (Y-2b): the
/// session's level / 5 out of 20. Written at start and once the keys rest, only when they change: persist is fsynced,
/// and a held key repeats.
pub(super) fn write_volume_mirror(store: &ConfigStore, level: i32) {
    for (key, value) in [
        (KEY_NANO_VOLMAX, VOLUME_MIRROR_MAX),
        (KEY_NANO_VOLUME, volume_mirror(level)),
    ] {
        let value = value.to_string();
        if store.get(key.as_bytes()).unwrap_or_default() != value.as_bytes() {
            let _ = store.set(key.as_bytes(), value.as_bytes());
        }
    }
}

impl Session {
    // ---- The volume ----

    pub(super) fn step_volume(&self, direction: i32) {
        // The output may have changed since the last step (a key watch not yet seen, Multi-Volume switched): the step
        // is taken from that output's level.
        self.follow_volume_output(false);
        let level = (self.levels.volume() + direction * 5).clamp(0, 100);
        self.levels.volume.borrow_mut().level = level;
        self.write_hud_step(KEY_HUD_VOLUME, KEY_HUD_VOLUME_STEPS, level);
        self.apply_volume();
        // Persisted once the keys rest (flush_levels): the file is fsynced, and a held key repeats. 1 s, under Nano's
        // 1.5 s volume bar: its next burst reads the mirror already written.
        self.levels.volume.borrow_mut().persist_at = monotonic_ms() + PERSIST_REST;
    }

    /// One step for Nano's bar over a game (parity-08): the new level, then the kind's step count one higher. The count
    /// goes on from the key's value, so a session started again in the same boot (the run keys stay) never writes a
    /// count Nano has already seen.
    fn write_hud_step(&self, level_key: &str, steps_key: &str, level: i32) {
        self.set(level_key, level.to_string());
        let steps = parse_int(&self.get(steps_key));
        let steps = steps.filter(|n| (0..i64::from(i32::MAX)).contains(n));
        self.set(steps_key, (steps.unwrap_or(0) + 1).to_string());
    }

    /// The volume request (DUAL-PANEL-b2, CU-DUAL-PANEL-6): the Control Center's volume slider sets a level, as a key
    /// steps it, on the output that plays now, without Nano's volume bar (the slider is its own). Persisted, and the
    /// mirror written, once the requests rest, as the keys'.
    pub(super) fn set_volume_level(&self, percent: i32) {
        self.follow_volume_output(false);
        self.levels.volume.borrow_mut().level = percent.clamp(0, 100);
        self.apply_volume();
        self.levels.volume.borrow_mut().persist_at = monotonic_ms() + PERSIST_REST;
    }

    /// The control of the built-in card's volume
    fn volume_control(&self) -> Vec<u8> {
        self.store.get_or(KEY_VOLUME_CONTROL, "Master")
    }

    /// AUDIO-BT: the output changed (the card, the jack, or Multi-Volume). The old output keeps a level not yet
    /// persisted; with Multi-Volume on the new one's own level comes back; and with `apply` the level is set at once
    /// when the new output has another mixer (a Bluetooth sink would otherwise play at bluealsa's starting volume) or
    /// another level. When only Multi-Volume was turned on or off, the level that plays stays and its new key takes it
    /// (volume_level_stays): the next key steps from what is heard, and no older level comes back. Nothing happens
    /// while the output and its key stay the same, and no amixer runs while both the mixer and the level do (the
    /// speaker, the headphones and HDMI share the built-in card's control).
    pub(super) fn follow_volume_output(&self, apply: bool) {
        let cards = &self.facts.audio_cards;
        let was = *self.levels.volume.borrow();
        let output = output_now(&self.store, cards);
        let key = volume_key_for(output, was.multi);
        if output == was.output && key == was.key {
            return;
        }
        if was.persist_at != NEVER {
            self.set(was.key, was.level.to_string());
        }
        let control = self.volume_control();
        let mixer = |output| volume_mixer_for(output, cards, &control);
        let other_mixer = mixer(was.output) != mixer(output);
        let new_key = key != was.key;
        let stays = volume_level_stays(was.key, key, other_mixer);
        let how = match (new_key, stays) {
            (false, _) => String::new(),
            (true, true) => format!(", level kept in {key}"),
            (true, false) => format!(", level from {key}"),
        };
        let (from, to) = (was.output.name(), output.name());
        self.log(format!("volume: output {from} -> {to}{how}"));
        let mut level = was.level;
        if stays {
            let text = level.to_string();
            if !self.is(key, &text) {
                self.set(key, text);
            }
        } else if new_key {
            level = volume_level_from(&self.get(key), &self.get(KEY_SHARED_VOLUME), level);
        }
        self.levels.volume.replace(Volume {
            level,
            persist_at: NEVER,
            output,
            key,
            multi: was.multi,
        });
        write_volume_mirror(&self.store, level);
        if apply && (other_mixer || level != was.level) {
            self.apply_volume();
        }
    }

    /// The level on the mixer of the output that plays now (core/audio_route.rs, volume_mixer_for): the built-in card's
    /// control for the speaker, the headphones and HDMI (an HDMI card has no volume control, and the TV's own volume
    /// applies there: DECISIONS.md W38-audio-3), bluez-alsa's for a Bluetooth sink.
    fn apply_volume(&self) {
        let volume = *self.levels.volume.borrow();
        self.set_mixer_level(volume.output, volume.level);
    }

    fn set_mixer_level(&self, output: VolumeOutput, level: i32) {
        let mixer = volume_mixer_for(output, &self.facts.audio_cards, &self.volume_control());
        let spec = SpawnSpec {
            log_file: self.path(TOOLS_LOG),
            new_session: false,
            ..SpawnSpec::new(amixer_argv(&self.options.tool(b"amixer"), &mixer, level))
        };
        self.spawn_child(spec, Child::Tool);
    }

    /// thimsy-btaudio writes "1" again when another sink takes the sound, a new one or the one left when one of two
    /// goes. The card stays the same, and that sink's mixer has a level of its own until this one is set on it.
    pub(super) fn bluetooth_sink_changed(&self) {
        if output_now(&self.store, &self.facts.audio_cards) == VolumeOutput::Bluetooth {
            self.follow_volume_output(false);
            self.apply_volume();
        }
    }

    /// Multi-Volume may have been turned on or off. The level follows after the modules, so Jack has read the jack, but
    /// by the switch as it was before them: one turned on while they ran is in the next pass, after Jack has heard of
    /// it.
    pub(super) fn on_persist_changed(&self) {
        let multi = android_bool(&self.get(KEY_MULTI_VOLUME_SWITCH), false);
        self.modules.persist_changed();
        self.levels.volume.borrow_mut().multi = multi;
        self.follow_volume_output(true);
    }

    /// D20sound has left the built-in card's volume at its lowest (core/audio_route.rs, KEY_VOLUME_RESTORE): the level
    /// of the output that plays now goes on it, once.
    pub(super) fn volume_after_restore(&self, deferred_over: bool) {
        if !volume_due_after_restore(&self.get(KEY_VOLUME_RESTORE), deferred_over) {
            return;
        }
        // A codec that came late brings its jack with it: the Jack module hears of the plug first.
        self.drain_uevents();
        self.follow_volume_output(false);
        self.set(KEY_VOLUME_RESTORE, "");
        let volume = *self.levels.volume.borrow();
        self.log(format!(
            "volume: the mixer is restored, setting the level for {}",
            volume.output.name()
        ));
        if volume.output != VolumeOutput::Bluetooth {
            self.apply_volume();
            return;
        }
        // A Bluetooth sink plays already, on a mixer of its own: the built-in card gets the level of what plays there
        // once the sink goes.
        let headphones = self.get(KEY_AUDIO_HEADPHONES);
        let wired = volume_output_for(b"", &self.facts.audio_cards, &headphones);
        let own = self.get(volume_key_for(wired, volume.multi));
        let level = volume_level_from(&own, &self.get(KEY_SHARED_VOLUME), volume.level);
        self.set_mixer_level(wired, level);
    }

    // ---- The brightness ----

    /// Function + Volume (C-9b): one step of Nano's brightness level (1-255), through the brightness verb, and the
    /// level kept in Nano's own record so its bar and its next start agree.
    pub(super) fn step_brightness(&self, direction: i32) {
        // A step not yet persisted is the latest.
        let level = self.levels.pending_brightness.get();
        let level = level.or_else(|| self.kept_brightness());
        let level = level.or_else(|| {
            let backlight = self.sysfs.backlight()?;
            let number = |file: &str| {
                let file = text([&backlight, b"/", file.as_bytes()]);
                self.sysfs.read_int(file)
            };
            brightness_level_from_raw(number("brightness")?, number("max_brightness")?)
        });
        let level = level.unwrap_or((BRIGHTNESS_MIN + BRIGHTNESS_MAX) / 2);
        // The press is a chord press whether or not the step below works (a runtime key, not fsynced).
        let used = parse_int(&self.get(KEY_PADD_FN_USED)).filter(|n| *n >= 0);
        self.set(KEY_PADD_FN_USED, (used.unwrap_or(0) + 1).to_string());
        let next = step_brightness(level, direction, self.levels.brightness_step);
        if let Err(why) = self.set_brightness(brightness_percent(next)) {
            self.log(format!("brightness key: error:{why}"));
            return;
        }
        self.write_hud_step(KEY_HUD_BRIGHTNESS, KEY_HUD_BRIGHTNESS_STEPS, next); // parity-08: the bar over the game
        // Kept in Nano's record once the keys rest, as the volume is.
        self.levels.pending_brightness.set(Some(next));
        self.levels
            .persist_brightness_at
            .set(monotonic_ms() + PERSIST_REST);
    }

    /// Nano's record of the level, when it holds one.
    pub(super) fn kept_brightness(&self) -> Option<i32> {
        let level = parse_int(&self.get(KEY_NANO_BRIGHTNESS))?;
        let level = i32::try_from(level).ok()?;
        (BRIGHTNESS_MIN..=BRIGHTNESS_MAX)
            .contains(&level)
            .then_some(level)
    }

    /// Every backlight gets the level, each scaled to its own max_brightness: a device with two panels has two, and
    /// nano-144 drives them together (NanoBacklight.h's nanoBacklightSet). The first that cannot be set is the error;
    /// the others are still set.
    pub(super) fn set_brightness(&self, percent: i32) -> Result<(), String> {
        let all = self.sysfs.backlights();
        if all.is_empty() {
            return Err("no backlight".into());
        }
        let mut result = Ok(());
        let mut set = Vec::new();
        for backlight in all {
            let max = self.sysfs.read_int(text([&backlight, b"/max_brightness"]));
            let done = max
                .filter(|max| *max > 0)
                .ok_or_else(|| "no max_brightness".to_owned())
                .and_then(|max| {
                    let raw = match percent {
                        0 => 0,
                        _ => (max.saturating_mul(percent.into()).saturating_add(50) / 100).max(1),
                    };
                    let raw = raw.to_string();
                    self.sysfs
                        .write(text([&backlight, b"/brightness"]), &raw)
                        .map(|()| raw)
                });
            match done {
                Ok(raw) => set.push(raw),
                Err(why) => result = result.and(Err(why)),
            }
        }
        if !set.is_empty() {
            self.log(format!("brightness {percent}% ({})", set.join(", ")));
        }
        result
    }

    // ---- Kept ----

    /// The persist writes the volume and brightness keys put off until the keys rest: those due at `now`; all of them
    /// with NEVER (a shutdown). Each is an fsynced replace of the persist file, so never per repeat.
    pub(super) fn flush_levels(&self, now: Ms) {
        let volume = *self.levels.volume.borrow();
        if volume.persist_at != NEVER && now >= volume.persist_at {
            self.levels.volume.borrow_mut().persist_at = NEVER;
            self.set(volume.key, volume.level.to_string());
            write_volume_mirror(&self.store, volume.level);
        }
        if now >= self.levels.persist_brightness_at.get() {
            self.levels.persist_brightness_at.set(NEVER);
            if let Some(level) = self.levels.pending_brightness.take() {
                let level = level.to_string();
                if !self.is(KEY_NANO_BRIGHTNESS, &level) {
                    self.set(KEY_NANO_BRIGHTNESS, level);
                }
            }
        }
    }
}
