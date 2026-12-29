// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The HDMI unplug during a docked game (docs/linux/overlay.md section 8, "HDMI is unplugged during a docked game").
//!
//! The game owns the display it was launched on, so when that output is an external one and it is disconnected, the stage
//! runs the close ladder after a delay (2 s) without it connected, and the session brings the home back on the panel. A
//! reconnect within the 2 s cancels it (a loose cable, a monitor that renegotiates). A plug during a game changes nothing
//! in v1. A launch on the panel (DSI, eDP, LVDS, DPI) is never watched, so the stage opens no uevent socket for it. A game
//! kept behind the home (Keep Running) is on no screen: the watch is off until its unpark, which names the screen it
//! comes back on, the panel or a TV, and sets the watch by it (reset).

use super::{Ms, NEVER};

/// The kernel's connector type names (drm_connector.c, drm_connector_enum_list) that a user plugs a monitor or TV into,
/// each followed by "-<n>" in the connector's name.
const EXTERNAL: [&str; 13] = [
    "HDMI-A-",
    "HDMI-B-",
    "DP-",
    "DVI-I-",
    "DVI-D-",
    "DVI-A-",
    "VGA-",
    "Composite-",
    "SVIDEO-",
    "Component-",
    "DIN-",
    "TV-",
    "USB-",
];

/// HDMI-A-1, DP-1, DVI-D-1, VGA-1, ... (not eDP, DSI, LVDS, DPI, SPI or Unknown).
pub fn is_external_connector(name: &[u8]) -> bool {
    EXTERNAL.iter().any(|kind| {
        name.strip_prefix(kind.as_bytes())
            .is_some_and(|number| !number.is_empty())
    })
}

pub struct UnplugWatch {
    enabled: bool,
    delay: Ms,
    deadline: Ms,
    fired: bool,
}

impl UnplugWatch {
    pub fn new(enabled: bool, delay: Ms) -> Self {
        Self {
            enabled,
            delay,
            deadline: NEVER,
            fired: false,
        }
    }

    pub fn reset(&mut self, enabled: bool) {
        *self = Self::new(enabled, self.delay);
    }

    /// The output's state, read at start and at each drm uevent.
    pub fn changed(&mut self, now: Ms, connected: bool) {
        if !self.enabled || self.fired {
            return;
        }
        if connected {
            self.deadline = NEVER;
        } else if self.deadline == NEVER {
            self.deadline = now + self.delay;
        }
    }

    /// True once, when the output has been gone for the delay.
    pub fn fire(&mut self, now: Ms) -> bool {
        if !self.enabled || self.fired || now < self.deadline {
            return false;
        }
        self.fired = true;
        self.deadline = NEVER;
        true
    }

    pub fn next_deadline(&self) -> Ms {
        self.deadline
    }
}
