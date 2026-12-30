// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Syncthing (SYNCTHING, FEATURE-GAPS N-7; linux/docs/session.md "Syncthing"; DECISIONS.md CU-SYNCTHING): Settings >
//! Network Shares > Syncthing on Linux. Nano's client (NanoMenuSyncthing.cpp) switches the service with
//! persist.gammaos.syncthing.enabled and asks for a restart with sys.gammaos.syncthing.restart=1, the keys Android's
//! init acts on (syncthing.rc); this module does init's part. Nano talks to the daemon itself, over its REST API on
//! 127.0.0.1:8384, with the API key from the daemon's config.xml.
//!
//! - The daemon is the Syncthing pack's (OQ-SYNCTHING, OA-83: an optional pack, not in every root):
//!   /storage/thimsy/packs/syncthing.erofs on the card's data partition, which card assembly puts there when the tier
//!   built the syncthing package (the installer's profile may leave it out). It is mounted only inside the daemon's own
//!   mount namespace, only while it runs: nothing is mounted, read or started while Syncthing is off. Without the pack
//!   the module publishes why and starts nothing.
//! - Home /storage/.config/thimsy/syncthing (config.xml, the keys, the database). A fresh config serves the web GUI on
//!   127.0.0.1:8384 only; Nano's Web Interface switch moves it to 0.0.0.0:8384 with a sign-in, then asks for a restart.
//! - The daemon runs as a user of its own, syncthing (1004:1004), with group library and no other (ROOT-ORDERS-9). Its
//!   page on 127.0.0.1 has no password, so any game or app can tell it what to do; it must therefore not be Nano, whose
//!   processes and settings lead to the orders root takes. Its files stay nano's on the disk, home included (given to
//!   nano first, by the session and on the folder's own descriptor, never through a link), so Nano reads its
//!   config.xml: the daemon has the views a game has (core/launch_views.rs plan_syncthing_views), in which nano's files
//!   are its own.
//! - Its mount namespace shows /storage/.config with only its home in it, /run/thimsy with only the pack in it,
//!   /storage/thimsy read-only, /dev with only null, zero, full, random and urandom, /sys read-only without what is
//!   mounted under it (configfs, the cgroup tree), and /proc/sys, /proc/sysrq-trigger, /proc/irq and /proc/bus
//!   read-only. The folders of the system's programs are empty in it and nothing it can write may be run, so a setting
//!   of Syncthing's that names a command runs nothing (io/syncthing.rs).
//! - It syncs internal storage, the ports, .local and the drives under /storage. A drive put in later appears by
//!   itself, but as nano's: the module starts the daemon again [`DRIVE_RESTART`] after the last change, with a view of
//!   it.
//! - Supervision: a daemon that ends while Syncthing is on is started again, after 2 s, 5 s, 10 s, 30 s, then every 60
//!   s (back to 2 s after a run of 60 s or more); one that ends with 0 or 3 (shut down or restarted from its own GUI)
//!   is started again after 1 s. It runs with --no-restart, as syncthing.rc: one process, no Syncthing monitor, so
//!   every exit reaches the module. A switch-off or a restart sends SIGTERM to its process group, and SIGKILL after 10
//!   s.
//! - Publishes sys.thimsy.syncthing.state (off, starting, running, stopping, failed) and sys.thimsy.syncthing.error
//!   (why it is not running, in English, which Nano shows on the Status row; "" while it runs).
//! - Resets sys.gammaos.syncthing.restart to 0 after acting on it, so the next 1 is a change.
//! - A daemon left by a session before (its pid file names a live syncthing) is stopped first (SIGTERM, then SIGKILL
//!   after 10 s): a second one would find the database locked.
//! - Its output goes to /run/thimsy/log/syncthing.log, cut back to nothing when it passes 1 MiB (looked at before each
//!   start and every 10 minutes while it runs); Nano's Logs screen reads the daemon's own buffer.
//! - nice 10, best-effort I/O at the lowest level, oom_score_adj 300: syncing gives way to a game.
//!
//! Nothing per frame, and no timer at all while Syncthing is off (OA-4 R3/R4: Nano shows the row only where the image
//! has the marker syncthing, Cap::Syncthing).

use std::collections::BTreeSet;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::os::unix::fs::OpenOptionsExt;
use std::rc::Rc;

