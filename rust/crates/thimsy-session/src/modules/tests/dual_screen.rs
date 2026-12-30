// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The DualScreen module on a fake card (fake_kms.rs): the probe, Cap::DualScreen and main_now, a launch's two leases,
//! given to the launch's children through the module host (Module::launch_fds) and taken back at its end, Main Screen,
//! and a device with two panels.

use std::cell::{Cell, RefCell};
use std::fs::{File, OpenOptions};
use std::io;
use std::ops::Deref;
use std::os::fd::{AsRawFd, OwnedFd, RawFd};
use std::rc::Rc;

use thimsy_base::kms::drm::ROTATE_0;
use thimsy_base::sys::ENOENT;

use super::fake_kms::{DSI, FakeKms, State};
use crate::core::Ms;
use crate::core::display_route::{KEY_DISPLAY_CONNECTED, KEY_DISPLAY_MODE};
use crate::core::dual_screen::*;
use crate::core::module::{Context, Env, GameInfo, LaunchFd, LaunchFdFor, Module};
use crate::modules::dual_screen::{DualScreenIo, make_with};
use crate::modules::shader_preload::{HOOK_LIB, HOOK_LIB_32, KEY_SAFE_MODE};
use crate::testing::{FakeServices, Rig, text, uevent, with_write_hook};

const DEVICE: &str = r#"{"outputs": {"external": [{"connector": "HDMI-A-1", "kind": "hdmi"}]}}"#;
const TWO_PANELS: &str = r#"{"panels": {"count": 2}}"#;
const ROTATE_90: u64 = 2;

/// What the holder below shares with its test.
struct Held {
    game: RefCell<GameInfo>,
    fds: RefCell<Vec<LaunchFd>>,
    ctx: RefCell<Option<Context>>,
}

/// The module that holds Nano for a launch, as the Launch module does: it asks for the launch's descriptors once Nano
/// has gone, and ends the launch when told to.
struct Holder(Rc<Held>);

impl Module for Holder {
    fn name(&self) -> &'static str {
        "Launch"
    }

    fn start(&mut self, ctx: &Context) -> bool {
        *self.0.ctx.borrow_mut() = Some(ctx.clone());
        true
    }

    fn on_launch_ready(&mut self, ctx: &Context) {
        *self.0.fds.borrow_mut() = ctx.launch_fds(&self.0.game.borrow());
    }
}

/// A second module that would give the game a descriptor too.
struct Greedy(File);

impl Module for Greedy {
    fn name(&self) -> &'static str {
        "Zgreedy"
    }

    fn launch_fds(&mut self, _ctx: &Context, _game: &GameInfo) -> Vec<LaunchFd> {
        vec![LaunchFd {
            fd: self.0.as_raw_fd(),
            to: LaunchFdFor::Game,
        }]
    }
}

/// What stood as the session started Nano again.
#[derive(Default)]
struct AtEnd {
    master: Cell<bool>,
    main_now: RefCell<String>,
}

struct Test {
    rig: Rig,
    kms: Rc<FakeKms>,
    held: Rc<Held>,
    opened: Rc<RefCell<Vec<String>>>,
    /// The card's node is not there.
    no_card_yet: Rc<Cell<bool>>,
    at_end: Rc<AtEnd>,
}

