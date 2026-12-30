// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Keep Running in the Launch module: an app that stays behind the home with a display lease of its own, comes back,
//! makes room for another copy, and ends at a power-off or for want of memory; and the card, which stays open between
//! Nano and a program. The card is a fake one (fake_kms.rs).

use std::cell::{Cell, RefCell, RefMut};
use std::fs::File;
use std::io::PipeReader;
use std::ops::Deref;
use std::os::fd::{AsRawFd, RawFd};
use std::os::unix::fs::{MetadataExt, chown};
use std::rc::Rc;

use thimsy_base::json::{self, Value};
use thimsy_base::process::{SIGKILL, SIGTERM, Status};
use thimsy_base::socket::packet_pair;
use thimsy_base::sys::{POLLHUP, PollFd, effective_ids, poll_fds};

use super::fake_kms::{FakeKms, State};
use super::launch::*;
use crate::core::Ms;
use crate::core::module::{Module, SleepPhase};
use crate::modules::battery::{PROMPT_DIR, TOAST_KEY};
use crate::modules::launch::parked::*;
use crate::modules::launch::screen::{LEFT_PICTURE_KEY, LEFT_PICTURE_MS, NANO_ON_CARD_KEY};
use crate::modules::launch::spec::{LAUNCH_JSON, STAGE_GRACE_MS, Spec, parse_spec};
use crate::modules::launch::*;
use crate::testing::text;

/// The same app with another game
const OTHER_GAME: &str = r#"{"version": 1, "definition": "ppsspp", "kind": "standalone",
  "argv": ["/usr/bin/ppsspp", "/r/b.iso"], "package": "org.ppsspp.ppsspp", "rom": "/r/b.iso"}"#;
/// It asks for longer to close.
const SLOW: &str = r#"{"version": 1, "definition": "ppsspp", "kind": "standalone", 
  "argv": ["/usr/bin/ppsspp", "/r/a.iso"], "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso",
  "close_grace_ms": 15000}"#;
const PPSSPP_TURNED_PANEL: &str = r#"{"version": 1, "definition": "ppsspp", "kind": "standalone",
  "argv": ["/usr/bin/ppsspp", "--fullscreen", "/r/a.iso"], "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso",
  "rotation": 270, "rotation_mode": "sdl", "sdl_program": "1"}"#;
const FLYCAST: &str = r#"{"version": 1, "definition": "flycast", "kind": "standalone",
  "argv": ["/usr/bin/flycast", "/r/c.chd"], "package": "com.flycast.emulator", "rom": "/r/c.chd"}"#;
const BROWSER: &str = r#"{"version": 1, "definition": "cog", "kind": "app", "argv": ["/c"], "package": "emu:cog",
  "browser": "1"}"#;
const PAGE: &str = r#"{"version": 1, "definition": "cog", "kind": "app", "argv": ["/c", "https://example.org/"],
  "package": "emu:cog", "browser": "1", "url": "https://example.org/"}"#;

const PACKAGES_KEY: &str = "persist.gammaos.nano.background_pkgs";
const LEASES_KEY: &str = "sys.thimsy.display.leases";
const PID_KEY: &str = "sys.thimsy.game.pid";
const PSP_PARKED: &str = "1:org.ppsspp.ppsspp";
/// The wait for a parked copy that is replaced, and for the park or close that a switch waits for, with the default
/// grace
const REPLACE_WAIT: Ms = close_limit(STAGE_GRACE_MS);

/// DRM_MODE_ROTATE_*
const ROTATE_0: u64 = 1;
const ROTATE_90: u64 = 2;
const ROTATE_270: u64 = 8;

/// The session on a handheld that keeps apps, with a fake card
struct Kept {
    rig: Rig,
    kms: Rc<FakeKms>,
}

impl Deref for Kept {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

/// The files of the card that the session opened, and whether it can make a launch channel
#[derive(Default)]
struct Files {
    /// The other end of each
    opened: RefCell<Vec<PipeReader>>,
    no_channel: Cell<bool>,
}

impl Files {
    fn count(&self) -> usize {
        self.opened.borrow().len()
    }

    /// Whether the session still has the nth open, or closes it in so many milliseconds. (A child that another test
    /// starts may hold a copy until its exec.)
    fn is_open(&self, n: usize, wait: i32) -> bool {
        let mut fds = [PollFd {
            fd: self.opened.borrow()[n].as_raw_fd(),
            events: 0,
            revents: 0,
        }];
        poll_fds(&mut fds, wait).unwrap();
        fds[0].revents & POLLHUP == 0
    }
}

impl Kept {
    fn with(kms: Rc<FakeKms>, io: LaunchIo, more: Vec<Box<dyn Module>>) -> Self {
        let rig = Rig::with(io, more);
        rig.install_stage();
        rig.launch_json(PPSSPP_LAUNCH);
        rig.write(KEEP_RUNNING_MARKER, "");
        rig.write(
            MEMINFO,
            "MemTotal:        1913408 kB\nMemAvailable:    900000 kB\n",
        );
        rig.set(PACKAGES_KEY, "com.flycast.emulator,org.ppsspp.ppsspp");
        rig.set(LEASES_KEY, "1");
        for id in ["flycast", "cog"] {
            let kind = if id == "cog" { "app" } else { "standalone" };
            rig.write(
                &format!("/usr/share/thimsy/emulators/{id}.json"),
                format!(
                    r#"{{"id": "{id}", "kind": "{kind}", "browser": {}}}"#,
                    id == "cog"
                ),
            );
        }
        Self { rig, kms }
    }

    /// Not started
    fn new() -> Self {
        Self::watching(Vec::new())
    }

    fn watching(more: Vec<Box<dyn Module>>) -> Self {
        let kms: Rc<FakeKms> = Rc::default();
        let io = LaunchIo {
            open: Box::new(|_| Ok(File::open("/dev/null")?.into())),
            ioctl: Rc::clone(&kms) as _,
            ..LaunchIo::default()
        };
        Self::with(kms, io, more)
    }

    /// Its files of the card are counted. With `just_gone` Nano has just gone as each is opened: the kernel makes the
    /// first file there the master.
    fn counting(just_gone: bool) -> (Self, Rc<Files>) {
        let files: Rc<Files> = Rc::default();
        let kms: Rc<FakeKms> = Rc::default();
        let (opens, card, fails) = (Rc::clone(&files), Rc::clone(&kms), Rc::clone(&files));
        let io = LaunchIo {
            open: Box::new(move |_| {
                let (reader, writer) = std::io::pipe()?;
                opens.opened.borrow_mut().push(reader);
                card.0.borrow_mut().master |= just_gone;
                Ok(writer.into())
            }),
            ioctl: Rc::clone(&kms) as _,
            channel: Box::new(move || {
                if fails.no_channel.get() {
                    return Err(std::io::Error::other("no pair"));
                }
                packet_pair()
            }),
        };
        (Self::with(kms, io, Vec::new()), files)
    }

    fn started() -> Self {
        let rig = Self::new();
        rig.start();
        rig
    }

    /// The kernel has PSI.
    fn with_psi() -> Self {
        let rig = Self::new();
        rig.write(PRESSURE_MEMORY, "");
        rig.start();
        rig
    }

    fn card(&self) -> RefMut<'_, State> {
        self.kms.0.borrow_mut()
    }

    /// What was done to the planes and CRTCs since the last look
    fn shown(&self) -> Vec<String> {
        std::mem::take(&mut self.card().kms_calls)
    }

    fn is_master(&self) -> bool {
        self.card().master
    }

    fn leases(&self) -> usize {
        self.card().leases.len()
    }

    /// The connector of the last lease that the card gave: its first object
    fn last_lease(&self) -> String {
        let card = self.card();
        let mut leases = card.calls.iter().filter_map(|c| c.strip_prefix("lease "));
        let last = leases.next_back().expect("a lease");
        last.split(',').next().unwrap().to_owned()
    }

    /// Nano has the card, or has let it go.
    fn nano_on_card(&self, on: &str) {
        self.set(NANO_ON_CARD_KEY, on);
        self.host.key_changed(NANO_ON_CARD_KEY);
    }

    #[track_caller]
    fn park(&self, run: &Run) {
        self.says(&run.stage, "parked");
    }

    /// The first launch, parked behind the home
    #[track_caller]
    fn parked_run(&self) -> Run {
        let run = self.run(1);
        self.park(&run);
        run
    }

    /// parked.json
    fn parked(&self) -> Vec<Value> {
        let text = self.read("/run/thimsy/parked.json");
        let list = json::parse(text.as_bytes(), Default::default());
        list.expect("parked.json").elements().to_vec()
    }

