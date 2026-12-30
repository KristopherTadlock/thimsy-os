// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Sounds (SESSION-POWER; FEATURE-GAPS S-24; DECISIONS.md CU-SESSION-POWER): Settings > Sound Settings' Charging Sounds
//! and Screen Lock Sounds, the Android system sounds Nano mode keeps.
//!
//!   charging  outside power goes from out to in (a power_supply uevent): charging.wav, when
//!             persist.thimsy.sound.charging is not "0" (Nano's Charging Sounds row, Android's secure
//!             charging_sounds_enabled; unset is on, as on Android). Not on the charge screen (sys.thimsy.charge.state
//!             "charging" or "poweroff", modules/charge.rs): Android's off-mode charger plays no sound on a re-plug
//!             (CU-CHARGE-SCREEN-8, CU-PARITY-12-4).
//!   lock      before the device sleeps: lock.wav (waited for, under a second, so it is heard before the suspend);
//!             after the wake, once the screen is lit: unlock.wav. Neither while the screen is kept dark (PlugWake's
//!             dark wake and the sleep again after it). When persist.thimsy.sound.lock is not "0" (Screen Lock Sounds,
//!             Android's system lockscreen_sounds_enabled; unset is on, as Nano's row and Android read it).
//!
//! Each needs its feature marker (/usr/share/thimsy/features/charging-sounds, lock-sounds), which also shows the
//! Settings row (Cap::ChargingSounds, Cap::LockSounds), and its sound file in /usr/share/thimsy/sounds. The lock-sounds
//! marker is not installed: Android's Nano mode plays no lock sounds (no keyguard, no SystemUI; parity-12, DECISIONS
//! CU-PARITY-12), so nothing plays and the row stays hidden (Android's row shows and does nothing until nano-144 hides
//! it, PARITY PA-237). The lock code stays dormant behind its marker. A doze runs no module step, so it plays no lock
//! sound.
//!
//! Sounds play with aplay on ALSA's "default" (the dmix), with the ALSA_CARD Nano was given (read from Nano's
//! environment at its start), so they mix with Nano's and a game's sound.

use std::collections::BTreeSet;

use thimsy_base::uevent::Uevent;

use super::{battery, charge};
use crate::core::Ms;
use crate::core::module::{Context, Declarations, Env, Module, SleepPhase, SpawnSpec};
use crate::io::proc::run_wait;

pub fn make() -> Box<dyn Module> {
    Box::new(Sounds::default())
}

pub const SOUNDS_DIR: &str = "/usr/share/thimsy/sounds";
pub const FEATURES_DIR: &str = "/usr/share/thimsy/features";
pub const CHARGING_KEY: &str = "persist.thimsy.sound.charging";
pub const LOCK_KEY: &str = "persist.thimsy.sound.lock";

/// The lock sound is waited for before the suspend, at most this long (a sleep step stays under a second,
/// core/module.rs). AOSP's Lock sound lasts about 0.3 s.
const LOCK_WAIT: Ms = 900;

/// Whether a sound is on, from its marker and its key's value (empty when unset).
pub fn sound_on(marker: bool, value: &[u8]) -> bool {
    marker && value != b"0"
}

#[derive(Default)]
struct Sounds {
    /// Nano's ALSA card
    card: Vec<u8>,
    /// Outside power
    online: bool,
    missing_logged: BTreeSet<&'static str>,
}

fn outside_power(ctx: &Context) -> bool {
    battery::read_supplies(ctx.sysfs()).external_power
}

fn is_on(ctx: &Context, marker: &str, key: &str) -> bool {
    let marker = ctx.sysfs().exists(format!("{FEATURES_DIR}/{marker}"));
    sound_on(marker, &ctx.value(key))
}

impl Sounds {
    fn play(&mut self, ctx: &Context, file: &'static str, wait: bool) {
        let path = format!("{SOUNDS_DIR}/{file}");
        if !ctx.sysfs().exists(&path) {
            if self.missing_logged.insert(file) {
                ctx.log(format!("no {path}: nothing played"));
            }
            return;
        }
        let words = ["-q", "-D", "default"].map(Vec::from);
        let argv = [ctx.tool("aplay")].into_iter().chain(words);
        let mut spec = SpawnSpec::new(argv.chain([ctx.path(&path)]));
        spec.env.push([b"ALSA_CARD=", &self.card[..]].concat());
        if !wait {
            if ctx.spawn(spec).is_none() {
                ctx.log(format!("cannot play {path}"));
            }
            return;
        }
        // Before the suspend: heard first. The session's thread waits, under a second.
        spec.log_file = ctx.path("/run/thimsy/log/session-tools.log");
        // Context::spawn adds the root for the programs the session starts; run_wait does not.
        let root = ctx.sysfs().root();
        if !root.is_empty() {
            spec.env.push([b"THIMSY_ROOT=", root].concat());
        }
        let (code, why) = run_wait(&spec, LOCK_WAIT);
        if code < 0 {
            let why = why.unwrap_or_default();
            ctx.log(format!("cannot play {path}: {why}"));
        }
    }
}

impl Module for Sounds {
    fn name(&self) -> &'static str {
        "Sounds"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .uevents("power_supply")
            // After Nano hears of the sleep, before the game stops (rank::STOP_GAME).
            .sleep_step(SleepPhase::PreSuspend, 150, "lock")
            // After the backlight is back (rank::WAKE_BACKLIGHT).
            .sleep_step(SleepPhase::PostWake, 250, "unlock");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        let card = ctx.device()["audio"]["card_index"].as_int();
        self.card = card.unwrap_or(0).to_string().into();
        self.online = outside_power(ctx);
        true
    }

    /// Nano's card is the session's choice at each start (Sound card, session.md): the sounds use it too, since one
    /// dmix serves one card.
    fn nano_environment(&mut self, _ctx: &Context, env: &mut Env) {
        let card = env.get("ALSA_CARD");
        if !card.is_empty() {
            self.card = card.to_vec();
        }
    }

    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        let online = outside_power(ctx);
        let plugged = online && !self.online;
        self.online = online;
        if !plugged {
            return;
        }
        // Android's off-mode charger plays no sound on a re-plug (CU-CHARGE-SCREEN-8, CU-PARITY-12-4): nor does the
        // charge screen here, nor the power-off after it.
        let state = ctx.value(charge::STATE_KEY);
        if state == b"charging" || state == b"poweroff" {
            return;
        }
        if is_on(ctx, "charging-sounds", CHARGING_KEY) {
            self.play(ctx, "charging.wav", false);
        }
    }

    fn on_sleep_step(&mut self, ctx: &Context, phase: SleepPhase, _id: &str) {
        // A dark screen plays neither: a wake PlugWake kept dark is no unlock, and the sleep again after it is no lock
        // (the screen stays dark from keep_screen_off until a lit wake).
        if ctx.screen_kept_off() || !is_on(ctx, "lock-sounds", LOCK_KEY) {
            return;
        }
        match phase {
            SleepPhase::PreSuspend => self.play(ctx, "lock.wav", true),
            SleepPhase::PostWake => self.play(ctx, "unlock.wav", false),
        }
    }
}
