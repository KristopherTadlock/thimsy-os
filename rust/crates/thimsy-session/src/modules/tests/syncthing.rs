// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Syncthing with a fake daemon: nothing runs while Syncthing is off; the switch starts and stops the daemon; no pack,
//! no start; a daemon that ends is started again with the back-off (and at once after its own shutdown or restart);
//! Nano's restart key restarts it and is reset; a daemon that ignores SIGTERM gets SIGKILL; a daemon a session before
//! left running is stopped before this session's starts; the log is looked at while it runs. And the rules: the
//! switch's values, the delays, the command line and the reasons.

use std::cell::{Cell, RefCell};
use std::rc::Rc;

use thimsy_base::config::MAX_VALUE_LENGTH;
use thimsy_base::process::{SIGKILL, SIGTERM, Status};
use thimsy_base::users::{GID_APP, GID_GAME, GID_LIBRARY, GID_NANO, UID_APP, UID_GAME, UID_NANO};

use crate::core::NEVER;
use crate::core::launch_views::{SYNCTHING_HOME, plan_syncthing_views};
use crate::core::module::{Context, SpawnSpec};
use crate::core::volume_policy::MountInfo;
use crate::io::proc::Start;
use crate::modules::syncthing::*;
use crate::testing::{Rig, text};

/// The daemon's side, recorded: starts go through the fake services (so a test ends them there), signals and the pid
/// file are noted.
struct World {
    pack: Cell<bool>,
    /// Why the folders cannot be made
    no_folder: Cell<Option<&'static str>>,
    leftover: Cell<Option<i32>>,
    pid_file: Cell<Option<i32>>,
    drive_without_view: Cell<bool>,
    trims: Cell<u32>,
    signals: RefCell<Vec<(i32, i32)>>,
    covers: RefCell<Vec<String>>,
}

struct FakeIo(Rc<World>);

impl SyncthingIo for FakeIo {
    fn pack_present(&self, _ctx: &Context) -> bool {
        self.0.pack.get()
    }

    fn prepare(&self, _ctx: &Context) -> Result<(), String> {
        self.0.no_folder.get().map_or(Ok(()), |why| Err(why.into()))
    }

    fn start(&mut self, _ctx: &Context, start: Start) -> Option<i32> {
        let args = daemon_args(b"/pack/usr/bin/syncthing", b"/home");
        let mut spec = SpawnSpec::new(args);
        spec.env = daemon_env(b"/home");
        start(spec)
    }

    fn signal(&self, pid: i32, signal: i32) {
        self.0.signals.borrow_mut().push((pid, signal));
    }

    fn alive(&self, pid: i32) -> bool {
        self.0.leftover.get() == Some(pid)
    }

    fn leftover(&self, _ctx: &Context) -> Option<i32> {
        self.0.leftover.get()
    }

    fn record_pid(&self, _ctx: &Context, pid: i32) {
        self.0.pid_file.set(Some(pid));
    }

    fn clear_pid(&self, _ctx: &Context) {
        self.0.pid_file.set(None);
    }

    fn new_drive(&mut self, _ctx: &Context) -> bool {
        self.0.drive_without_view.get()
    }

    fn trim_log(&self, _ctx: &Context) {
        self.0.trims.set(self.0.trims.get() + 1);
    }

    fn cover_drive(&self, _ctx: &Context, pid: i32, drive: &[u8], on: bool) {
        let how = if on { "on" } else { "off" };
        let cover = format!("{pid} {how} {}", text(drive));
        self.0.covers.borrow_mut().push(cover);
    }
}

struct Test {
    rig: Rig,
    world: Rc<World>,
}

impl std::ops::Deref for Test {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

impl Test {
    /// Not started, and switched off.
    fn new() -> Self {
        let world = Rc::new(World {
            pack: Cell::new(true),
            no_folder: Cell::new(None),
            leftover: Cell::new(None),
            pid_file: Cell::new(None),
            drive_without_view: Cell::new(false),
            trims: Cell::new(0),
            signals: RefCell::default(),
            covers: RefCell::default(),
        });
        let module = make_with(Box::new(FakeIo(Rc::clone(&world))));
        Self {
            rig: Rig::of(module, "{}"),
            world,
        }
    }

