// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The DisplayRoute module (DISP-OUT; FEATURE-GAPS D-2, D-10; DECISIONS.md CU-DISP-OUT; linux/docs/session.md "Docked
//! output"): the HDMI hotplug watch and where Nano shows.
//!
//!   - It hears drm uevents (HOTPLUG=1, a connector added or removed), waits for them to settle (DISPLAY_SETTLE_MS, or
//!     device.json outputs.settle_ms) and reads every /sys/class/drm/card<N>-<connector>/status; also when
//!     persist.gammaos.display.mode or Nano's ask for the panel (sys.thimsy.display.panel_notice) changes.
//!     core/display_route.rs decides.
//!   - It publishes sys.thimsy.display.hdmi and .external at once, and .docked and .output when the route changes,
//!     except while a game runs: a plug-in during a game keeps the game's output (the game opened the card itself), and
//!     the route is applied when the game ends. A game that is only starting holds it too, on the screen it was asked
//!     for (Module::on_launch_screen). An unplug during a game is the stage's to handle (STAGE-2's ladder reads .hdmi
//!     "0" with .docked "1").
//!   - Nano reads .output at each start and shows there (its Linux Display, Display.h), and while it runs at its home
//!     it follows a new .output in place: it splashes again on the named connector and lays its home out at the new
//!     size, as Android moves its home to the monitor in the same process (CU-W40-D7-3, replacing CU-DISP-OUT-3's
//!     restart). It writes what it shows (sys.thimsy.display.shown); the module asks nothing of it.
//!   - With device.json outputs.poll_ms, the connectors are also read at that rate, for a device whose HDMI sends no
//!     HOTPLUG uevent on card0. TODO(Phase 0, DISP-OUT): `udevadm monitor -k -s drm` on each ARC while plugging a TV;
//!     if nothing comes, set poll_ms (2000) in its device.json.
//!
//! Nothing runs per frame: the module wakes only for a drm uevent, a watched key, its settle timer and, only where
//! device.json asks for it, the poll.

use std::collections::BTreeSet;

use thimsy_base::show;
use thimsy_base::uevent::Uevent;

use crate::core::Ms;
use crate::core::audio_route::{KEY_DISPLAY_DOCKED, connector_connected};
use crate::core::display_route::*;
use crate::core::dual_screen::{KEY_DISPLAY_MAIN_NOW, is_panel_connector_name};
use crate::core::module::{Context, Declarations, Env, Module};
use crate::io::sysfs::{Sysfs, text};

const TIMER_SETTLE: i32 = 1;
const TIMER_POLL: i32 = 2;

const GAME_PID_KEY: &str = "sys.thimsy.game.pid";

pub fn make() -> Box<dyn Module> {
    Box::new(DisplayRouteModule {
        listed: Vec::new(),
        settle: DISPLAY_SETTLE_MS,
        poll: None,
        published: Published {
            docked: false,
            output: DISPLAY_PANEL.into(),
        },
        holding: false,
        starting: false,
    })
}

/// A connector name as device.json may give it: letters, digits and '-', as the kernel names them.
fn is_connector_name(name: &[u8]) -> bool {
    let known = |c: &u8| c.is_ascii_alphanumeric() || *c == b'-';
    (1..=32).contains(&name.len()) && name.iter().all(known)
}

/// The connectors of device.json's outputs.external, in its order (a malformed name left out, and logged when
/// `log_left_out`). The DualScreen module reads the same list.
pub fn listed_outputs(ctx: &Context, log_left_out: bool) -> Vec<String> {
    let mut listed = Vec::new();
    for output in ctx.device()["outputs"]["external"].elements() {
        let name = output["connector"].as_bytes().unwrap_or_default();
        if is_connector_name(name) {
            listed.push(show(name).into_owned());
        } else if log_left_out {
            ctx.log(format!(
                "device.json outputs.external: a connector name \"{}\" left out",
                show(name)
            ));
        }
    }
    listed
}

/// How long a hotplug is left to settle: device.json's outputs.settle_ms, 10 s at most, or [`DISPLAY_SETTLE_MS`].
pub fn settle_time(ctx: &Context) -> Ms {
    let asked = ctx.device()["outputs"]["settle_ms"].as_int();
    asked.map_or(DISPLAY_SETTLE_MS, |ms| ms.clamp(0, 10_000))
}