use thimsy_base::atomic_file;
use thimsy_base::config::MAX_VALUE_LENGTH;
use thimsy_base::process::{SIGKILL, SIGTERM, Status, send_signal};
use thimsy_base::sys::{O_NOFOLLOW, code, effective_ids, strerror};
use thimsy_base::users::{GID_LIBRARY, GID_NANO, GID_SYNCTHING, UID_NANO, UID_SYNCTHING};
use thimsy_base::{path as as_path, show};

use crate::core::bytes::{contains, parent};
use crate::core::Ms;
use crate::core::accounts::UserCreds;
use crate::core::launch_views::{
    LaunchViewPlan, SYNCTHING_HOME, launch_drives, plan_syncthing_views,
};
use crate::core::module::{Context, Declarations, Module, SpawnSpec};
use crate::core::node_policy::Owner;
use crate::core::programs::LIST_FILE;
use crate::core::volume_policy::{MountInfo, parse_mount_info};
use crate::io::drive_covers::cover_drive_of;
use crate::io::idmap::{PRIVATE_STAGE_DIR, RealMountSys};
use crate::io::launch_views::{
    PreparedViews, RealViewSys, ViewContext, ViewNamespaces, prepare_launch_views,
};
use crate::io::privileges::drop_to_user;
use crate::io::proc::{self, Start, cmdline, exit_code, read_pid_file};
use crate::io::run_paths::{own_dir, trusted_dir};
use crate::io::syncthing::{Sandbox, make_folders};

pub fn make() -> Box<dyn Module> {
    make_with(Box::new(SystemIo::default()))
}

/// With another system side: the tests' own.
pub fn make_with(io: Box<dyn SyncthingIo>) -> Box<dyn Module> {
    Box::new(Syncthing {
        io,
        wanted: false,
        daemon: None,
        failures: 0,
        leftover: None,
        state: "",
        error: Vec::new(),
    })
}

/// Nano's keys (the same names as Android's)
pub const ENABLED_KEY: &str = "persist.gammaos.syncthing.enabled";
pub const RESTART_KEY: &str = "sys.gammaos.syncthing.restart";
/// This module's
pub const STATE_KEY: &str = "sys.thimsy.syncthing.state";
pub const ERROR_KEY: &str = "sys.thimsy.syncthing.error";
/// The session's: it moves when a drive comes or goes (core/usb_gadget.rs has it too).
pub const DRIVES_KEY: &str = "sys.thimsy.volumes.serial";
/// The PortsImage module's: it moves when the ports' image is mounted or goes.
const PORTS_KEY: &str = "sys.thimsy.ports.image";

/// Nano's SyncthingPaths.cpp names the same file.
pub const PACK_FILE: &str = "/storage/thimsy/packs/syncthing.erofs";
/// The daemon's home
pub const HOME: &str = SYNCTHING_HOME;
/// The module's own folder in /run, which holds the pack's mount point and the pid file
const RUN_DIR: &str = "/run/thimsy/syncthing";
const PACK_MOUNT: &str = "/run/thimsy/syncthing/pack";
const PROGRAM: &str = "/run/thimsy/syncthing/pack/usr/bin/syncthing";
const PID_FILE: &str = "/run/thimsy/syncthing/syncthing.pid";
const LOG_FILE: &str = "/run/thimsy/log/syncthing.log";

/// The daemon's scheduling: below Nano and a game
const NICE: i32 = 10;
const OOM_SCORE_ADJ: i32 = 300;

/// SIGKILL this long after a SIGTERM the daemon did not end on.
pub const STOP_TIMEOUT: Ms = 10_000;
/// A run at least this long resets the failure count.
pub const STABLE_RUN: Ms = 60_000;
/// The wait after an end that was the daemon's own choice ([`planned_exit`])
pub const QUICK_RESTART: Ms = 1000;
/// How often a leftover daemon is looked at while the module waits for it to end
pub const LEFTOVER_POLL: Ms = 250;
/// How often the log's size is looked at while the daemon runs
pub const LOG_CHECK: Ms = 600_000;
/// The restart for a new drive waits this long after the last change: a card's drives come one after another.
pub const DRIVE_RESTART: Ms = 3000;
const LOG_CAP: u64 = 1024 * 1024;

const TIMER_START: i32 = 1;
const TIMER_KILL: i32 = 2;
const TIMER_LEFTOVER: i32 = 3;
const TIMER_LOG: i32 = 4;
const TIMER_DRIVE: i32 = 5;