    /// The one entry of parked.json closes.
    #[track_caller]
    fn lists_one_that_closes(&self) -> Value {
        let list = self.parked();
        assert_eq!(list.len(), 1);
        assert!(list[0]["closing"].as_bool(false));
        list[0].clone()
    }

    /// The pressure trigger's descriptor
    #[track_caller]
    fn psi(&self) -> RawFd {
        let fds = self.priority.borrow();
        assert_eq!(fds.len(), 1);
        *fds.first().unwrap()
    }

    fn write_events(&self, launch: i32, populated: u8) {
        let events = self.cgroup(&format!("launch-{launch}/game/cgroup.events"));
        self.write(&events, format!("populated {populated}\nfrozen 0\n"));
    }

    fn oom(&self, n: usize) -> String {
        format!("/proc/{}/oom_score_adj", self.pid(n))
    }

    /// The game is in its cgroup, with a plain oom_score_adj.
    fn in_cgroup(&self, run: &Run) {
        let procs = self.cgroup("launch-1/game/cgroup.procs");
        self.write(&procs, format!("{}\n", self.pid(run.game)));
        self.write(&self.oom(run.game), "0\n");
    }

    /// Both of a launch's processes were killed.
    #[track_caller]
    fn both_killed(&self, run: &Run) {
        self.killed(run.game);
        self.killed(run.stage.n);
    }

    fn launch_spec(&self) -> Spec {
        parse_spec(self.read(LAUNCH_JSON).as_bytes()).expect("launch.json")
    }
}

// ---- The card between Nano and the program --------------------------------------------------------------------------

/// CU-ARCD-JOEY64-3: Nano's "Starting..." stays on the screen while the program starts, which needs a file of the card
/// open from before Nano goes until the program has its own. The session's is never the master.
#[test]
fn the_card_stays_open_from_nano_to_the_program() {
    let (rig, files) = Kept::counting(true);
    rig.set(PACKAGES_KEY, ""); // no lease of its own
    rig.start();
    assert_eq!(files.count(), 0);

    rig.nano_on_card("1");
    assert_eq!(files.count(), 1);
    assert!(!rig.is_master());
    rig.nano_on_card("0"); // drmStop: Nano has left its picture and let the card go
    assert!(files.is_open(0, 0));
    rig.run(1);
    assert!(files.is_open(0, 0));
    assert_eq!(files.count(), 1);
    assert!(!rig.is_master());
    rig.host.stop();
    assert!(!files.is_open(0, 1000));
}

/// CU-ARCD-19: the launcher's last picture stays on the screen until Nano goes on from it, which takes a file of the
/// card that is open all the way home.
#[test]
fn the_card_stays_open_from_the_program_to_nano() {
    let (rig, files) = Kept::counting(false);
    rig.set(NANO_ON_CARD_KEY, "1"); // a Nano that was there before this session
    rig.start();
    assert_eq!(files.count(), 1);
    let a = rig.run(1);
    let before = files.count(); // the launch's own lease opened the card as well
    assert_eq!(rig.value(LEFT_PICTURE_KEY), "");
    rig.park(&a); // Nano comes back
    assert_eq!(rig.home_returns(), 1);
    assert!(files.is_open(0, 0));
    assert_eq!(rig.value(LEFT_PICTURE_KEY), "1");

    // Nano takes the picture; it ends without a launch and comes back: still the one file.
    rig.set(LEFT_PICTURE_KEY, "");
    for on in ["1", "0", "1"] {
        rig.nano_on_card(on);
    }
    assert_eq!(files.count(), before);
    rig.advance(LEFT_PICTURE_MS);
    assert!(files.is_open(0, 0));
    // It went for a launch that cannot start: its "Starting..." is there for the next Nano.
    rig.launch_json(r#"{"definition": "retroarch", "argv": ["/a"]}"#);
    assert_eq!(rig.ask("2:launch"), "");
    files.no_channel.set(true); // no stage
    rig.host.launch_ready();
    assert_eq!(rig.home_returns(), 2);
    assert!(files.is_open(0, 0));
    assert_eq!(rig.value(LEFT_PICTURE_KEY), "1");

    // That Nano never comes: a picture that answers nothing does not stay. The parked game still has the card open, so
    // closing the file alone would leave it.
    rig.card().plane_crtc = [(57, 85), (64, 85)].into();
    rig.card().crtc_fb = [(85, 1)].into();
    rig.shown();
    rig.advance(LEFT_PICTURE_MS - 1);
    assert!(files.is_open(0, 0));
    assert!(rig.shown().is_empty());
    rig.advance(1);
    assert!(!files.is_open(0, 1000));
    assert_eq!(rig.shown(), ["plane 64 off", "off 85"]);
    assert!(!rig.is_master());
    assert_eq!(rig.value(LEFT_PICTURE_KEY), "");
    rig.nano_on_card("0");
    rig.nano_on_card("1"); // and one that does after all has its file again
    let last = files.count() - 1;
    assert!(files.is_open(last, 0));
}

/// Without a file of the card the kernel's console is there by now: no picture for Nano to go on from.
#[test]
fn no_picture_is_left_without_the_card() {
    let rig = Kept::started();
    rig.parked_run();
    assert_eq!(rig.home_returns(), 1);
    assert_eq!(rig.value(LEFT_PICTURE_KEY), "");
}

/// CU-ARCD-19: a switch's next program is not to come up under the launcher's last picture.
#[test]
fn a_launcher_left_on_a_plane_is_off_between_games() {
    let rig = Kept::new();
    rig.card().plane_crtc = [(57, 85), (64, 85)].into();
    rig.set(PACKAGES_KEY, "");
    rig.start();
    let a = rig.run(1);
    assert!(rig.shown().is_empty());
    rig.says(&a.stage, "between");
    assert_eq!(rig.shown(), ["plane 64 off"]); // the primary: the next mode set
    assert!(!rig.is_master());
}

#[test]
fn a_launcher_left_on_a_plane_is_off_before_the_launch_that_follows() {
    let rig = Kept::started();
    let a = rig.run(1);
    rig.launch_json(RETROARCH_LAUNCH);
    assert_eq!(rig.ask("2:next:park"), "ok");
    rig.card().plane_crtc = [(64, 85)].into();
    rig.shown();
    rig.park(&a);
    assert_eq!(rig.home_returns(), 0);
    assert_eq!(rig.shown(), ["plane 64 off"]);
    assert!(!rig.is_master());
    assert_eq!(rig.value(LEFT_PICTURE_KEY), "");
}

// ---- ROOT-ORDERS-1 --------------------------------------------------------------------------------------------------
// The stage runs as nano and a game as another user, so it asks the session, which is root, to signal the game it runs.
// The message names no process: only this launch's own is reached.

#[test]
fn the_stage_has_its_game_signalled() {
    let rig = Kept::started();
    let a = rig.run(1);
    rig.says(&a.stage, "signal term");
    assert_eq!(rig.ended(a.game), Status::Signaled(SIGTERM));
    assert!(rig.runs(a.stage.n)); // and nothing else
    rig.killed(a.game);
}

#[test]
fn the_stage_has_its_game_killed() {
    let rig = Kept::started();
    let a = rig.run(1);
    rig.says(&a.stage, "signal kill");
    assert_eq!(rig.ended(a.game), Status::Signaled(SIGKILL));
    rig.killed(a.game);
}

#[test]
fn a_parked_launchs_stage_has_its_own_game_signalled() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.launch_json(RETROARCH_LAUNCH); // the same app would come back
    let b = rig.run(2); // another game in front
    a.stage.say("signal cont");
    rig.says(&a.stage, "signal term");
    assert_eq!(rig.ended(a.game), Status::Signaled(SIGTERM));
    assert!(rig.runs(b.game));
    rig.killed(a.game);
}

#[test]
fn a_signal_before_the_game_runs_reaches_nothing() {
    let rig = Kept::started();
    rig.launch(1);
    assert_eq!(rig.started(), 1);
    rig.says(&rig.stage(), "signal kill");
    assert!(rig.runs(0));
    assert!(rig.logged("but no game runs"));
}

// ---- Parked, and back -----------------------------------------------------------------------------------------------