    fn off() -> Self {
        let test = Self::new();
        test.start();
        test
    }

    /// Switched on before the session started.
    fn on() -> Self {
        let test = Self::new();
        test.set(ENABLED_KEY, "1");
        test.start();
        assert_eq!(test.starts(), 1);
        test
    }

    fn switch(&self, value: &str) {
        self.set_key(ENABLED_KEY, value);
    }

    fn starts(&self) -> usize {
        self.spawned().len()
    }

    #[track_caller]
    fn ended(&self, n: usize, code: i32) {
        assert!(self.finish(n, code));
    }

    fn state(&self) -> String {
        self.value(STATE_KEY)
    }

    fn error(&self) -> String {
        self.value(ERROR_KEY)
    }

    fn failures(&self) -> u32 {
        self.host.look(Syncthing::failures)
    }

    fn daemon_pid(&self) -> Option<i32> {
        self.host.look(Syncthing::daemon_pid)
    }

    fn signalled(&self, pid: i32, signal: i32) -> bool {
        self.world.signals.borrow().contains(&(pid, signal))
    }

    fn next(&self) -> i64 {
        self.host.next_deadline()
    }
}

// ---- The rules ------------------------------------------------------------------------------------------------------

#[test]
fn the_switch_reads_as_property_get_bool() {
    for on in ["1", "y", "yes", "true", "on"] {
        assert!(switch_on(on.as_bytes()), "{on}");
    }
    for off in ["0", "n", "no", "false", "off", "", "2", "On", "enabled"] {
        assert!(!switch_on(off.as_bytes()), "{off}");
    }
}

#[test]
fn the_back_off() {
    let delays = [0, 1, 2, 3, 4, 5, 50].map(restart_delay);
    let expected = [2000, 2000, 5000, 10_000, 30_000, 60_000, 60_000];
    assert_eq!(delays, expected);
}

#[test]
fn the_command_line_and_the_reasons() {
    let program = "/run/thimsy/syncthing/pack/usr/bin/syncthing";
    let args = daemon_args(program.as_bytes(), HOME.as_bytes());
    let args: Vec<_> = args.iter().map(text).collect();
    let expected = [
        program,
        "serve",
        "--home=/storage/.config/thimsy/syncthing",
        "--no-browser",
        "--no-upgrade",
        "--no-port-probing",
        "--no-restart",
    ];
    assert_eq!(args, expected);
    let env: Vec<_> = daemon_env(b"/h").iter().map(text).collect();
    assert_eq!(env, ["HOME=/h", "STNODEFAULTFOLDER=1"]);
    for (code, reason) in [
        (126, "could not be started"),
        (127, "no syncthing program"),
        (-1, "a signal"),
        (1, "exit code 1"),
    ] {
        assert!(exit_problem(code).contains(reason), "{code}");
    }
    assert!(planned_exit(0));
    assert!(planned_exit(3));
    assert!(!planned_exit(1));
    assert!(!planned_exit(-1));
    // Nano's SyncthingPaths.cpp names the same pack and home (the two share no code, I5).
    assert_eq!(PACK_FILE, "/storage/thimsy/packs/syncthing.erofs");
    assert_eq!(HOME, "/storage/.config/thimsy/syncthing");
}

/// ROOT-ORDERS-9: any game can steer the daemon through its page, so it must be neither Nano nor root, nor a launch,
/// nor in the group that may write the store.
#[test]
fn the_daemon_is_a_user_of_its_own() {
    let daemon = daemon_creds();
    assert!(![0, UID_NANO, UID_GAME, UID_APP].contains(&daemon.uid));
    assert!(![0, GID_NANO, GID_GAME, GID_APP].contains(&daemon.gid));
    assert_eq!(daemon.groups, [GID_LIBRARY]);
    assert_eq!(HOME, SYNCTHING_HOME);
}

#[test]
fn only_a_drive_it_has_no_view_of_is_new() {
    fn mounted<'a>(at: &'a str, source: &'a str, fs: &'a str) -> MountInfo<'a> {
        MountInfo {
            mount_point: at.as_bytes(),
            mount_options: b"rw",
            fs_type: fs.as_bytes(),
            source: source.as_bytes(),
            super_options: b"",
        }
    }
    let plan = plan_syncthing_views();
    let names = |mounts: &[MountInfo]| drive_names(mounts, &plan);
    let a = || mounted("/storage/A", "/dev/sda1", "exfat");
    let b = || mounted("/storage/B", "/dev/sdb1", "exfat");
    let mut known = names(&[a()]);
    assert!(!new_drive(&names(&[a()]), &mut known));
    assert!(new_drive(&names(&[a(), b()]), &mut known));
    assert!(new_drive(&names(&[a(), b()]), &mut known)); // until a daemon is started with it
    assert!(!new_drive(&names(&[]), &mut known)); // ejected
    assert!(new_drive(&names(&[a()]), &mut known)); // and put in again: its view went with it
    known = names(&[a()]);
    let another = mounted("/storage/A", "/dev/sdc1", "exfat");
    assert!(new_drive(&names(&[another]), &mut known));
    // The ports' image, mounted after the daemon had its view of the plain folder there
    known = names(&[a()]);
    let ports = || mounted("/storage/ports", "/dev/loop0", "ext4");
    assert!(new_drive(&names(&[a(), ports()]), &mut known));
    known = names(&[a(), ports()]);
    assert!(!new_drive(&names(&[a(), ports()]), &mut known));
}