// ---- The rules ------------------------------------------------------------------------------------------------------

/// The daemon's user: its own ids and group library (network shares, a drive with no view)
pub fn daemon_creds() -> UserCreds {
    UserCreds {
        uid: UID_SYNCTHING,
        gid: GID_SYNCTHING,
        groups: vec![GID_LIBRARY],
        ..UserCreds::default()
    }
}

/// What is mounted in the daemon's sight, as "<path> <device>": the drives, and a file system on a folder the plan has
/// a view of (the ports' image).
pub fn drive_names(mounts: &[MountInfo], plan: &LaunchViewPlan) -> BTreeSet<Vec<u8>> {
    let drives = launch_drives(mounts, plan);
    let drives = drives.iter().map(|drive| (drive.path, drive.device));
    let has_view = |m: &&MountInfo| {
        let views = &mut plan.views.iter();
        views.any(|view| view.path.as_bytes() == m.mount_point)
    };
    let views = mounts.iter().filter(has_view);
    let views = views.map(|m| (m.mount_point, m.source));
    let name = |(path, device): (&[u8], &[u8])| [path, b" ", device].concat();
    drives.chain(views).map(name).collect()
}

/// The drives a running daemon was started with, against the ones mounted now: true when one is there that it has no
/// view of. Forgets the ones that went, so the same drive put in again counts as new.
pub fn new_drive(now: &BTreeSet<Vec<u8>>, known: &mut BTreeSet<Vec<u8>>) -> bool {
    known.retain(|drive| now.contains(drive));
    now.len() > known.len()
}

/// The values [`ENABLED_KEY`] may hold, read as Android's property_get_bool reads them: these are on; anything else (0,
/// n, no, false, off, "", other) is off.
pub fn switch_on(value: &[u8]) -> bool {
    matches!(value, b"1" | b"y" | b"yes" | b"true" | b"on")
}

/// How long to wait before starting again after the n-th failure in a row (from 1).
pub fn restart_delay(failures: u32) -> Ms {
    match failures {
        0 | 1 => 2000,
        2 => 5000,
        3 => 10_000,
        4 => 30_000,
        _ => 60_000,
    }
}

/// The daemon's command line, syncthing.rc's. The GUI address stays the config's: Nano's Web Interface switch sets it;
/// no monitor process, so a restart from its GUI exits 3 and the module starts it again.
pub fn daemon_args(program: &[u8], home: &[u8]) -> Vec<Vec<u8>> {
    let switches = ["--no-browser", "--no-upgrade", "--no-port-probing", "--no-restart"];
    let home = [b"--home=", home].concat();
    let args = [program.to_vec(), b"serve".to_vec(), home];
    args.into_iter().chain(switches.map(Vec::from)).collect()
}

/// The variables added to its environment: STNODEFAULTFOLDER=1 so a first start makes no "Default Folder" inside the
/// config folder (the user adds folders where they want them).
pub fn daemon_env(home: &[u8]) -> Vec<Vec<u8>> {
    vec![[b"HOME=", home].concat(), b"STNODEFAULTFOLDER=1".to_vec()]
}

// The texts for ERROR_KEY. The store refuses a value over MAX_VALUE_LENGTH, which would leave Nano's Status row with no
// reason at all, so every text is at most that long.

/// The pack file is not on the card.
pub const NO_PACK_PROBLEM: &str =
    "The Syncthing pack is not on this card. Add thimsy/packs/syncthing.erofs with the installer";
/// The session could not start the daemon's process.
pub const NO_START_PROBLEM: &str = "Syncthing could not be started. Trying again.";

/// Why the daemon ended, by its exit code (-1 for a signal). 126 is the start failing before the program ran (the
/// pack's mount, the namespace or the user), 127 a pack without the program.
pub fn exit_problem(code: i32) -> String {
    match code {
        126 => "Syncthing could not be started: its pack did not mount or its sandbox failed (see its log).".into(),
        127 => "The Syncthing pack has no syncthing program. Copy the pack again with the installer.".into(),
        ..0 => "Syncthing stopped unexpectedly (a signal). Starting it again.".into(),
        code => format!("Syncthing stopped unexpectedly (exit code {code}). Starting it again."),
    }
}