/// Sections 2 to 6: a kept launch has its own lease; parked, it keeps its cgroups and processes, its lease is revoked
/// and master dropped, the keys say no game runs, and Nano comes back; resumed, it gets a new lease with `unpark`, its
/// keys and its oom_score_adj come back; it then ends as any.
#[test]
fn a_kept_launch_parks_behind_the_home_and_resumes() {
    let rig = Kept::started();
    assert_eq!(rig.value(KEEP_RUNNING_KEY), "1");
    let a = rig.run(1);
    let env = |name: &str| rig.env(a.game, name).unwrap_or_default();
    assert_eq!(env("THIMSY_DRM_LEASE_FD"), "9"); // its own lease, by the hook's open()
    assert_eq!(env("THIMSY_STAGE_SOCK"), "/run/thimsy/stage.sock");
    assert!(rig.is_master());
    assert_eq!(rig.leases(), 1);
    assert_eq!(rig.value("sys.thimsy.game.package"), "org.ppsspp.ppsspp");
    rig.in_cgroup(&a);

    rig.park(&a);
    assert_eq!(rig.home_returns(), 1); // Nano comes back
    assert!(!rig.is_master());
    assert_eq!(rig.leases(), 0);
    // padd's Back hold and its app opening see no game.
    for name in ["game.pid", "stage.pid", "game.definition", "game.package"] {
        assert_eq!(rig.value(&format!("sys.thimsy.{name}")), "", "{name}");
    }
    assert_eq!(rig.value(PARKED_KEY), PSP_PARKED);
    assert!(rig.there(1));
    assert!(rig.runs(a.game));
    assert_eq!(rig.read(&rig.oom(a.game)), "900");
    let list = rig.parked();
    assert_eq!(list.len(), 1);
    assert_eq!(list[0]["n"].as_int(), Some(1));
    assert_eq!(list[0]["definition"], "ppsspp".into());
    assert_eq!(list[0]["rom"], "/r/a.iso".into());

    assert_eq!(
        rig.ask("2:launch:resume:1"),
        "error:launch takes no argument"
    ); // the choice is the session's
    // Nano writes launch.json before each request; after the resume it says how the app was started again (the live
    // turn reads its rotation there, parity item 20), and it is still its writer's file: one the session (root) owned
    // could not be replaced by nano in the sticky /run/thimsy.
    rig.launch_json(
        r#"{"version": 1, "definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/ppsspp"],
            "package": "org.ppsspp.ppsspp", "rotation": 90}"#,
    );
    let file = rig.root().at(LAUNCH_JSON);
    let file = thimsy_base::path(&file);
    let root = effective_ids().0 == 0;
    if root {
        chown(file, Some(1000), Some(1000)).unwrap();
    }
    rig.launch(2);
    // With the new lease, for the game's plane hook
    assert_eq!(a.stage.hears_with_fd(), ("unpark".into(), true));
    assert_eq!(rig.last_answer(), "2:ok");
    assert_eq!(rig.read(LAUNCH_JSON), PPSSPP_LAUNCH);
    if root {
        let owner = file.metadata().unwrap();
        assert_eq!((owner.uid(), owner.gid()), (1000, 1000));
    }
    assert!(rig.is_master());
    assert_eq!(rig.leases(), 1);
    assert_eq!(rig.value(PID_KEY), rig.pid(a.game).to_string());
    let stage = rig.pid(a.stage.n).to_string();
    assert_eq!(rig.value("sys.thimsy.stage.pid"), stage);
    assert_eq!(rig.value("sys.thimsy.game.definition"), "ppsspp");
    assert_eq!(rig.value("sys.thimsy.game.package"), "org.ppsspp.ppsspp");
    assert_eq!(rig.value(PARKED_KEY), "");
    assert!(rig.parked().is_empty());
    assert_eq!(rig.read(&rig.oom(a.game)), "0");
    rig.says(&a.stage, "unparked");

    rig.game_ends(&a);
    rig.end(a.stage.n, SIGTERM);
    assert_eq!(rig.home_returns(), 2);
    assert!(!rig.is_master());
    assert_eq!(rig.leases(), 0);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
}

/// CU-TURN-11: a plane that turned the game's picture keeps its rotation in the kernel when the game loses its lease,
/// and Nano's plain mode set would be shown with it. The session puts the plane upright first.
#[test]
fn a_plane_a_parked_game_left_turned_is_upright_before_nano() {
    let rig = Kept::new();
    rig.card().rotation = [(50, ROTATE_0), (57, ROTATE_90)].into();
    rig.card().plane_crtc = [(57, 85)].into();
    rig.start();
    let a = rig.run(1);
    assert!(rig.shown().is_empty()); // a running game's planes are its own
    rig.park(&a);
    assert_eq!(rig.home_returns(), 1); // Nano comes back
    assert_eq!(rig.shown(), ["atomic 57 fb 0 crtc 0 rotation 1"]);
    assert!(
        rig.card()
            .calls
            .ends_with(&["revoke 1".into(), "drop_master".into()])
    );
    assert_eq!(rig.card().rotation[&57], ROTATE_0);
    assert!(!rig.is_master());
    assert!(rig.logged("plane 57 was left turned"));
}

/// The same for a game that has no lease and was killed: before its stage hears of the exit, so what the stage shows
/// between two games is upright too. While another process of the game's lives, not yet.
#[test]
fn a_plane_a_killed_game_left_turned_is_upright_before_the_next_picture() {
    let rig = Kept::new();
    rig.launch_json(RETROARCH_LAUNCH);
    let turn = |rig: &Kept| {
        rig.card().rotation = [(57, ROTATE_270)].into();
        rig.card().plane_crtc = [(57, 85)].into();
    };
    turn(&rig);
    rig.start();
    let a = rig.run(1);
    assert!(!rig.is_master());
    rig.end(a.game, SIGKILL);
    assert_eq!(rig.shown(), ["atomic 57 fb 0 crtc 0 rotation 1"]);
    assert!(!rig.is_master()); // the stage's own programs, and Nano, take it next
    let exited = format!("exited {} signal 9", rig.pid(a.game));
    assert_eq!(a.stage.hears(), exited);
    rig.end(a.stage.n, SIGTERM);
    assert_eq!(rig.home_returns(), 1);
    assert!(rig.shown().is_empty()); // nothing left to put right

    turn(&rig);
    let a = rig.run(2);
    rig.write_events(2, 1);
    rig.end(a.game, SIGTERM); // the port's script ended, its program goes on
    assert!(rig.shown().is_empty());
    rig.write_events(2, 0);
    rig.end(a.stage.n, SIGTERM);
    assert_eq!(rig.home_returns(), 2);
    assert_eq!(rig.shown(), ["atomic 57 fb 0 crtc 0 rotation 1"]);
}

/// Another program that still holds the card is never in the way: the launch ends as it did.
#[test]
fn a_card_another_holds_is_left_alone() {
    let rig = Kept::new();
    rig.launch_json(RETROARCH_LAUNCH);
    rig.card().rotation = [(57, ROTATE_270)].into();
    rig.start();
    let a = rig.run(1);
    rig.card().held_elsewhere = true;
    rig.game_ends(&a);
    rig.end(a.stage.n, SIGTERM);
    assert_eq!(rig.home_returns(), 1);
    assert!(rig.shown().is_empty());
    assert!(rig.logged("planes are not looked at"));
}

// ---- Which apps are kept --------------------------------------------------------------------------------------------

/// Section 1: not kept at or below the cutoff, without the marker, or off the list: no lease, and a park from the stage
/// is answered with its ladder's close.
#[test]
fn not_kept_on_a_low_memory_device_and_its_park_is_a_close() {
    let rig = Kept::new();
    rig.write(MEMINFO, "MemTotal:        1300000 kB\n");
    rig.start();
    assert_eq!(rig.value(KEEP_RUNNING_KEY), "0");
    let a = rig.run(1);
    assert_eq!(rig.env(a.game, "THIMSY_DRM_LEASE_FD"), None);
    assert!(!rig.is_master());
    assert!(rig.logged(
        "is not kept running: Keep Running is not in this image or this is a low-memory device"
    ));
    rig.park(&a);
    assert_eq!(a.stage.hears(), "close");
    assert_eq!(rig.home_returns(), 0);
    assert_eq!(rig.value(PARKED_KEY), "");
    rig.both_end(&a);
    assert_eq!(rig.home_returns(), 1);
}

#[test]
fn not_kept_without_the_marker_or_the_list() {
    let rig = Kept::new();
    rig.remove(KEEP_RUNNING_MARKER);
    rig.start();
    assert_eq!(rig.value(KEEP_RUNNING_KEY), "0");
    let a = rig.run(1);
    assert!(!rig.is_master());
    rig.both_end(&a);
    rig.write(KEEP_RUNNING_MARKER, "");
    rig.set(PACKAGES_KEY, "com.flycast.emulator");
    let more = format!("{PACKAGES_KEY}_1");
    rig.set(&more, "");
    let a = rig.run(2);
    assert!(!rig.is_master()); // not on the list: not even asked
    rig.both_end(&a);
    // A continuation of the list counts (NanoPkgList.h's form).
    rig.set(&more, "org.ppsspp.ppsspp");
    let a = rig.run(3);
    assert!(rig.is_master());
    rig.both_end(&a);
    assert!(!rig.is_master());
}