/// The connectors of /sys/class/drm whose status reads connected, by name (two cards with one name: connected if either
/// is).
pub fn connected_connectors(sysfs: &Sysfs) -> BTreeSet<String> {
    let mut connected = BTreeSet::new();
    for entry in sysfs.list("/sys/class/drm") {
        let Some(name) = drm_connector_of_entry(&entry) else {
            continue;
        };
        let status = sysfs.read_line(text([b"/sys/class/drm/", &entry, b"/status"]));
        if status.is_some_and(|status| connector_connected(&status)) {
            connected.insert(show(name).into_owned());
        }
    }
    connected
}

/// A hotplug: a connector's state changed (HOTPLUG=1 on the card), or a connector came or went (DP MST, a USB-C dock).
pub fn is_hotplug(event: &Uevent) -> bool {
    event.get("HOTPLUG") == b"1" || matches!(&*event.action, b"add" | b"remove")
}

fn set_key(ctx: &Context, key: &str, value: &[u8], force: bool) {
    if (force || ctx.value(key) != value) && ctx.store().set(key.as_bytes(), value).is_err() {
        ctx.log(format!("could not set {key}"));
    }
}

fn flag(on: bool) -> &'static [u8] {
    if on { b"1" } else { b"0" }
}

/// Dual Screen has the screens: its module leases the game its main one, whatever launch.json names.
fn dual_arranged(mode: &[u8], main_now: &[u8]) -> bool {
    mode == b"dual" && !main_now.is_empty()
}

/// .docked and .output as published.
#[derive(Clone, PartialEq, Eq)]
struct Published {
    docked: bool,
    output: Vec<u8>,
}

struct DisplayRouteModule {
    listed: Vec<String>,
    settle: Ms,
    poll: Option<Ms>,
    published: Published,
    /// A route waits for the game to end
    holding: bool,
    /// A game is on its way (on_launch_screen) and has no pid yet
    starting: bool,
}

impl DisplayRouteModule {
    fn read(&self, ctx: &Context) -> DisplayFacts {
        DisplayFacts {
            mode: ctx.value(KEY_DISPLAY_MODE),
            listed: self.listed.clone(),
            connected: connected_connectors(ctx.sysfs()),
            panel_notice: ctx.is_on(KEY_DISPLAY_PANEL_NOTICE),
            dual_main: ctx.value(KEY_DISPLAY_MAIN_NOW),
        }
    }

    fn evaluate(&mut self, ctx: &Context, force: bool) {
        let facts = self.read(ctx);
        let route = choose_display_route(&facts);
        // The facts at once: STAGE-2's unplug ladder reads .hdmi during a game, and Nano's ghost-on-wake rule reads
        // .connected (SYNC54 slice 6) before the route itself moves.
        let connected = match route.connected_listed.join(",") {
            none if none.is_empty() => "-".into(),
            names => names,
        };
        set_key(ctx, KEY_DISPLAY_CONNECTED, connected.as_bytes(), force);
        set_key(ctx, KEY_DISPLAY_HDMI, flag(route.hdmi), force);
        set_key(ctx, KEY_DISPLAY_EXTERNAL, flag(route.external), force);
        let next = Published {
            docked: route.docked,
            output: route.output,
        };
        let changed = next != self.published;
        let runs = ctx.game_pgid() > 0;
        if runs {
            // From here its pid holds the route; between two games nothing does.
            self.starting = false;
        }
        if runs || self.starting && !dual_arranged(&facts.mode, &facts.dual_main) {
            if changed && !self.holding {
                ctx.log(format!("held while the game runs: {}", route.why));
            }
            self.holding = changed;
            if force {
                // Keys a respawned session found, kept.
                self.publish(ctx, self.published.clone(), true);
            }
            return;
        }
        self.holding = false;
        if changed {
            let output = show(&next.output);
            ctx.log(format!("{}: Nano's output is {output}", route.why));
        }
        if changed || force {
            self.publish(ctx, next, force);
        }
    }