/// The home or the run folder could not be made. `why` is the system side's "<step> <path>: <reason>": the reason alone
/// is shown (the whole line is in the session's log), cut to fit.
pub fn folder_problem(why: &str) -> Vec<u8> {
    let reason = why.rsplit_once(": ").map_or(why, |(_, reason)| reason);
    fit_problem(&format!("Syncthing's folder could not be made: {reason}"))
}

/// The text when it fits the store, else its start with "..." in the last three bytes.
pub fn fit_problem(text: &str) -> Vec<u8> {
    let text = text.as_bytes();
    if text.len() > MAX_VALUE_LENGTH {
        [&text[..MAX_VALUE_LENGTH - 3], b"..."].concat()
    } else {
        text.to_vec()
    }
}

/// Whether an exit with this code is the daemon's own choice (0: shut down from its GUI or REST; 3: its restart, which
/// --no-restart leaves to the module, as init on Android): started again after [`QUICK_RESTART`], not counted as a
/// failure.
pub fn planned_exit(code: i32) -> bool {
    matches!(code, 0 | 3)
}

// ---- The system side ------------------------------------------------------------------------------------------------

/// The system side, so the tests can give a fake.
pub trait SyncthingIo {
    /// Whether the pack is on the card (the file, non-empty).
    fn pack_present(&self, ctx: &Context) -> bool;
    /// The home (0700), the run folder and the pack's mount point. An error when one cannot be made.
    fn prepare(&self, ctx: &Context) -> Result<(), String>;
    /// Starts the daemon with `start`, in its own process group. None when it could not be started.
    fn start(&mut self, ctx: &Context, start: Start) -> Option<i32>;
    /// A signal to the daemon's process group.
    fn signal(&self, pid: i32, signal: i32);
    fn alive(&self, pid: i32) -> bool;
    /// The pid file: a daemon a session before left running (alive and named syncthing).
    fn leftover(&self, ctx: &Context) -> Option<i32>;
    fn record_pid(&self, ctx: &Context, pid: i32);
    fn clear_pid(&self, ctx: &Context);
    /// Whether a drive is mounted that the running daemon has no view of ([`new_drive`]).
    fn new_drive(&mut self, ctx: &Context) -> bool;
    /// Cuts the log file back to nothing when it passes 1 MiB.
    fn trim_log(&self, ctx: &Context);
    /// The covers over what of the system's is on the drive (io/drive_covers.rs), in the daemon's namespace.
    fn cover_drive(&self, ctx: &Context, pid: i32, drive: &[u8], on: bool);
}

/// The device's (the namespace, the pack's loop mount, the dropped privileges) or the fake hardware's: the tool
/// directory's syncthing under the root, started as the session's user with no namespace; the pack file is still what
/// says it is installed.
#[derive(Default)]
struct SystemIo {
    /// Made at the first start
    mounts: Option<Rc<RealMountSys>>,
    namespaces: ViewNamespaces,
    /// The running daemon's
    drives: BTreeSet<Vec<u8>>,
}

/// The fake hardware's root is the test's own.
fn run_dir_is_ours(ctx: &Context) -> bool {
    ctx.fake_hw() || trusted_dir(&ctx.path(RUN_DIR), false).is_ok()
}

/// Without the list of programs nothing on a drive is the system's but what always was.
fn has_programs_on_a_drive(ctx: &Context) -> bool {
    ctx.sysfs().exists(LIST_FILE)
}

impl SystemIo {
    /// What the daemon sees of /storage, made before the fork as a launch's is.
    fn prepare_views(&mut self, ctx: &Context) -> Result<PreparedViews, String> {
        let text = atomic_file::read(b"/proc/self/mountinfo");
        let text = text.map_err(|_| "/proc/self/mountinfo cannot be read")?;
        let mount_info = parse_mount_info(&text);
        let mounts = self.mounts.get_or_insert_default();
        let plan = LaunchViewPlan {
            cover_system: has_programs_on_a_drive(ctx),
            ..plan_syncthing_views()
        };
        self.drives = drive_names(&mount_info, &plan);
        let views = ViewContext {
            sys: &RealViewSys,
            mounts: &**mounts,
            namespaces: &self.namespaces,
            mount_info: &mount_info,
            stage_root: &ctx.path(PRIVATE_STAGE_DIR),
            log: &|line| ctx.log(line),
        };
        prepare_launch_views(&views, &plan)
    }
}