/// The gates one by one: leases that do not work here, and RetroArch, which is never kept.
#[test]
fn not_kept_without_leases_nor_for_retroarch() {
    let rig = Kept::started();
    rig.set(LEASES_KEY, "0");
    let a = rig.run(1);
    assert!(!rig.is_master());
    assert!(rig.logged("is not kept running: display leases do not work here"));
    rig.both_end(&a);
    rig.set(LEASES_KEY, "1");
    rig.set(PACKAGES_KEY, "com.retroarch.aarch64");
    rig.launch_json(
        r#"{"version": 1, "definition": "retroarch", "kind": "retroarch", "argv": ["/usr/bin/retroarch"],
            "package": "com.retroarch.aarch64"}"#,
    );
    let a = rig.run(2);
    assert!(!rig.is_master());
    assert!(rig.logged("RetroArch is never kept"));
    rig.both_end(&a);
}

/// A switch inside a kept launch to a game without the plane hook: it could never get the new lease a resume brings, so
/// going home closes it.
#[test]
fn a_game_switched_to_without_the_hook_is_not_parked() {
    let rig = Kept::started();
    let a = rig.run(1);
    rig.between(&a);
    rig.launch_json(
        r#"{"version": 1, "definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/ppsspp", "/r/b.iso"],
            "package": "org.ppsspp.ppsspp", "rom": "/r/b.iso", "hook": "none"}"#,
    );
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(a.stage.hears(), "next");
    let game = rig.spawns(&a.stage);
    assert_ne!(rig.pid(game), rig.pid(a.game));
    rig.park(&a);
    assert_eq!(a.stage.hears(), "close");
    assert!(rig.logged("runs without the plane hook"));
    assert_eq!(rig.value(PARKED_KEY), "");
    rig.end(game, SIGTERM);
    rig.end(a.stage.n, SIGTERM);
    assert_eq!(rig.home_returns(), 1);
}

// ---- Beside another launch, and at a power-off ----------------------------------------------------------------------

/// Section 5: another launch runs beside a parked one; a power-off closes both through their ladders at once; a sleep
/// freezes only the active one; a parked launch whose stage ends is reaped without Nano starting again.
#[test]
fn a_second_launch_beside_a_parked_one_and_the_power_off() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.value(PARKED_KEY), PSP_PARKED);
    rig.launch_json(RETROARCH_LAUNCH);
    let b = rig.run(2);
    assert!(!rig.is_master()); // RetroArch is never kept
    assert!(rig.there(1));
    assert!(rig.there(2));
    assert_eq!(rig.value(PID_KEY), rig.pid(b.game).to_string());

    // A sleep: only the active launch is asked; the parked one stays frozen through it.
    b.stage.say("frozen sleep");
    rig.sleep_step(SleepPhase::PreSuspend);
    assert_eq!(b.stage.hears(), "freeze sleep");
    b.stage.say("thawed sleep");
    rig.sleep_step(SleepPhase::PostWake);
    assert_eq!(b.stage.hears(), "thaw sleep");

    // Power: both ladders at once; the wait is one ladder's. Quick Resume's state is asked of the game in front alone:
    // the parked copy writes none (CU-AUTOSAVE-OFF-2).
    rig.set(AUTOSAVE_KEY, "1");
    assert_eq!(rig.close(false), CLOSE_WAIT);
    assert_eq!(a.stage.hears(), "close"); // no unpark first: close thaws it
    assert_eq!(b.stage.hears(), "close save");
    assert_eq!(rig.value(PARKED_KEY), ""); // closing: never resumed again
    // The parked launch's game and stage end: reaped, removed, and Nano is not started for it.
    let before = rig.home_returns();
    rig.game_ends(&a);
    rig.end(a.stage.n, SIGTERM);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.home_returns(), before);
    assert!(rig.parked().is_empty());
    rig.both_end(&b);
    assert_eq!(rig.home_returns(), before + 1);
}

/// A port can hand its open /dev/uinput to an app kept behind the home, whose device would then be taken for the
/// system's own the moment the port ended.
#[test]
fn a_ports_devices_stay_guarded_while_a_kept_app_lives() {
    let rig = Kept::started();
    let kept = rig.parked_run();
    assert_eq!(rig.value(PARKED_KEY), PSP_PARKED);
    rig.ports.take();
    rig.launch_json(PORT_LAUNCH);
    let port = rig.run(2);
    let told = || {
        let ports = rig.ports.borrow();
        ports.iter().map(|(on, _)| *on).collect::<Vec<_>>()
    };
    assert_eq!(told(), [true]);
    rig.both_end(&port);
    assert!(!rig.exists(&rig.cgroup("launch-2")));
    assert_eq!(told(), [true]); // still guarded
    rig.end(kept.stage.n, SIGTERM);
    rig.killed(kept.game);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(told(), [true, false]);
}

/// At the home no game is in front, and the parked app gets its ladder all the same: the shutdown waits while it saves.
/// One that closes already is waited for by its own grace, and asked nothing more.
#[test]
fn a_power_off_at_the_home_waits_for_the_parked_apps() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.value(PID_KEY), "");
    assert_eq!(rig.close(false), CLOSE_WAIT);
    assert_eq!(a.stage.hears(), "close");
    assert!(rig.host.launch_open());
    rig.game_ends(&a);
    assert!(rig.host.launch_open()); // its stage reports and goes
    rig.end(a.stage.n, SIGTERM);
    assert!(!rig.host.launch_open());
    assert_eq!(rig.close(false), 0);
}

#[test]
fn a_power_off_waits_for_a_copy_that_closes_already() {
    let rig = Kept::new();
    rig.launch_json(SLOW);
    rig.start();
    let a = rig.parked_run();
    assert_eq!(rig.ask("2:launch:close:1"), "ok");
    assert_eq!(a.stage.hears(), "close");
    assert_eq!(rig.close(false), stage_close_wait(15000));
    assert!(rig.host.launch_open());
    rig.game_ends(&a); // and no second close
    rig.end(a.stage.n, SIGTERM);
    assert!(!rig.host.launch_open());
}

/// The launch that waits for the copy it replaces is dropped at a power-off; the copy's ladder goes on.
#[test]
fn a_power_off_during_a_replace_waits_for_the_old_game_alone() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.launch_json(OTHER_GAME);
    rig.launch(2);
    assert_eq!(a.stage.hears(), "close");
    let started = rig.started();
    assert_eq!(rig.close(false), CLOSE_WAIT);
    assert!(rig.host.launch_open());
    rig.both_end(&a);
    assert!(!rig.host.launch_open());
    assert_eq!(rig.started(), started); // nothing starts in a shutdown
}

/// A power-off between the request that brings a copy back and Nano's exit: it is closed as the others are.
#[test]
fn a_power_off_closes_a_copy_that_was_about_to_come_back() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.ask("2:launch"), "");
    assert_eq!(rig.close(false), CLOSE_WAIT);
    assert_eq!(a.stage.hears(), "close"); // and no unpark
    assert_eq!(rig.cancels.get(), 1);
    assert_eq!(rig.last_answer(), "2:error:the session closes everything");
    rig.both_end(&a);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert!(!rig.host.launch_open());
}

// ---- A copy that dies -----------------------------------------------------------------------------------------------

/// The kernel's OOM killer takes a parked app first. When it does between the request and Nano's exit, the app the user
/// asked for starts anew once the old copy has gone; Nano does not come back in its place.
#[test]
fn a_resume_whose_game_dies_before_nano_goes_starts_the_app_anew() {
    let rig = Kept::started();
    let a = rig.parked_run();
    let (ended, started) = (rig.home_returns(), rig.started());
    assert_eq!(rig.ask("2:launch"), "");
    rig.end(a.game, SIGKILL);
    let exited = format!("exited {} signal 9", rig.pid(a.game));
    assert_eq!(a.stage.hears(), exited);
    rig.host.launch_ready();
    assert_eq!(rig.started(), started); // the old stage is not gone yet
    rig.killed(a.stage.n);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.started(), started + 1);
    assert!(rig.there(2));
    assert_eq!(rig.last_answer(), "2:ok");
    assert_eq!(rig.home_returns(), ended);
    assert!(rig.parked().is_empty());
}

