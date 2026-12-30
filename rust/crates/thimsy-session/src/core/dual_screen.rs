// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Dual Screen with a monitor (DUAL-1; DECISIONS.md OQ-LEASES, OQ-MOVES, CU-DUAL): whether the screens are arranged as
//! Dual Screen, which is the main screen, and the capability Nano's Dual Screen Mode row follows. Pure: the DualScreen
//! module (modules/dual_screen.rs) reads the keys, device.json and the connectors and passes them in.
//!
//! The rule, nano-144's (dual_screen_plan.md, dual_screen_43_plan.md section 5) on Linux's terms:
//!   - Cap::DualScreen (sys.thimsy.display.dual "1") while display leases work on this card (the module's probe: it
//!     took the card's master, made a lease and revoked it), device.json lists an output, and Nano can draw its home on
//!     two screens. OQ-LEASES: leases are the Linux way to give the game one screen and the Quick Menu the other, so
//!     without them the row stays hidden.
//!   - The screens are arranged as Dual Screen while the capability holds, persist.gammaos.display.mode is "dual", an
//!     output device.json lists reads connected (the first, in its order) and so does a built-in panel (the first
//!     connected DSI, eDP, LVDS or DPI connector that device.json does not list as an output).
//!   - The main screen, where games run, is the monitor unless persist.gammaos.display.main is "panel" (nano-144's
//!     default "monitor"); the other is the second screen, where the Quick Menu draws over a game.
//!     sys.gammaos.display.main_now names it as Nano's Main Screen row reads it: "monitor" or "panel", empty while the
//!     screens are not arranged as Dual Screen.
//!   - Main Screen (DUAL-2, CU-DUAL-14): nano-144's `cmd display gammaos-main` as the request "dual-main:<args>"
//!     ([`answer_main_command`]). "try panel" makes the built-in screen main for a 15 s trial, "keep" keeps it
//!     (persist.gammaos.display.main "panel"), "revert" or the trial's end gives the monitor back; "try monitor" makes
//!     the monitor main again with no trial. While a launch runs the game holds the main screen's lease, so the main
//!     screen is not changed then ("game", which Nano shows as "Close the game to change the main screen").
//!     sys.gammaos.display.second, which nano-144's system_server sets to the second screen's display id, is "1" while
//!     arranged and "-1" otherwise, so Nano's Main Screen row shows.
//!
//! While a game runs arranged so, the module leases the main screen to the game and the second to the overlay
//! (kms::plan_leases), and gives both back when the launch ends. The arrangement is the launch's until then
//! ([`held_dual_arrangement`]): a monitor that comes meanwhile waits for the game's end.

use std::collections::BTreeSet;

use super::Ms;

/// Nano's Cap::DualScreen (nano/platform/linux/Capabilities.cpp).
pub const KEY_DISPLAY_DUAL: &str = "sys.thimsy.display.dual";
/// The module's probe: "1" leases work on this card, "0" they do not, empty not tried yet (Nano held the card since the
/// session started). For the log, the tests and DUAL-PANEL.
pub const KEY_DISPLAY_LEASES: &str = "sys.thimsy.display.leases";
/// "<main> <second>" (connector names) while a launch holds the two leases, else empty.
pub const KEY_DISPLAY_LEASED: &str = "sys.thimsy.display.leased";
/// nano-144's keys (dual_screen_43_plan.md section 5).
pub const KEY_DISPLAY_MAIN: &str = "persist.gammaos.display.main";
pub const KEY_DISPLAY_MAIN_NOW: &str = "sys.gammaos.display.main_now";
/// The second screen's connector while the screens are arranged as Dual Screen, else empty: Nano's home lights it
/// beside the main screen (DUAL-1b2, CU-DUAL-9; nano/platform/linux/SecondScreenSeam.cpp). The main screen is
/// DisplayRoute's output (display_route.rs, from [`KEY_DISPLAY_MAIN_NOW`]).
pub const KEY_DISPLAY_SECOND: &str = "sys.thimsy.display.second";
/// nano-144's second display id (> 0 while arranged), which Nano's Main Screen row and its signature read
/// (NanoScreenChoice.h dualScreenRowsShown).
pub const KEY_DISPLAY_SECOND_ID: &str = "sys.gammaos.display.second";
/// The trial's time: system_server's (`trial panel 15`), which Nano's Keep This Main Screen? counts down.
pub const MAIN_TRIAL_MS: Ms = 15_000;
/// A device with two built-in panels (DUAL-PANEL-b, CU-DUAL-PANEL-5): the panel Nano lit its menu on (Nano's display
/// writes it at its splash), and the other one while the session has arranged them, which the overlay lights on its
/// lease over a game.
pub const KEY_DISPLAY_PANEL_MAIN: &str = "sys.thimsy.display.panel_main";
pub const KEY_DISPLAY_PANEL_SECOND: &str = "sys.thimsy.display.panel_second";
/// "1" while it has (DUAL-PANEL-b3, CU-DUAL-PANEL-7): Nano's Cap::ControlCenter, the Control Center the overlay draws
/// on the bottom panel over a game.
pub const KEY_DISPLAY_PANELS_SPLIT: &str = "sys.thimsy.display.panels_split";