/// In the child: its namespace and its user. An error is in the daemon's log too.
fn enter_sandbox(views: &PreparedViews) -> Result<(), String> {
    let sandbox = Sandbox {
        pack: PACK_FILE,
        pack_mount: PACK_MOUNT,
        home: HOME,
    };
    let entered = sandbox.enter(views);
    entered
        .and_then(|()| drop_to_user(&daemon_creds()))
        .inspect_err(|why| {
            let line = format!("syncthing-start: {why}\n");
            let _ = std::io::stdout().write_all(line.as_bytes());
        })
}

fn made(path: &[u8]) -> Result<(), String> {
    make_folders(path, 0o755)
        .map_err(|e| format!("make {}: {}", show(path), strerror(code(&e))))
}

impl SyncthingIo for SystemIo {
    fn pack_present(&self, ctx: &Context) -> bool {
        let about = fs::metadata(as_path(&ctx.path(PACK_FILE)));
        about.is_ok_and(|about| about.is_file() && about.len() > 0)
    }

    fn prepare(&self, ctx: &Context) -> Result<(), String> {
        // The home: nano's, 0700 (config.xml holds the API key, which Nano reads); the daemon's view shows it as its
        // own. It sits in /storage/.config/thimsy, where Nano's user can make a name and can rename or replace an entry
        // it owns, as it does this one after the first start. So the session gives the name to no path-based chmod or
        // chown: own_dir opens it without following a link and sets the owner and the mode on the descriptor, and a
        // link there is refused (io/run_paths.rs). Nothing below the home is touched: a new home is empty, and a home
        // an earlier image's root daemon filled is given to nano, whole, by S00base's nano_owner before anything of
        // nano's runs. The fake hardware's tree is the test's own user's.
        made(&ctx.path(parent(HOME.as_bytes())))?;
        let (uid, gid) = if ctx.fake_hw() {
            effective_ids()
        } else {
            (UID_NANO, GID_NANO)
        };
        let owner = Owner {
            uid,
            gid,
            mode: 0o700,
        };
        own_dir(&ctx.path(HOME), owner)?;
        // The run folder holds the pid file root writes and the pack's mount point. /run/thimsy lets nano make a name
        // in it, and this runs long after Nano started (when the switch goes on), so a folder nano made first, or a
        // link, is refused rather than written into as root (io/run_paths.rs).
        let run_dir = ctx.path(RUN_DIR);
        make_folders(&ctx.path(parent(RUN_DIR.as_bytes())), 0o755)
            .map_err(|e| format!("make {}: {}", show(&run_dir), strerror(code(&e))))?;
        if !ctx.fake_hw() {
            trusted_dir(&run_dir, true)?;
        }
        made(&ctx.path(PACK_MOUNT))?;
        made(&ctx.path(parent(LOG_FILE.as_bytes())))
    }

    fn start(&mut self, ctx: &Context, start: Start) -> Option<i32> {
        let home = ctx.path(HOME);
        let mut spec = if ctx.fake_hw() {
            // The tool directory's syncthing, as the session's user, no sandbox (the session adds THIMSY_ROOT, as for
            // every child).
            SpawnSpec::new(daemon_args(&ctx.tool("syncthing"), &home))
        } else {
            let views = self.prepare_views(ctx).map_err(|why| ctx.log(why)).ok()?;
            let mut spec = SpawnSpec::new(daemon_args(PROGRAM.as_bytes(), &home));
            spec.pre_exec = Some(Rc::new(move || enter_sandbox(&views)));
            spec
        };
        spec.env = daemon_env(&home);
        spec.log_file = ctx.path(LOG_FILE);
        spec.new_session = true; // its own process group, so a stop reaches all of it
        spec.nice = NICE;
        spec.oom_score_adj = OOM_SCORE_ADJ;
        spec.ioprio_idle = true;
        start(spec)
    }

    fn signal(&self, pid: i32, signal: i32) {
        if pid > 0 {
            let _ = send_signal(-pid, signal);
        }
    }

    fn alive(&self, pid: i32) -> bool {
        pid > 0 && proc::alive(pid)
    }

    fn leftover(&self, ctx: &Context) -> Option<i32> {
        // Only root's own pid file names a daemon to signal: not one in a folder nano made.
        if !run_dir_is_ours(ctx) {
            return None;
        }
        let pid = read_pid_file(&ctx.path(PID_FILE));
        // A pid reused by another program is not ours.
        let is_ours = self.alive(pid) && contains(&cmdline(pid, b""), "syncthing");
        is_ours.then_some(pid)
    }

