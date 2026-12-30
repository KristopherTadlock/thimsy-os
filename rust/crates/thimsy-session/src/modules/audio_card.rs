// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The AudioCard module (AUDIO-ROUTE; FEATURE-GAPS D-8; DECISIONS.md CU-AUDIO-ROUTE): the sound card follows External
//! Display > Audio Output and the dock while the system runs, not only at Nano's start.
//!
//!   - It chooses the card again (core/audio_route.rs, the same rule as the session's at Nano's start) when
//!     persist.gammaos.display.audio, sys.thimsy.display.docked, sys.gammaos.display.main_now (Dual Screen's main
//!     screen) or sys.thimsy.audio.a2dp (AUDIO-BT: thimsy-btaudio's "a Bluetooth sink is connected") changes, and 300
//!     ms after a drm or sound uevent (a connector plugged in, an HDMI sound card registering), and publishes it as
//!     sys.thimsy.audio.card whenever it changes. Nano's AudioAlsa and the routing PCM read that key.
//!   - Each game gets ALSA_CARD from it, chosen again at the launch: this contribution is the game's one source of
//!     ALSA_CARD (session.md, "Shared runtime keys"). So a change made in the menu reaches the next game.
//!   - Nano and each game get THIMSY_AUDIO_ROUTE, which /etc/alsa/conf.d/20-route.conf reads: "live" ends "default" in
//!     the routing PCM, which moves an open stream to the new card; "launch" ends it in the card's own dmix, chosen
//!     when the stream opens. persist.thimsy.audio.route picks it ("live" unless it says "launch"), and a program whose
//!     ABI has no routing plugin on the image gets "launch".
//!   - While sys.thimsy.audio.a2dp says "1" it also chooses again every 5 s, so a thimsy-btaudio that died (its key
//!     left at "1") sends the sound back to the wired card (CU-AUDIO-BT-5).
//!
//! Nothing runs per frame: the module wakes on those key changes and uevents only, and on the 5 s check while a
//! Bluetooth sink is said to be connected.

use thimsy_base::show;
use thimsy_base::uevent::Uevent;

use crate::core::Ms;
use crate::core::audio_route::*;
use crate::core::dual_screen::KEY_DISPLAY_MAIN_NOW;
use crate::core::module::{Context, Declarations, Env, GameInfo, Module};

const SETTLE_TIMER: i32 = 1;
/// A connector's change and a sound card's registration each come as a burst of uevents (the card, its controls, its
/// PCMs): the card is chosen again once the burst is over.
const SETTLE_MS: Ms = 300;
/// AUDIO-BT: a forwarder that dies leaves sys.thimsy.audio.a2dp at "1" and changes nothing the module watches. While
/// that key says "1" the card is chosen again every 5 s, so a dead forwarder sends the sound back to the wired card
/// (and a restarted one takes it again). The timer runs only then.
const BT_CHECK_TIMER: i32 = 2;
const BT_CHECK_MS: Ms = 5000;

pub fn make() -> Box<dyn Module> {
    Box::new(AudioCard::default())
}

#[derive(Default)]
struct AudioCard {
    cards: AudioCards,
}

impl AudioCard {
    /// Chooses the card and writes sys.thimsy.audio.card when it differs from the key's value. Arms the forwarder check
    /// while a sink is said to be connected on a device with a Bluetooth card, and cancels it otherwise.
    fn publish(&self, ctx: &Context, trigger: &str) -> AudioRoute {
        let facts = read_audio_facts(ctx.store(), ctx.sysfs(), &self.cards);
        let route = choose_audio_route(&self.cards, &facts);
        if facts.bt_sink && self.cards.bt.is_some() {
            ctx.set_timer_in(BT_CHECK_TIMER, BT_CHECK_MS);
        } else {
            ctx.cancel_timer(BT_CHECK_TIMER);
        }
        let card = &route.card;
        if ctx.value(KEY_AUDIO_CARD) != card.as_bytes() {
            if ctx.store().set(KEY_AUDIO_CARD.as_bytes(), card.as_bytes()).is_ok() {
                ctx.log(format!("card {card} ({}), after {trigger}", route.why));
            } else {
                ctx.log(format!("cannot write {KEY_AUDIO_CARD}={card}"));
            }
            if !routable_card(card) {
                // 20-route.conf has a dmix key for cards 0 to 7 only: "default" fails on another.
                ctx.log(format!(
                    "card {card} is past card {MAX_ROUTE_CARD}, which /etc/alsa/conf.d/20-route.conf serves: no sound"
                ));
            }
        }
        route
    }
}

/// The value of THIMSY_AUDIO_ROUTE for a program of this ABI.
fn mode_for(ctx: &Context, abi: &[u8]) -> &'static str {
    let plugin = ctx.sysfs().exists(route_plugin_for(abi));
    RouteMode::from_value(&ctx.value(KEY_AUDIO_ROUTE_MODE))
        .effective(plugin)
        .name()
}

impl Module for AudioCard {
    fn name(&self) -> &'static str {
        "AudioCard"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .watch(KEY_DISPLAY_AUDIO)
            .watch(KEY_DISPLAY_DOCKED)
            .watch(KEY_DISPLAY_MAIN_NOW)
            .watch(KEY_AUDIO_ROUTE_MODE)
            .watch(KEY_BT_AUDIO)
            .uevents("drm")
            .uevents("sound");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.cards = AudioCards::from_device(ctx.device());
        self.publish(ctx, "the session started");
        ctx.log(format!(
            "route mode {} for aarch64 programs, {} for armhf ones",
            mode_for(ctx, b"aarch64"),
            mode_for(ctx, b"armhf")
        ));
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        if key == KEY_AUDIO_ROUTE_MODE {
            // Read at each Nano start and each launch (the environment): a running program keeps its mode.
            ctx.log(format!(
                "route mode '{}' asked: from Nano's next start and the next launch",
                show(value)
            ));
            return;
        }
        self.publish(ctx, &format!("{key} changed"));
    }

    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        ctx.set_timer_in(SETTLE_TIMER, SETTLE_MS);
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        match id {
            SETTLE_TIMER => self.publish(ctx, "a drm or sound uevent"),
            _ => self.publish(ctx, "the Bluetooth forwarder check"),
        };
    }

    /// Nano's ALSA_CARD stays the session's (the same rule, read at the same moment); this adds the mode.
    fn nano_environment(&mut self, ctx: &Context, env: &mut Env) {
        self.publish(ctx, "Nano starts");
        env.set(ENV_AUDIO_ROUTE, mode_for(ctx, b"aarch64"));
    }

    /// Chosen again at the launch, so the game gets the card of this moment (AUD-NEXT).
    fn game_environment(&mut self, ctx: &Context, game: &GameInfo, env: &mut Env) {
        let route = self.publish(ctx, "a game starts");
        env.set("ALSA_CARD", route.card);
        env.set(ENV_AUDIO_ROUTE, mode_for(ctx, &game.abi));
    }
}