impl Deref for Test {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

fn null() -> io::Result<File> {
    OpenOptions::new().read(true).write(true).open("/dev/null")
}

/// A device, not started: Nano is away, and both screens read connected.
fn build(device: &str, nano_two_screens: bool, greedy: bool) -> Test {
    let kms = Rc::new(FakeKms::default());
    let opened: Rc<RefCell<Vec<String>>> = Rc::default();
    let no_card_yet = Rc::new(Cell::new(false));
    let open = {
        let (opened, no_card_yet) = (Rc::clone(&opened), Rc::clone(&no_card_yet));
        move |path: &[u8]| {
            opened.borrow_mut().push(text(path));
            if no_card_yet.get() {
                return Err(io::Error::from_raw_os_error(ENOENT));
            }
            null().map(OwnedFd::from)
        }
    };
    let held = Rc::new(Held {
        game: RefCell::new(GameInfo {
            definition: b"ppsspp".to_vec(),
            kind: b"standalone".to_vec(),
            hook: b"on".to_vec(),
            display: b"kms".to_vec(),
            ..GameInfo::default()
        }),
        fds: RefCell::default(),
        ctx: RefCell::default(),
    });
    let mut modules: Vec<Box<dyn Module>> = vec![
        make_with(DualScreenIo {
            open: Box::new(open),
            ioctl: Rc::clone(&kms) as _,
            nano_two_screens,
        }),
        Box::new(Holder(Rc::clone(&held))),
    ];
    if greedy {
        modules.push(Box::new(Greedy(null().expect("/dev/null"))));
    }
    let services = FakeServices::new(device, "");
    services.nano_running.set(false);
    let at_end = Rc::new(AtEnd::default());
    let seen = (Rc::clone(&at_end), Rc::clone(&kms));
    *services.at_launch_end.borrow_mut() = Some(Box::new(move |services| {
        seen.0.master.set(seen.1.0.borrow().master);
        *seen.0.main_now.borrow_mut() = services.value(KEY_DISPLAY_MAIN_NOW);
    }));
    let test = Test {
        rig: Rig::new(modules, services),
        kms,
        held,
        opened,
        no_card_yet,
        at_end,
    };
    test.write("/sys/class/drm/card0/dev", "226:0\n");
    test.write("/sys/class/drm/card0-DSI-1/status", "connected\n");
    test.hdmi(true);
    // The plane hook's copy for the image's ABI is installed, as in every image (ShaderPreload): a game that takes the
    // hook by LD_PRELOAD gets leases only when it will be loaded.
    test.write(HOOK_LIB, "");
    test
}

fn device() -> Test {
    build(DEVICE, true, false)
}

fn started() -> Test {
    let test = device();
    test.start();
    test
}

/// Started, and Dual Screen chosen.
fn dual() -> Test {
    let test = started();
    test.set_key(KEY_DISPLAY_MODE, "dual");
    test
}

impl Test {
    fn hdmi(&self, on: bool) {
        let status = if on { "connected\n" } else { "disconnected\n" };
        self.write("/sys/class/drm/card0-HDMI-A-1/status", status);
    }

    fn hotplug(&self) {
        let event = uevent("change", "drm", &["HOTPLUG=1"]);
        self.host.uevent(&event);
        self.advance(1000);
    }

    /// The HDMI plug pulled or put in, and the uevent for it.
    fn plug(&self, on: bool) {
        self.hdmi(on);
        self.hotplug();
    }

    fn game_runs(&self, pid: i32) {
        self.game_pgid.set(pid);
        let value = if pid > 0 {
            pid.to_string()
        } else {
            String::new()
        };
        self.set_key("sys.thimsy.game.pid", &value);
    }

    fn card(&self) -> std::cell::RefMut<'_, State> {
        self.kms.0.borrow_mut()
    }

    /// The calls since the last look.
    fn calls(&self) -> Vec<String> {
        std::mem::take(&mut self.card().calls)
    }

    fn game(&self) -> std::cell::RefMut<'_, GameInfo> {
        self.held.game.borrow_mut()
    }

    fn holder(&self) -> Context {
        self.held.ctx.borrow().clone().expect("started")
    }

    /// The holder holds Nano, which has gone, so its on_launch_ready runs. What each child gets.
    fn launch(&self) -> Vec<LaunchFdFor> {
        self.held.fds.borrow_mut().clear();
        assert!(self.holder().hold_nano_for_launch().is_ok());
        self.host.launch_ready();
        self.held.fds.borrow().iter().map(|fd| fd.to).collect()
    }

    fn end_launch(&self) {
        self.holder().launch_ended();
    }

    /// The game's environment.
    fn env(&self) -> Vec<String> {
        let mut env = Env::default();
        self.host
            .game_environment(&self.held.game.borrow(), &mut env);
        env.entries().iter().map(text).collect()
    }

    fn main_now(&self) -> String {
        self.value(KEY_DISPLAY_MAIN_NOW)
    }

    fn second(&self) -> String {
        self.value(KEY_DISPLAY_SECOND)
    }

    fn leased(&self) -> String {
        self.value(KEY_DISPLAY_LEASED)
    }
}

