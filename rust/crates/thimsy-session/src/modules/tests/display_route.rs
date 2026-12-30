// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The DisplayRoute module: the hotplug watch and its settle time, the keys it publishes, the route held during a game
//! and published as the next Nano's environment is built, and that nothing is asked of Nano when the route changes:
//! Nano follows it in place (CU-W40-D7-3).

use std::cell::RefCell;
use std::rc::Rc;

use crate::core::display_route::DISPLAY_SETTLE_MS;
use crate::core::module::{Context, Env, Module};
use crate::core::{Ms, NEVER};
use crate::modules::display_route::make;
use crate::testing::{FakeServices, Rig, uevent};

const ARC: &str = r#"{"outputs": {"external": [{"connector": "HDMI-A-1", "kind": "hdmi"}]}}"#;

/// What the launcher below shares with its test: the screen that its launch.json names (empty: the built-in one), and
/// its handle on the session.
#[derive(Default)]
struct Launch {
    output: RefCell<String>,
    ctx: RefCell<Option<Context>>,
}

/// Holds Nano for a launch and says which screen its game is for, as the Launch module does.
struct Launcher(Rc<Launch>);

impl Module for Launcher {
    fn name(&self) -> &'static str {
        "Launch"
    }

    fn start(&mut self, ctx: &Context) -> bool {
        *self.0.ctx.borrow_mut() = Some(ctx.clone());
        true
    }

    fn on_launch_ready(&mut self, ctx: &Context) {
        ctx.launch_screen(self.0.output.borrow().as_bytes());
    }
}

struct Test {
    rig: Rig,
    launch: Rc<Launch>,
}

impl std::ops::Deref for Test {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

/// Not started.
fn device(device: &str) -> Test {
    let launch = Rc::new(Launch::default());
    let launcher = Launcher(Rc::clone(&launch));
    let services = FakeServices::new(device, "rk3566");
    let test = Test {
        rig: Rig::new(vec![make(), Box::new(launcher)], services),
        launch,
    };
    test.write("/sys/class/drm/card0/dev", "226:0\n");
    test.write("/sys/class/drm/card0-DSI-1/status", "connected\n");
    test.hdmi(false);
    test
}

/// Started, with nothing in the HDMI connector.
fn undocked() -> Test {
    let test = device(ARC);
    test.start();
    test
}

fn docked() -> Test {
    let test = device(ARC);
    test.hdmi(true);
    test.start();
    test
}

impl Test {
    fn hdmi(&self, on: bool) {
        let status = if on { "connected\n" } else { "disconnected\n" };
        self.write("/sys/class/drm/card0-HDMI-A-1/status", status);
    }

    /// The kernel's uevent for a hotplug on card0.
    fn hotplug(&self) {
        let event = uevent("change", "drm", &["HOTPLUG=1"]);
        self.host.uevent(&event);
    }

    fn output(&self) -> String {
        self.value("sys.thimsy.display.output")
    }

    fn docked(&self) -> String {
        self.value("sys.thimsy.display.docked")
    }

    fn hdmi_key(&self) -> String {
        self.value("sys.thimsy.display.hdmi")
    }

    /// Nano started and showed on `at`, in its Linux Display's order: what an earlier Nano showed cleared, the display
    /// up (drmEarlySplash), then what this one shows.
    fn nano_shows(&self, at: &str) {
        self.set_key("sys.thimsy.display.shown", "");
        self.set_key("sys.gammaos.nano.drm_active", "1");
        self.set_key("sys.thimsy.display.shown", at);
    }

    fn asked_nothing(&self) -> bool {
        self.requests.borrow().is_empty()
    }

    fn launcher(&self) -> Context {
        self.launch.ctx.borrow().clone().expect("started")
    }

    /// A launch whose launch.json names this screen: Nano has gone, and the game has no pid yet.
    fn launch(&self, output: &str) {
        self.nano_running.set(false);
        *self.launch.output.borrow_mut() = output.into();
        assert!(self.launcher().hold_nano_for_launch().is_ok());
        self.host.launch_ready();
    }

    fn game_pid(&self, pid: i32) {
        self.game_pgid.set(pid);
        let value = if pid > 0 {
            pid.to_string()
        } else {
            String::new()
        };
        self.set_key("sys.thimsy.game.pid", &value);
    }