    fn record_pid(&self, ctx: &Context, pid: i32) {
        if !run_dir_is_ours(ctx) {
            return; // prepare() made it; never a write through nano's folder
        }
        let mut options = OpenOptions::new();
        options.write(true).create(true).truncate(true).mode(0o644);
        let file = options
            .custom_flags(O_NOFOLLOW)
            .open(as_path(&ctx.path(PID_FILE)));
        if let Ok(mut file) = file {
            let _ = file.write_all(format!("{pid}\n").as_bytes());
        }
    }

    fn clear_pid(&self, ctx: &Context) {
        let _ = fs::remove_file(as_path(&ctx.path(PID_FILE)));
    }

    fn new_drive(&mut self, ctx: &Context) -> bool {
        if ctx.fake_hw() {
            return false;
        }
        let Ok(text) = atomic_file::read(b"/proc/self/mountinfo") else {
            return false;
        };
        let now = drive_names(&parse_mount_info(&text), &plan_syncthing_views());
        new_drive(&now, &mut self.drives)
    }

    fn trim_log(&self, ctx: &Context) {
        let path = ctx.path(LOG_FILE);
        if !fs::metadata(as_path(&path)).is_ok_and(|about| about.len() > LOG_CAP) {
            return;
        }
        // The daemon appends (O_APPEND), so it goes on writing at the new end.
        let log = OpenOptions::new().write(true).open(as_path(&path));
        if log.and_then(|log| log.set_len(0)).is_ok() {
            ctx.log("syncthing.log passed 1 MiB: cut back");
        }
    }

    fn cover_drive(&self, ctx: &Context, pid: i32, drive: &[u8], on: bool) {
        if !ctx.fake_hw() && has_programs_on_a_drive(ctx) {
            cover_drive_of(&[pid], &ctx.path(drive), on);
        }
    }
}

// ---- The module -----------------------------------------------------------------------------------------------------

/// The daemon this session started
struct Daemon {
    pid: i32,
    started: Ms,
    /// SIGTERM was sent; waiting for its end.
    stopping: bool,
    /// It is stopped to be started again.
    restart: bool,
}

/// A session before's daemon, being stopped
struct Leftover {
    pid: i32,
    deadline: Ms,
    killed: bool,
}

pub struct Syncthing {
    io: Box<dyn SyncthingIo>,
    /// The switch
    wanted: bool,
    daemon: Option<Daemon>,
    /// Unplanned ends in a row
    failures: u32,
    leftover: Option<Leftover>,
    /// Last published
    state: &'static str,
    error: Vec<u8>,
}

impl Syncthing {
    pub fn daemon_pid(&self) -> Option<i32> {
        self.daemon.as_ref().map(|daemon| daemon.pid)
    }

    pub fn failures(&self) -> u32 {
        self.failures
    }

    /// The daemon, unless it is being stopped.
    fn steady(&mut self) -> Option<&mut Daemon> {
        self.daemon.as_mut().filter(|daemon| !daemon.stopping)
    }

    /// Starts or stops the daemon to match the switch, unless a step is under way.
    fn evaluate(&mut self, ctx: &Context) {
        let stopping = self.daemon.as_ref().is_some_and(|daemon| daemon.stopping);
        if self.leftover.is_some() || stopping {
            return; // the step under way ends with evaluate again
        }
        match (self.wanted, self.daemon.is_some()) {
            (true, false) if !ctx.timer_set(TIMER_START) => self.start_daemon(ctx),
            (true, _) => {}
            (false, true) => self.stop_daemon(ctx, "switched off", false),
            (false, false) => self.publish(ctx, "off", ""),
        }
    }

    /// The start failed: another one follows.
    fn start_failed(&mut self, ctx: &Context, problem: &[u8]) {
        self.failures += 1;
        self.publish(ctx, "starting", problem);
        ctx.set_timer_in(TIMER_START, restart_delay(self.failures));
    }