/// The store keeps a value of 91 bytes at most and refuses a longer one, so a longer problem would never reach Nano's
/// Status row.
#[test]
fn messages_fit_the_store() {
    for code in [126, 127, -1, 1, 255] {
        assert!(exit_problem(code).len() <= MAX_VALUE_LENGTH, "{code}");
    }
    assert!(NO_PACK_PROBLEM.len() <= MAX_VALUE_LENGTH);
    assert!(NO_START_PROBLEM.len() <= MAX_VALUE_LENGTH);
    // The system side's real error names the path, which alone is 38 bytes: the reason is what is shown.
    let real = folder_problem("make /storage/.config/thimsy/syncthing: Read-only file system");
    let shown = "Syncthing's folder could not be made: Read-only file system";
    assert_eq!(text(real), shown);
    // A reason that is itself too long is cut, never refused.
    let cut = text(folder_problem(
        "/run/thimsy/syncthing is not the session's own folder (owner 1000, mode 0755), left alone",
    ));
    assert_eq!(cut.len(), MAX_VALUE_LENGTH);
    assert!(cut.ends_with("..."));
    assert!(cut.starts_with("Syncthing's folder could not be made: "));
    let fit = |problem: &str| text(fit_problem(problem));
    assert_eq!(fit("short"), "short");
    assert_eq!(fit(&"x".repeat(91)), "x".repeat(91));
    assert_eq!(fit(&"x".repeat(92)), format!("{}...", "x".repeat(88)));
}

// ---- The module -----------------------------------------------------------------------------------------------------

#[test]
fn off_starts_nothing_and_sets_no_timer() {
    let test = Test::new();
    test.set(ERROR_KEY, "left by a session before");
    test.start();
    assert!(test.running("Syncthing"));
    assert_eq!(test.starts(), 0);
    assert_eq!(test.state(), "off");
    assert_eq!(test.error(), "");
    assert_eq!(test.next(), NEVER);
    test.switch("0");
    assert_eq!(test.starts(), 0);
    assert_eq!(test.next(), NEVER);
}