/// Dual-Stack Display (DUAL-PANEL-c, CU-DUAL-PANEL-8): launch.json's "dual_stack" is "1" for a game on Nano's list
/// (persist.gammaos.dualstack.pkgs). On two panels it gets one lease of both; the hook is told the lower panel by
/// THIMSY_OUTPUT_BELOW (THIMSY_OUTPUT names the top one) and shows the game one screen twice as tall, its top half on
/// the top panel and its bottom half on the other.
pub const LAUNCH_DUAL_STACK: &str = "dual_stack";
pub const ENV_OUTPUT_BELOW: &str = "THIMSY_OUTPUT_BELOW";
pub const MAIN_MONITOR: &str = "monitor";
pub const MAIN_PANEL: &str = "panel";

/// A built-in panel's connector: DSI, eDP, LVDS or DPI (the kernel's names, kms::connector_type_name).
pub fn is_panel_connector_name(name: &[u8]) -> bool {
    let kinds: [&[u8]; 4] = [b"DSI-", b"eDP-", b"LVDS-", b"DPI-"];
    kinds.iter().any(|kind| name.starts_with(kind))
}

#[derive(Clone, Debug, Default)]
pub struct DualFacts {
    /// persist.gammaos.display.mode
    pub mode: Vec<u8>,
    /// The main screen now: persist.gammaos.display.main, or "panel" while Main Screen's trial runs
    pub main: Vec<u8>,
    /// The module's probe
    pub leases_work: bool,
    /// Nano draws its home on two screens (DUAL-1b2)
    pub nano_two_screens: bool,
    /// The connectors of device.json's outputs, in its order
    pub listed: Vec<String>,
    /// The connectors of /sys/class/drm that read connected
    pub connected: BTreeSet<String>,
    /// device.json's panels.count is 2
    pub two_panels: bool,
    /// The panel Nano's menu is on ([`KEY_DISPLAY_PANEL_MAIN`])
    pub main_panel: Vec<u8>,
}

impl DualFacts {
    /// The connected built-in panels: what device.json lists as an output is none.
    fn panels(&self) -> impl Iterator<Item = &String> {
        let is_panel = |name: &&String| {
            is_panel_connector_name(name.as_bytes()) && !self.listed.contains(name)
        };
        self.connected.iter().filter(is_panel)
    }
}

/// Two screens' connectors: the game's, and the one beside it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Screens {
    pub main: String,
    pub second: String,
}

impl Screens {
    fn connected(&self, connected: &BTreeSet<String>) -> bool {
        connected.contains(&self.main) && connected.contains(&self.second)
    }
}

/// Equal when the arrangement is; `why` does not count.
#[derive(Clone, Debug, Default)]
pub struct DualArrangement {
    /// Cap::DualScreen
    pub cap: bool,
    /// While arranged as Dual Screen
    pub screens: Option<Screens>,
    /// The main one is the built-in panel
    pub panel_main: bool,
    /// One line for the session's log
    pub why: String,
}