    /// The launch ends and the session builds the next Nano's environment.
    fn launch_ends(&self) {
        self.launcher().launch_ended();
        self.host.nano_environment(&mut Env::default());
        self.nano_running.set(true);
    }
}

#[test]
fn publishes_at_start() {
    let t = undocked();
    // The DRM facts for Nano's ghost-on-wake rule (SYNC54 slice 6): "-" for none connected.
    assert_eq!(t.value("sys.thimsy.display.connected"), "-");
    assert_eq!(t.output(), "panel");
    assert_eq!(t.docked(), "0");
    assert_eq!(t.hdmi_key(), "0");
    assert_eq!(t.value("sys.thimsy.display.external"), "1");
    assert!(t.logged("outputs HDMI-A-1 (settle 1000 ms)"));
    assert!(t.asked_nothing());
}

#[test]
fn booted_docked() {
    let t = docked();
    assert_eq!(t.output(), "HDMI-A-1");
    assert_eq!(t.docked(), "1");
    assert_eq!(t.hdmi_key(), "1");
    assert_eq!(t.value("sys.thimsy.display.connected"), "HDMI-A-1");
    // Nano starts after the module and reads the output itself: no restart.
    t.nano_shows("HDMI-A-1");
    assert!(t.asked_nothing());
}

#[test]
fn a_plug_in_settles_then_docks_and_nano_follows_itself() {
    let t = undocked();
    t.nano_shows("panel");
    t.hdmi(true);
    t.hotplug();
    t.advance(500);
    // The plug bounces: the timer moves.
    t.hotplug();
    t.advance(900);
    // Not read yet.
    assert_eq!(t.docked(), "0");
    t.advance(100);
    assert_eq!(t.docked(), "1");
    assert_eq!(t.output(), "HDMI-A-1");
    assert_eq!(t.hdmi_key(), "1");
    // Nano moves to the monitor in place (CU-W40-D7-3): nothing is asked of the session.
    t.nano_shows("HDMI-A-1");
    assert!(t.asked_nothing());

    // Unplugged: back to the panel, Nano again in place.
    t.hdmi(false);
    t.hotplug();
    t.advance(1000);
    assert_eq!(t.docked(), "0");
    assert_eq!(t.output(), "panel");
    assert!(t.asked_nothing());
}

#[test]
fn dual_screen_moves_nano_to_the_main_screen() {
    let t = device(ARC);
    t.hdmi(true);
    t.set("persist.gammaos.display.mode", "dual");
    t.start();
    // Not arranged yet.
    assert_eq!(t.output(), "panel");
    t.set_key("sys.gammaos.display.main_now", "monitor");
    assert_eq!(t.output(), "HDMI-A-1");
    assert_eq!(t.docked(), "0");
    t.set_key("sys.gammaos.display.main_now", "panel");
    assert_eq!(t.output(), "panel");
    assert!(t.logged("dual screen: the panel is the main screen"));
    assert!(t.asked_nothing());
}

#[test]
fn other_uevents_are_ignored() {
    let t = undocked();
    t.hdmi(true);
    // No HOTPLUG (a property change, say).
    t.host.uevent(&uevent("change", "drm", &[]));
    t.advance(5000);
    assert_eq!(t.docked(), "0");
}

#[test]
fn a_plug_in_during_a_game_waits_for_its_end() {
    let t = undocked();
    t.nano_shows("panel");
    // A launch: Nano stops its display, the game runs.
    t.set_key("sys.gammaos.nano.drm_active", "0");
    t.nano_running.set(false);
    t.game_pid(4321);
    t.hdmi(true);
    t.hotplug();
    t.advance(1000);
    // The fact, at once; the route held.
    assert_eq!(t.hdmi_key(), "1");
    assert_eq!(t.docked(), "0");
    assert_eq!(t.output(), "panel");
    assert!(t.logged("held while the game runs"));
    assert!(t.asked_nothing());
    // The game ends: the session clears its pid and starts Nano, which reads the output.
    t.nano_running.set(true);
    t.game_pid(0);
    assert_eq!(t.docked(), "1");
    assert_eq!(t.output(), "HDMI-A-1");
    t.nano_shows("HDMI-A-1");
    assert!(t.asked_nothing());
}

#[test]
fn an_unplug_during_a_game_is_the_stages_to_handle() {
    let t = docked();
    t.nano_running.set(false);
    t.game_pid(4321);
    t.hdmi(false);
    t.hotplug();
    t.advance(1000);
    // .hdmi says the monitor went; .docked still says where the game shows (STAGE-2 closes it).
    assert_eq!(t.hdmi_key(), "0");
    assert_eq!(t.docked(), "1");
    assert_eq!(t.output(), "HDMI-A-1");
}

#[test]
fn the_mode_decides() {
    let t = docked();
    t.nano_shows("HDMI-A-1");
    t.set_key("persist.gammaos.display.mode", "mirror");
    assert_eq!(t.docked(), "0");
    assert_eq!(t.output(), "panel");
    t.nano_shows("panel");
    t.set_key("persist.gammaos.display.mode", "docked");
    assert_eq!(t.output(), "HDMI-A-1");
    assert!(t.asked_nothing());
}

#[test]
fn the_panel_for_a_dock_notice_and_back() {
    let t = docked();
    t.nano_shows("HDMI-A-1");
    // Nano asks for the built-in screen.
    t.set_key("sys.thimsy.display.panel_notice", "1");
    assert_eq!(t.docked(), "1");
    assert_eq!(t.output(), "panel");
    t.nano_shows("panel");
    // The notice closed: the monitor again at once, as Android re-arranges (no wait for a launch that gave the panel
    // back: Nano moves in place, and the launch goes on, CU-W40-D7-3).
    t.set_key("sys.thimsy.display.panel_notice", "");
    assert_eq!(t.output(), "HDMI-A-1");
    t.nano_shows("HDMI-A-1");
    assert!(t.asked_nothing());
}

#[test]
fn the_route_is_published_during_the_setup_or_an_ota_or_sleep() {
    // These held a restart (CU-DISP-OUT-11, -12); Nano now moves in place and holds a move itself while the device
    // sleeps (Display.h), so the route is published as for any other time.
    for (key, value) in [
        ("sys.gammaos.nano.setup_active", "1"),
        ("sys.gammaos.nano.ota_busy", "1"),
        ("sys.thimsy.power.state", "sleeping"),
    ] {
        let t = undocked();
        t.nano_shows("panel");
        t.set_key(key, value);
        t.hdmi(true);
        t.hotplug();
        t.advance(DISPLAY_SETTLE_MS);
        assert_eq!(t.output(), "HDMI-A-1", "{key}");
        assert!(t.asked_nothing(), "{key}");
    }
}

#[test]
fn the_nano_after_a_game_gets_the_route_in_its_environment_step() {
    let t = undocked();
    t.nano_shows("panel");
    t.set_key("sys.gammaos.nano.drm_active", "0");
    t.nano_running.set(false);
    t.game_pid(4321);
    t.hdmi(true);
    t.hotplug();
    t.advance(DISPLAY_SETTLE_MS);
    // Held.
    assert_eq!(t.output(), "panel");
    // The game ends: the session clears the pid and builds the next Nano's environment at once, before the key's change
    // reaches the module.
    t.game_pgid.set(0);
    t.set("sys.thimsy.game.pid", "");
    let mut env = Env::default();
    t.host.nano_environment(&mut env);
    assert_eq!(t.output(), "HDMI-A-1");
    // The sound card, chosen next, reads it.
    assert_eq!(t.docked(), "1");
    // Nothing is added to the environment.
    assert_eq!(env.len(), 0);
    assert!(t.asked_nothing());
    // Then the spawn, the key's change, and the new Nano on the monitor: no restart.
    t.nano_running.set(true);
    t.host.key_changed("sys.thimsy.game.pid");
    t.nano_shows("HDMI-A-1");
    assert!(t.asked_nothing());
}

#[test]
fn no_output_listed_never_docks() {
    let t = device("{}");
    t.hdmi(true);
    t.start();
    assert_eq!(t.value("sys.thimsy.display.external"), "0");
    assert_eq!(t.hdmi_key(), "1");
    assert_eq!(t.docked(), "0");
    assert_eq!(t.output(), "panel");
    assert!(t.logged("no output in device.json"));
}

#[test]
fn device_json_settle_and_poll() {
    let t = device(
        r#"{"outputs": {"external": [{"connector": "HDMI-A-1"}, {"connector": "bad name"}],
            "settle_ms": 300, "poll_ms": 2000}}"#,
    );
    t.start();
    assert!(t.logged("a connector name \"bad name\" left out"));
    assert!(t.logged("outputs HDMI-A-1 (settle 300 ms, poll 2000 ms)"));
    // No uevent at all (a card that sends none): the poll reads the connectors.
    t.hdmi(true);
    t.advance(1999);
    assert_eq!(t.docked(), "0");
    t.advance(1);
    assert_eq!(t.docked(), "1");
    t.hdmi(false);
    t.hotplug();
    t.advance(300);
    assert_eq!(t.docked(), "0");
}