const BOTH: [LaunchFdFor; 2] = [LaunchFdFor::Game, LaunchFdFor::Overlay];

fn is_open(fd: RawFd) -> bool {
    std::fs::symlink_metadata(format!("/proc/self/fd/{fd}")).is_ok()
}

#[test]
fn probes_at_start_while_nano_is_away() {
    let t = started();
    assert_eq!(t.value(KEY_DISPLAY_LEASES), "1");
    assert_eq!(
        t.calls(),
        [
            "set_master",
            "lease 170,68,50,64,80",
            "revoke 1",
            "drop_master"
        ]
    );
    assert!(!t.card().master);
    let card = text(t.root().at("/dev/dri/card0"));
    assert_eq!(*t.opened.borrow(), [card]);
    assert!(t.logged("display leases work here (DSI-1 leased and revoked)"));
    // The capability; the mode is not dual, so nothing is arranged.
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "1");
    assert_eq!(t.main_now(), "");
}

#[test]
fn nano_holds_the_card_at_start() {
    let t = device();
    t.nano_running.set(true);
    t.start();
    assert_eq!(t.value(KEY_DISPLAY_LEASES), "");
    assert!(t.calls().is_empty());
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "0");
    assert!(t.logged("tried at the first launch"));
}

#[test]
fn a_card_another_holds_is_tried_again_later() {
    let t = device();
    t.card().held_elsewhere = true;
    t.start();
    assert_eq!(t.value(KEY_DISPLAY_LEASES), "");
    assert!(t.logged("another holds the card"));
}

#[test]
fn a_kernel_without_leases() {
    let t = device();
    t.card().refuse_leases = true;
    t.start();
    assert_eq!(t.value(KEY_DISPLAY_LEASES), "0");
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "0");
    assert!(!t.card().master);
    assert!(t.logged("display leases do not work here (CREATE_LEASE"));
}

#[test]
fn no_capability_until_nano_draws_on_two_screens() {
    let t = build(DEVICE, false, false);
    t.set(KEY_DISPLAY_MODE, "dual");
    t.start();
    assert_eq!(t.value(KEY_DISPLAY_LEASES), "1");
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "0");
    assert_eq!(t.main_now(), "");
    assert_eq!(t.second(), "");
    assert_eq!(t.launch(), []);
    assert!(!t.card().master);
}

#[test]
fn main_now_follows_the_mode_the_main_key_and_the_plug() {
    let t = dual();
    assert_eq!(t.main_now(), "monitor");
    // The home lights it beside the monitor (DUAL-1b2).
    assert_eq!(t.second(), "DSI-1");
    t.set_key(KEY_DISPLAY_MAIN, "panel");
    assert_eq!(t.main_now(), "panel");
    assert_eq!(t.second(), "HDMI-A-1");
    t.plug(false);
    assert_eq!(t.main_now(), "");
    assert_eq!(t.second(), "");
    // The row stays; the arrangement waits for a monitor.
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "1");
    t.plug(true);
    assert_eq!(t.main_now(), "panel");
}

/// A device whose HDMI sends no uevent: DisplayRoute polls (outputs.poll_ms) and publishes what it finds.
#[test]
fn a_plug_found_by_polling_arranges_the_screens() {
    let t = device();
    t.hdmi(false);
    t.start();
    t.set_key(KEY_DISPLAY_MODE, "dual");
    assert_eq!(t.main_now(), "");
    t.hdmi(true);
    t.set_key(KEY_DISPLAY_CONNECTED, "HDMI-A-1");
    assert_eq!(t.main_now(), "monitor");
    t.hdmi(false);
    t.set_key(KEY_DISPLAY_CONNECTED, "-");
    assert_eq!(t.main_now(), "");
}