#[test]
fn a_resume_whose_stage_dies_before_nano_goes_starts_the_app_anew() {
    let rig = Kept::started();
    let a = rig.parked_run();
    let (ended, started) = (rig.home_returns(), rig.started());
    assert_eq!(rig.ask("2:launch"), "");
    rig.end(a.stage.n, SIGKILL);
    rig.host.launch_ready();
    assert_eq!(rig.started(), started); // the frozen game goes first
    rig.killed(a.game);
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.last_answer(), "2:ok");
    assert_eq!(rig.home_returns(), ended);
}

#[test]
fn a_resume_of_a_copy_that_has_wholly_gone_starts_the_app_at_once() {
    let rig = Kept::started();
    let a = rig.parked_run();
    let started = rig.started();
    assert_eq!(rig.ask("2:launch"), "");
    rig.end(a.game, SIGKILL);
    rig.end(a.stage.n, SIGTERM);
    rig.host.launch_ready();
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.last_answer(), "2:ok");
}

/// The same, and the device goes off before Nano has gone: the dead copy is not listed as parked again.
#[test]
fn a_copy_that_dies_before_a_power_off_is_not_listed_again() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.ask("2:launch"), "");
    rig.end(a.game, SIGKILL);
    rig.close(false);
    assert_eq!(rig.last_answer(), "2:error:the session closes everything");
    assert_eq!(rig.value(PARKED_KEY), "");
    rig.killed(a.stage.n);
    assert!(rig.parked().is_empty());
    assert!(!rig.exists(&rig.cgroup("launch-1")));
}

/// A parked game that has died is not brought back while its stage goes: its launch waits, then starts anew.
#[test]
fn a_parked_game_that_has_died_is_not_brought_back() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.end(a.game, SIGKILL);
    let exited = format!("exited {} signal 9", rig.pid(a.game));
    assert_eq!(a.stage.hears(), exited);
    assert_eq!(rig.value(PARKED_KEY), "");
    rig.lists_one_that_closes();
    let started = rig.started();
    rig.launch(2);
    assert_eq!(rig.started(), started);
    rig.end(a.stage.n, SIGTERM);
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.last_answer(), "2:ok");
}

#[test]
fn a_parked_launch_whose_stage_ends_is_reaped() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.end(a.stage.n, SIGTERM); // the stage died: its frozen game goes with it
    assert!(rig.logged("parked launch 1 (ppsspp) is ended: its stage ended"));
    rig.killed(a.game);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.value(PARKED_KEY), "");
    assert_eq!(rig.home_returns(), 1); // only the park's own return of Nano
    // Its app starts again from the beginning: launch.json, whatever Nano last read of the parked list.
    let b = rig.run(3);
    assert_ne!(b.stage.n, a.stage.n);
    assert!(rig.there(2));
    rig.both_end(&b);
}

#[test]
fn a_parked_launch_keeps_its_program() {
    let programs = Programs::default();
    let p = Rc::clone(&programs.0);
    let rig = Kept::watching(vec![Box::new(programs)]);
    rig.start();
    let a = rig.parked_run();
    assert_eq!(p.kernel.open(), ["device"]);
    let calls = p.calls();
    assert!(!calls.contains("done"), "{calls}");
    rig.end(a.stage.n, SIGTERM);
    rig.killed(a.game);
    assert!(p.kernel.nothing_left());
    let calls = p.calls();
    assert!(calls.contains("done"), "{calls}");
}

/// The stage's `parked` can be read only as its exit is handled (both come from one epoll_wait in no set order):
/// nothing is left to thaw the game, so the launch ends and is not listed as parked.
#[test]
fn a_stage_that_dies_as_it_parks_ends_the_launch() {
    let rig = Kept::started();
    let a = rig.run(1);
    a.stage.say("parked"); // sent, not read yet
    rig.end(a.stage.n, SIGKILL);
    assert!(rig.logged("launch 1 cannot stay behind the home: its stage has ended"));
    assert!(!rig.logged("parked behind the home"));
    assert!(rig.logged("the stage ended"));
    assert_eq!(rig.value(PARKED_KEY), "");
    rig.killed(a.game);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert!(!rig.is_master());
    assert_eq!(rig.leases(), 0);
    assert_eq!(rig.home_returns(), 1); // Nano comes back, once
    // Nothing of it is in the next launch's way.
    let b = rig.run(2);
    rig.both_end(&b);
    assert_eq!(rig.home_returns(), 2);
}

/// The same during a switch: the launch that waited for the park starts at the end, and stays.
#[test]
fn a_stage_that_dies_as_it_parks_for_a_switch_starts_the_next_launch() {
    let rig = Kept::started();
    let a = rig.run(1);
    rig.launch_json(RETROARCH_LAUNCH);
    assert_eq!(rig.ask("2:next:park"), "ok");
    let started = rig.started();
    a.stage.say("parked");
    rig.end(a.stage.n, SIGKILL);
    rig.killed(a.game);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.value(PARKED_KEY), "");
    assert_eq!(rig.home_returns(), 0); // Nano stays down
    assert_eq!(rig.started(), started + 1);
    assert!(rig.runs(started));
    assert!(rig.there(2));
    let stage = rig.pid(started).to_string();
    assert_eq!(rig.value("sys.thimsy.stage.pid"), stage);
}

/// An app evicted since Nano last read the parked list starts from the beginning: the choice is made on the list as it
/// is at the request.
#[test]
fn an_app_evicted_before_its_launch_starts_again() {
    let rig = Kept::with_psi();
    let a = rig.parked_run();
    rig.host.fd_ready(rig.psi());
    assert_eq!(rig.value(PARKED_KEY), "");
    rig.both_killed(&a);
    rig.run(2); // a new stage and game
    assert_eq!(rig.last_answer(), "2:ok");
}

// ---- The browser, and the notices -----------------------------------------------------------------------------------

/// A parked browser: a page (Internet Search, Default Browser) closes it by its ladder, which keeps its tabs, and the
/// new launch opens the page; its own start from Applications brings it back.
#[test]
fn a_page_replaces_a_parked_browser_and_its_plain_start_brings_it_back() {
    let rig = Kept::new();
    rig.set(PACKAGES_KEY, "emu:cog");
    rig.launch_json(PAGE);
    rig.start();
    let a = rig.parked_run();
    assert_eq!(rig.value(PARKED_KEY), "1:emu:cog");
    rig.launch_json(BROWSER);
    rig.launch(2);
    assert_eq!(a.stage.hears(), "unpark");
    rig.says(&a.stage, "unparked");
    rig.park(&a);
    assert_eq!(rig.value(PARKED_KEY), "1:emu:cog");
    // The page it was started on: the user may be on another by now, so it is opened.
    rig.launch_json(PAGE);
    let started = rig.started();
    assert_eq!(rig.ask("3:launch"), "");
    assert_eq!(a.stage.hears(), "close");
    rig.host.launch_ready();
    rig.both_end(&a);
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.last_answer(), "3:ok");
}

/// padd's Browser Mode turned its cursor on or off: gammapad's toast, as Nano's banner, while the browser is in front
/// and at no other time.
#[test]
fn the_browsers_cursor_mode_is_said_in_a_banner() {
    let rig = Kept::new();
    rig.launch_json(BROWSER);
    rig.start();
    assert_eq!(rig.ask("browser-cursor:on"), "error:no browser runs");
    let a = rig.run(1);
    for (arg, said, count) in [("on", "ON", "1"), ("off", "OFF", "2")] {
        assert_eq!(rig.ask(&format!("browser-cursor:{arg}")), "ok");
        let v = toast(&rig);
        assert_eq!(v["kind"], "toast".into());
        assert_eq!(v["text"], format!("Cursor mode {said}").as_str().into());
        assert_eq!(rig.value(TOAST_KEY), count);
    }
    assert_eq!(
        rig.ask("browser-cursor"),
        "error:browser-cursor takes on or off"
    );
    rig.both_end(&a);
}

fn toast(rig: &Rig) -> Value {
    json::parse(rig.toast().as_bytes(), Default::default()).expect("a toast")
}

/// Mouse Mode turned on or off over any game or app: a notice, which Nano words in the user's language.
#[test]
fn mouse_mode_is_said_in_a_notice() {
    let rig = Kept::started();
    let say = |mode: &str| {
        rig.set("sys.thimsy.padd.mouse_mode", mode);
        rig.host.key_changed("sys.thimsy.padd.mouse_mode");
    };
    say("on"); // nothing runs
    assert!(!rig.exists(&format!("{PROMPT_DIR}/toast.json")));
    say("");
    let a = rig.run(1);
    say("on");
    let v = toast(&rig);
    assert_eq!(v["kind"], "notice".into());
    assert_eq!(v["key"], "mouse_mode".into());
    assert_eq!(v["arg"], "on".into());
    say("off");
    assert_eq!(toast(&rig)["arg"], "off".into());
    say(""); // a change without a word
    assert_eq!(toast(&rig)["arg"], "off".into());
    rig.both_end(&a);
}