    fn start_daemon(&mut self, ctx: &Context) {
        if !self.io.pack_present(ctx) {
            // Nothing to retry until the switch moves again (the installer adds the pack with the card out of the
            // device).
            ctx.log(format!("not started: no {PACK_FILE}"));
            self.publish(ctx, "failed", NO_PACK_PROBLEM);
            return;
        }
        if let Err(why) = self.io.prepare(ctx) {
            ctx.log(format!("not started: {why}"));
            self.start_failed(ctx, &folder_problem(&why));
            return;
        }
        // Here too: the timer never fires for a daemon that keeps ending within LOG_CHECK, and /run is memory.
        self.io.trim_log(ctx);
        let started = self.io.start(ctx, &|spec| {
            ctx.spawn_then::<Self>(spec, |module, ctx, pid, status| {
                module.daemon_ended(ctx, pid, status);
            })
        });
        let Some(pid) = started else {
            ctx.log("the daemon could not be started");
            self.start_failed(ctx, NO_START_PROBLEM.as_bytes());
            return;
        };
        self.daemon = Some(Daemon {
            pid,
            started: ctx.now(),
            stopping: false,
            restart: false,
        });
        self.io.record_pid(ctx, pid);
        ctx.log(format!("started the daemon (pid {pid})"));
        self.publish(ctx, "running", "");
        ctx.set_timer_in(TIMER_LOG, LOG_CHECK);
    }

    fn stop_daemon(&mut self, ctx: &Context, why: &str, restart: bool) {
        let Some(daemon) = self.steady() else {
            return;
        };
        daemon.stopping = true;
        daemon.restart = restart;
        let pid = daemon.pid;
        ctx.log(format!("stopping the daemon: {why}"));
        self.io.signal(pid, SIGTERM);
        ctx.set_timer_in(TIMER_KILL, STOP_TIMEOUT);
        self.publish(ctx, "stopping", "");
    }

    fn daemon_ended(&mut self, ctx: &Context, pid: i32, status: Status) {
        let Some(daemon) = self.daemon.take_if(|daemon| daemon.pid == pid) else {
            return;
        };
        self.io.clear_pid(ctx);
        ctx.cancel_timer(TIMER_KILL);
        ctx.cancel_timer(TIMER_LOG);
        if daemon.stopping {
            ctx.log("the daemon stopped");
            if daemon.restart {
                self.failures = 0;
            }
            if daemon.restart && self.wanted {
                self.start_daemon(ctx);
            } else {
                self.evaluate(ctx);
            }
            return;
        }
        if !self.wanted {
            self.evaluate(ctx); // ended by itself just as it was switched off
            return;
        }
        let code = exit_code(status);
        if planned_exit(code) {
            ctx.log(format!("the daemon ended (exit code {code}): starting it again"));
            self.failures = 0;
            self.publish(ctx, "starting", "");
            ctx.set_timer_in(TIMER_START, QUICK_RESTART);
            return;
        }
        if ctx.now() - daemon.started >= STABLE_RUN {
            self.failures = 0;
        }
        self.failures += 1;
        // A pack without the program will not have it in 2 s either.
        let delay = restart_delay(if code == 127 { u32::MAX } else { self.failures });
        let how = if code < 0 {
            "a signal".into()
        } else {
            format!("exit code {code}")
        };
        let seconds = delay / 1000;
        ctx.log(format!("the daemon ended ({how}): starting it again in {seconds} s"));
        self.publish(ctx, "starting", exit_problem(code));
        ctx.set_timer_in(TIMER_START, delay);
    }

    /// Whether the wait for a session before's daemon goes on.
    fn wait_for_leftover(&mut self, ctx: &Context) -> bool {
        let Some(old) = &mut self.leftover else {
            return false;
        };
        if !self.io.alive(old.pid) {
            return false;
        }
        if ctx.now() >= old.deadline {
            if old.killed {
                ctx.log("the earlier daemon is still there after SIGKILL: starting anyway");
                return false;
            }
            ctx.log("the earlier daemon did not stop: SIGKILL");
            self.io.signal(old.pid, SIGKILL);
            old.killed = true;
            old.deadline = ctx.now() + STOP_TIMEOUT;
        }
        ctx.set_timer_in(TIMER_LEFTOVER, LEFTOVER_POLL);
        true
    }

    fn publish(&mut self, ctx: &Context, state: &'static str, problem: impl AsRef<[u8]>) {
        let problem = problem.as_ref();
        if state != self.state {
            ctx.set(STATE_KEY, state);
            self.state = state;
        }
        if problem != self.error {
            // "" removes the key (the store's rule), which Nano reads as no problem.
            ctx.set(ERROR_KEY, problem);
            self.error = problem.to_vec();
        }
    }
}