#[test]
fn the_switch_starts_and_stops_the_daemon() {
    let test = Test::off();
    test.switch("1");
    assert_eq!(test.starts(), 1);
    assert_eq!(test.spawned()[0].argv[1], b"serve");
    assert_eq!(test.state(), "running");
    assert_eq!(test.error(), "");
    let pid = test.pids()[0];
    assert_eq!(test.daemon_pid(), Some(pid));
    assert_eq!(test.world.pid_file.get(), Some(pid));

    test.switch("0");
    assert!(test.signalled(pid, SIGTERM));
    assert_eq!(test.state(), "stopping");
    test.ended(0, 0);
    assert_eq!(test.state(), "off");
    assert_eq!(test.daemon_pid(), None);
    assert_eq!(test.world.pid_file.get(), None);
    assert_eq!(test.starts(), 1); // not started again
    assert_eq!(test.next(), NEVER);
}

#[test]
fn on_at_start_starts_at_once() {
    let test = Test::new();
    test.set(ENABLED_KEY, "true");
    test.start();
    assert_eq!(test.starts(), 1);
    assert_eq!(test.state(), "running");
}

#[test]
fn no_pack_no_start() {
    let test = Test::off();
    test.world.pack.set(false);
    test.switch("1");
    assert_eq!(test.starts(), 0);
    assert_eq!(test.state(), "failed");
    assert!(test.error().contains("pack is not on this card"));
    assert_eq!(test.next(), NEVER); // nothing retried until the switch moves
    test.switch("0");
    assert_eq!(test.state(), "off");
    assert_eq!(test.error(), "");
    test.world.pack.set(true);
    test.switch("1");
    assert_eq!(test.starts(), 1);
}

#[test]
fn an_ended_daemon_is_started_again_with_the_back_off() {
    let test = Test::on();
    test.ended(0, 1);
    assert_eq!(test.failures(), 1);
    assert_eq!(test.state(), "starting");
    assert!(test.error().contains("exit code 1"));
    test.advance(1999);
    assert_eq!(test.starts(), 1);
    test.advance(1);
    assert_eq!(test.starts(), 2);
    assert_eq!(test.state(), "running");
    assert_eq!(test.error(), "");

    test.ended(1, 2);
    assert_eq!(test.failures(), 2);
    test.advance(4999);
    assert_eq!(test.starts(), 2);
    test.advance(1);
    assert_eq!(test.starts(), 3);

    // A run of a minute or more: the count starts again.
    test.advance(STABLE_RUN);
    test.ended(2, 1);
    assert_eq!(test.failures(), 1);
    test.advance(2000);
    assert_eq!(test.starts(), 4);
}

/// A device short of memory: the kernel kills the daemon before the game (its oom_score_adj), and its folders must go
/// on syncing after that.
#[test]
fn a_daemon_killed_for_its_memory_is_started_again() {
    let test = Test::on();
    assert!(test.end(0, Status::Signaled(SIGKILL)));
    assert_eq!(test.state(), "starting");
    assert!(test.error().contains("a signal"));
    assert_eq!(test.world.pid_file.get(), None);
    test.advance(2000);
    assert_eq!(test.starts(), 2);
    assert_eq!(test.state(), "running");
    assert_eq!(test.error(), "");
}

#[test]
fn its_own_shutdown_or_restart_is_started_again_after_a_second() {
    let test = Test::on();
    test.ended(0, 0);
    assert_eq!(test.failures(), 0);
    assert_eq!(test.error(), "");
    test.advance(QUICK_RESTART);
    assert_eq!(test.starts(), 2);
    test.ended(1, 3);
    test.advance(QUICK_RESTART);
    assert_eq!(test.starts(), 3);
}

#[test]
fn switched_off_while_waiting_to_start_again() {
    let test = Test::on();
    test.ended(0, 1);
    test.switch("0");
    assert_eq!(test.state(), "off");
    assert_eq!(test.error(), "");
    assert_eq!(test.next(), NEVER);
    test.advance(60000);
    assert_eq!(test.starts(), 1);
}