/// A page that follows a kept game (next:park), with the browser parked: the same rule.
#[test]
fn a_page_that_follows_a_game_replaces_the_parked_browser_too() {
    let rig = Kept::new();
    rig.set(PACKAGES_KEY, "emu:cog,org.ppsspp.ppsspp");
    rig.launch_json(BROWSER);
    rig.start();
    let a = rig.parked_run();
    rig.launch_json(PPSSPP_LAUNCH);
    let b = rig.run(2);
    rig.launch_json(PAGE);
    assert_eq!(rig.ask("3:next:park"), "ok");
    let started = rig.started();
    rig.park(&b);
    assert_eq!(rig.value(PARKED_KEY), "2:org.ppsspp.ppsspp"); // the browser is closing
    assert_eq!(a.stage.hears(), "close");
    rig.both_end(&a);
    assert_eq!(rig.started(), started + 1);
}

// ---- Memory ---------------------------------------------------------------------------------------------------------

/// Section 6: memory pressure ends the oldest parked launch, one a second at most.
#[test]
fn memory_pressure_evicts_the_oldest_first() {
    let rig = Kept::with_psi();
    let a = rig.run(1);
    assert!(rig.priority.borrow().is_empty());
    rig.park(&a);
    // The PSI trigger, registered while a launch is parked, for its events alone: the kernel's poll of a trigger always
    // says readable, which would end each app as soon as it is parked. The stage's channel is watched for what it
    // sends.
    let psi = rig.psi();
    assert_ne!(psi, a.stage.channel);
    assert!(rig.watched.borrow().contains(&psi));
    rig.host.tick();
    assert!(!rig.logged("is evicted")); // parked, with no pressure event: it stays
    assert_eq!(rig.read(PRESSURE_MEMORY), format!("{PSI_TRIGGER}\0"));
    rig.launch_json(FLYCAST);
    let b = rig.run(2);
    rig.park(&b);
    let both = format!("{PSP_PARKED},2:com.flycast.emulator");
    assert_eq!(rig.value(PARKED_KEY), both);
    let ended = rig.home_returns();
    rig.host.fd_ready(psi);
    assert!(rig.logged(
        "parked launch 1 (ppsspp) is ended: memory pressure (PSI): the oldest parked launch is evicted"
    ));
    assert_eq!(rig.value(PARKED_KEY), "2:com.flycast.emulator");
    rig.host.fd_ready(psi); // within a second: nothing more
    assert!(!rig.logged("parked launch 2 (flycast) is ended"));
    rig.both_killed(&a);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.home_returns(), ended); // Nano runs: not started again
    rig.clock.set(rig.clock.get() + EVICT_GAP_MS);
    rig.host.fd_ready(psi);
    assert!(rig.logged("parked launch 2 (flycast) is ended"));
    rig.both_killed(&b);
    assert!(rig.parked().is_empty());
    assert!(!rig.watched.borrow().contains(&psi)); // nothing parked: no watch
}

#[test]
fn without_psi_mem_available_is_polled() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert!(rig.logged("MemAvailable is read once a second"));
    rig.advance(MEM_POLL_MS);
    assert!(!rig.logged("is ended")); // 900000 kB available
    rig.write(
        MEMINFO,
        "MemTotal:        1913408 kB\nMemAvailable:      65536 kB\n",
    );
    rig.advance(MEM_POLL_MS);
    assert!(rig.logged("parked launch 1 (ppsspp) is ended: MemAvailable 65536 kB"));
    rig.both_killed(&a);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
}

// ---- A copy that closes for another launch --------------------------------------------------------------------------

/// Section 5, Q4: the same package with another game closes the parked launch by its ladder, waits for it to end, then
/// starts launch.json; Nano stays down meanwhile.
#[test]
fn a_replace_runs_the_ladder_to_its_end_then_launches() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.launch_json("{"); // a bad one leaves the parked app alone
    assert!(rig.ask("4:launch").starts_with("error:"));
    assert_eq!(rig.value(PARKED_KEY), PSP_PARKED);
    rig.launch_json(OTHER_GAME);
    let started = rig.started();
    assert_eq!(rig.ask("5:launch"), "");
    assert_eq!(a.stage.hears(), "close"); // its ladder thaws it and lets it save
    assert_eq!(rig.value(PARKED_KEY), "");
    rig.host.launch_ready();
    assert_eq!(rig.started(), started); // waits for the parked launch to end
    assert!(rig.logged("waits for parked launch 1 to end"));
    rig.both_end(&a);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.started(), started + 1); // the new launch's stage
    assert_eq!(rig.last_answer(), "5:ok");
    assert!(rig.there(2));
}

/// Nano closes the parked copy before it writes the next game's settings (CU-SEEDLESS-LINUX-9): the ladder runs while
/// Nano is up, parked.json names the launch as closing until it has ended, and then it is gone.
#[test]
fn a_close_for_a_launch_is_listed_until_its_end() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.ask("4:launch:close:9"), "error:no parked launch 9");
    assert_eq!(rig.ask("4:launch:close:1"), "ok");
    assert_eq!(a.stage.hears(), "close");
    assert_eq!(rig.value(PARKED_KEY), ""); // never resumed or replaced again
    let entry = rig.lists_one_that_closes();
    assert_eq!(entry["n"].as_int(), Some(1));
    assert_eq!(entry["package"], "org.ppsspp.ppsspp".into());
    assert_eq!(rig.ask("5:launch:close:1"), "error:no parked launch 1"); // asked once
    rig.game_ends(&a);
    assert_eq!(rig.parked().len(), 1); // its stage is still there
    rig.end(a.stage.n, SIGTERM);
    assert!(rig.parked().is_empty());
    assert_eq!(rig.home_returns(), 1); // Nano ran on: only the park brought it back
    rig.launch_json(OTHER_GAME);
    let started = rig.started();
    rig.launch(6);
    assert_eq!(rig.started(), started + 1);
}

/// A launch of an app whose parked copy still closes (Nano waited no longer, or something else closed it) starts at its
/// end; another app's launch does not wait.
#[test]
fn a_launch_of_an_app_that_still_closes_waits_for_its_end() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.ask("4:launch:close:1"), "ok");
    rig.launch_json(OTHER_GAME);
    let started = rig.started();
    rig.launch(5);
    assert_eq!(rig.started(), started);
    rig.both_end(&a);
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.last_answer(), "5:ok");
}

#[test]
fn another_apps_launch_does_not_wait_for_one_that_closes() {
    let rig = Kept::started();
    rig.parked_run();
    assert_eq!(rig.ask("4:launch:close:1"), "ok");
    rig.launch_json(RETROARCH_LAUNCH);
    let started = rig.started();
    rig.launch(5);
    assert_eq!(rig.started(), started + 1);
}

/// And one that never ends is killed at the replace's limit, with the launch going on.
#[test]
fn a_launch_that_waits_for_a_hung_close_goes_on_at_the_limit() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.ask("4:launch:close:1"), "ok");
    rig.launch_json(OTHER_GAME);
    let started = rig.started();
    rig.launch(5);
    rig.advance(REPLACE_WAIT);
    assert!(rig.logged("its ladder did not end within 10 s for a replace"));
    assert_eq!(rig.started(), started + 1);
    rig.both_killed(&a);
}

/// The overlay's switch over another app: the launch that waited for that app's end waits for the closing copy too.
#[test]
fn a_switch_to_an_app_that_still_closes_waits_for_its_end() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.launch_json(RETROARCH_LAUNCH);
    let b = rig.run(2);
    assert_eq!(rig.ask("4:launch:close:1"), "ok"); // over a running game too
    rig.launch_json(OTHER_GAME);
    assert_eq!(rig.ask("5:next:park"), "ok");
    let (started, ended) = (rig.started(), rig.home_returns());
    rig.both_end(&b);
    assert_eq!(rig.started(), started);
    rig.both_end(&a);
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.home_returns(), ended); // Nano stayed down
}

/// Between two games the same: no second copy beside the one that closes; the launch in front ends first.
#[test]
fn a_next_game_in_an_app_that_still_closes_waits_for_its_end() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.launch_json(RETROARCH_LAUNCH);
    let b = rig.run(2);
    rig.between(&b);
    assert_eq!(rig.ask("4:launch:close:1"), "ok");
    rig.launch_json(OTHER_GAME);
    assert_eq!(rig.ask("5:next"), "");
    assert_eq!(rig.last_answer(), "5:ok");
    assert_eq!(b.stage.hears(), "close");
    let started = rig.started();
    rig.end(b.stage.n, SIGTERM);
    assert_eq!(rig.started(), started);
    rig.both_end(&a);
    assert_eq!(rig.started(), started + 1);
}