impl Module for Syncthing {
    fn name(&self) -> &'static str {
        "Syncthing"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .watch(ENABLED_KEY)
            .watch(RESTART_KEY)
            .watch(DRIVES_KEY)
            .watch(PORTS_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        // This boot's state starts clean (a session before may have left its keys).
        ctx.set(ERROR_KEY, "");
        self.wanted = switch_on(&ctx.value(ENABLED_KEY));
        if ctx.is_on(RESTART_KEY) {
            ctx.set(RESTART_KEY, "0");
        }
        let Some(old) = self.io.leftover(ctx) else {
            self.io.clear_pid(ctx);
            self.evaluate(ctx);
            return true;
        };
        // A session before this one started it; this one cannot reap it, and a second daemon would find the database
        // locked. Stop it, then start this session's own.
        ctx.log(format!("stopping the daemon a session before left running (pid {old})"));
        self.leftover = Some(Leftover {
            pid: old,
            deadline: ctx.now() + STOP_TIMEOUT,
            killed: false,
        });
        self.io.signal(old, SIGTERM);
        self.publish(ctx, "stopping", "");
        ctx.set_timer_in(TIMER_LEFTOVER, LEFTOVER_POLL);
        true
    }

    fn stop(&mut self, ctx: &Context) {
        for timer in [TIMER_START, TIMER_KILL, TIMER_LEFTOVER, TIMER_LOG, TIMER_DRIVE] {
            ctx.cancel_timer(timer);
        }
        if let Some(daemon) = &self.daemon {
            // The daemon shuts down on its own (it saves its state on SIGTERM). Its pid file stays, so a session
            // started again waits for it to end.
            self.io.signal(daemon.pid, SIGTERM);
            ctx.log("asked the daemon to stop: the session is ending");
        }
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        match key {
            ENABLED_KEY => {
                let on = switch_on(value);
                if on == self.wanted {
                    return;
                }
                self.wanted = on;
                ctx.log(if on { "switched on" } else { "switched off" });
                self.failures = 0;
                if !on {
                    ctx.cancel_timer(TIMER_START);
                }
                self.evaluate(ctx);
            }
            RESTART_KEY if value == b"1" => {
                ctx.set(RESTART_KEY, "0"); // so Nano's next 1 is a change again
                match &mut self.daemon {
                    // Stopping already: start again once it has ended.
                    Some(daemon) if daemon.stopping => daemon.restart = self.wanted,
                    Some(_) => self.stop_daemon(ctx, "restart asked for", true),
                    None if self.wanted && self.leftover.is_none() => {
                        ctx.cancel_timer(TIMER_START);
                        self.failures = 0;
                        self.evaluate(ctx);
                    }
                    None => {}
                }
            }
            RESTART_KEY => {}
            // The drives. A daemon that is not running gets its views when it starts.
            _ => {
                if self.steady().is_some() && self.io.new_drive(ctx) {
                    ctx.set_timer_in(TIMER_DRIVE, DRIVE_RESTART);
                }
            }
        }
    }

    fn cover_drive(&mut self, ctx: &Context, drive: &[u8], on: bool) {
        if let Some(daemon) = &self.daemon {
            self.io.cover_drive(ctx, daemon.pid, drive, on);
        }
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        match id {
            TIMER_START => self.evaluate(ctx),
            TIMER_KILL => {
                if let Some(daemon) = self.daemon.as_ref().filter(|daemon| daemon.stopping) {
                    let seconds = STOP_TIMEOUT / 1000;
                    ctx.log(format!("the daemon did not stop within {seconds} s: SIGKILL"));
                    self.io.signal(daemon.pid, SIGKILL);
                }
            }
            TIMER_LOG => {
                if self.daemon.is_some() {
                    self.io.trim_log(ctx);
                    ctx.set_timer_in(TIMER_LOG, LOG_CHECK);
                }
            }
            TIMER_DRIVE => {
                // Looked at again: the drive may have gone, or the daemon have been started since.
                if self.steady().is_some() && self.io.new_drive(ctx) {
                    self.stop_daemon(ctx, "a drive was put in", true);
                }
            }
            _ => {
                if !self.wait_for_leftover(ctx) {
                    self.leftover = None;
                    self.io.clear_pid(ctx);
                    self.evaluate(ctx);
                }
            }
        }
    }
}