#[test]
fn no_poll_unless_asked() {
    let t = undocked();
    // Nothing wakes the session while nothing happens.
    assert_eq!(t.host.next_deadline(), NEVER);
    t.hotplug();
    let settled: Ms = t.clock.get() + DISPLAY_SETTLE_MS;
    assert_eq!(t.host.next_deadline(), settled);
    t.advance(DISPLAY_SETTLE_MS);
    assert_eq!(t.host.next_deadline(), NEVER);
}

/// A TV plugged in as a game starts, the settle time over before the game has a pid: the game is on the built-in
/// screen, so its sound must not go to the TV.
#[test]
fn a_tv_plugged_in_as_a_game_starts_waits_for_its_end() {
    let t = undocked();
    t.hdmi(true);
    t.hotplug();
    t.launch("");
    t.advance(DISPLAY_SETTLE_MS);
    assert_eq!(t.hdmi_key(), "1");
    assert_eq!(t.docked(), "0");
    assert_eq!(t.output(), "panel");
    t.game_pid(4321);
    assert_eq!(t.docked(), "0");
    t.game_pid(0);
    t.launch_ends();
    assert_eq!(t.docked(), "1");
    assert_eq!(t.output(), "HDMI-A-1");
}

/// The same, and the game does not start: the home that comes back is on the TV.
#[test]
fn a_launch_that_fails_lets_the_route_go() {
    let t = undocked();
    t.launch("");
    t.hdmi(true);
    t.hotplug();
    t.advance(DISPLAY_SETTLE_MS);
    assert_eq!(t.output(), "panel");
    t.launch_ends();
    assert_eq!(t.output(), "HDMI-A-1");
    assert_eq!(t.docked(), "1");
}

