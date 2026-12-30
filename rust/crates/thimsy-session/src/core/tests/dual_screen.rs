// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! DUAL-1: the rule of Dual Screen, of two built-in panels, and Main Screen's commands. modules/tests/dual_screen.rs
//! has the module's tests.

use crate::core::dual_screen::*;

fn facts() -> DualFacts {
    DualFacts {
        mode: b"dual".to_vec(),
        leases_work: true,
        nano_two_screens: true,
        listed: vec!["HDMI-A-1".into()],
        connected: ["DSI-1".into(), "HDMI-A-1".into()].into(),
        ..DualFacts::default()
    }
}

fn screens(main: &str, second: &str) -> Option<Screens> {
    Some(Screens {
        main: main.into(),
        second: second.into(),
    })
}

#[test]
fn monitor_is_the_main_screen_by_default() {
    let a = choose_dual_arrangement(&facts());
    assert!(a.cap);
    assert_eq!(a.screens, screens("HDMI-A-1", "DSI-1"));
    assert_eq!(a.main_now(), "monitor");
}

#[test]
fn the_panel_as_the_main_screen() {
    let mut f = facts();
    f.main = b"panel".to_vec();
    let a = choose_dual_arrangement(&f);
    assert_eq!(a.screens, screens("DSI-1", "HDMI-A-1"));
    assert_eq!(a.main_now(), "panel");
    // nano-144 reads anything but "panel" as the monitor.
    f.main = b"something else".to_vec();
    assert_eq!(choose_dual_arrangement(&f).main_now(), "monitor");
}

#[test]
fn the_capability_needs_leases_an_output_and_nano() {
    let mut f = facts();
    f.leases_work = false;
    assert!(!choose_dual_arrangement(&f).cap);
    let mut f = facts();
    f.listed.clear();
    assert!(!choose_dual_arrangement(&f).cap);
    let mut f = facts();
    f.nano_two_screens = false;
    assert!(!choose_dual_arrangement(&f).cap);
    assert!(choose_dual_arrangement(&f).screens.is_none());
    // The capability without the mode: not arranged.
    let mut f = facts();
    f.mode = b"docked".to_vec();
    assert!(choose_dual_arrangement(&f).cap);
    assert!(choose_dual_arrangement(&f).screens.is_none());
    assert_eq!(choose_dual_arrangement(&f).main_now(), "");
}

#[test]
fn both_screens_must_read_connected() {
    let mut f = facts();
    f.connected.remove("HDMI-A-1");
    assert!(choose_dual_arrangement(&f).screens.is_none());
    let mut f = facts();
    f.connected.remove("DSI-1");
    assert!(choose_dual_arrangement(&f).screens.is_none());
    // An HDMI connector is no panel; a second listed output is no panel either.
    let mut f = facts();
    f.connected = ["HDMI-A-1".into(), "DP-1".into()].into();
    f.listed = vec!["HDMI-A-1".into(), "DP-1".into()];
    assert!(choose_dual_arrangement(&f).screens.is_none());
    f.connected.insert("eDP-1".into());
    let a = choose_dual_arrangement(&f);
    assert_eq!(a.screens, screens("HDMI-A-1", "eDP-1"));
}

/// A game keeps the arrangement it started with ([`held_dual_arrangement`]): one can go, no other can come.
#[test]
fn what_stands_while_a_game_runs() {
    let monitor_main = choose_dual_arrangement(&facts());
    let mut f = facts();
    f.main = b"panel".to_vec();
    let panel_main = choose_dual_arrangement(&f);
    let mut f = facts();
    f.connected.remove("HDMI-A-1");
    let unplugged = choose_dual_arrangement(&f);
    assert!(unplugged.screens.is_none());
    let both = facts().connected;

    // Started on one screen, a monitor plugged in since: one screen, the capability stays.
    let a = held_dual_arrangement(&monitor_main, &unplugged, &both);
    assert!(a.cap);
    assert_eq!(a.main_now(), "");
    assert_eq!(a.screens, None);
    // Started on two: they stay, go with the unplug, and are back with the plug.
    assert!(held_dual_arrangement(&monitor_main, &monitor_main, &both) == monitor_main);
    let gone = held_dual_arrangement(&unplugged, &monitor_main, &f.connected);
    assert!(gone.screens.is_none());
    // The main screen chosen anew meanwhile is the next game's.
    assert!(held_dual_arrangement(&panel_main, &monitor_main, &both) == monitor_main);
    // Another arrangement once the game's own screen has gone: neither.
    let neither = held_dual_arrangement(&panel_main, &monitor_main, &f.connected);
    assert!(neither.screens.is_none());
}

#[test]
fn panel_names() {
    for name in ["DSI-1", "eDP-1", "DPI-1", "LVDS-1"] {
        assert!(is_panel_connector_name(name.as_bytes()), "{name}");
    }
    for name in ["HDMI-A-1", "DP-1"] {
        assert!(!is_panel_connector_name(name.as_bytes()), "{name}");
    }
}