impl PartialEq for DualArrangement {
    fn eq(&self, other: &Self) -> bool {
        let told = |a: &Self| (a.cap, a.panel_main);
        told(self) == told(other) && self.screens == other.screens
    }
}

impl DualArrangement {
    /// sys.gammaos.display.main_now: "monitor" or "panel" while arranged, else empty.
    pub fn main_now(&self) -> &'static str {
        match self.screens {
            None => "",
            Some(_) if self.panel_main => MAIN_PANEL,
            Some(_) => MAIN_MONITOR,
        }
    }

    fn none(cap: bool, why: &str) -> Self {
        Self {
            cap,
            why: why.into(),
            ..Self::default()
        }
    }
}

pub fn choose_dual_arrangement(facts: &DualFacts) -> DualArrangement {
    let none = DualArrangement::none;
    if !facts.leases_work {
        return none(false, "display leases do not work here");
    }
    if facts.listed.is_empty() {
        return none(false, "device.json lists no output");
    }
    if !facts.nano_two_screens {
        return none(false, "Nano does not draw on two screens yet");
    }
    if facts.mode != b"dual" {
        return none(true, "the mode is not dual");
    }
    let mut monitors = facts.listed.iter();
    let Some(monitor) = monitors.find(|name| facts.connected.contains(*name)) else {
        return none(true, "dual, but no listed output is connected");
    };
    let Some(panel) = facts.panels().next() else {
        return none(true, "dual, but no built-in panel reads connected");
    };
    let panel_main = facts.main == MAIN_PANEL.as_bytes();
    let (main, second) = if panel_main {
        (panel, monitor)
    } else {
        (monitor, panel)
    };
    DualArrangement {
        cap: true,
        why: format!("dual: {main} is the main screen, {second} the second"),
        screens: Some(Screens {
            main: main.clone(),
            second: second.clone(),
        }),
        panel_main,
    }
}

/// What stands while a game runs: `now` is the rule's answer, `at_launch` what stood as the game took the screen. A
/// game cannot change its screen, and the overlay has the lease of that launch or none, so an arrangement goes with an
/// unplug or the mode, but no other one takes its place before the game's end (as DisplayRoute holds Nano's output).
/// Otherwise a monitor plugged in beside a game on the built-in screen would be named the main screen, and the Quick
/// Menu on that game would ignore the touchscreen.
pub fn held_dual_arrangement(
    now: &DualArrangement,
    at_launch: &DualArrangement,
    connected: &BTreeSet<String>,
) -> DualArrangement {
    if now.screens.is_none() || now == at_launch {
        return now.clone();
    }
    match &at_launch.screens {
        Some(screens) if screens.connected(connected) => at_launch.clone(),
        _ => DualArrangement::none(now.cap, "the screens the game started with are gone"),
    }
}

/// A two-panel device's panels, outside Dual Screen (DUAL-PANEL-b, CU-DUAL-PANEL-5): the panel Nano's menu is on is the
/// game's, the other the overlay's, as nano-144's RG DS has an app on the top panel and the Control Center on the
/// bottom one. Not Dual Screen: no Main Screen, no Cap::DualScreen.
#[derive(Clone, Debug, Default)]
pub struct PanelArrangement {
    /// The game's panel and the overlay's, while they are arranged
    pub screens: Option<Screens>,
    pub why: String,
}

/// `dual_active`: Dual Screen is arranged, which keeps its own two screens.
pub fn choose_panel_arrangement(facts: &DualFacts, dual_active: bool) -> PanelArrangement {
    match panel_screens(facts, dual_active) {
        Ok(screens) => PanelArrangement {
            why: format!(
                "panels: {} is the game's, {} the overlay's",
                screens.main, screens.second
            ),
            screens: Some(screens),
        },
        Err(why) => PanelArrangement {
            screens: None,
            why: format!("panels: {why}"),
        },
    }
}