#[test]
fn a_launch_leases_both_screens_and_the_end_takes_them_back() {
    let t = dual();
    t.calls();
    assert_eq!(t.launch(), BOTH);
    assert!(t.held.fds.borrow().iter().all(|fd| is_open(fd.fd)));
    assert_eq!(
        t.calls(),
        ["set_master", "lease 172,68,50,64,80", "lease 170,85,57"]
    );
    // The lessor, until the launch ends.
    assert!(t.card().master);
    assert_eq!(t.leased(), "HDMI-A-1 DSI-1");
    // The game's output, for the hook.
    assert!(t.env().contains(&"THIMSY_OUTPUT=HDMI-A-1".into()));

    t.end_launch();
    assert_eq!(t.launches_ended.get(), 1);
    // Given back before Nano is started again.
    assert!(!t.at_end.master.get());
    assert!(t.card().leases.is_empty());
    assert!(t.card().descriptors_closed());
    assert_eq!(t.leased(), "");
    assert!(t.env().is_empty());
}

/// A TV plugged in beside a game that started on the built-in screen, in Dual Screen: the game stays where it is and
/// has no leases, so the monitor is not called the main screen (the Quick Menu would ignore the touchscreen the game
/// and the menu are on) before the game ends. Then it is, before Nano starts.
#[test]
fn a_monitor_plugged_in_during_a_game_waits_for_its_end() {
    let t = device();
    t.hdmi(false);
    t.start();
    t.set_key(KEY_DISPLAY_MODE, "dual");
    assert_eq!(t.launch(), []);
    // The game has no pid yet.
    t.plug(true);
    assert_eq!(t.main_now(), "");
    t.game_runs(4242);
    t.hotplug();
    assert_eq!(t.main_now(), "");
    assert_eq!(t.second(), "");
    assert_eq!(t.value(KEY_DISPLAY_SECOND_ID), "-1");
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "1");
    assert!(t.logged("held while the game runs: dual: HDMI-A-1 is the main screen"));
    t.game_runs(0);
    // The launch still holds the screen.
    assert_eq!(t.main_now(), "");
    t.end_launch();
    assert_eq!(*t.at_end.main_now.borrow(), "monitor");
    assert_eq!(t.second(), "DSI-1");
}

/// The second screen pulled and plugged in again under a game: the overlay's lease of it stands.
#[test]
fn the_games_second_screen_comes_back_with_the_plug() {
    let t = dual();
    t.set_key(KEY_DISPLAY_MAIN, "panel");
    assert_eq!(t.launch(), BOTH);
    t.game_pgid.set(4242);
    t.plug(false);
    // The Quick Menu goes to the game's screen.
    assert_eq!(t.main_now(), "");
    assert_eq!(t.second(), "");
    assert_eq!(t.leased(), "DSI-1 HDMI-A-1");
    t.plug(true);
    assert_eq!(t.main_now(), "panel");
    assert_eq!(t.second(), "HDMI-A-1");
}

/// A kept app that comes back asks for no descriptors, so only its pid says so.
#[test]
fn a_monitor_plugged_in_during_a_kept_app_waits_too() {
    let t = device();
    t.hdmi(false);
    t.start();
    t.set_key(KEY_DISPLAY_MODE, "dual");
    t.game_runs(4242);
    t.plug(true);
    assert_eq!(t.main_now(), "");
    assert_eq!(t.second(), "");
    t.game_runs(0);
    assert_eq!(t.main_now(), "monitor");
}

/// CU-TURN-11: the panel's plane that turned the game's picture is upright before Nano lights the panel.
#[test]
fn a_plane_left_turned_is_upright_when_the_leases_end() {
    let t = device();
    t.card().rotation = [(50, ROTATE_0), (57, ROTATE_90)].into();
    t.card().plane_crtc = [(50, 68), (57, 85)].into();
    t.start();
    // The probe looks at no plane's rotation.
    assert!(t.card().kms_calls.is_empty());
    t.set_key(KEY_DISPLAY_MODE, "dual");
    assert_eq!(t.launch(), BOTH);
    t.end_launch();
    assert_eq!(t.launches_ended.get(), 1);
    assert_eq!(t.card().kms_calls, ["atomic 57 fb 0 crtc 0 rotation 1"]);
    assert!(!t.at_end.master.get());
    assert!(t.card().leases.is_empty());
}

