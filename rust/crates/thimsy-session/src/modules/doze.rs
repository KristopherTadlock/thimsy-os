// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Doze (DOZE's docked doze; W40-D7d; DECISIONS.md CU-W40-D7-4; controls.md Q9): docked to a TV on outside power, a
//! sleep is a doze, so a controller's button can wake the device, as nano-144's DockWake does (OWNER_DECISIONS_43
//! fix-nanousb-5, fix-nanousb-6 and fix-review3-1, written again from their text: "when docked, any controller input or
//! the power button wakes it"; on battery or undocked nothing changes). I5: no code from Nano.
//!
//!   - docked: a TV or monitor reads connected (DisplayRoute's sys.thimsy.display.hdmi, or .docked), as nano-144's
//!     dockedNow() is a USB-C dock or a DisplayPort monitor, whatever the display mode;
//!   - while docked on outside power, the module holds a doze (its doze reason), as nano-144's nano_dock wakelock keeps
//!     the SoC up: the screen goes off and the game stops, nothing suspends. Undocking or unplugging while dozing lets
//!     the doze go, and the sleep completes (the suspend);
//!   - while the device dozes for it, sys.thimsy.dock.idle is "1" (else "0"): padd arms its dock wake on it while a
//!     game is in front and at the home, except while Nano's own sleep loop holds the screen off
//!     (sys.gammaos.nano.screenoff), which wakes on a button through its Dock seam (nano/platform/seams/Dock.h);
//!   - its request "wake" ends the doze with the screen on (Context::wake_screen), as the power key does. padd asks it
//!     for a button under a game and at the home; Nano's sys.gammaos.nano.dowake asks it from its own sleep loop
//!     (controlkeys.d/dock-wake.inc). Outside a doze it does nothing and answers ok.
//!
//! nano-144 also wakes a sleeping Cube when a monitor or dock is plugged in. Linux cannot: undocked, the device
//! suspends, and a TV's hot-plug is not a wakeup source here (a Phase 0 check per family). device.json power.dock_wake
//! false turns the module off.

use thimsy_base::padd::{DOCK_IDLE_KEY, DOCK_WAKE_VERB, POWER_STATE_KEY};
use thimsy_base::uevent::Uevent;

use super::battery::read_supplies;
use crate::core::audio_route::KEY_DISPLAY_DOCKED;
use crate::core::display_route::KEY_DISPLAY_HDMI;
use crate::core::module::{Context, Declarations, Module, Request};

pub fn make() -> Box<dyn Module> {
    Box::new(Doze::default())
}

/// What the rule goes by.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Dock {
    /// a TV or monitor is connected
    pub docked: bool,
    /// outside power
    pub powered: bool,
    /// the session's sys.thimsy.power.state is "sleeping"
    pub sleeping: bool,
}

impl Dock {
    pub fn holds(self) -> bool {
        self.docked && self.powered
    }

    pub fn idle(self) -> bool {
        self.sleeping && self.holds()
    }
}

#[derive(Default)]
struct Doze {
    off: bool,
    dock: Dock,
    holding: bool,
    published: bool,
}

impl Doze {
    fn read_keys(&mut self, ctx: &Context) {
        let says = |key, value: &str| ctx.value(key) == value.as_bytes();
        self.dock.docked = says(KEY_DISPLAY_HDMI, "1") || says(KEY_DISPLAY_DOCKED, "1");
        self.dock.sleeping = says(POWER_STATE_KEY, "sleeping");
    }

    fn update(&mut self, ctx: &Context) {
        let holding = !self.off && self.dock.holds();
        if holding != self.holding {
            self.holding = holding;
            ctx.log(match self.dock.docked {
                _ if holding => {
                    "docked on outside power: a sleep dozes, so a controller's button can wake it"
                }
                true => "on battery: a sleep suspends",
                false => "undocked: a sleep suspends",
            });
            ctx.doze_reason_changed(); // a doze held only for the dock ends in the suspend
        }
        if self.published != (self.holding && self.dock.sleeping) {
            self.publish(ctx);
        }
    }

    fn publish(&mut self, ctx: &Context) {
        self.published = self.holding && self.dock.sleeping;
        let idle = if self.published { "1" } else { "0" };
        ctx.set(DOCK_IDLE_KEY, idle);
    }
}

impl Module for Doze {
    fn name(&self) -> &'static str {
        "Doze"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb(DOCK_WAKE_VERB)
            .uevents("power_supply")
            .watch(KEY_DISPLAY_HDMI)
            .watch(KEY_DISPLAY_DOCKED)
            .watch(POWER_STATE_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.off = !ctx.device()["power"]["dock_wake"].as_bool(true);
        if self.off {
            ctx.log("off (device.json power.dock_wake is false)");
        }
        self.dock.powered = read_supplies(ctx.sysfs()).external_power;
        self.read_keys(ctx);
        self.holding = !self.off && self.dock.holds();
        self.publish(ctx);
        true
    }

    fn on_key_changed(&mut self, ctx: &Context, _key: &str, _value: &[u8]) {
        self.read_keys(ctx);
        self.update(ctx);
    }

    fn on_uevent(&mut self, ctx: &Context, _event: &Uevent) {
        self.dock.powered = read_supplies(ctx.sysfs()).external_power;
        self.update(ctx);
    }

    fn doze_reason(&mut self, _ctx: &Context) -> Option<String> {
        self.holding
            .then(|| "docked on outside power: a controller's button wakes it".into())
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Option<String> {
        if !request.arg.is_empty() {
            return Some("error:wake takes no argument".into());
        }
        // Awake already: nothing to end.
        if self.dock.sleeping {
            ctx.log("a controller's button: the screen comes on");
            ctx.wake_screen("a controller's button while docked");
        }
        Some("ok".into())
    }
}