// ---- Two built-in panels (DUAL-PANEL-b, CU-DUAL-PANEL-5) ------------------------------------------------------------

fn two_panels() -> DualFacts {
    DualFacts {
        leases_work: true,
        nano_two_screens: true,
        two_panels: true,
        // The RG DS's top panel
        main_panel: b"DSI-2".to_vec(),
        connected: ["DSI-1".into(), "DSI-2".into()].into(),
        ..DualFacts::default()
    }
}

#[test]
fn the_menus_panel_is_the_games_the_other_the_overlays() {
    let p = choose_panel_arrangement(&two_panels(), false);
    assert_eq!(p.screens, screens("DSI-2", "DSI-1"));
    // Not Dual Screen: no capability, no Main Screen.
    let a = choose_dual_arrangement(&two_panels());
    assert!(!a.cap);
    assert!(a.screens.is_none());
}

#[test]
fn what_two_panels_need() {
    let arranged = |f: &DualFacts| choose_panel_arrangement(f, false).screens.is_some();
    let why = |f: &DualFacts| choose_panel_arrangement(f, false).why;
    let mut f = two_panels();
    f.two_panels = false;
    assert!(!arranged(&f));
    let mut f = two_panels();
    // Dual Screen keeps its screens.
    assert!(choose_panel_arrangement(&f, true).screens.is_none());
    f.leases_work = false;
    assert!(!arranged(&f));
    let mut f = two_panels();
    f.main_panel.clear();
    assert_eq!(
        why(&f),
        "panels: Nano has not named the panel its menu is on"
    );
    f.main_panel = b"HDMI-A-1".to_vec();
    assert!(!arranged(&f));
    let mut f = two_panels();
    f.connected.remove("DSI-1");
    assert_eq!(why(&f), "panels: no second built-in panel reads connected");
    let mut f = two_panels();
    f.connected.remove("DSI-2");
    assert!(!arranged(&f));
}

// ---- Main Screen's commands (DUAL-2, CU-DUAL-14) --------------------------------------------------------------------

#[test]
fn parses_nanos_arguments() {
    let parse = |args: &str| parse_main_command(args.as_bytes());
    let on = |panel, game: &str| MainCommand::Try {
        panel,
        game: game.into(),
    };
    assert_eq!(parse("try panel"), on(true, ""));
    assert_eq!(
        parse("try monitor game org.ppsspp.ppsspp"),
        on(false, "org.ppsspp.ppsspp")
    );
    assert_eq!(parse("keep"), MainCommand::Keep);
    assert_eq!(parse("revert"), MainCommand::Revert);
    for bad in ["try", "try hdmi", "try panel gam x", ""] {
        assert_eq!(parse(bad), MainCommand::Bad, "{bad}");
    }
}

#[test]
fn answers_as_system_server() {
    // The answer to a command: arranged, trial open, launch runs, persisted.
    let answer = |command: &str, arranged, trial, launch, persisted: &str| {
        let command = parse_main_command(command.as_bytes());
        answer_main_command(&command, arranged, trial, launch, persisted.as_bytes())
    };
    let (panel, monitor) = ("try panel", "try monitor");
    let a = answer(panel, true, false, false, "");
    assert_eq!(a.answer, "ok");
    assert!(a.trial_starts);
    assert_eq!(a.persist, None);
    // Already the main screen: nothing to try.
    assert!(!answer(panel, true, false, false, "panel").trial_starts);
    // Refusals: a trial running, a game holding the main screen, not arranged.
    assert_eq!(answer(panel, true, true, false, "").answer, "error:trial");
    assert_eq!(answer(panel, true, false, true, "").answer, "error:game");
    assert_eq!(
        answer(monitor, true, false, true, "panel").answer,
        "error:game"
    );
    assert_eq!(answer(panel, false, false, false, "").answer, "error:dual");
    // Keep: the trial's end, kept.
    let a = answer("keep", true, true, false, "");
    assert_eq!(a.answer, "ok");
    assert!(a.trial_ends);
    assert_eq!(a.persist, Some("panel"));
    assert_eq!(answer("keep", true, false, false, "").answer, "error:trial");
    // Revert is never refused.
    let a = answer("revert", false, true, true, "");
    assert_eq!(a.answer, "ok");
    assert!(a.trial_ends);
    // The monitor again: no trial, the kept panel undone.
    let a = answer(monitor, true, false, false, "panel");
    assert_eq!(a.answer, "ok");
    assert!(!a.trial_starts);
    assert_eq!(a.persist, Some("monitor"));
    assert!(answer(monitor, true, true, false, "").trial_ends);
    assert_eq!(
        answer("x", true, false, false, "").answer,
        "error:bad request"
    );
}