#[test]
fn the_restart_key_restarts_and_is_reset() {
    let test = Test::on();
    let first = test.pids()[0];
    test.set_key(RESTART_KEY, "1");
    assert_eq!(test.value(RESTART_KEY), "0");
    // The session's run-directory watch sees the module's own write of 0 (ignored by the module), so Nano's next 1 is a
    // change.
    test.host.key_changed(RESTART_KEY);
    assert!(test.signalled(first, SIGTERM));
    assert_eq!(test.starts(), 1);
    test.ended(0, 0);
    assert_eq!(test.starts(), 2); // at once: the stop was asked for
    assert_eq!(test.state(), "running");
    assert_eq!(test.failures(), 0);

    // While off, the key changes nothing but is reset.
    test.switch("0");
    test.ended(1, 0);
    test.set_key(RESTART_KEY, "1");
    assert_eq!(test.value(RESTART_KEY), "0");
    assert_eq!(test.starts(), 2);
}

#[test]
fn a_new_drive_restarts_it_once_the_drives_are_all_in() {
    let test = Test::on();
    let first = test.pids()[0];
    test.set_key(DRIVES_KEY, "2"); // an eject, or a drive it has already
    test.advance(DRIVE_RESTART);
    assert!(!test.signalled(first, SIGTERM));

    test.world.drive_without_view.set(true);
    test.set_key(DRIVES_KEY, "3");
    test.advance(DRIVE_RESTART - 1);
    test.set_key(DRIVES_KEY, "4"); // the card's second partition
    test.advance(DRIVE_RESTART - 1);
    assert!(!test.signalled(first, SIGTERM));
    test.advance(1);
    assert!(test.signalled(first, SIGTERM));
    test.world.drive_without_view.set(false); // the next start gives it its view
    test.ended(0, 0);
    assert_eq!(test.starts(), 2);
    assert_eq!(test.state(), "running");
    assert_eq!(test.failures(), 0);
}

#[test]
fn the_covers_of_a_drive_go_before_it_does() {
    let test = Test::off();
    test.host.cover_drive(b"/storage/1234-ABCD", false);
    assert!(test.world.covers.borrow().is_empty()); // no daemon runs
    test.set_key(ENABLED_KEY, "1");
    assert_eq!(test.starts(), 1);
    test.host.cover_drive(b"/storage/1234-ABCD", false);
    test.host.cover_drive(b"/storage/1234-ABCD", true);
    let pid = test.pids()[0];
    let covers = ["off", "on"].map(|how| format!("{pid} {how} /storage/1234-ABCD"));
    assert_eq!(*test.world.covers.borrow(), covers);
}

#[test]
fn a_drive_that_went_again_restarts_nothing() {
    let test = Test::on();
    test.world.drive_without_view.set(true);
    test.set_key(DRIVES_KEY, "2");
    test.world.drive_without_view.set(false);
    test.advance(DRIVE_RESTART);
    assert!(!test.signalled(test.pids()[0], SIGTERM));
}

#[test]
fn a_drive_starts_no_daemon_that_is_off() {
    let test = Test::off();
    test.world.drive_without_view.set(true);
    test.set_key(DRIVES_KEY, "2");
    assert_eq!(test.next(), NEVER);
    assert_eq!(test.starts(), 0);
}

#[test]
fn a_daemon_that_ignores_sigterm_is_killed() {
    let test = Test::on();
    let pid = test.pids()[0];
    test.switch("0");
    test.advance(STOP_TIMEOUT - 1);
    assert!(!test.signalled(pid, SIGKILL));
    test.advance(1);
    assert!(test.signalled(pid, SIGKILL));
    test.ended(0, 137);
    assert_eq!(test.state(), "off");
}