// The two halves of Keep Running's rule together (CU-BATCH-NEXT1-1): Nano has the old copy closed (`launch:close:<n>`),
// and each `launch` is decided on the list as it is then.

/// The copy asked to close is not brought back, though the launch that follows names its own content: it is ending, and
/// the app starts anew once it has.
#[test]
fn a_copy_asked_to_close_is_not_brought_back() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.ask("4:launch:close:1"), "ok");
    assert_eq!(a.stage.hears(), "close");
    let started = rig.started();
    rig.launch(5); // launch.json is still the parked game's
    assert_eq!(rig.started(), started);
    rig.game_ends(&a); // and no unpark
    rig.end(a.stage.n, SIGTERM);
    assert_eq!(rig.started(), started + 1);
    assert!(rig.there(2));
    assert_eq!(rig.last_answer(), "5:ok");
}

/// One that memory pressure ended just before its launch, whose processes have not gone yet: the launch is not lost,
/// and does not run beside them.
#[test]
fn a_launch_of_an_app_being_evicted_waits_for_its_end() {
    let rig = Kept::with_psi();
    let a = rig.parked_run();
    rig.host.fd_ready(rig.psi());
    rig.lists_one_that_closes(); // to Nano its program still runs
    assert_eq!(rig.ask("2:launch:close:1"), "error:no parked launch 1");
    let started = rig.started();
    rig.launch(3);
    assert_eq!(rig.started(), started);
    rig.both_killed(&a);
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.last_answer(), "3:ok");
}

/// The stage dies as it closes the copy: nothing would thaw the game, so it is killed; Nano sees it listed until it has
/// gone, and the launch that waits starts then.
#[test]
fn a_stage_that_dies_as_it_closes_the_copy_leaves_none_behind() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.ask("4:launch:close:1"), "ok");
    rig.end(a.stage.n, SIGKILL);
    assert!(rig.logged("parked launch 1 (ppsspp) is ended: its stage ended"));
    rig.lists_one_that_closes();
    rig.launch_json(OTHER_GAME);
    let started = rig.started();
    rig.launch(5);
    assert_eq!(rig.started(), started);
    rig.killed(a.game);
    assert!(rig.parked().is_empty());
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.last_answer(), "5:ok");
}

/// A switch whose front app dies as it parks, to an app whose old copy still closes: the front app's end starts the
/// launch, which waits for the copy, and Nano stays down.
#[test]
fn a_stage_that_dies_as_it_parks_for_an_app_that_still_closes_keeps_the_launch() {
    let rig = Kept::started();
    let a = rig.parked_run();
    let ended = rig.home_returns();
    rig.launch_json(FLYCAST);
    let b = rig.run(2);
    assert_eq!(rig.ask("3:launch:close:1"), "ok");
    rig.launch_json(OTHER_GAME);
    assert_eq!(rig.ask("4:next:park"), "ok");
    let started = rig.started();
    b.stage.say("parked");
    rig.end(b.stage.n, SIGKILL);
    rig.killed(b.game);
    assert!(!rig.exists(&rig.cgroup("launch-2")));
    assert_eq!(rig.started(), started);
    rig.both_end(&a);
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.value(PARKED_KEY), "");
    assert_eq!(rig.home_returns(), ended);
}

/// Parity item 4 over a kept app: the overlay hands the next launch in (`next:park`), then has the stage park the app;
/// the next one starts at the park, Nano staying down. Back over the second app, a launch of the parked one (`next`
/// between games) ends the second and brings the first back.
#[test]
fn a_switch_from_a_kept_app_parks_it_and_a_switch_to_it_brings_it_back() {
    let rig = Kept::started();
    let a = rig.run(1);
    rig.launch_json(RETROARCH_LAUNCH);
    assert_eq!(rig.ask("2:next:park"), "ok");
    let started = rig.started();
    rig.set("sys.gammaos.nano.killing", "1");
    rig.park(&a);
    assert_eq!(rig.home_returns(), 0); // Nano stays down
    assert_eq!(rig.value("sys.gammaos.nano.killing"), "0");
    assert_eq!(rig.value(PARKED_KEY), PSP_PARKED);
    assert_eq!(rig.started(), started + 1); // the next launch's stage
    assert!(rig.there(1));
    assert!(rig.there(2));
    assert_eq!(rig.value("sys.thimsy.game.definition"), "retroarch");

    // RetroArch's game runs, is closed for the switch, and the next pick is the parked app.
    let stage = rig.stage();
    let game = rig.spawns(&stage);
    let b = Run { stage, game };
    rig.between(&b);
    rig.launch_json(PPSSPP_LAUNCH);
    assert_eq!(rig.ask("3:next"), "");
    assert_eq!(rig.last_answer(), "3:ok");
    assert_eq!(b.stage.hears(), "close"); // no second copy of the app: this launch ends
    rig.end(b.stage.n, SIGTERM);
    assert_eq!(rig.home_returns(), 0);
    assert_eq!(a.stage.hears_with_fd(), ("unpark".into(), true));
    assert_eq!(rig.value(PARKED_KEY), "");
    assert_eq!(rig.value(PID_KEY), rig.pid(a.game).to_string());
    rig.both_end(&a);
    assert_eq!(rig.home_returns(), 1); // now Nano
}

// ---- The TV: the game comes back on the screen Nano is on -----------------------------------------------------------

/// The TV went while the game was parked: it comes back on the built-in screen, which the stage hears.
#[test]
fn a_game_from_the_tv_comes_back_on_the_built_in_screen() {
    let screens = ScreenWatcher::default();
    let rig = Kept::watching(vec![Box::new(screens.clone())]);
    rig.launch_json(PPSSPP_TV);
    rig.start();
    let a = rig.run(1);
    assert_eq!(rig.last_lease(), "172");
    rig.park(&a);
    rig.card().connectors[1].connected = false;
    assert!(rig.runs(a.game)); // nothing closes it
    rig.launch_json(PPSSPP_TURNED_PANEL);
    rig.launch(2);
    assert_eq!(a.stage.hears_with_fd(), ("unpark - 270".into(), true));
    assert_eq!(*screens.0.borrow(), ["HDMI-A-1", ""]); // where it comes back, not where it was
    assert_eq!(rig.last_lease(), "170");
    let now = rig.launch_spec();
    assert_eq!(text(&now.output), "");
    assert_eq!(now.rotation, 0);
    // Parked and brought back again there, it has not moved.
    rig.park(&a);
    rig.launch_json(PPSSPP_TURNED_PANEL);
    rig.launch(3);
    assert_eq!(a.stage.hears(), "unpark");
    rig.both_end(&a);
}

/// The other way round: a TV plugged in while the game was parked, or before, with the game on the panel.
#[test]
fn a_game_from_the_built_in_screen_comes_back_on_the_tv() {
    let rig = Kept::new();
    rig.card().connectors.swap(0, 1); // the card lists the TV first
    rig.start();
    let a = rig.run(1);
    assert_eq!(rig.last_lease(), "170"); // though the TV is connected too
    rig.park(&a);
    rig.launch_json(PPSSPP_TV);
    rig.launch(2);
    assert_eq!(a.stage.hears(), "unpark HDMI-A-1 0");
    assert_eq!(rig.last_lease(), "172");
    rig.both_end(&a);
}

/// A switch from the Quick Menu to the parked game: no home in between, the same rule.
#[test]
fn a_switch_back_to_a_kept_game_uses_the_screen_of_the_switch() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.launch_json(
        r#"{"version": 1, "definition": "flycast", "kind": "standalone", "argv": ["/usr/bin/flycast", "/r/c.gdi"],
            "package": "com.flycast.emulator", "rom": "/r/c.gdi", "output": "HDMI-A-1"}"#,
    );
    let b = rig.run(2);
    rig.launch_json(PPSSPP_TV);
    assert_eq!(rig.ask("3:next:park"), "ok");
    rig.park(&b);
    assert_eq!(a.stage.hears(), "unpark HDMI-A-1 0");
    rig.both_end(&a);
    rig.both_end(&b);
}