#[test]
fn the_panel_as_the_main_screen_goes_to_the_game() {
    let t = dual();
    t.set_key(KEY_DISPLAY_MAIN, "panel");
    assert_eq!(t.launch(), BOTH);
    assert_eq!(t.leased(), "DSI-1 HDMI-A-1");
    assert_eq!(t.env(), ["THIMSY_OUTPUT=panel"]);
}

#[test]
fn no_leases_for_a_game_without_the_hook() {
    let t = dual();
    t.game().hook = b"off".to_vec();
    t.calls();
    assert_eq!(t.launch(), []);
    assert!(t.calls().is_empty());
    assert!(t.logged("ppsspp takes no plane hook: no leases, one screen"));
    t.game().hook = b"on".to_vec();
    t.game().display = b"wayland".to_vec();
    assert_eq!(t.launch(), []);
}

/// A launch whose plane hook will not run gets no leases (review of #75): with the session master and no hook to draw
/// through a lease, the game would have no picture. It opens the card itself.
#[test]
fn no_leases_in_safe_mode() {
    let t = dual();
    t.set(KEY_SAFE_MODE, "1");
    t.calls();
    assert_eq!(t.launch(), []);
    assert!(t.calls().is_empty());
    assert!(!t.card().master);
    assert_eq!(t.leased(), "");
    assert!(t.logged("ppsspp runs without the plane hook (safe mode): no leases, one screen"));
    // No THIMSY_OUTPUT either.
    assert!(t.env().is_empty());
    // A program that links the hook leaves it unused in safe mode (THIMSY_HOOK=none): none either.
    t.end_launch();
    t.game().kind = b"retroarch".to_vec();
    assert_eq!(t.launch(), []);
    assert!(t.calls().is_empty());
    // Out of safe mode the linked hook draws through the leases.
    t.end_launch();
    t.set(KEY_SAFE_MODE, "");
    assert_eq!(t.launch(), BOTH);
}

/// The panel kept as the main screen, a monitor beside it, and a game with no leases: it finds both on the card, so it
/// is told the panel's connector.
#[test]
fn a_game_without_leases_is_told_the_panel_that_is_the_main_screen() {
    let t = dual();
    t.set_key(KEY_DISPLAY_MAIN, "panel");
    t.set(KEY_SAFE_MODE, "1");
    assert_eq!(t.launch(), []);
    assert_eq!(t.env(), ["THIMSY_OUTPUT=DSI-1"]);
    t.end_launch();
    assert!(t.env().is_empty());
    // A definition with "hook: none" too.
    t.set(KEY_SAFE_MODE, "");
    t.game().hook = b"off".to_vec();
    t.launch();
    assert_eq!(t.env(), ["THIMSY_OUTPUT=DSI-1"]);
}

/// The hook knows the panel's colour as "panel": a game it runs in is not given the connector's name.
#[test]
fn a_game_with_the_hook_but_no_leases_is_not_told_a_connector() {
    let t = dual();
    t.set_key(KEY_DISPLAY_MAIN, "panel");
    t.card().refuse_leases = true;
    assert_eq!(t.launch(), []);
    assert!(t.env().is_empty());
}

#[test]
fn no_leases_when_the_games_abi_has_no_hook_copy() {
    let t = dual();
    // A 32-bit port; its copy of the hook is not installed.
    t.game().abi = b"armhf".to_vec();
    t.calls();
    assert_eq!(t.launch(), []);
    assert!(t.calls().is_empty());
    assert!(!t.card().master);
    assert!(t.logged("ppsspp runs without the plane hook ("));
    // With the armhf copy installed the same launch gets its two leases.
    t.end_launch();
    t.write(HOOK_LIB_32, "");
    assert_eq!(t.launch(), BOTH);
}

/// A card that cannot be opened when the session starts (its node not made yet) is no verdict (review of #75): "0"
/// would stand for the whole boot. It is tried again at the first launch.
#[test]
fn a_card_not_there_yet_is_tried_again_at_the_first_launch() {
    let t = device();
    t.no_card_yet.set(true);
    t.set(KEY_DISPLAY_MODE, "dual");
    t.start();
    assert_eq!(t.value(KEY_DISPLAY_LEASES), "");
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "0");
    assert!(t.logged("display leases not tried: cannot open"));
    // The probe gave no verdict.
    assert!(!t.logged("display leases do not work here ("));
    t.no_card_yet.set(false);
    assert_eq!(t.launch(), BOTH);
    assert_eq!(t.value(KEY_DISPLAY_LEASES), "1");
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "1");
}