/// A kept app on the built-in screen, a TV plugged in, then a game started from the Quick Menu: its launch.json was
/// written before the app parked, so it names the built-in screen. The app's pid goes first, which publishes the TV.
#[test]
fn a_switched_game_keeps_the_screen_it_was_asked_for() {
    let t = undocked();
    t.launch("");
    t.game_pid(4321);
    t.hdmi(true);
    t.hotplug();
    t.advance(DISPLAY_SETTLE_MS);
    assert_eq!(t.output(), "panel");
    // Parked.
    t.game_pid(0);
    assert_eq!(t.output(), "HDMI-A-1");
    t.launcher().launch_follows();
    t.launcher().launch_screen(b"");
    assert_eq!(t.output(), "panel");
    assert_eq!(t.docked(), "0");
    t.game_pid(4322);
    assert_eq!(t.docked(), "0");
    t.game_pid(0);
    t.launch_ends();
    assert_eq!(t.docked(), "1");
}

/// The TV goes as its game starts: the route stays the game's, and .hdmi with .docked tells the stage.
#[test]
fn a_tv_unplugged_as_its_game_starts_keeps_the_route() {
    let t = docked();
    t.launch("HDMI-A-1");
    t.hdmi(false);
    t.hotplug();
    t.advance(DISPLAY_SETTLE_MS);
    assert_eq!(t.hdmi_key(), "0");
    assert_eq!(t.docked(), "1");
    assert_eq!(t.output(), "HDMI-A-1");
}

/// Docked with the built-in screen lit for a dock notice: a launch from there changes nothing.
#[test]
fn a_launch_from_a_dock_notice_stays_docked() {
    let t = docked();
    t.set_key("sys.thimsy.display.panel_notice", "1");
    t.launch("DSI-1");
    assert_eq!(t.docked(), "1");
    assert_eq!(t.output(), "panel");
}

/// Dual Screen leases the game its main screen itself, after launch.json: a Main Screen trial that the launch ends
/// moves the game, and the route with it.
#[test]
fn a_launch_in_dual_screen_follows_the_main_screen() {
    let t = device(ARC);
    t.hdmi(true);
    t.set("persist.gammaos.display.mode", "dual");
    t.set("sys.gammaos.display.main_now", "panel");
    t.start();
    t.launch("");
    t.set_key("sys.gammaos.display.main_now", "monitor");
    assert_eq!(t.output(), "HDMI-A-1");
    assert_eq!(t.docked(), "0");
}

/// The session was started again during a game on the TV, which was unplugged meanwhile: the route it found stays the
/// game's until it ends.
#[test]
fn a_session_started_again_during_a_game_keeps_its_route() {
    let t = device(ARC);
    t.set("sys.thimsy.display.output", "HDMI-A-1");
    t.set("sys.thimsy.display.docked", "1");
    t.set("sys.thimsy.game.pid", "4321");
    t.game_pgid.set(4321);
    t.nano_running.set(false);
    t.start();
    assert_eq!(t.hdmi_key(), "0");
    assert_eq!(t.output(), "HDMI-A-1");
    assert_eq!(t.docked(), "1");
    t.game_pid(0);
    assert_eq!(t.output(), "panel");
    assert_eq!(t.docked(), "0");
}