/// The TV goes between the request and the lease: the game is not put on a screen that is gone, nor closed.
#[test]
fn a_tv_that_goes_during_the_resume_leaves_the_game_parked() {
    let rig = Kept::started();
    let a = rig.run(1);
    rig.in_cgroup(&a);
    rig.park(&a);
    assert_eq!(rig.home_returns(), 1);
    rig.launch_json(PPSSPP_TV);
    assert_eq!(rig.ask("2:launch"), "");
    rig.card().connectors[1].connected = false;
    rig.host.launch_ready();
    assert_eq!(
        rig.last_answer(),
        "2:error:HDMI-A-1 is not connected any more"
    );
    assert_eq!(rig.home_returns(), 2); // Nano comes back
    assert_eq!(rig.value(PARKED_KEY), PSP_PARKED);
    assert_eq!(rig.value(PID_KEY), "");
    assert_eq!(rig.read(&rig.oom(a.game)), "900");
    assert!(!rig.is_master());
    assert_eq!(rig.leases(), 0);
    // Asked again from the built-in screen, it comes back where it was.
    rig.launch_json(PPSSPP_LAUNCH);
    rig.launch(3);
    assert_eq!(a.stage.hears(), "unpark"); // the first word its stage hears
    rig.both_end(&a);
}

/// The plane hook could not show the game on the other screen: its stage closed it (it saved) and ended with status 4.
/// The home says so.
#[test]
fn a_game_that_cannot_move_leaves_the_notice() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.launch_json(PPSSPP_TV);
    rig.launch(2);
    assert_eq!(a.stage.hears(), "unpark HDMI-A-1 0");
    rig.end(a.game, SIGTERM);
    rig.exits(a.stage.n, 4);
    assert_eq!(rig.home_returns(), 2);
    assert!(rig.has_failed_notice());
}

// ---- Waits that run out, refusals, and exits in an awkward order ----------------------------------------------------

/// The freeze failed: the overlay has the stage close the app, and the launch that waited starts at its end; a bad
/// launch.json, or no game, drops nothing.
#[test]
fn a_switch_whose_park_failed_starts_at_the_close() {
    let rig = Kept::started();
    assert_eq!(rig.ask("1:next:park"), "error:no game runs");
    let a = rig.run(1);
    let running = rig.read(LAUNCH_JSON);
    rig.launch_json("{");
    assert!(rig.ask("2:next:park").starts_with("error:"));
    // The kept app goes on, and launch.json is its own again (Nano reads its turn there).
    assert_eq!(rig.read(LAUNCH_JSON), running);
    rig.launch_json(RETROARCH_LAUNCH);
    assert_eq!(rig.ask("3:next:park"), "ok");
    let started = rig.started();
    rig.both_end(&a);
    assert_eq!(rig.home_returns(), 0);
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.value(PARKED_KEY), "");
}

/// Neither a park nor a close came: the launch that waited is dropped, and the game's end is an end.
#[test]
fn a_switch_with_no_park_is_dropped() {
    let rig = Kept::started();
    let a = rig.run(1);
    rig.launch_json(RETROARCH_LAUNCH);
    assert_eq!(rig.ask("2:next:park"), "ok");
    rig.advance(REPLACE_WAIT);
    assert!(rig.logged("the launch waiting for it is dropped"));
    rig.both_end(&a);
    assert_eq!(rig.home_returns(), 1);
}

/// The waits follow the closing launch's own grace: a parked app that asked 15 s is not killed at 10 s for a replace, a
/// switch waits as long for its close, and a power-off waits for the longest ladder.
#[test]
fn the_waits_follow_the_closing_launchs_grace() {
    let rig = Kept::new();
    rig.launch_json(SLOW);
    rig.start();
    let a = rig.run(1);
    // `next:park` with neither a park nor a close: dropped at the limit of the running launch, not before.
    rig.launch_json(RETROARCH_LAUNCH);
    assert_eq!(rig.ask("2:next:park"), "ok");
    rig.advance(REPLACE_WAIT);
    assert!(!rig.logged("the launch waiting for it is dropped"));
    rig.advance(close_limit(15000) - REPLACE_WAIT);
    assert!(rig.logged("the launch waiting for it is dropped"));

    rig.park(&a);
    rig.launch_json(RETROARCH_LAUNCH);
    let b = rig.run(3); // the default grace: the parked app's is the longer one
    assert_eq!(rig.close(false), stage_close_wait(15000));
    assert_eq!(a.stage.hears(), "close");
    assert_eq!(b.stage.hears(), "close");
    rig.both_end(&a);
    rig.both_end(&b);
}

#[test]
fn a_replace_of_a_slow_closer_is_not_cut_at_the_defaults_wait() {
    let rig = Kept::new();
    rig.launch_json(SLOW);
    rig.start();
    let a = rig.parked_run();
    let started = rig.started();
    // The new launch's own grace is the default: the wait is the closing one's.
    rig.launch_json(OTHER_GAME);
    rig.launch(6);
    rig.advance(REPLACE_WAIT);
    assert!(!rig.logged("its ladder did not end"));
    assert_eq!(rig.started(), started);
    rig.advance(close_limit(15000) - REPLACE_WAIT);
    assert!(rig.logged("its ladder did not end within 22 s for a replace"));
    assert_eq!(rig.started(), started + 1);
    rig.both_killed(&a);
}

#[test]
fn a_replace_whose_ladder_hangs_is_killed_after_its_wait() {
    let rig = Kept::started();
    let a = rig.parked_run();
    let started = rig.started();
    rig.launch_json(OTHER_GAME);
    rig.launch(6);
    assert_eq!(rig.started(), started);
    rig.advance(REPLACE_WAIT);
    assert!(rig.logged("its ladder did not end within 10 s for a replace"));
    assert_eq!(rig.started(), started + 1); // the new launch goes on
    rig.both_killed(&a);
}

/// Nothing in front, an app behind the home: a power-off lets it save as it closes, and waits for it.
#[test]
fn a_power_off_with_only_a_parked_app_closes_it() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert!(rig.host.launch_open());
    // No game in front
    assert_eq!(rig.host.close_game(false), closing(CLOSE_WAIT, false));
    assert_eq!(a.stage.hears(), "close");
    rig.end(a.game, SIGTERM);
    assert!(rig.host.launch_open());
    rig.end(a.stage.n, SIGTERM);
    assert!(!rig.host.launch_open());
}

/// A game no stage runs, beside a parked app: the app's wait, and the session told to signal the game.
#[test]
fn a_power_off_says_when_the_game_in_front_is_not_the_stages() {
    let rig = Kept::started();
    let a = rig.parked_run();
    rig.remove("/usr/share/thimsy/features/stage");
    rig.launch_json(RETROARCH_LAUNCH);
    rig.launch(2);
    let game = rig.started() - 1;
    assert_ne!(game, a.game);
    assert_eq!(rig.host.close_game(false), closing(CLOSE_WAIT, false));
    assert_eq!(a.stage.hears(), "close");
    rig.end(game, SIGTERM);
    assert!(rig.host.launch_open()); // the parked one still saves
    rig.both_end(&a);
    assert!(!rig.host.launch_open());
}

/// A parked app on its way back (Nano has not gone yet) closes with the rest at a power-off, and ends with them when
/// the session stops.
#[test]
fn a_resume_that_waits_for_nano_is_closed_by_a_power_off() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.ask("2:launch"), ""); // the same app and game: it comes back
    assert_eq!(rig.close(false), CLOSE_WAIT);
    assert_eq!(a.stage.hears(), "close"); // not unpark
    assert_eq!(rig.last_answer(), "2:error:the session closes everything");
    assert_eq!(rig.cancels.get(), 1);
    rig.both_end(&a);
    assert!(!rig.host.launch_open());
    assert!(!rig.exists(&rig.cgroup("launch-1")));
}

#[test]
fn a_resume_that_waits_for_nano_ends_with_the_session() {
    let rig = Kept::started();
    let a = rig.parked_run();
    assert_eq!(rig.ask("2:launch"), ""); // the same app and game: it comes back
    rig.host.stop();
    rig.both_killed(&a);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
}

/// Nano cannot be held (it left a game of its own): the parked app stays as it was, not closed for a launch that never
/// comes.
#[test]
fn a_refused_resume_or_replace_leaves_the_app_parked() {
    let rig = Kept::started();
    let a = rig.parked_run();
    let why = "a game Nano started is still running";
    rig.refuse_hold.set(Some(why));
    // The parked one would be replaced, then come back.
    for (seq, json) in [(2, OTHER_GAME), (3, PPSSPP_LAUNCH)] {
        rig.launch_json(json);
        assert_eq!(rig.ask(&format!("{seq}:launch")), format!("error:{why}"));
        assert_eq!(rig.value(PARKED_KEY), PSP_PARKED);
    }
    assert_eq!(rig.parked().len(), 1);
    rig.refuse_hold.set(None);
    rig.launch(4);
    assert_eq!(a.stage.hears(), "unpark"); // the first word its stage hears
    rig.both_end(&a);
}