#[test]
fn switched_on_again_while_stopping() {
    let test = Test::on();
    test.switch("0");
    test.switch("1");
    assert_eq!(test.starts(), 1); // the old one is still ending
    test.ended(0, 0);
    assert_eq!(test.starts(), 2);
    assert_eq!(test.state(), "running");
}

#[test]
fn a_leftover_daemon_is_stopped_first() {
    let test = Test::new();
    test.set(ENABLED_KEY, "1");
    test.world.leftover.set(Some(4242));
    test.start();
    assert!(test.signalled(4242, SIGTERM));
    assert_eq!(test.starts(), 0);
    assert_eq!(test.state(), "stopping");
    test.advance(LEFTOVER_POLL);
    assert_eq!(test.starts(), 0);
    test.world.leftover.set(None);
    test.advance(LEFTOVER_POLL);
    assert_eq!(test.starts(), 1);
    assert_eq!(test.state(), "running");
}

#[test]
fn a_leftover_daemon_that_ignores_sigterm_is_killed() {
    let test = Test::new();
    test.world.leftover.set(Some(4242));
    test.start();
    test.advance(STOP_TIMEOUT);
    assert!(test.signalled(4242, SIGKILL));
    test.world.leftover.set(None);
    test.advance(LEFTOVER_POLL);
    assert_eq!(test.state(), "off"); // switched off: nothing started
    assert_eq!(test.starts(), 0);
    assert_eq!(test.next(), NEVER);
}

#[test]
fn a_folder_that_cannot_be_made_is_tried_again() {
    let test = Test::off();
    test.world.no_folder.set(Some("read-only file system"));
    test.switch("1");
    assert_eq!(test.starts(), 0);
    assert!(test.error().contains("read-only file system"));
    test.world.no_folder.set(None);
    test.advance(2000);
    assert_eq!(test.starts(), 1);
    assert_eq!(test.error(), "");
}

/// Its view of the storage could not be made, or no memory for the child: no daemon comes of that start, and only the
/// module's own timer tries again.
#[test]
fn a_start_that_fails_is_tried_again() {
    let test = Test::off();
    test.fail_spawn.set(true);
    test.switch("1");
    assert_eq!(test.starts(), 0);
    assert_eq!(test.state(), "starting");
    assert_eq!(test.error(), NO_START_PROBLEM);
    test.advance(2000);
    assert_eq!(test.failures(), 2);
    test.fail_spawn.set(false);
    test.advance(4999);
    assert_eq!(test.starts(), 0);
    test.advance(1);
    assert_eq!(test.starts(), 1);
    assert_eq!(test.state(), "running");
    assert_eq!(test.error(), "");
}

/// The system side's error names the folder's path: with the sentence before it, it is over the store's 91 bytes, and
/// the store refuses such a value whole.
#[test]
fn the_real_folders_error_still_reaches_nano() {
    let test = Test::off();
    let real = "make /storage/.config/thimsy/syncthing: Read-only file system";
    test.world.no_folder.set(Some(real));
    test.switch("1");
    assert_eq!(test.state(), "starting");
    let shown = "Syncthing's folder could not be made: Read-only file system";
    assert_eq!(test.error(), shown);
}

#[test]
fn the_log_is_looked_at_while_it_runs() {
    let test = Test::on();
    assert_eq!(test.world.trims.get(), 1); // before the start
    test.advance(LOG_CHECK);
    assert_eq!(test.world.trims.get(), 2);
    test.advance(LOG_CHECK);
    assert_eq!(test.world.trims.get(), 3);
    test.switch("0");
    test.ended(0, 0);
    test.advance(LOG_CHECK);
    assert_eq!(test.world.trims.get(), 3);
    assert_eq!(test.next(), NEVER);
}

#[test]
fn the_session_ending_asks_the_daemon_to_stop() {
    let test = Test::on();
    let pid = test.pids()[0];
    test.host.stop();
    assert!(test.signalled(pid, SIGTERM));
    assert_eq!(test.world.pid_file.get(), Some(pid)); // kept: a session started again waits for it
}