fn panel_screens(facts: &DualFacts, dual_active: bool) -> Result<Screens, String> {
    if !facts.two_panels {
        return Err("one built-in panel".into());
    }
    if dual_active {
        return Err("Dual Screen has the screens".into());
    }
    if !facts.leases_work {
        return Err("display leases do not work here".into());
    }
    if !is_panel_connector_name(&facts.main_panel) {
        return Err("Nano has not named the panel its menu is on".into());
    }
    let main = String::from_utf8_lossy(&facts.main_panel);
    if !facts.connected.contains(&*main) {
        return Err(format!("{main} does not read connected"));
    }
    match facts.panels().find(|name| **name != main) {
        Some(second) => Ok(Screens {
            main: main.into(),
            second: second.clone(),
        }),
        None => Err("no second built-in panel reads connected".into()),
    }
}

/// One Main Screen command (the text after "dual-main:"): nano-144's gammaos-main arguments, NanoScreenChoice.h
/// mainTryArgs ("try panel", "try monitor game <pkg>"), "keep" and "revert".
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum MainCommand {
    Try {
        /// The built-in screen
        panel: bool,
        /// The game Nano names; empty when none
        game: Vec<u8>,
    },
    Keep,
    Revert,
    Bad,
}

pub fn parse_main_command(args: &[u8]) -> MainCommand {
    let words = args.split(|c| *c == b' ').filter(|word| !word.is_empty());
    let words: Vec<&[u8]> = words.collect();
    let (screen, game) = match words[..] {
        [b"keep"] => return MainCommand::Keep,
        [b"revert"] => return MainCommand::Revert,
        [b"try", screen] => (screen, Vec::new()),
        [b"try", screen, b"game", game] => (screen, game.to_vec()),
        _ => return MainCommand::Bad,
    };
    let panel = screen == MAIN_PANEL.as_bytes();
    if panel || screen == MAIN_MONITOR.as_bytes() {
        MainCommand::Try { panel, game }
    } else {
        MainCommand::Bad
    }
}

/// What the module does for a command, and its answer.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct MainAnswer {
    /// "ok", or "error:<why>" (why: "game", "trial", "dual", "bad request"; the module's own "save": persist could not
    /// be stored)
    pub answer: &'static str,
    /// The built-in screen is main for [`MAIN_TRIAL_MS`]
    pub trial_starts: bool,
    /// The trial is over (kept or given back)
    pub trial_ends: bool,
    /// persist.gammaos.display.main's new value
    pub persist: Option<&'static str>,
}

/// `arranged`: the screens are arranged as Dual Screen; `trial_open`: a trial runs; `launch_runs`: a game holds the
/// main screen; `persisted`: persist.gammaos.display.main.
pub fn answer_main_command(
    command: &MainCommand,
    arranged: bool,
    trial_open: bool,
    launch_runs: bool,
    persisted: &[u8],
) -> MainAnswer {
    let refuse = |answer| MainAnswer {
        answer,
        ..MainAnswer::default()
    };
    let done = MainAnswer {
        answer: "ok",
        ..MainAnswer::default()
    };
    let panel_kept = persisted == MAIN_PANEL.as_bytes();
    match command {
        MainCommand::Bad => refuse("error:bad request"),
        // Nothing to keep: the trial ended (its time, an unplug).
        MainCommand::Keep if !trial_open => refuse("error:trial"),
        MainCommand::Keep => MainAnswer {
            trial_ends: true,
            persist: Some(MAIN_PANEL),
            ..done
        },
        // system_server reverts at the trial's end anyway: never refused.
        MainCommand::Revert => MainAnswer {
            trial_ends: trial_open,
            ..done
        },
        MainCommand::Try { .. } if !arranged => refuse("error:dual"),
        // The game holds the main screen's lease (OQ-MOVES, DUAL-2b).
        MainCommand::Try { .. } if launch_runs => refuse("error:game"),
        MainCommand::Try { panel: true, .. } if trial_open => refuse("error:trial"),
        MainCommand::Try { panel: true, .. } => MainAnswer {
            trial_starts: !panel_kept,
            ..done
        },
        // The monitor, the default: no trial (a trial running is given back).
        MainCommand::Try { panel: false, .. } => MainAnswer {
            trial_ends: trial_open,
            persist: panel_kept.then_some(MAIN_MONITOR),
            ..done
        },
    }
}
