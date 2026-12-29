// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-stage's shell: one epoll loop over the launch channel, stage.sock and its connections, signals (a signalfd), the
//! game's pidfd, its cgroup.events (inotify), RetroArch's reply and log pipes and, for a launch on an external output, the
//! kernel's drm uevents. Every event goes to the core (core/stage_core.rs), which answers with actions this file carries
//! out. With nothing pending the loop sleeps with no timeout: no timer and no per-frame work.

use std::collections::{BTreeMap, VecDeque};
use std::fs::File;
use std::io::{ErrorKind, Read, Write};
use std::os::fd::{AsRawFd, OwnedFd, RawFd};
use std::os::unix::fs::MetadataExt;
use std::time::Instant;

use thimsy_base::config::{ConfigStore, Roots};
use thimsy_base::poll::{Epoll, Ready};
use thimsy_base::process::{
    self, Child, Program, SIGCHLD, SIGCONT, SIGHUP, SIGINT, SIGKILL, SIGPIPE, SIGTERM, SignalSet,
    Status, Wait,
};
use thimsy_base::socket::{self, receive_packet, send_packet};
use thimsy_base::{atomic_file, kms, path as as_path, show, sys, uevent};

use crate::core::launch_info::LaunchInfo;
use crate::core::miss_record::miss_value;
use crate::core::output::is_external_connector;
use crate::core::protocol::{FromSession, HELLO, PeerClass, SignalRoute, Verb, spawn_message};
use crate::core::stage_core::{StageConfig, StageCore, StageSetup};
use crate::core::{Act, Acts, Ms, NEVER, retroarch};
use crate::io::cgroup::{Cgroup, game_cgroup_from_self};
use crate::io::proc;

const MAX_CONNECTIONS: usize = 16;
/// Of those, the game's own (its hook's `lease`, `lease shown`...)
const MAX_LAUNCH_CONNECTIONS: usize = 4;
const MAX_LINE: usize = 4096;
/// Reads, packets or connections one event takes at most. epoll tells what is left again, after the other descriptors and
/// on_tick had their turn: a game that never stops writing or asking cannot keep the close ladder, SIGTERM or the overlay
/// waiting. More than a full pipe or a full listen queue holds.
const MAX_PER_WAKE: usize = 32;
/// game.log is in RAM (/run): at this size it becomes game.log.1, in place of the one before.
const GAME_LOG_HALF: u64 = 1024 * 1024;

const STAGE_SOCK_ENV: &str = "THIMSY_STAGE_SOCK";
const OVERLAY_SOCK_ENV: &str = "THIMSY_OVERLAY_SOCK";

/// The stage's exit status for a usage or set-up error (stage_core.rs has the others)
const NOT_SET_UP: u8 = 2;

pub struct Options {
    /// --display: kms (v1); wayland is O7's and refused
    pub display: Vec<u8>,
    /// --def: the definition's id (launch.json's wins when both)
    pub definition: Vec<u8>,
    /// --output: the connector the game runs on
    pub output: Vec<u8>,
    /// --rotation: logged; the game rotates itself (3.3)
    pub rotation: i32,
    /// --channel-fd: the launch channel
    pub channel_fd: RawFd,
    /// --cgroup: the game's cgroup; empty: from /proc/self/cgroup
    pub cgroup: Vec<u8>,
    pub launch_file: Vec<u8>,
    /// --overlay; "none": no overlay
    pub overlay: Vec<u8>,
    /// --rescue; "none": no CPU Quick Menu
    pub rescue: Vec<u8>,
    /// --sock; empty: $THIMSY_STAGE_SOCK, else /run/thimsy/stage.sock
    pub sock: Vec<u8>,
    /// --sock-fd: a listening socket the session bound for us; -1: none
    pub sock_fd: RawFd,
    /// --lease-fd: the second screen's DRM lease (DUAL-1), which the overlay inherits as kms::LEASE_FD; -1: none
    pub lease_fd: RawFd,
    pub overlay_sock: Vec<u8>,
    /// --overlay-hb: the overlay's heartbeat for thimsy-rescue (NanoRescueShm.h's /dev/nano/overlay_hb; the session links
    /// /dev/nano to this folder, which is Nano's user's, as the stage is)
    pub overlay_heartbeat: Vec<u8>,
    pub sysfs: Vec<u8>,
    pub log_dir: Vec<u8>,
    /// --no-uevents: no unplug watch (tests)
    pub uevents: bool,
    pub verbose: bool,
}

impl Default for Options {
    fn default() -> Self {
        Self {
            display: b"kms".to_vec(),
            definition: vec![],
            output: vec![],
            rotation: 0,
            channel_fd: 3,
            cgroup: vec![],
            launch_file: b"/run/thimsy/launch.json".to_vec(),
            overlay: b"/usr/bin/thimsy-nano --overlay".to_vec(),
            rescue: b"/usr/bin/thimsy-rescue".to_vec(),
            sock: vec![],
            sock_fd: -1,
            lease_fd: -1,
            overlay_sock: b"/run/thimsy/overlay.sock".to_vec(),
            overlay_heartbeat: b"/run/thimsy/nano/overlay_hb".to_vec(),
            sysfs: b"/sys".to_vec(),
            log_dir: b"/run/thimsy/log/nano".to_vec(),
            uevents: true,
            verbose: false,
        }
    }
}

/// Runs one launch; returns the stage's exit status.
pub fn run(options: Options) -> u8 {
    match Stage::set_up(options) {
        Some(mut stage) => stage.run(),
        None => NOT_SET_UP,
    }
}

fn log(line: &str) {
    // One write, so that lines of several programs do not mix.
    let _ = std::io::stderr().write_all(format!("thimsy-stage: {line}\n").as_bytes());
}

fn why(error: &std::io::Error) -> String {
    sys::strerror(sys::code(error))
}