    fn publish(&mut self, ctx: &Context, route: Published, force: bool) {
        // The output first: a reader that sees .docked change finds the output already named.
        set_key(ctx, KEY_DISPLAY_OUTPUT, &route.output, force);
        set_key(ctx, KEY_DISPLAY_DOCKED, flag(route.docked), force);
        self.published = route;
    }
}

impl Module for DisplayRouteModule {
    fn name(&self) -> &'static str {
        "DisplayRoute"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .uevents("drm")
            .watch(KEY_DISPLAY_MODE)
            .watch(KEY_DISPLAY_PANEL_NOTICE)
            .watch(KEY_DISPLAY_MAIN_NOW)
            .watch(GAME_PID_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.listed = listed_outputs(ctx, true);
        self.settle = settle_time(ctx);
        let poll = ctx.device()["outputs"]["poll_ms"].as_int();
        self.poll = poll.filter(|ms| *ms > 0).map(|ms| ms.clamp(1000, 60_000));
        if self.listed.is_empty() {
            ctx.log("no output in device.json: Nano stays on the panel");
        } else {
            let poll = self.poll.map(|ms| format!(", poll {ms} ms"));
            ctx.log(format!(
                "outputs {} (settle {} ms{})",
                self.listed.join(", "),
                self.settle,
                poll.unwrap_or_default()
            ));
        }
        // What a respawned session finds published stays while a game runs (evaluate holds it).
        self.published.docked = ctx.is_on(KEY_DISPLAY_DOCKED);
        self.published.output = match ctx.value(KEY_DISPLAY_OUTPUT) {
            unset if unset.is_empty() => DISPLAY_PANEL.into(),
            output => output,
        };
        self.evaluate(ctx, true);
        if let Some(poll) = self.poll {
            ctx.set_timer_in(TIMER_POLL, poll);
        }
        true
    }

    /// The settle timer moves with each one, so a bouncing plug is read once.
    fn on_uevent(&mut self, ctx: &Context, event: &Uevent) {
        if is_hotplug(event) {
            ctx.set_timer_in(TIMER_SETTLE, self.settle);
        }
    }

    /// Each Nano the session starts: the route first, so the Nano after a game reads the output the game's end calls
    /// for (the session clears sys.thimsy.game.pid and spawns Nano at once, before the key's change reaches
    /// on_key_changed), and the session's sound card, chosen after this, reads the new .docked (CU-DISP-OUT-6, -10).
    fn nano_environment(&mut self, ctx: &Context, _env: &mut Env) {
        self.evaluate(ctx, false);
    }

    /// A game starts or comes back, and has no pid yet. It runs on the screen launch.json names, which Nano read before
    /// it exited: a monitor that came or went since is not this game's, and a route that moved to it would send the
    /// game's sound to a TV that shows nothing.
    fn on_launch_screen(&mut self, ctx: &Context, output: &[u8]) {
        self.starting = true;
        let mode = ctx.value(KEY_DISPLAY_MODE);
        if dual_arranged(&mode, &ctx.value(KEY_DISPLAY_MAIN_NOW)) {
            return;
        }
        let panel = output.is_empty()
            || output == DISPLAY_PANEL.as_bytes()
            || is_panel_connector_name(output);
        let route = Published {
            docked: !panel && display_mode_docked(&mode),
            output: if panel { DISPLAY_PANEL.into() } else { output.to_vec() },
        };
        if route.output == self.published.output {
            return;
        }
        ctx.log(format!(
            "the game starts on {}, where it was asked for: Nano's output was {}",
            show(&route.output),
            show(&self.published.output)
        ));
        self.publish(ctx, route, false);
    }

    /// The launch is over, or its game never started. The next Nano's environment reads the route anew.
    fn on_launch_ended(&mut self, _ctx: &Context) {
        self.starting = false;
    }

    /// The panel asked for or given back (a dock notice), the mode, a game's start or end. A Nano at its home follows a
    /// new .output itself, in place (CU-W40-D7-3): nothing is asked of it here.
    fn on_key_changed(&mut self, ctx: &Context, _key: &str, _value: &[u8]) {
        self.evaluate(ctx, false);
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        self.evaluate(ctx, false);
        if let (TIMER_POLL, Some(poll)) = (id, self.poll) {
            ctx.set_timer_in(TIMER_POLL, poll);
        }
    }
}
