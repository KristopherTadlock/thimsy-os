// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Docked output (FEATURE-GAPS D-2, D-10; DECISIONS.md CU-DISP-OUT; linux/docs/session.md "Docked output"): where Nano
//! shows, decided by the session and published for Nano, the sound card choice (audio_route.rs) and the game's launch.
//! Pure: the DisplayRoute module (modules/display_route.rs) reads the connectors, the keys and device.json and passes
//! them in.
//!
//! The rule, Android's Docked mode written again from its documented behaviour (dual_screen_plan.md, OWNER_DECISIONS_44
//! docknotice2; I5: no code from Nano):
//!   - docked while persist.gammaos.display.mode is docked (unset, or any value but "dual" and "mirror", as Android's
//!     LogicalDisplayMapper reads it) and an output device.json lists (outputs.external, in its order) reads
//!     "connected" in /sys/class/drm/card<N>-<name>/status;
//!   - docked, Nano shows on that output alone, the panel off; while Nano asks for the panel for a dock notice
//!     (sys.thimsy.display.panel_notice "1"), on the panel instead, still docked (Android keeps the mode Docked and
//!     arranges the screens as mirror mode for the notice);
//!   - arranged as Dual Screen (the DualScreen module's sys.gammaos.display.main_now, dual_screen.rs), on the main
//!     screen: the listed output when it is "monitor", the panel when it is "panel", never docked; the second screen is
//!     the DualScreen module's sys.thimsy.display.second (DUAL-1b2);
//!   - else on the panel ("panel"). Mirror is not done on Linux yet (MIRROR): its row is hidden, and a "mirror", or a
//!     "dual" while the screens are not arranged as Dual Screen (CU-DISP-OUT-2), carried over from an Android settings
//!     file leaves Nano on the panel, as the brief has it.
//!
//! What the module publishes: sys.thimsy.display.docked ("1" or "0"), .output (the connector name or "panel"), .hdmi
//! ("1" while any HDMI connector reads connected, listed or not) and .external ("1" when device.json lists an output:
//! Nano's Cap::ExternalDisplay).

use std::collections::BTreeSet;

use thimsy_base::show;

use super::Ms;
use super::dual_screen::{MAIN_MONITOR, MAIN_PANEL};

pub const KEY_DISPLAY_MODE: &str = "persist.gammaos.display.mode";
pub const KEY_DISPLAY_OUTPUT: &str = "sys.thimsy.display.output";
pub const KEY_DISPLAY_HDMI: &str = "sys.thimsy.display.hdmi";
pub const KEY_DISPLAY_EXTERNAL: &str = "sys.thimsy.display.external";
/// The DRM facts alone, for Nano's ghost-on-wake rule (NanoDockState.h, SYNC54 slice 6): the listed outputs whose
/// connector reads connected, comma-joined in device.json's order, "-" for none (an empty value is "not published").
/// The session supplies facts; Nano judges whether a monitor it still names is a ghost.
pub const KEY_DISPLAY_CONNECTED: &str = "sys.thimsy.display.connected";
/// Written by Nano (its Linux Display): what it shows on now (for the log and the tests), and its ask for the panel.
pub const KEY_DISPLAY_SHOWN: &str = "sys.thimsy.display.shown";
pub const KEY_DISPLAY_PANEL_NOTICE: &str = "sys.thimsy.display.panel_notice";
pub const DISPLAY_PANEL: &str = "panel";

/// The time a hotplug is left to settle before the connectors are read: dw-hdmi's hot-plug line bounces as a plug goes
/// in, and a TV takes a moment to answer. device.json's outputs.settle_ms replaces it. TODO(Phase 0, DISP-OUT): measure
/// on each ARC (udevadm monitor -k -s drm while plugging a TV: the HOTPLUG uevents' spacing, and when status first
/// reads connected).
pub const DISPLAY_SETTLE_MS: Ms = 1000;

/// What the module read.
#[derive(Clone, Debug, Default)]
pub struct DisplayFacts {
    /// persist.gammaos.display.mode
    pub mode: Vec<u8>,
    /// The connectors of device.json's outputs, in its order: "HDMI-A-1", without "card<N>-"
    pub listed: Vec<String>,
    /// The connectors of /sys/class/drm that read connected
    pub connected: BTreeSet<String>,
    /// sys.thimsy.display.panel_notice is "1"
    pub panel_notice: bool,
    /// sys.gammaos.display.main_now: "monitor", "panel" or empty
    pub dual_main: Vec<u8>,
}

#[derive(Clone, Debug)]
pub struct DisplayRoute {
    pub docked: bool,
    /// A connector name, or "panel"
    pub output: Vec<u8>,
    pub hdmi: bool,
    pub external: bool,
    /// The facts: listed outputs reading connected
    pub connected_listed: Vec<String>,
    /// One line for the session's log
    pub why: String,
}

/// The mode is docked: anything but "dual" and "mirror" (compared as stored, as Android does).
pub fn display_mode_docked(mode: &[u8]) -> bool {
    !matches!(mode, b"dual" | b"mirror")
}

/// A /sys/class/drm entry's connector name: "card0-HDMI-A-1" gives "HDMI-A-1"; None for an entry that is no connector
/// ("card0", "renderD128", "version").
pub fn drm_connector_of_entry(entry: &[u8]) -> Option<&[u8]> {
    let card = entry.strip_prefix(b"card")?;
    let dash = card.iter().position(|c| !c.is_ascii_digit())?;
    let name = card[dash..].strip_prefix(b"-")?;
    (dash > 0 && !name.is_empty()).then_some(name)
}

/// An HDMI connector's name ("HDMI-A-1", "HDMI-B-1").
pub fn is_hdmi_connector_name(name: &str) -> bool {
    name.starts_with("HDMI-")
}

pub fn choose_display_route(facts: &DisplayFacts) -> DisplayRoute {
    let connected = facts
        .listed
        .iter()
        .filter(|name| facts.connected.contains(*name));
    let mut route = DisplayRoute {
        docked: false,
        output: DISPLAY_PANEL.into(),
        hdmi: facts.connected.iter().any(|c| is_hdmi_connector_name(c)),
        external: !facts.listed.is_empty(),
        connected_listed: connected.cloned().collect(),
        why: String::new(),
    };
    let Some(monitor) = route.connected_listed.first().cloned() else {
        route.why = if route.external {
            "no listed output is connected".into()
        } else {
            "device.json lists no output".into()
        };
        return route;
    };
    let main_is = |screen: &str| facts.dual_main == screen.as_bytes();
    if facts.mode == b"dual" && main_is(MAIN_MONITOR) {
        route.why = format!("dual screen: {monitor} is the main screen");
        route.output = monitor.into();
        return route;
    }
    if facts.mode == b"dual" && main_is(MAIN_PANEL) {
        route.why = "dual screen: the panel is the main screen".into();
        return route;
    }
    if !display_mode_docked(&facts.mode) {
        route.why = format!(
            "{monitor} is connected, but the mode is {} (not done on Linux yet): the panel",
            show(&facts.mode)
        );
        return route;
    }
    route.docked = true;
    route.why = format!("docked on {monitor}");
    if facts.panel_notice {
        route.why += ", the panel lit for a dock notice";
    } else {
        route.output = monitor.into();
    }
    route
}