/// Nothing more to read now.
fn is_dry(error: &std::io::Error) -> bool {
    matches!(error.kind(), ErrorKind::WouldBlock | ErrorKind::Interrupted)
}

/// Nano's launch guard measures against elapsedRealtime, which is CLOCK_BOOTTIME (CU-W40-C3), so the start time the stage
/// writes is on that clock too.
fn boot_ms() -> i64 {
    (sys::seconds_up() * 1000.0) as i64
}

/// The inode of a socket file, to know this stage's own by.
fn inode(path: &[u8]) -> Option<u64> {
    std::fs::symlink_metadata(as_path(path))
        .ok()
        .map(|about| about.ino())
}

fn read_launch(file: &[u8]) -> Result<LaunchInfo, String> {
    let text = atomic_file::read(file).map_err(|e| format!("{}: {}", show(file), why(&e)))?;
    LaunchInfo::parse(&text)
}

/// game.log, and its size. Never through a link, and never waiting on a FIFO planted in nano's log folder: only a regular
/// file is kept.
fn open_game_log(folder: &[u8]) -> Option<(File, u64)> {
    let opened = process::open_log(&[folder, b"/game.log"].concat()).and_then(|file| {
        let about = file.metadata().ok()?;
        about.is_file().then_some((file, about.len()))
    });
    if opened.is_none() {
        let folder = show(folder);
        log(&format!(
            "no game.log in {folder}: the game's output is not kept"
        ));
    }
    opened
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Kind {
    Channel,
    Listen,
    Connection,
    Signal,
    Pidfd,
    Cgroup,
    RaOut,
    GameErr,
    Uevents,
}

/// A client on stage.sock
struct Connection {
    fd: OwnedFd,
    peer: PeerClass,
}

/// A program that the stage keeps alive
#[derive(Clone, Copy, PartialEq, Eq)]
enum Helper {
    Overlay,
    Rescue,
}

struct Stage {
    options: Options,
    started: Instant,
    core: StageCore,
    store: Option<ConfigStore>,
    cgroup: Cgroup,
    launch: LaunchInfo,
    epoll: Epoll,
    kinds: BTreeMap<RawFd, Kind>,
    signals: OwnedFd,
    channel: Option<OwnedFd>,
    listening: Option<OwnedFd>,
    connections: BTreeMap<RawFd, Connection>,
    pidfd: Option<OwnedFd>,
    /// RetroArch's stdin: the stage writes commands
    ra_in: Option<File>,
    /// RetroArch's stdout: GET_STATUS answers (and anything else it prints)
    ra_out: Option<File>,
    ra_text: Vec<u8>,
    /// The game's stderr (and stdout, for games that are not RetroArch)
    game_err: Option<File>,
    uevents: Option<OwnedFd>,
    /// The output's status file, while it is watched
    status_file: Option<Vec<u8>>,
    game_log: Option<(File, u64)>,
    /// DUAL-1: the second screen's lease, for every overlay this launch starts
    lease: Option<OwnedFd>,
    /// Keep Running: the game's lease since its last unpark, for its hook's `lease`
    game_lease: Option<OwnedFd>,
    /// The stage.sock connection waiting for `park`'s answer
    park_connection: Option<RawFd>,
    denied_at: Option<Ms>,
    sock: Vec<u8>,
    /// This stage binds stage.sock itself, and the inode of the file it made there: removed only while it is still its own
    own_sock: bool,
    sock_inode: Option<u64>,
    game_pid: i32,
    overlay_pid: i32,
    rescue_pid: i32,
    /// The latest cgroup.freeze write's failure, for the channel's answer
    freeze_error: Option<String>,
    exit: Option<i32>,
}

impl Drop for Stage {
    fn drop(&mut self) {
        // The channel stays open until the process ends: the session reads its close as the stage's end.
        std::mem::forget(self.channel.take());
        // Not another launch's (a parked launch's stage gave the path up).
        self.remove_sock();
    }
}

impl Stage {
    fn set_up(options: Options) -> Option<Self> {
        // The descriptors that the session left for this program, before it opens any of its own.
        let mut taken = vec![];
        let mut inherit = |fd: RawFd| {
            if taken.contains(&fd) {
                return None;
            }
            taken.push(fd);
            sys::inherited(fd).ok()
        };
        let channel = inherit(options.channel_fd);
        let bound = inherit(options.sock_fd);
        let lease = inherit(options.lease_fd);

        // Signals through a descriptor; SIGPIPE ignored (a dead reader of RetroArch's stdin is an EPIPE).
        let signals = SignalSet::new(&[SIGTERM, SIGINT, SIGCHLD, SIGHUP]);
        signals.block();
        process::ignore(SIGPIPE);
        let (signals, epoll) = match (signals.descriptor(), Epoll::new()) {
            (Ok(signals), Ok(epoll)) => (signals, epoll),
            (Err(e), _) | (_, Err(e)) => {
                log(&format!("signalfd or epoll failed: {}", why(&e)));
                return None;
            }
        };

        if options.display != b"kms" {
            // O7 (WL-1, WL-2) adds the Wayland stage; v1 runs every game on KMS.
            let display = show(&options.display);
            log(&format!(
                "display {display} is not built (O7); refusing the launch"
            ));
            return None;
        }

        // The launch: launch.json, or --def alone when it cannot be read.
        let definition = show(&options.definition);
        let mut launch = match read_launch(&options.launch_file) {
            Ok(launch) => {
                if !options.definition.is_empty() && options.definition != launch.definition {
                    log(&format!(
                        "--def {definition} differs from launch.json's {}; launch.json wins",
                        show(&launch.definition)
                    ));
                }
                launch
            }
            Err(why) => {
                log(&format!(
                    "launch.json not read ({why}); the launch is --def {definition} alone"
                ));
                LaunchInfo {
                    definition: options.definition.clone(),
                    ..LaunchInfo::default()
                }
            }
        };
        if launch.output.is_empty() {
            launch.output.clone_from(&options.output);
        }

        let dir = if options.cgroup.is_empty() {
            atomic_file::read(b"/proc/self/cgroup")
                .ok()
                .and_then(|text| game_cgroup_from_self(&text))
        } else {
            Some(options.cgroup.clone())
        };
        let mut cgroup = Cgroup::new(dir.clone());
        let have_cgroup = cgroup.present();
        let mut changes = None;
        if have_cgroup {
            match cgroup.watch() {
                Ok(fd) => changes = Some(fd),
                Err(why) => log(&format!(
                    "cgroup.events not watched: {why}; the game's end is seen through its pidfd only"
                )),
            }
        } else {
            let where_ = dir.map_or("not in a launch's stage cgroup".into(), |dir| {
                show(&dir).into_owned()
            });
            log(&format!(
                "no game cgroup ({where_}): the close kills the game's process group instead"
            ));
        }

        // The store, for sys.thimsy.stage.display, sys.thimsy.overlay.path and rescue_active.
        let store = ConfigStore::open(&Roots::from_env())
            .inspect_err(|why| log(&format!("the config store did not open: {}", show(why))))
            .ok();

        let sock = if options.sock.is_empty() {
            use std::os::unix::ffi::OsStringExt;
            std::env::var_os(STAGE_SOCK_ENV)
                .map(OsStringExt::into_vec)
                .filter(|path| !path.is_empty())
                .unwrap_or_else(|| b"/run/thimsy/stage.sock".to_vec())
        } else {
            options.sock.clone()
        };

        // The GPU pack's environment, which the session gives this process for the overlay.
        let software = std::env::var_os("LIBGL_ALWAYS_SOFTWARE").is_some_and(|on| on == "1");
        let runs = |command: &[u8]| !command.is_empty() && command != b"none";
        let core = StageCore::new(
            StageConfig::default(),
            StageSetup {
                launch: launch.clone(),
                have_cgroup,
                overlay: runs(&options.overlay),
                rescue: runs(&options.rescue),
                overlay_opens_card: software,
                display: "kms".into(),
                boot_ms: boot_ms(),
            },
        );

        let mut stage = Self {
            started: Instant::now(),
            core,
            store,
            cgroup,
            launch,
            epoll,
            kinds: BTreeMap::new(),
            signals,
            channel: None,
            listening: None,
            connections: BTreeMap::new(),
            pidfd: None,
            ra_in: None,
            ra_out: None,
            ra_text: vec![],
            game_err: None,
            uevents: None,
            status_file: None,
            game_log: None,
            lease: None,
            game_lease: None,
            park_connection: None,
            denied_at: None,
            sock,
            own_sock: false,
            sock_inode: None,
            game_pid: 0,
            overlay_pid: 0,
            rescue_pid: 0,
            freeze_error: None,
            exit: None,
            options,
        };
        stage.watch(stage.signals.as_raw_fd(), Kind::Signal);
        if let Some(changes) = changes {
            stage.watch(changes, Kind::Cgroup);
        }
        stage.serve_first(bound);

        let Some(channel) = channel else {
            log(&format!(
                "no launch channel on fd {}: the session must start the stage",
                stage.options.channel_fd
            ));
            return None;
        };
        stage.watch(channel.as_raw_fd(), Kind::Channel);
        if let Err(e) = send_packet(channel.as_raw_fd(), HELLO.as_bytes(), &[]) {
            log(&format!("hello not sent: {}", why(&e)));
        }
        stage.channel = Some(channel);

        // DUAL-1: the second screen's lease, which the session made for the overlay. Kept for the whole launch: a respawned
        // overlay gets it again. No lease: the overlay draws through the game's hook.
        if stage.options.lease_fd >= 0 {
            let fd = stage.options.lease_fd;
            log(&if lease.is_some() {
                format!("the overlay draws on its own screen's lease (fd {fd})")
            } else {
                format!("no display lease on fd {fd}: the overlay shares the game's screen")
            });
            stage.lease = lease;
        }

        let _ = atomic_file::make_dirs(&stage.options.log_dir, 0o755);
        stage.game_log = open_game_log(&stage.options.log_dir);
        stage.watch_output();
        stage.core.set_watch_output(stage.uevents.is_some());
        if stage.options.rotation != 0 {
            log(&format!(
                "panel rotation {} (the game rotates in its last pass)",
                stage.options.rotation
            ));
        }
        Some(stage)
    }

    /// stage.sock: a socket the session bound for us, else our own.
    fn serve_first(&mut self, bound: Option<OwnedFd>) {
        let served = if self.options.sock_fd >= 0 {
            bound
                .ok_or_else(|| format!("no socket on fd {}", self.options.sock_fd))
                .and_then(|fd| {
                    sys::set_nonblocking(fd.as_raw_fd(), true).map_err(|e| why(&e))?;
                    Ok(fd)
                })
        } else {
            self.own_sock = true;
            socket::listen_for_packets(&self.sock)
        };
        match served {
            Ok(fd) => self.listen(fd),
            // The game still runs and closes; only the overlay's and padd's verbs are lost.
            Err(why) => {
                self.own_sock = false;
                log(&format!("stage.sock not served: {why}"));
            }
        }
    }

    fn listen(&mut self, fd: OwnedFd) {
        if self.own_sock {
            self.sock_inode = inode(&self.sock);
        }
        self.watch(fd.as_raw_fd(), Kind::Listen);
        self.listening = Some(fd);
    }

    fn remove_sock(&mut self) {
        // The number may come back with the next stage's socket, which is not ours to remove.
        if let Some(own) = self.sock_inode.take()
            && inode(&self.sock) == Some(own)
        {
            let _ = std::fs::remove_file(as_path(&self.sock));
        }
    }

    fn now(&self) -> Ms {
        self.started.elapsed().as_millis() as Ms
    }

    fn watch(&mut self, fd: RawFd, kind: Kind) -> bool {
        match self.epoll.add(fd) {
            Ok(()) => {
                self.kinds.insert(fd, kind);
                true
            }
            Err(e) => {
                log(&format!("epoll add: {}", why(&e)));
                false
            }
        }
    }

    fn unwatch(&mut self, fd: RawFd) {
        self.epoll.remove(fd);
        self.kinds.remove(&fd);
    }

    /// The unplug watch's uevent socket, open only while the launch is on an external output.
    fn watch_output(&mut self) {
        if !is_external_connector(&self.launch.output) || !self.options.uevents {
            self.status_file = None;
            if let Some(uevents) = self.uevents.take() {
                self.unwatch(uevents.as_raw_fd());
            }
            return;
        }
        self.status_file = proc::connector_status_path(&self.options.sysfs, &self.launch.output);
        if self.uevents.is_some() {
            return;
        }
        match socket::uevents() {
            Ok(uevents) => {
                self.watch(uevents.as_raw_fd(), Kind::Uevents);
                self.uevents = Some(uevents);
            }
            Err(e) => log(&format!(
                "drm uevents not watched ({}): no unplug ladder",
                why(&e)
            )),
        }
    }

    /// The output's state now, told to the core.
    fn report_output(&mut self) {
        if self.uevents.is_some() {
            let connected = proc::connector_connected(self.status_file.as_deref());
            self.core.output_changed(self.now(), connected);
        }
    }

    fn run(&mut self) -> u8 {
        let acts = self.core.start(self.now());
        self.execute(acts);
        self.report_output();
        loop {
            let acts = self.core.on_tick(self.now());
            self.execute(acts);
            if let Some(status) = self.exit {
                return status as u8;
            }
            let timeout = match self.core.next_deadline() {
                NEVER => -1,
                deadline => (deadline - self.now()).clamp(0, 60000) as i32,
            };
            let ready = match self.epoll.wait(timeout) {
                Ok(ready) => ready,
                Err(e) if e.kind() == ErrorKind::Interrupted => continue,
                Err(e) => {
                    log(&format!("epoll_wait: {}", why(&e)));
                    return NOT_SET_UP;
                }
            };
            for Ready { fd, hung_up } in ready {
                // None: closed by an earlier event of this round.
                match self.kinds.get(&fd) {
                    None => {}
                    Some(Kind::Channel) => self.on_channel(),
                    Some(Kind::Listen) => self.on_listen(),
                    Some(Kind::Connection) => self.on_connection(fd, hung_up),
                    Some(Kind::Signal) => {
                        self.on_signal();
                        break; // it may have closed a descriptor of this round: epoll tells the rest again
                    }
                    Some(Kind::Pidfd) => self.on_pidfd(),
                    Some(Kind::Cgroup) => {
                        self.cgroup.drain_watch();
                        self.check_cgroup();
                    }
                    Some(Kind::RaOut) => self.on_ra_out(),
                    Some(Kind::GameErr) => self.on_game_err(),
                    Some(Kind::Uevents) => self.on_uevents(),
                }
                if self.exit.is_some() {
                    break;
                }
            }
        }
    }

    // ---- carrying out ----------------------------------------------------------------------------

    /// Carries out actions in order; follow-up actions from the core join the queue.
    fn execute(&mut self, acts: Acts) {
        let mut queue = VecDeque::from(acts);
        while let Some(act) = queue.pop_front() {
            queue.extend(self.act(act));
        }
    }

    fn act(&mut self, act: Act) -> Acts {
        match act {
            Act::SpawnGame => return self.spawn_game(),
            Act::WriteRa(command) => self.write_ra(&command),
            Act::SignalGame(signal) => self.signal_game(signal),
            Act::CgroupKill => {
                if let Err(why) = self.cgroup.kill() {
                    log(&format!(
                        "cgroup.kill failed ({why}): SIGKILL to the game's process group"
                    ));
                    self.signal_game(SIGKILL);
                }
            }
            Act::CgroupFreeze(on) => {
                // freeze_error is of the latest write only: an old failure (say the close's thaw, which has no answer) must
                // not turn a later write that worked into a failed answer.
                self.freeze_error = self.cgroup.freeze(on).err();
                if let Some(why) = &self.freeze_error {
                    let what = if on { "freeze" } else { "thaw" };
                    log(&format!("{what} failed: {why}"));
                }
            }
            Act::StartOverlay => return self.start_helper(Helper::Overlay),
            Act::SignalOverlay(signal) => {
                signal_group(self.overlay_pid, signal, "overlay");
            }
            // overlay.md 8.1: it reaches the stage by THIMSY_STAGE_SOCK and serves rescue.sock, whose path the session gives
            // the game (THIMSY_RESCUE_SOCK).
            Act::StartRescue => return self.start_helper(Helper::Rescue),
            Act::SignalRescue(signal) => {
                signal_group(self.rescue_pid, signal, "thimsy-rescue");
            }
            Act::SetKey(key, value) => match &self.store {
                None => log(&format!("store closed: {key} not set")),
                Some(store) => {
                    if store.set(key.as_bytes(), &value).is_err() {
                        log(&format!("could not set {key}"));
                    }
                }
            },
            Act::Channel(text) => self.tell_session(text),
            Act::Log(text) => log(&text),
            // The record itself is written by STAGE-2 (miss_record.rs); the stage logs what it would be.
            Act::Miss(key, reason) => log(&format!(
                "hook miss: {key}={}",
                miss_value(&proc::today(), &reason)
            )),
            Act::Exit(status) => self.exit = Some(status),
            Act::Reply(text) => {
                // Its own close (on_connection) closes it.
                if let Some(fd) = self.park_connection.take() {
                    let _ = send_packet(fd, text.as_bytes(), &[]); // the overlay may have gone: nothing is lost
                }
            }
            Act::CheckCgroup => self.check_cgroup(),
            Act::ReadWork => {
                let used = self
                    .cgroup
                    .cpu_usec()
                    .or_else(|| proc::process_cpu_usec(self.game_pid));
                return self.core.game_work(self.now(), used);
            }
            Act::ServeSock(on) => self.serve_sock(on),
            Act::DropHeartbeat => {
                let file = &self.options.overlay_heartbeat;
                if let Err(e) = std::fs::remove_file(as_path(file))
                    && e.kind() != ErrorKind::NotFound
                {
                    let (file, why) = (show(file), why(&e));
                    log(&format!(
                        "the last overlay's heartbeat stays: {file}: {why}"
                    ));
                }
            }
        }
        vec![]
    }

    fn start_helper(&mut self, which: Helper) -> Acts {
        let entry = |name: &str, value: &[u8]| [name.as_bytes(), b"=", value].concat();
        let mut env = vec![entry(STAGE_SOCK_ENV, &self.sock)];
        let mut keep = None;
        let (command, log_name, name) = match which {
            Helper::Overlay => {
                env.push(entry(OVERLAY_SOCK_ENV, &self.options.overlay_sock));
                if let Some(lease) = &self.lease {
                    keep = Some((lease.as_raw_fd(), kms::LEASE_FD));
                    env.push(entry(
                        kms::LEASE_FD_ENV,
                        kms::LEASE_FD.to_string().as_bytes(),
                    ));
                }
                (&self.options.overlay, "/overlay.log", "overlay")
            }
            Helper::Rescue => (&self.options.rescue, "/rescue.log", "thimsy-rescue"),
        };
        let argv = proc::split_words(command);
        let started = match Program::new(&argv, &env) {
            None => Err("nothing to run".into()),
            Some(program) => Child {
                program: &program,
                name: &argv[0],
                parent: "thimsy-stage",
                log: Some(&[&self.options.log_dir, log_name.as_bytes()].concat()),
                keep,
            }
            .start()
            .map_err(|e| format!("fork: {}", why(&e))),
        };
        let pid = started
            .inspect_err(|why| log(&format!("{name}: {why}")))
            .ok();
        let now = self.now();
        match which {
            Helper::Overlay => {
                self.overlay_pid = pid.unwrap_or(0);
                self.core.overlay_started(now, pid)
            }
            Helper::Rescue => {
                self.rescue_pid = pid.unwrap_or(0);
                self.core.rescue_started(now, pid)
            }
        }
    }

    fn send_to_session(&self, text: &str, fds: &[RawFd]) -> Result<(), String> {
        let channel = self.channel.as_ref().ok_or("closed")?;
        send_packet(channel.as_raw_fd(), text.as_bytes(), fds).map_err(|e| why(&e))
    }

    fn tell_session(&mut self, mut text: String) {
        let failed = match &text[..] {
            "frozen sleep" => Some("freeze-failed"),
            "thawed sleep" => Some("thaw-failed"),
            _ => None,
        };
        if let Some(failed) = failed
            && let Some(why) = self.freeze_error.take()
        {
            text = format!("{failed} sleep {why}");
        }
        if self.send_to_session(&text, &[]).is_err() {
            log(&format!("not sent to the session: {text}"));
        }
    }

    /// Keep Running (parity item 19): stage.sock given up while the launch is parked, served again at its unpark (another
    /// launch's stage binds the same path meanwhile).
    fn serve_sock(&mut self, on: bool) {
        if !self.own_sock {
            return; // a socket the session bound for us: not ours to give up
        }
        if !on {
            if let Some(listening) = self.listening.take() {
                self.unwatch(listening.as_raw_fd());
                drop(listening);
                self.remove_sock();
                log("parked: stage.sock is left to the next launch's stage");
            }
            return;
        }
        if self.listening.is_some() {
            return;
        }
        match socket::listen_for_packets(&self.sock) {
            Ok(fd) => {
                self.listen(fd);
                log("unparked: stage.sock is served again");
            }
            Err(why) => log(&format!("stage.sock not served again: {why}")),
        }
    }

    fn reset_game_pipes(&mut self) {
        self.ra_in = None;
        self.close_ra_out();
        self.close_game_err();
        self.close_pidfd();
        self.ra_text.clear();
        self.game_pid = 0;
    }

    fn close_ra_out(&mut self) {
        if let Some(pipe) = self.ra_out.take() {
            self.unwatch(pipe.as_raw_fd());
        }
    }

    fn close_game_err(&mut self) {
        if let Some(pipe) = self.game_err.take() {
            self.unwatch(pipe.as_raw_fd());
        }
    }

    fn close_pidfd(&mut self) {
        if let Some(pidfd) = self.pidfd.take() {
            self.unwatch(pidfd.as_raw_fd());
        }
    }

    /// The pipe ends that the stage keeps: RetroArch's stdin and stdout, for RetroArch alone, and the game's stderr. The
    /// session gets copies of the others, and the stage's own close here.
    fn ask_for_game(&self) -> Result<(Option<[File; 2]>, File), String> {
        let pipe = || std::io::pipe().map_err(|e| format!("pipe: {}", why(&e)));
        let (err_out, err_in) = pipe()?;
        let commands = if self.launch.retroarch() {
            Some((pipe()?, pipe()?))
        } else {
            None
        };
        let mut send = vec![];
        if let Some(((stdin, _), (_, stdout))) = &commands {
            send.extend([stdin.as_raw_fd(), stdout.as_raw_fd()]);
        }
        send.push(err_in.as_raw_fd());
        let ra = commands.is_some();
        self.send_to_session(&spawn_message(ra, ra, true), &send)
            .map_err(|why| format!("the launch channel: {why}"))?;
        let own = |fd: OwnedFd| {
            let _ = sys::set_nonblocking(fd.as_raw_fd(), true);
            File::from(fd)
        };
        Ok((
            commands.map(|((_, stdin), (stdout, _))| [own(stdin.into()), own(stdout.into())]),
            own(err_out.into()),
        ))
    }

    fn spawn_game(&mut self) -> Acts {
        self.reset_game_pipes();
        match self.ask_for_game() {
            Err(why) => return self.core.spawn_failed(self.now(), &why),
            Ok((commands, stderr)) => {
                if let Some([stdin, stdout]) = commands {
                    self.ra_in = Some(stdin);
                    self.watch(stdout.as_raw_fd(), Kind::RaOut);
                    self.ra_out = Some(stdout);
                }
                self.watch(stderr.as_raw_fd(), Kind::GameErr);
                self.game_err = Some(stderr);
            }
        }
        vec![]
    }

    fn write_ra(&mut self, command: &str) {
        let Some(pipe) = &mut self.ra_in else {
            log(&format!("no RetroArch command pipe: {command} dropped"));
            return;
        };
        let line = format!("{command}\n");
        let failed = match pipe.write(line.as_bytes()) {
            Ok(n) if n == line.len() => return,
            Ok(_) => "short write".into(),
            Err(e) => why(&e),
        };
        log(&format!(
            "RetroArch command {command} not written: {failed}"
        ));
    }

    fn signal_game(&mut self, signal: i32) {
        let error = signal_group(self.game_pid, signal, "game");
        let mut route = SignalRoute::after(error, signal, self.channel.is_some());
        if let SignalRoute::AskSession(message) = route
            && self.send_to_session(message, &[]).is_err()
        {
            route = SignalRoute::after(error, signal, false);
        }
        let name = match signal {
            SIGTERM => "Terminated",
            SIGCONT => "Continued",
            _ => "Killed",
        };
        match route {
            SignalRoute::Done | SignalRoute::AskSession(_) => {}
            SignalRoute::KillCgroup => {
                log(&format!(
                    "the session cannot be asked for {name}: the game's cgroup is killed"
                ));
                if let Err(why) = self.cgroup.kill() {
                    log(&format!("cgroup.kill failed: {why}"));
                }
            }
            SignalRoute::GiveUp => {
                log(&format!("the session cannot be asked for {name}: not sent"))
            }
        }
    }

    // ---- the session ------------------------------------------------------------------------------

    fn on_channel(&mut self) {
        while let Some(channel) = &self.channel {
            let fd = channel.as_raw_fd();
            let packet = match receive_packet(fd) {
                Err(e) if is_dry(&e) => return,
                Ok(Some(packet)) => packet,
                closed => {
                    // The session went (it is restarted by init): the stage goes on supervising the game through its pidfd
                    // and cgroup; sleep requests no longer reach it.
                    let how = closed
                        .err()
                        .map_or("end of stream".into(), |error| why(&error));
                    log(&format!("the launch channel closed: {how}"));
                    self.unwatch(fd);
                    self.channel = None;
                    return;
                }
            };
            // The one that a message may bring; what is not used closes here.
            let fd = packet.fds.into_iter().next();
            self.on_message(FromSession::parse(&packet.text), fd);
            if self.exit.is_some() {
                return;
            }
        }
    }

    fn on_message(&mut self, message: FromSession, fd: Option<OwnedFd>) {
        let now = self.now();
        match message {
            FromSession::Spawned(pid) => {
                self.game_pid = pid;
                self.close_pidfd();
                self.pidfd = fd.or_else(|| process::open_pidfd(pid).ok());
                match self.pidfd.as_ref().map(AsRawFd::as_raw_fd) {
                    Some(fd) => {
                        self.watch(fd, Kind::Pidfd);
                    }
                    None => log("no pidfd for the game: its end is seen through its cgroup only"),
                }
                let acts = self.core.game_spawned(now, pid);
                self.execute(acts);
                self.check_cgroup(); // a game that ended before this answer
            }
            FromSession::SpawnFailed(why) => {
                let acts = self.core.spawn_failed(now, &why);
                self.execute(acts);
            }
            FromSession::Exited(_, by_signal, code) => {
                self.on_ra_out(); // its last words first
                let how = if by_signal { "signal" } else { "code" };
                log(&format!(
                    "the session reports the game's exit: {how} {code}"
                ));
                let acts = self.core.game_exited(now);
                self.execute(acts);
                self.check_cgroup();
            }
            FromSession::Verb(Verb::Next) => self.on_next(),
            FromSession::Verb(verb) => {
                if let Verb::Unpark(screen) = &verb {
                    // The game's new display lease (Keep Running), for its plane hook's `lease`.
                    self.game_lease = fd;
                    self.core.set_has_lease(self.game_lease.is_some());
                    if self.core.parked()
                        && let Some(screen) = screen
                    {
                        self.launch.output.clone_from(&screen.output);
                        self.watch_output();
                    }
                }
                let acts = self.core.verb(now, &verb, true).acts;
                self.execute(acts);
                // The screen may have gone since the session leased it, or while the game was parked.
                if matches!(verb, Verb::Unpark(_)) && self.exit.is_none() {
                    self.report_output();
                }
            }
            FromSession::Invalid(why) => {
                log(&format!("from the session, not understood: {why}"));
            }
        }
    }

    fn on_next(&mut self) {
        // Only in Between: a `next` while a game runs (or ends) must not touch the running game's pipes, pidfd or launch, so
        // the core answers it (next-failed not-between) before anything is read.
        let info = if self.core.between() {
            match read_launch(&self.options.launch_file) {
                Ok(info) => info,
                Err(why) => {
                    log(&format!("next: launch.json not read ({why})"));
                    let _ = self.send_to_session("next-failed launch.json", &[]);
                    return;
                }
            }
        } else {
            LaunchInfo::default()
        };
        // Another display mode is the core's to refuse (next-failed display).
        let goes = self.core.between() && info.display == self.options.display;
        if goes {
            self.launch = info.clone();
            self.watch_output();
            self.reset_game_pipes();
        }
        let acts = self.core.next_game(info, boot_ms());
        self.execute(acts);
        if goes {
            self.report_output();
        }
    }

    // ---- stage.sock -------------------------------------------------------------------------------

    fn on_listen(&mut self) {
        for _ in 0..MAX_PER_WAKE {
            let Some(listening) = &self.listening else {
                return;
            };
            let Ok(fd) = socket::accept(listening.as_raw_fd()) else {
                return;
            };
            let who = socket::peer(fd.as_raw_fd());
            let peer = who.map_or(PeerClass::Refused, |who| {
                PeerClass::of(who.uid, sys::real_user())
            });
            if peer == PeerClass::Refused {
                let who = who.unwrap_or_default();
                log(&format!(
                    "stage.sock: refused a peer (uid {}, pid {})",
                    who.uid, who.pid
                ));
                continue;
            }
            let launched = self
                .connections
                .values()
                .filter(|c| c.peer == PeerClass::Launch)
                .count();
            // A game cannot take the places the overlay and padd need.
            if self.connections.len() >= MAX_CONNECTIONS
                || (peer == PeerClass::Launch && launched >= MAX_LAUNCH_CONNECTIONS)
            {
                log("stage.sock: too many connections; one refused");
                continue;
            }
            if self.watch(fd.as_raw_fd(), Kind::Connection) {
                self.connections
                    .insert(fd.as_raw_fd(), Connection { fd, peer });
            }
        }
    }

    fn close_connection(&mut self, fd: RawFd) {
        if self.park_connection == Some(fd) {
            self.park_connection = None;
        }
        self.unwatch(fd);
        self.connections.remove(&fd);
    }

    fn on_connection(&mut self, number: RawFd, hung_up: bool) {
        for _ in 0..MAX_PER_WAKE {
            let Some(connection) = self.connections.get(&number) else {
                return;
            };
            let fd = connection.fd.as_raw_fd();
            let text = match receive_packet(fd) {
                Ok(Some(packet)) => packet.text,
                Err(e) if is_dry(&e) => {
                    if hung_up {
                        self.close_connection(number);
                    }
                    return;
                }
                _ => {
                    self.close_connection(number);
                    return;
                }
            };
            let verb = Verb::parse(&text);
            let now = self.now();
            if !connection.peer.may_send(&verb) {
                // The game or app itself: it neither pauses nor closes anything here. One line a second at most, however
                // often it asks.
                if self.denied_at.is_none_or(|at| now - at >= 1000) {
                    log(&format!(
                        "stage.sock: a launched program asked for {}: denied",
                        verb.name()
                    ));
                    self.denied_at = Some(now);
                }
                let _ = send_packet(fd, b"error denied", &[]);
                continue;
            }
            let answer = self.core.verb(now, &verb, false);
            let reply = &answer.reply;
            if self.options.verbose || matches!(verb, Verb::Invalid(_)) {
                log(&format!("stage.sock: {} -> {reply}", show(&text)));
            }
            if answer.deferred {
                self.park_connection = Some(number); // answered by Act::Reply once the game is frozen (or the wait ends)
            } else {
                let lease = self.game_lease.as_ref().filter(|_| answer.with_lease);
                let lease: Vec<_> = lease.iter().map(|lease| lease.as_raw_fd()).collect();
                let _ = send_packet(fd, reply.as_bytes(), &lease); // the client may have gone already: nothing is lost
            }
            self.execute(answer.acts);
            if self.exit.is_some() {
                return;
            }
        }
        // Not closed here: a client that went may have left more verbs.
    }

    /// A child's exit and the last verbs it sent wait side by side, and epoll gives them in no set order. The verbs come
    /// first: taken after the exit, a dead rescue's `pause rescue` would hold the game with no menu to resume it, and its
    /// `rescue-active 1` would keep the overlay from starting again.
    fn drain_sock(&mut self) {
        self.on_listen();
        let waiting: Vec<_> = self.connections.keys().copied().collect();
        for fd in waiting {
            if self.exit.is_some() {
                return;
            }
            self.on_connection(fd, false);
        }
    }

    // ---- processes --------------------------------------------------------------------------------

    fn on_signal(&mut self) {
        while let Some(signal) = process::read_signal(&self.signals) {
            match signal {
                SIGCHLD => self.reap(),
                SIGTERM | SIGINT => {
                    let acts = self.core.terminate(self.now());
                    self.execute(acts);
                }
                _ => {}
            }
            if self.exit.is_some() {
                return;
            }
        }
    }

    fn reap(&mut self) {
        let now = self.now();
        while let Ok(Some((pid, status))) = process::wait_child(-1, Wait::Now) {
            let which = match pid {
                pid if pid == self.overlay_pid => Helper::Overlay,
                pid if pid == self.rescue_pid => Helper::Rescue,
                _ => continue,
            };
            self.drain_sock();
            if self.exit.is_some() {
                return;
            }
            let how = match status {
                Status::Signaled(signal) => format!("signal {signal}"),
                Status::Exited(code) => format!("code {code}"),
                Status::Stopped => continue, // not told of: only ends are asked for
            };
            let acts = match which {
                Helper::Overlay => {
                    log(&format!("overlay {pid} exited ({how})"));
                    self.overlay_pid = 0;
                    self.core.overlay_exited(now)
                }
                Helper::Rescue => {
                    log(&format!("thimsy-rescue {pid} exited ({how})"));
                    self.rescue_pid = 0;
                    self.core.rescue_exited(now)
                }
            };
            self.execute(acts);
        }
    }

    fn on_pidfd(&mut self) {
        self.close_pidfd();
        self.on_ra_out(); // its last words (THIMSY_STATE) before its end is acted on
        let acts = self.core.game_exited(self.now());
        self.execute(acts);
        self.check_cgroup();
    }

    fn check_cgroup(&mut self) {
        if self.exit.is_some() {
            return;
        }
        let Some(events) = self.cgroup.events() else {
            return;
        };
        if events.populated {
            let acts = self.core.cgroup_populated();
            self.execute(acts);
        }
        if events.frozen {
            let acts = self.core.cgroup_frozen(self.now(), true); // a park's wait
            self.execute(acts);
        }
        if self.exit.is_some() || events.populated {
            return;
        }
        self.on_ra_out();
        self.on_game_err(); // why it ended is in game.log before the stage goes
        let acts = self.core.cgroup_emptied(self.now());
        self.execute(acts);
    }

    // ---- the game's output ------------------------------------------------------------------------

    fn keep(&mut self, text: &[u8]) {
        if text.is_empty() {
            return;
        }
        if let Some((_, GAME_LOG_HALF..)) = self.game_log {
            let folder = &self.options.log_dir;
            let file = |name: &str| [folder, name.as_bytes()].concat();
            let _ = std::fs::rename(as_path(&file("/game.log")), as_path(&file("/game.log.1")));
            self.game_log = open_game_log(folder);
            if let Some((file, size @ GAME_LOG_HALF..)) = &mut self.game_log {
                // Not renamed: cut instead.
                if let Err(e) = file.set_len(0) {
                    log(&format!("game.log not cut: {}", why(&e)));
                }
                *size = 0;
            }
        }
        if let Some((file, size)) = &mut self.game_log
            && let Ok(n) = file.write(text)
        {
            *size += n as u64;
        }
    }

    fn on_ra_line(&mut self, line: &[u8]) {
        if line.starts_with(b"GET_STATUS ") {
            let acts = self
                .core
                .ra_status(self.now(), retroarch::Status::parse(line));
            self.execute(acts);
            return;
        }
        if let Some(saved) = retroarch::saved_state(line) {
            log(&format!("RetroArch at its quit: {}", show(line)));
            self.core.ra_state(saved);
        }
        self.keep(line);
        self.keep(b"\n");
    }

    /// RetroArch 1.22.2 answers GET_STATUS with no content loaded as "GET_STATUS CONTENTLESS" with no '\n'
    /// (command_get_status in command.c); its PLAYING and PAUSED answers end in '\n'. A bare CONTENTLESS at the head of the
    /// buffer is taken as a whole line, so it counts as an answer and the next reply is not glued onto it. A '\n' right after
    /// it (a RetroArch that adds one) goes with it.
    fn take_contentless(&mut self) {
        const CONTENTLESS: &[u8] = b"GET_STATUS CONTENTLESS";
        while self.exit.is_none()
            && let Some(rest) = self.ra_text.strip_prefix(CONTENTLESS)
        {
            self.ra_text = rest.strip_prefix(b"\n").unwrap_or(rest).to_vec();
            self.on_ra_line(CONTENTLESS);
        }
    }

    fn on_ra_out(&mut self) {
        let mut buffer = [0; 4096];
        for _ in 0..MAX_PER_WAKE {
            let Some(pipe) = &mut self.ra_out else {
                return;
            };
            match pipe.read(&mut buffer) {
                Ok(n) if n > 0 => self.ra_text.extend_from_slice(&buffer[..n]),
                Err(e) if is_dry(&e) => return,
                _ => {
                    let last = std::mem::take(&mut self.ra_text);
                    if !last.is_empty() {
                        self.on_ra_line(&last);
                    }
                    self.close_ra_out();
                    return;
                }
            }
            self.take_contentless();
            while self.exit.is_none()
                && let Some(end) = self.ra_text.iter().position(|c| *c == b'\n')
            {
                let mut line: Vec<_> = self.ra_text.drain(..=end).collect();
                line.pop();
                self.on_ra_line(&line);
                self.take_contentless();
            }
            if self.exit.is_some() {
                return;
            }
            if self.ra_text.len() > MAX_LINE {
                // A line with no end: logged as it is.
                let text = std::mem::take(&mut self.ra_text);
                self.keep(&text);
            }
        }
    }

    fn on_game_err(&mut self) {
        let mut buffer = [0; 4096];
        for _ in 0..MAX_PER_WAKE {
            let Some(pipe) = &mut self.game_err else {
                return;
            };
            match pipe.read(&mut buffer) {
                Ok(n) if n > 0 => self.keep(&buffer[..n]),
                Err(e) if is_dry(&e) => return,
                _ => {
                    self.close_game_err();
                    return;
                }
            }
        }
    }

    fn on_uevents(&mut self) {
        let Some(uevents) = &self.uevents else {
            return;
        };
        let mut buffer = [0; 8192];
        let mut drm = false;
        loop {
            match socket::receive(uevents.as_raw_fd(), &mut buffer) {
                Ok(n) if n > 0 => {
                    let event = uevent::parse(&buffer[..n]);
                    drm |= event.is_ok_and(|event| event.get("SUBSYSTEM") == b"drm");
                }
                // Events were lost, the unplug's perhaps: the output is read.
                Err(e) if sys::code(&e) == sys::ENOBUFS => drm = true,
                _ => break,
            }
        }
        if drm {
            self.report_output();
        }
    }
}

/// `signal` to a process group, or to its leader alone when there is no such group: 0, or C's error number.
fn signal_group(pid: i32, signal: i32, what: &str) -> i32 {
    if pid <= 0 {
        log(&format!("no {what} to signal"));
        return 0;
    }
    // The game and the overlay lead their own sessions and process groups (setsid).
    match process::send_signal(-pid, signal) {
        Err(sys::ESRCH) => process::send_signal(pid, signal).err().unwrap_or(0),
        sent => sent.err().unwrap_or(0),
    }
}