#[test]
fn no_leases_on_one_screen() {
    let t = started();
    // Docked mode.
    assert_eq!(t.launch(), []);
    assert!(!t.card().master);
}

#[test]
fn probed_at_the_first_launch_when_nano_had_the_card() {
    let t = device();
    t.nano_running.set(true);
    t.set(KEY_DISPLAY_MODE, "dual");
    t.start();
    assert_eq!(t.value(KEY_DISPLAY_LEASES), "");
    // Nano exits for the launch.
    t.nano_running.set(false);
    assert_eq!(t.launch(), BOTH);
    assert_eq!(t.value(KEY_DISPLAY_LEASES), "1");
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "1");
}

#[test]
fn a_card_that_cannot_serve_both_screens() {
    let t = device();
    t.card().encoders = vec![(169, 1), (171, 1)];
    t.start();
    t.set_key(KEY_DISPLAY_MODE, "dual");
    assert_eq!(t.launch(), []);
    assert!(!t.card().master);
    assert!(t.card().leases.is_empty());
    assert!(t.logged("dual: no leases for this launch: the card has no CRTC"));
}

#[test]
fn a_second_descriptor_for_the_game_is_not_passed_on() {
    let t = build(DEVICE, true, true);
    t.start();
    t.set_key(KEY_DISPLAY_MODE, "dual");
    assert_eq!(t.launch(), BOTH);
    assert!(t.logged("Zgreedy: a second launch descriptor for one child: not passed on"));
}

#[test]
fn stopping_the_session_takes_the_leases_back() {
    let t = dual();
    assert_eq!(t.launch(), BOTH);
    t.host.stop();
    assert!(t.card().leases.is_empty());
    assert!(!t.card().master);
}

// ---- Main Screen through the module (DUAL-2, CU-DUAL-14): the trial, Keep, its end and a game -----------------------

fn ask(t: &Test, args: &str) -> String {
    t.ask(&format!("dual-main:{args}"))
}

/// Started in Dual Screen.
fn arranged() -> Test {
    let t = device();
    t.set(KEY_DISPLAY_MODE, "dual");
    t.start();
    t
}

#[test]
fn the_second_id_shows_the_rows() {
    let t = arranged();
    assert_eq!(t.value(KEY_DISPLAY_SECOND_ID), "1");
    t.plug(false);
    assert_eq!(t.value(KEY_DISPLAY_SECOND_ID), "-1");
}

#[test]
fn a_trial_not_kept_gives_the_monitor_back() {
    let t = arranged();
    assert_eq!(ask(&t, "try panel"), "ok");
    assert_eq!(t.main_now(), "panel");
    assert_eq!(t.second(), "HDMI-A-1");
    // Not kept yet.
    assert_eq!(t.value(KEY_DISPLAY_MAIN), "");
    assert_eq!(ask(&t, "try panel"), "error:trial");
    // Nano's Keep This Main Screen? counts down its own 15 (MonitorModes.h, held by monitormodes_test).
    assert_eq!(MAIN_TRIAL_MS, 15_000 as Ms);
    t.advance(MAIN_TRIAL_MS - 1);
    assert_eq!(t.main_now(), "panel");
    t.advance(1);
    assert_eq!(t.main_now(), "monitor");
    assert_eq!(t.second(), "DSI-1");
    assert!(t.logged("trial was not kept"));
    assert_eq!(ask(&t, "keep"), "error:trial");
}

#[test]
fn keep_and_back() {
    let t = arranged();
    assert_eq!(ask(&t, "try panel"), "ok");
    assert_eq!(ask(&t, "keep"), "ok");
    assert_eq!(t.value(KEY_DISPLAY_MAIN), "panel");
    t.advance(MAIN_TRIAL_MS + 1000);
    // Kept: the trial's timer is gone.
    assert_eq!(t.main_now(), "panel");
    assert_eq!(ask(&t, "try monitor"), "ok");
    assert_eq!(t.value(KEY_DISPLAY_MAIN), "monitor");
    assert_eq!(t.main_now(), "monitor");
}

