// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Docked output: the rule (FEATURE-GAPS D-2, D-10; DECISIONS.md CU-DISP-OUT). modules/tests/display_route.rs has the
//! module's tests.

use std::collections::BTreeSet;

use crate::core::display_route::*;

fn names(names: &[&str]) -> BTreeSet<String> {
    names.iter().map(|name| (*name).to_owned()).collect()
}

fn arc_facts(hdmi: bool) -> DisplayFacts {
    let connected: &[&str] = if hdmi {
        &["DSI-1", "HDMI-A-1"]
    } else {
        &["DSI-1"]
    };
    DisplayFacts {
        listed: vec!["HDMI-A-1".into()],
        connected: names(connected),
        ..DisplayFacts::default()
    }
}

#[test]
fn docked_on_a_connected_listed_output() {
    let route = choose_display_route(&arc_facts(true));
    assert!(route.docked);
    assert_eq!(route.output, b"HDMI-A-1");
    assert!(route.hdmi);
    assert!(route.external);
    assert!(route.why.contains("docked on HDMI-A-1"));
}

#[test]
fn no_monitor_the_panel() {
    let route = choose_display_route(&arc_facts(false));
    assert!(!route.docked);
    assert_eq!(route.output, b"panel");
    assert!(!route.hdmi);
    assert!(route.external);
    assert!(route.why.contains("no listed output"));
}

#[test]
fn the_mode_as_android_reads_it() {
    let in_mode = |mode: &str| {
        choose_display_route(&DisplayFacts {
            mode: mode.into(),
            ..arc_facts(true)
        })
    };
    // Unset, empty, docked and anything unknown are Docked.
    for mode in ["", "docked", "Docked", "tv", " dual"] {
        assert!(in_mode(mode).docked, "{mode}");
    }
    // Mirror is not done on Linux yet, nor Dual Screen while the screens are not arranged so: the panel, the monitor
    // left dark.
    for mode in ["dual", "mirror"] {
        let route = in_mode(mode);
        assert!(!route.docked, "{mode}");
        assert_eq!(route.output, b"panel", "{mode}");
        assert!(route.hdmi, "{mode}");
        assert!(route.why.contains(mode), "{}", route.why);
    }
}

/// Arranged as Dual Screen (the DualScreen module's main_now): Nano's output is the main screen, never docked; the
/// second screen is the DualScreen module's key (DUAL-1b2).
#[test]
fn dual_screen_shows_on_the_main_screen() {
    let route = |mode: &str, main: &str, hdmi| {
        choose_display_route(&DisplayFacts {
            mode: mode.into(),
            dual_main: main.into(),
            ..arc_facts(hdmi)
        })
    };
    let monitor = route("dual", "monitor", true);
    assert!(!monitor.docked);
    assert_eq!(monitor.output, b"HDMI-A-1");
    assert_eq!(monitor.why, "dual screen: HDMI-A-1 is the main screen");
    let panel = route("dual", "panel", true);
    assert!(!panel.docked);
    assert_eq!(panel.output, b"panel");
    assert_eq!(panel.why, "dual screen: the panel is the main screen");
    // A main_now left from Dual Screen does nothing in another mode, nor with the monitor unplugged.
    assert_eq!(route("mirror", "monitor", true).output, b"panel");
    assert_eq!(route("dual", "monitor", false).output, b"panel");
    // Docked: main_now is not read.
    assert_eq!(route("", "panel", true).output, b"HDMI-A-1");
}

#[test]
fn only_listed_outputs_dock() {
    // A monitor on a device whose device.json lists none.
    let mut facts = DisplayFacts {
        connected: names(&["HDMI-A-1"]),
        ..DisplayFacts::default()
    };
    let route = choose_display_route(&facts);
    assert!(!route.docked);
    assert_eq!(route.output, b"panel");
    // The fact is published all the same.
    assert!(route.hdmi);
    assert!(!route.external);
    // A listed output that the card does not have.
    facts.listed.push("HDMI-A-2".into());
    let route = choose_display_route(&facts);
    assert!(!route.docked);
    assert!(route.external);
}

#[test]
fn the_first_connected_in_device_json_order() {
    let mut facts = DisplayFacts {
        listed: vec!["DP-1".into(), "HDMI-A-1".into()],
        connected: names(&["HDMI-A-1"]),
        ..DisplayFacts::default()
    };
    assert_eq!(choose_display_route(&facts).output, b"HDMI-A-1");
    facts.connected.insert("DP-1".into());
    let route = choose_display_route(&facts);
    assert_eq!(route.output, b"DP-1");
    // HDMI-A-1 is still connected.
    assert!(route.hdmi);
}

#[test]
fn connected_listed_is_the_facts_in_device_json_order() {
    // A panel is not a listed output.
    let mut facts = DisplayFacts {
        listed: vec!["DP-1".into(), "HDMI-A-1".into()],
        connected: names(&["DP-1", "DSI-1", "HDMI-A-1"]),
        ..DisplayFacts::default()
    };
    let route = choose_display_route(&facts);
    assert_eq!(route.connected_listed, ["DP-1", "HDMI-A-1"]);
    facts.connected.remove("DP-1");
    let route = choose_display_route(&facts);
    assert_eq!(route.connected_listed, ["HDMI-A-1"]);
}

#[test]
fn the_panel_for_a_dock_notice() {
    let asked = |hdmi| {
        choose_display_route(&DisplayFacts {
            panel_notice: true,
            ..arc_facts(hdmi)
        })
    };
    // Still Docked, as Android keeps the mode.
    assert!(asked(true).docked);
    assert_eq!(asked(true).output, b"panel");
    // No monitor, or not docked: the ask changes nothing.
    assert!(!asked(false).docked);
}

#[test]
fn connector_entries() {
    for (entry, name) in [
        ("card0-HDMI-A-1", Some("HDMI-A-1")),
        ("card12-DSI-1", Some("DSI-1")),
        ("card0", None),
        ("card0-", None),
        ("renderD128", None),
        ("version", None),
        ("cardX-HDMI-A-1", None),
    ] {
        let of = drm_connector_of_entry(entry.as_bytes());
        assert_eq!(of, name.map(str::as_bytes), "{entry}");
    }
    assert!(is_hdmi_connector_name("HDMI-A-1"));
    assert!(is_hdmi_connector_name("HDMI-B-1"));
    assert!(!is_hdmi_connector_name("DP-1"));
    assert!(!is_hdmi_connector_name("DSI-1"));
}