/// Full storage: the choice cannot be stored, so Nano is not told it was kept. Only the persist file's write fails; the
/// runtime keys are on a tmpfs.
#[test]
fn a_choice_that_cannot_be_stored_is_not_kept() {
    let t = arranged();
    let ask_with_full_storage = |args| {
        let fail = |temp: &[u8]| {
            if text(temp).contains("persist.props") {
                let _ = std::fs::remove_file(thimsy_base::path(temp));
            }
        };
        with_write_hook(t.root(), fail, || ask(&t, args))
    };
    assert_eq!(ask(&t, "try panel"), "ok");
    assert_eq!(ask_with_full_storage("keep"), "error:save");
    assert_eq!(t.value(KEY_DISPLAY_MAIN), "");
    // Back at once, not at the trial's end.
    assert_eq!(t.main_now(), "monitor");
    assert_eq!(ask(&t, "keep"), "error:trial");
    // The way back to the monitor: the kept panel stays what it is.
    assert_eq!(ask(&t, "try panel"), "ok");
    assert_eq!(ask(&t, "keep"), "ok");
    assert_eq!(ask_with_full_storage("try monitor"), "error:save");
    assert_eq!(t.value(KEY_DISPLAY_MAIN), "panel");
    assert_eq!(t.main_now(), "panel");
}

#[test]
fn revert_and_unplug_end_the_trial() {
    let t = arranged();
    assert_eq!(ask(&t, "try panel"), "ok");
    assert_eq!(ask(&t, "revert"), "ok");
    assert_eq!(t.main_now(), "monitor");
    assert_eq!(ask(&t, "try panel"), "ok");
    t.plug(false);
    assert_eq!(t.main_now(), "");
    t.plug(true);
    // The trial did not survive the unplug.
    assert_eq!(t.main_now(), "monitor");
    assert!(t.logged("no longer arranged"));
}

/// A launch begun during the trial (review of #79): nothing can answer Keep once Nano has gone, and the trial's timer
/// must not change the main screen under the game's lease. The trial ends there: the game gets the monitor, and nothing
/// changes when the 15 s are over.
#[test]
fn a_launch_during_the_trial_ends_it_and_the_timer_changes_nothing_under_the_game() {
    let t = arranged();
    assert_eq!(ask(&t, "try panel"), "ok");
    assert_eq!(t.main_now(), "panel");
    t.advance(5000);
    let given = t.launch();
    t.game_pgid.set(4242);
    assert!(t.logged("trial was not kept before the launch"));
    assert_eq!(t.main_now(), "monitor");
    assert_eq!(given, BOTH);
    // The game on the monitor.
    assert_eq!(t.leased(), "HDMI-A-1 DSI-1");
    assert_eq!(t.second(), "DSI-1");
    // Past the trial's time, the game running.
    t.advance(MAIN_TRIAL_MS);
    assert_eq!(t.main_now(), "monitor");
    assert_eq!(t.second(), "DSI-1");
    assert_eq!(t.leased(), "HDMI-A-1 DSI-1");
    // The timer's own end never ran.
    assert!(!t.logged("trial was not kept: the monitor"));
    assert_eq!(ask(&t, "keep"), "error:trial");
    assert_eq!(t.value(KEY_DISPLAY_MAIN), "");
    t.game_pgid.set(0);
    t.end_launch();
    assert_eq!(t.main_now(), "monitor");
}

/// The same for a kept app that comes back during the trial: Nano's launcher takes it for the monitor's.
#[test]
fn a_kept_app_coming_back_ends_the_trial_too() {
    let t = arranged();
    assert_eq!(ask(&t, "try panel"), "ok");
    t.game_runs(4242);
    assert!(t.logged("trial was not kept before the launch"));
    assert_eq!(t.main_now(), "monitor");
    assert_eq!(ask(&t, "keep"), "error:trial");
    assert_eq!(t.value(KEY_DISPLAY_MAIN), "");
}

#[test]
fn not_while_a_game_holds_the_main_screen() {
    let t = arranged();
    t.game_pgid.set(4242);
    assert_eq!(ask(&t, "try panel game org.ppsspp.ppsspp"), "error:game");
    assert_eq!(t.main_now(), "monitor");
}

// ---- Two built-in panels (CU-DUAL-PANEL-5) --------------------------------------------------------------------------

/// The RG DS, started: two DSI panels, the second on video port 1 (a guess until it has a board).
fn two_panels() -> Test {
    let t = build(TWO_PANELS, true, false);
    {
        let second = &mut t.card().connectors[1];
        (second.kind, second.number) = (DSI, 2);
    }
    t.hdmi(false);
    t.write("/sys/class/drm/card0-DSI-2/status", "connected\n");
    t.start();
    t
}

#[test]
fn nanos_menu_panel_goes_to_the_game_the_other_to_the_overlay() {
    let t = two_panels();
    // Until Nano names its menu's panel.
    assert_eq!(t.value(KEY_DISPLAY_PANEL_SECOND), "");
    assert_eq!(t.value(KEY_DISPLAY_PANELS_SPLIT), "0");
    t.set_key(KEY_DISPLAY_PANEL_MAIN, "DSI-2");
    assert_eq!(t.value(KEY_DISPLAY_PANEL_SECOND), "DSI-1");
    // Cap::ControlCenter (CU-DUAL-PANEL-7), not Dual Screen.
    assert_eq!(t.value(KEY_DISPLAY_PANELS_SPLIT), "1");
    assert_eq!(t.value(KEY_DISPLAY_DUAL), "0");
    assert_eq!(t.second(), "");
    assert_eq!(t.launch(), BOTH);
    assert_eq!(t.leased(), "DSI-2 DSI-1");
    // The panel by name: "panel" names two.
    assert_eq!(t.env(), ["THIMSY_OUTPUT=DSI-2"]);
    t.end_launch();
    assert!(t.card().leases.is_empty());
}

fn dual_stack(t: &Test) {
    let mark = (LAUNCH_DUAL_STACK.into(), b"1".to_vec());
    t.game().extra.extend([mark]);
}

/// Dual-Stack Display (CU-DUAL-PANEL-8): a game launch.json marks gets one lease of both panels, the menu's on top, and
/// the overlay none; the hook is told the lower panel.
#[test]
fn a_dual_stack_game_leases_both_panels() {
    let t = two_panels();
    t.set_key(KEY_DISPLAY_PANEL_MAIN, "DSI-2");
    dual_stack(&t);
    assert_eq!(t.launch(), [LaunchFdFor::Game]);
    assert_eq!(t.leased(), "DSI-2+DSI-1");
    let leases: Vec<Vec<u32>> = t.card().leases.values().cloned().collect();
    assert_eq!(leases.len(), 1);
    for connector in [172, 170] {
        assert!(leases[0].contains(&connector), "{connector}");
    }
    assert_eq!(
        t.env(),
        ["THIMSY_OUTPUT=DSI-2", "THIMSY_OUTPUT_BELOW=DSI-1"]
    );
    t.end_launch();
    assert!(t.card().leases.is_empty());
    assert_eq!(t.leased(), "");
    assert!(t.env().is_empty());
}

/// A Dual-Stack game on one screen (or one panel left) is an ordinary game.
#[test]
fn dual_stack_needs_two_panels() {
    let t = dual();
    dual_stack(&t);
    // Dual Screen's two leases, as for any game.
    assert_eq!(t.launch(), BOTH);
}

#[test]
fn one_panel_left_is_one_screen() {
    let t = two_panels();
    t.set_key(KEY_DISPLAY_PANEL_MAIN, "DSI-2");
    t.write("/sys/class/drm/card0-DSI-1/status", "disconnected\n");
    t.hotplug();
    assert_eq!(t.value(KEY_DISPLAY_PANEL_SECOND), "");
    assert_eq!(t.value(KEY_DISPLAY_PANELS_SPLIT), "0");
    assert_eq!(t.launch(), []);
}
