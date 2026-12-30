// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Launch module: the session's half of O1 (docs/linux/overlay.md 4.1, 4.2, 4.4, 8 and 11; SESSION-LAUNCH;
//! linux/docs/session.md, "Launches"). Every game starts here, not in Nano:
//!
//!   1. Home Nano writes /run/thimsy/launch.json and the request "<seq>:launch", then exits (REV4-1). The module reads
//!      and checks the file at once (the definition exists; a port only if its definition says so, OA-45; no port and
//!      no user definition in safe mode), and asks the session to hold Nano (core/supervisor.rs).
//!   2. Once Nano has gone (the card is closed, master is free), the module makes
//!      /sys/fs/cgroup/thimsy/launch-<n>/{stage,game} (io/cgroup.rs) and writes sys.thimsy.game.definition. With
//!      thimsy-stage installed (/usr/share/thimsy/features/stage and the program), it starts the stage in
//!      launch-<n>/stage, as the user Nano runs as, without uinput, with RLIMIT_RTPRIO 2 and the launch channel (a
//!      SOCK_SEQPACKET socketpair) as descriptor 3, and writes sys.thimsy.stage.pid. The request is answered "ok" here.
//!   3. The stage sends "spawn" on the channel; the module forks the game into launch-<n>/game, in its own session
//!      (setsid), as the user game or app (never nano: core/accounts.rs launch_identity), with its own view of the
//!      files (core/launch_views.rs), uinput only for a port, RLIMIT_RTPRIO 0, the stdio the stage passed, and the game
//!      environment (launch.json's env, then the session's: the GPU pack's and every module's contribution, this
//!      module's overlay.md 4.2 variables among them). It writes sys.thimsy.game.pid and answers "spawned <pid>" with
//!      the game's pidfd; at the game's exit it sends "exited <pid> code|signal <n>".
//!   4. A power-off or reboot asks the stage to "close" (Module::close_game, STAGE-2): its ladder lets the game save
//!      before the kill.
//!   5. A sleep asks the stage for "freeze sleep" (a sleep step before the game's SIGSTOP) and "thaw sleep" (after the
//!      wake), each with a 500 ms wait for the answer; without one the module freezes or thaws the game's cgroup
//!      itself, and a stage that answered neither is taken as hung: the launch is ended (overlay.md 8, guard 4).
//!   6. When the stage exits (or, with no stage, the game), the module writes cgroup.kill on the launch, waits for the
//!      cgroup to empty (the game's file of the card closes with it), removes the cgroups, clears the keys and lets
//!      Nano come back.
//!
//! Keep Running in Background (parity item 19, docs/linux/design/parity-19-keep-running.md; session.md "Parked
//! launches"): a launch whose package is on persist.gammaos.nano.background_pkgs, on an image with the keep-running
//! marker and MemTotal above the low-memory cutoff (nano_rules::low_mem), and with display leases working, gets its own
//! lease of the panel (the module is master, the lessor). When its stage reports `parked` (the overlay's way home, the
//! game frozen) the lease is revoked, master dropped and Nano comes back while the launch stays: parked, frozen, its
//! cgroups and processes kept, its game at oom_score_adj 900. A `launch` of the same package brings it back with a new
//! lease (passed with `unpark`) of the screen launch.json names now, which a TV plugged in or out meanwhile makes
//! another one, or, for other content or a page, closes it by its ladder, waits for it to end, then starts launch.json
//! (nano_rules::keep_rule); Nano's request says neither. Before a launch with other content Nano asks
//! `launch:close:<n>` and writes the new game's settings once parked.json no longer lists the copy; a launch that comes
//! while one still closes waits for its end, so an app never runs twice. Any number may be parked beside the active
//! launch. A launch from the Quick Menu over a kept app (`next:park`) starts when that app has parked, and one of a
//! parked app (`next`) brings it back once the game in front has closed, both without Nano in between. Memory pressure
//! (PSI, or MemAvailable without it) ends the oldest, at most one a second; a power-off closes them all with the active
//! one; a sleep leaves them frozen. Parked launches are listed in sys.thimsy.launch.parked and /run/thimsy/parked.json.
//!
//! Without thimsy-stage the module forks the game itself (step 3 with no stage: /dev/null and the game log for its
//! stdio, no overlay socket) and freezes its cgroup itself at a sleep: the old direct path, for images built without
//! the stage. Nano's own fork (LAUNCH-NANO's test switch: it writes sys.thimsy.game.pid itself) still works through the
//! supervisor.
//!
//! MIT, like the rest of the session (I5): the definition's kind and the launch.json fields are read as data; of Nano's
//! code only the shared rules under Apache-2.0 OR MIT are used (the crate nano-rules).
//!
//!   spec      launch.json, and the emulator definition it is checked against
//!   start     the stage's and the game's start
//!   channel   the messages between the stage and the session
//!   end       the ends of a launch, a sleep and a power-off
//!   parked    Keep Running
//!   screen    the card: leases, planes, the launcher's last picture

use std::ffi::c_int;
use std::fs::{File, OpenOptions};
use std::io::{self, Write};
use std::os::fd::{AsRawFd, OwnedFd, RawFd};
use std::os::unix::fs::OpenOptionsExt;
use std::rc::Rc;
use std::time::Duration;

use nano_rules::keep_rule::ParkedUse;
use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::kms::{Ioctl, Kernel};
use thimsy_base::padd::{BROWSER_CURSOR_VERB, MOUSE_SAID_KEY};
use thimsy_base::process::open_pidfd;
use thimsy_base::socket::{Packet, packet_pair};
use thimsy_base::sys::{code, monotonic_ms, strerror};
use thimsy_base::{path as as_path, show, users};

use super::battery::{NOTICE_MS, TOAST_MS, write_notice, write_toast};
use super::dual_screen::Open;
use super::ports_image::{PARKED_FILE, SHUTDOWN_KEY};
use crate::core::Ms;
use crate::core::launch_end::ProgramEnd;
use crate::core::module::{
    Answer, Closing, Context, Declarations, Env, GameInfo, LaunchFdFor, Module, Request, SleepPhase,
    ok, refuse,
};
use crate::core::programs::{self, is_trouble};
use crate::io::cgroup::CgroupTree;
use crate::io::drive_covers::cover_drive_of;
use crate::io::idmap::RealMountSys;
use crate::io::launch_views::ViewNamespaces;
use crate::io::proc::alive;
use crate::io::program_mounts::ProgramDevices;
use crate::io::sysfs::parse_int;

pub mod channel;
mod end;
pub mod parked;
pub mod screen;
pub mod spec;
pub mod start;

pub use end::{
    AUTOSAVE_KEY, PRIME_KEY, SAVED_KEY, STAGE_END_MS, STAGE_KILL_MS, close_limit, stage_close_wait,
};

use end::{REAP_POLL_MS, hang_up, signal_game};
use parked::*;
use screen::{LEFT_PICTURE_KEY, Lease, NANO_ON_CARD_KEY};
use spec::{LAUNCH_JSON, Spec, check_definition, read_launch_json};
use start::{GAME_LOG, Views, add_environment};

const CGROUP_MOUNT: &str = "/sys/fs/cgroup";

const STAGE_PID_KEY: &str = "sys.thimsy.stage.pid";
const GAME_PID_KEY: &str = "sys.thimsy.game.pid";
/// The running definition's id, for padd's per-emulator action sets (PADD-ACTIONS) and the overlay
const GAME_DEFINITION_KEY: &str = "sys.thimsy.game.definition";
/// Its kind ("retroarch", "standalone", "port" or "app"), for padd: whether the program names the face buttons as
/// RetroPad or as an Xbox pad does (CU-ARCD-LABELS-1)
const GAME_KIND_KEY: &str = "sys.thimsy.game.kind";
/// "1" while the launch is a browser (CU-BROWSER), from the definition's "browser": true
const GAME_BROWSER_KEY: &str = "sys.thimsy.game.browser";
/// The running launch's package (launch.json's "package"), for padd's Back hold (KEEPRUN) and the shader hook's
/// 4x3.exclude and 4x3.window.<package> (libthimsy-shade's settings.c)
const GAME_PACKAGE_KEY: &str = "sys.thimsy.game.package";
/// "app" or "game": what Nano's switch is starting, by Nano's own rule, for the launch_failed notice's argument if it
/// never does. Read and cleared at the launch's end.
const LAUNCH_NEXT_KIND_KEY: &str = "sys.thimsy.launch.next_kind";
/// Nano's guard while its overlay switches apps ("1"); the overlay ends with its stage before it could clear it when
/// the switch goes through a park.
const KILLING_KEY: &str = "sys.gammaos.nano.killing";

/// Before the game's SIGSTOP (sleep_plan.rs rank::STOP_GAME, 200)
const FREEZE_RANK: i32 = 150;
/// After the backlight, before the game's SIGCONT (rank::WAKE_GAME, 300)
const THAW_RANK: i32 = 250;

/// Nano asks, then takes its menu down, which can wait 10 s for a BIOS install to stop (CU-NANO-HEAP-2); with the
/// software GPU driver it ends the frame it draws, seconds under QEMU (CU-FIRST-BOOT-7). After that it is killed, and
/// the launch starts: it handed everything over before it asked.
pub const NANO_EXIT_WAIT_MS: Ms = 20_000;
/// While its core is written instead: how often it is looked at again
pub const NANO_CORE_LOOK_MS: Ms = 500;
/// The stage asks for its game soon after it starts.
pub const SPAWN_WAIT_MS: Ms = 15_000;
/// With the software GPU driver the stage may hold the game back for its card_free (20 s; thimsy-stage's
/// core/stage_core.rs, CU-FIRST-BOOT-3), so this is longer.
const SPAWN_WAIT_SOFTWARE_MS: Ms = 35_000;
/// The stage waits between two games: its own timer is 20 s.
pub const STAGE_BETWEEN_MS: Ms = 30_000;
/// At the start: a leftover launch's processes die (a start stays under a second).
const LEFTOVER_WAIT_MS: Ms = 800;
/// So much of a channel is read before the loop looks at anything else.
const PACKETS_AT_ONCE: usize = 16;
const ONE_GAME: &str = "spawn-failed one game per launch";

const TIMER_NANO_EXIT: i32 = 1;
const TIMER_SPAWN_WAIT: i32 = 2;
const TIMER_REAP: i32 = 3;
const TIMER_REPLACE: i32 = 4;
const TIMER_PARKED_REAP: i32 = 5;
const TIMER_MEM_POLL: i32 = 6;
const TIMER_THEN: i32 = 7;
const TIMER_STAGE: i32 = 8;
const TIMER_PICTURE: i32 = 9;

const FD_CHANNEL: i32 = 1;
const FD_PRESSURE: i32 = 3;

/// What the module does to the system that its tests do otherwise
pub struct LaunchIo {
    /// Opens the card for Keep Running's leases (read-write, close-on-exec); DualScreen has its own.
    pub open: Open,
    pub ioctl: Rc<dyn Ioctl>,
    /// Makes the launch channel: the session's end and the stage's, both close-on-exec.
    pub channel: Box<dyn Fn() -> io::Result<(OwnedFd, OwnedFd)>>,
}

impl Default for LaunchIo {
    fn default() -> Self {
        Self {
            open: Box::new(screen::open_card),
            ioctl: Rc::new(Kernel),
            channel: Box::new(packet_pair),
        }
    }
}

pub fn make() -> Box<dyn Module> {
    make_with(LaunchIo::default())
}

pub fn make_with(io: LaunchIo) -> Box<dyn Module> {
    Box::new(Launch {
        io,
        views: Views::default(),
        tree: CgroupTree::new("", true),
        cgroups: false,
        next_n: 1,
        phase: Phase::Idle,
        active: Active::default(),
        then: None,
        parked: Vec::new(),
        port_runs: false,
        stuck: Vec::new(),
        card: None,
        held: None,
        psi: None,
        last_eviction: None,
    })
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Phase {
    Idle,
    WaitingForNano,
    /// Nano has gone for a launch that waits for a parked one, whose ladder runs.
    WaitingForReplace,
    /// Nano has gone, and a module gets the launch's files ready (the ports' image).
    WaitingForFiles,
    Starting,
    Running,
    /// The game before a switch has gone, the stage stays.
    Between,
    StartingNext,
    Ending,
}

/// A launch: the one in front, or a parked one
#[derive(Default)]
struct Active {
    /// From 1 on, once it has started
    n: i32,
    spec: Spec,
    /// Until it is answered
    request: Option<Request>,
    with_stage: bool,
    /// It has its cgroups.
    cgroup: bool,
    /// The stage's pid until it is reaped, and the game's
    stage: Option<i32>,
    game: Option<i32>,
    game_spawned: bool,
    /// A port has run in it: its processes may live until the cgroup is empty.
    ran_port: bool,
    channel: Option<OwnedFd>,
    ending_since: Ms,
    warned_slow: bool,
    /// The stage's `closed <how> saved` for this launch (parity-07)
    state_saved: bool,
    /// The session froze the game itself.
    frozen_here: bool,
    silent_at_freeze: bool,
    /// What Dual Screen's module gave this launch's children (Module::launch_fds), its to close: the game's lease and
    /// the overlay's
    given: Option<RawFd>,
    overlay: Option<RawFd>,
    /// A switch (parity item 4): the next game, and its request until it is answered. The original launch request stays
    /// answered as it was.
    next: Option<Spec>,
    next_request: Option<Request>,
    /// Stage status 4: the home with the launch_failed notice
    switch_failed: bool,
    /// How its program ended, and where that one's output begins in game.log (core/launch_end.rs)
    end: ProgramEnd,
    game_since: Ms,
    game_log_at: u64,
    /// The modules have been asked for its files.
    files_ready: bool,
    /// What its program from the games drive is read from (Module::mount_programs)
    programs: Option<Rc<ProgramDevices>>,
    /// Why that could not be mounted (core/programs.rs trouble)
    trouble: Option<String>,

    // Keep Running (parity item 19)
    /// It may park behind the home: it has its own lease of the panel.
    keep: bool,
    /// Why it is not kept; empty when it was never asked for
    keep_why: String,
    lease: Option<Lease>,
    /// A parked launch coming back
    resume: bool,
    /// ... on this screen, turned so, as the launch.json of that request has them (empty: the built-in one)
    to: (Vec<u8>, i32),
    /// This launch starts once that parked one has ended.
    replaces: Option<i32>,
    parked_at: Ms,
    /// Parked: closed by its ladder or killed (a replace, a power-off, an eviction)
    closing: bool,
    /// Each game process's oom_score_adj before the park
    oom_saved: Vec<(i32, Vec<u8>)>,
}

impl Active {
    /// No process of its game is left: its programs go. The one that proved damaged as it ran, as core/programs.rs's
    /// trouble.
    fn drop_programs(&mut self, ctx: &Context) -> Option<String> {
        ctx.programs_done(&*self.programs.take()?)
    }
}

struct Launch {
    io: LaunchIo,
    views: Views,
    tree: CgroupTree,
    /// There are cgroups to put launches in.
    cgroups: bool,
    next_n: i32,
    phase: Phase,
    active: Active,
    /// The launch that starts as the active one ends or parks, Nano staying down (a switch from the Quick Menu over a
    /// game, parity item 4, where Keep Running comes in): the running app is parked for it, or it is itself parked and
    /// so cannot be the stage's next game.
    then: Option<Spec>,
    /// Oldest first
    parked: Vec<Active>,
    /// What update_ports last told the session
    port_runs: bool,
    /// Launches that ended with a process still in the cgroup
    stuck: Vec<i32>,
    /// The card while this module is its master (a kept launch's lease is out)
    card: Option<OwnedFd>,
    /// The card, open but never its master, while Nano's "Starting..." may be on it
    held: Option<OwnedFd>,
    /// The PSI trigger on /proc/pressure/memory
    psi: Option<File>,
    last_eviction: Option<Ms>,
}

fn get(ctx: &Context, key: &str) -> Vec<u8> {
    ctx.store().get(key.as_bytes()).unwrap_or_default()
}

fn set(ctx: &Context, key: &str, value: impl AsRef<[u8]>) {
    let _ = ctx.store().set(key.as_bytes(), value.as_ref());
}

/// Writes a value that is another than the one there.
fn change(ctx: &Context, key: &str, value: impl AsRef<[u8]>) {
    if get(ctx, key) != value.as_ref() {
        set(ctx, key, value);
    }
}

/// Empties a key that has a value.
fn clear(ctx: &Context, key: &str) {
    change(ctx, key, "");
}

/// The GPU pack draws in software (gpu.json's env, tools/gpu_pack.py): every wait on a frame is longer.
fn software_gpu(ctx: &Context) -> bool {
    let mut gpu = ctx.gpu_environment().into_iter();
    gpu.any(|entry| entry == b"LIBGL_ALWAYS_SOFTWARE=1")
}

/// What a launch that did not start was for: Nano's word, else (Nano went before it could name it) the launch's own
/// kind. A program's trouble says more than either.
fn failed_kind(ctx: &Context, kind: &[u8]) -> Vec<u8> {
    if is_trouble(kind) {
        return kind.into();
    }
    let named = get(ctx, LAUNCH_NEXT_KIND_KEY);
    if named.is_empty() { kind.into() } else { named }
}

/// The home that starts next says "The app did not start" or "The game did not start", or what is wrong with the
/// program.
fn launch_failed_notice(ctx: &Context, kind: &[u8]) {
    let arg = if kind == b"app" || is_trouble(kind) { kind } else { b"" };
    write_notice(ctx, "launch_failed", arg, NOTICE_MS);
}

/// The notice for a launch from the home refused before it began: Nano's menu has ended by then and nobody there reads
/// the answer.
fn notice_refused(ctx: &Context, kind: &[u8]) {
    launch_failed_notice(ctx, &failed_kind(ctx, kind));
    clear(ctx, LAUNCH_NEXT_KIND_KEY);
}

fn on_browser_cursor(ctx: &Context, runs: bool, arg: &[u8]) -> Answer {
    // padd's Browser Mode (Select + A); the words are gammapad's.
    let words = match arg {
        b"on" => "Cursor mode ON",
        b"off" => "Cursor mode OFF",
        _ => return refuse("browser-cursor takes on or off"),
    };
    if !runs {
        return refuse("no browser runs");
    }
    if write_toast(ctx, words) {
        ok()
    } else {
        refuse("not written")
    }
}

impl Launch {
    /// The launch in front, which is none now
    fn take_active(&mut self) -> Active {
        self.phase = Phase::Idle;
        std::mem::take(&mut self.active)
    }

    fn answer(&mut self, ctx: &Context, result: &str) {
        if let Some(request) = self.active.request.take() {
            ctx.answer(&request, result);
        }
    }

    fn answer_next(&mut self, ctx: &Context, result: &str) {
        if let Some(request) = self.active.next_request.take() {
            ctx.answer(&request, result);
        }
    }

    // ---- The session's start and end ----

    /// A launch that an earlier session of this boot left (it died, or was stopped while a game ran): its processes are
    /// killed and its cgroups removed, so Nano can take the card. Bounded: a start stays under a second.
    fn clean_leftovers(&mut self, ctx: &Context) {
        let left = match self.cgroups {
            true => self.tree.launches(),
            false => Vec::new(),
        };
        for &n in &left {
            if self.tree.kill(&self.tree.launch_dir(n)).is_err() {
                self.kill_each(n);
            }
        }
        let until = monotonic_ms() + LEFTOVER_WAIT_MS;
        for n in left {
            self.wait_until_empty(n, until);
            match self.tree.remove_launch(n) {
                Ok(()) => ctx.log(format!(
                    "launch-{n} left by an earlier session: killed and removed"
                )),
                Err(why) => {
                    ctx.kmsg(format!(
                        "launch-{n} left by an earlier session could not be removed: {why}"
                    ));
                    self.next_n = self.next_n.max(n + 1);
                    self.stuck.push(n); // what it ran is not known: as if a port did
                }
            }
        }
        // Keys that an earlier session left: no stage runs now, and its file of the card went with it.
        for key in [
            STAGE_PID_KEY,
            GAME_DEFINITION_KEY,
            GAME_KIND_KEY,
            GAME_BROWSER_KEY,
            GAME_PACKAGE_KEY,
            LEFT_PICTURE_KEY,
        ] {
            clear(ctx, key);
        }
        // Parked launches went with the earlier session's (killed above): none is listed.
        self.publish_parked(ctx);
        let game = parse_int(&get(ctx, GAME_PID_KEY)).and_then(|pid| i32::try_from(pid).ok());
        if !game.is_some_and(|pid| pid > 1 && alive(pid)) {
            clear(ctx, GAME_PID_KEY);
        }
    }

    /// Until no process is in a launch's cgroup, or `until`.
    fn wait_until_empty(&self, n: i32, until: Ms) {
        while self.populated(&self.tree.launch_dir(n)) && monotonic_ms() < until {
            std::thread::sleep(Duration::from_millis(20));
        }
    }

    /// Removes a launch's cgroup, which is empty now. One that will not go still has a process in it.
    fn drop_cgroup(&mut self, ctx: &Context, n: i32, there: bool) {
        if !there {
            return;
        }
        if let Err(why) = self.tree.remove_launch(n) {
            ctx.log(format!("launch-{n} stays: {why}"));
            self.stuck.push(n);
        }
    }

    /// Whether a port's processes may live, or a program it may have handed its /dev/uinput to: the session then keeps
    /// devices they make from Nano and from itself (core/input_nodes.rs). Told before a port's first process and after
    /// the last program that ran beside it has gone.
    fn update_ports(&mut self, ctx: &Context) {
        let mut stuck = std::mem::take(&mut self.stuck);
        stuck.retain(|n| self.populated(&self.tree.launch_dir(*n)));
        self.stuck = stuck;
        let port = self.active.ran_port || self.parked.iter().any(|p| p.ran_port);
        let any = self.active.n != 0 || !self.parked.is_empty() || !self.stuck.is_empty();
        let on = guards_port_devices(self.port_runs, port, any);
        if on != self.port_runs {
            self.port_runs = on;
            ctx.port_runs(on);
        }
    }

    /// Parked launches end with the session too (a respawned session finds and kills leftovers anyway), one that was
    /// about to come back among them.
    fn stop_parked(&mut self, ctx: &Context) {
        if self.phase == Phase::WaitingForNano && self.active.resume {
            let mut back = std::mem::take(&mut self.active);
            // Its request is still to be answered, and it counts for update_ports until the module has stopped.
            self.active.request = back.request.take();
            (self.active.n, self.active.ran_port) = (back.n, back.ran_port);
            self.parked.push(back);
        }
        if self.parked.is_empty() {
            return;
        }
        for mut p in std::mem::take(&mut self.parked) {
            self.kill(ctx, &p);
            hang_up(ctx, &mut p);
            if p.cgroup {
                self.wait_until_empty(p.n, monotonic_ms() + 200);
            }
            self.drop_cgroup(ctx, p.n, p.cgroup);
        }
        self.publish_parked(ctx);
    }

    // ---- The requests ----

    fn on_launch(&mut self, ctx: &Context, request: &Request) -> Answer {
        if let Some(n) = parked_close_arg(&request.arg) {
            return self.close_for_launch(ctx, n);
        }
        let failed = request.arg == b"failed";
        if !request.arg.is_empty() && !failed {
            return refuse("launch takes no argument"); // but close:<n> and failed
        }
        if self.phase != Phase::Idle {
            return refuse("a launch is already starting or running");
        }
        if failed {
            notice_refused(ctx, b""); // Nano could not hand one over
            return ok();
        }
        // Keep Running (parity item 19): the app may be parked behind the home. The choice is made here, on the list as
        // it is now, never by Nano on a copy that an eviction may have changed since.
        let mut choice = ParkedUse::Launch;
        if !self.parked.is_empty() {
            let asked = match read_launch_json(ctx) {
                Ok(asked) => asked,
                Err(why) => {
                    notice_refused(ctx, b"");
                    return refuse(why);
                }
            };
            choice = self.choice_for(&asked);
            if let ParkedUse::Resume(n) = choice
                && let Some(i) = self.parked_index(n)
            {
                return self.resume_parked(ctx, request, i, &asked);
            }
        }
        if let Err(why) = self.prepare_launch(ctx, Some(request.clone())) {
            return refuse(why);
        }
        if let ParkedUse::Replace(n) = choice
            && let Some(i) = self.parked_index(n)
        {
            return self.replace_parked(ctx, i);
        }
        if let Some(i) = self.closing_of(self.active.spec.package()) {
            // Nano had it closed, or memory pressure did, and it has not ended yet: never two copies of one app over
            // the same files.
            self.wait_for_closing(ctx, i);
        }
        self.hold_nano(ctx)
    }

    /// A new launch from launch.json, parsed and checked against its definition; refused, there is none, and the home
    /// says so.
    fn prepare_launch(&mut self, ctx: &Context, request: Option<Request>) -> Result<(), String> {
        let mut spec = read_launch_json(ctx).inspect_err(|_| notice_refused(ctx, b""))?;
        if let Err(why) = check_definition(ctx, &mut spec) {
            ctx.log(format!("launch refused: {why}"));
            notice_refused(ctx, &spec.kind);
            return Err(why);
        }
        if let Some(trouble) = ctx.program_trouble(&spec.argv) {
            ctx.log(format!("launch refused: {trouble}"));
            notice_refused(ctx, trouble.as_bytes());
            return Err(trouble);
        }
        self.active = Active {
            spec,
            request,
            ..Active::default()
        };
        Ok(())
    }

    /// Holds Nano for the launch that was prepared: answered once it has started. on_launch_ready comes after this
    /// call, also when Nano has gone already.
    fn hold_nano(&mut self, ctx: &Context) -> Answer {
        let spec = &self.active.spec;
        let (id, kind) = (&spec.definition, show(&spec.kind));
        ctx.log(format!(
            "launch of {id} ({kind}) asked for; waiting for Nano to exit"
        ));
        self.phase = Phase::WaitingForNano;
        if let Err(why) = ctx.hold_nano_for_launch() {
            self.take_active();
            ctx.log(format!("launch refused: {why}"));
            return refuse(why);
        }
        ctx.set_timer_in(TIMER_NANO_EXIT, NANO_EXIT_WAIT_MS);
        None
    }

    /// The same package with another game (Q4), or a browser asked for a page: the new launch is prepared, checked
    /// already, so a bad launch.json leaves the parked launch alone. The parked one is closed by its ladder (it saves
    /// as at any quit), and the new launch starts once it has ended, close_limit at most.
    fn replace_parked(&mut self, ctx: &Context, i: usize) -> Answer {
        self.active.replaces = Some(self.parked[i].n);
        let why = format!("replaced by a launch of {}", self.active.spec.definition);
        // Nano first: refused, the parked launch stays as it is.
        let refused = self.hold_nano(ctx);
        if refused.is_none() {
            self.limit_replace(ctx, i);
            self.close_parked(ctx, i, false, &why);
        }
        refused
    }

    fn limit_replace(&self, ctx: &Context, i: usize) {
        let limit = close_limit(self.parked[i].spec.close_grace);
        ctx.set_timer_in(TIMER_REPLACE, limit);
    }

    /// The active launch starts once a parked one, which closes, has ended (close_limit at most).
    fn wait_for_closing(&mut self, ctx: &Context, i: usize) {
        let n = self.parked[i].n;
        self.active.replaces = Some(n);
        self.limit_replace(ctx, i);
        ctx.log(format!(
            "the launch of {} waits for parked launch {n}, which closes",
            self.active.spec.definition
        ));
    }

    /// The launch that waits for Nano's exit is dropped; one that was to come back stays parked.
    fn drop_waiting(&mut self, ctx: &Context, why: &str) {
        ctx.cancel_timer(TIMER_NANO_EXIT);
        ctx.cancel_timer(TIMER_REPLACE);
        ctx.cancel_launch();
        self.answer(ctx, &format!("error:{why}"));
        let asked = self.take_active();
        if asked.resume {
            self.back_to_parked(ctx, asked);
        }
    }

    // ---- A switch (parity item 4) ----

    fn read_next_spec(ctx: &Context) -> Result<Spec, String> {
        let mut spec = read_launch_json(ctx)?;
        check_definition(ctx, &mut spec)?;
        ctx.program_trouble(&spec.argv).map_or(Ok(spec), Err)
    }

    /// launch.json is the stage's next game.
    fn on_next(&mut self, ctx: &Context, request: &Request) -> Answer {
        match &request.arg[..] {
            b"park" => return self.on_next_after_park(ctx),
            b"" => {}
            _ => return refuse("next takes no argument"), // but park
        }
        if self.phase != Phase::Between || self.then.is_some() {
            // Before `between` the old game may still run: a stray next must not kill it.
            return refuse("not between games");
        }
        self.active.next_request = Some(request.clone());
        let spec = match Self::read_next_spec(ctx) {
            Ok(spec) => spec,
            Err(why) => {
                self.refuse_next(ctx, &why);
                return None;
            }
        };
        let files = ctx.launch_files_ready(&spec.game_info());
        let parked = self.choice_for(&spec) != ParkedUse::Launch;
        if !files || parked || self.closing_of(spec.package()).is_some() {
            // Keep Running: the app is parked behind the home. Another copy of it over the same settings would not do,
            // and its own stage has it frozen: this launch ends, then that one comes back. The same way for a launch
            // whose files take time: the stage would not wait for them.
            let why = match files {
                true => "is parked: this launch ends and it comes back",
                false => "needs its files first: this launch ends, then it starts",
            };
            ctx.log(format!("next game {} {why}", spec.definition));
            self.then = Some(spec);
            self.answer_next(ctx, "ok");
            self.close_active(ctx, "a parked app comes back");
            return None;
        }
        self.phase = Phase::StartingNext;
        set(ctx, GAME_DEFINITION_KEY, &spec.definition);
        change(ctx, GAME_KIND_KEY, &spec.kind);
        let (id, kind) = (spec.definition.clone(), show(&spec.kind).into_owned());
        self.active.next = Some(spec);
        if !self.active.say("next") {
            self.refuse_next(ctx, "the stage channel is closed");
            return None;
        }
        ctx.set_timer_in(TIMER_STAGE, SPAWN_WAIT_MS);
        ctx.log(format!("next game {id} ({kind}) asked of the stage"));
        None
    }

    /// `next:park`: launch.json starts once the overlay has parked the running launch. The overlay sends this, then the
    /// stage's `park` (or `close` when the freeze failed): either way the running launch leaves the screen, and
    /// launch.json's starts instead of Nano (park, finish_launch).
    fn on_next_after_park(&mut self, ctx: &Context) -> Answer {
        if self.phase != Phase::Running || self.active.channel.is_none() {
            return refuse("no game runs");
        }
        let spec = match Self::read_next_spec(ctx) {
            Ok(spec) => spec,
            Err(why) => {
                ctx.log(format!("next:park refused: {why}"));
                self.write_spec_back(ctx); // the kept app goes on: launch.json is its own again
                return refuse(why);
            }
        };
        let limit = close_limit(self.active.spec.close_grace);
        ctx.set_timer_in(TIMER_THEN, limit);
        ctx.log(format!(
            "{} starts once launch {} is parked",
            spec.definition, self.active.n
        ));
        self.then = Some(spec);
        ok()
    }

    /// launch.json says how the running app was started (Nano's live turn reads its rotation there): the active
    /// launch's own again after a request for another one was written over it.
    fn write_spec_back(&self, ctx: &Context) {
        let text = &self.active.spec.text;
        if text.is_empty() {
            return;
        }
        let options = WriteOptions {
            durable: false, // the run directory is a tmpfs
            // Nano's file: /run/thimsy is sticky, so a file that root owns there would block the rename of every later
            // launch.json that nano writes.
            keep_owner: true,
            ..WriteOptions::default()
        };
        if let Err(why) = atomic_file::write(&ctx.path(LAUNCH_JSON), text, &options) {
            ctx.log(format!("launch.json not written back: {why}"));
        }
    }

    fn refuse_next(&mut self, ctx: &Context, why: &str) {
        ctx.log(format!("next refused: {why}; closing the launch"));
        self.answer_next(ctx, &format!("error:{why}"));
        self.active.switch_failed = true; // as the stage's status 4 says, should the session have to end it
        if is_trouble(why.as_bytes()) {
            self.active.trouble = Some(why.to_owned());
        }
        self.close_active(ctx, &format!("next refused: {why}"));
    }

    /// The stage is asked to close the active launch, which ends with the stage's exit; a stage that cannot be asked,
    /// or has not exited close_limit later, has it ended by the session.
    fn close_active(&mut self, ctx: &Context, why: &str) {
        self.active.end.asked = true;
        if self.active.say(channel::CLOSE) {
            let limit = close_limit(self.active.spec.close_grace);
            ctx.set_timer_in(TIMER_STAGE, limit);
        } else {
            self.end_launch(ctx, why);
        }
    }

    fn on_between(&mut self, ctx: &Context) {
        if !matches!(self.phase, Phase::Running | Phase::Starting) {
            return;
        }
        self.phase = Phase::Between;
        self.active.game_spawned = false;
        self.active.game = None;
        clear(ctx, GAME_PID_KEY);
        ctx.set_timer_in(TIMER_STAGE, STAGE_BETWEEN_MS);
        ctx.log("the stage is between games (a switch)");
        self.overlay_planes_off(ctx);
    }

    fn on_next_failed(&mut self, ctx: &Context, why: &str) {
        ctx.log(format!("the stage refused next: {why}"));
        if self.phase == Phase::StartingNext {
            self.phase = Phase::Between;
        }
        self.refuse_next(ctx, if why.is_empty() { "next failed" } else { why });
    }

    /// The launch that waited starts: Nano is held already, and the launch before has let go of the screen. The app may
    /// be parked: it comes back, or is closed first (the same rule as for a launch from the home), or it closes
    /// already.
    fn start_then(&mut self, ctx: &Context, then: Spec) {
        ctx.cancel_timer(TIMER_THEN);
        ctx.launch_follows();
        self.overlay_planes_off(ctx);
        // The overlay that switched ended with its stage: its guard is not left up for the next one.
        if !get(ctx, KILLING_KEY).is_empty() {
            set(ctx, KILLING_KEY, "0");
        }
        let choice = self.choice_for(&then);
        if let ParkedUse::Resume(n) = choice
            && let Some(i) = self.parked_index(n)
        {
            self.bring_forward(ctx, i, &then);
            return self.resume(ctx);
        }
        let closing = self.closing_of(then.package());
        self.active = Active {
            spec: then,
            ..Active::default()
        };
        if let ParkedUse::Replace(n) = choice
            && let Some(i) = self.parked_index(n)
        {
            self.active.replaces = Some(n);
            self.phase = Phase::WaitingForReplace;
            self.limit_replace(ctx, i);
            let why = format!("replaced by a launch of {}", self.active.spec.definition);
            return self.close_parked(ctx, i, false, &why);
        }
        if let Some(i) = closing {
            self.phase = Phase::WaitingForReplace;
            return self.wait_for_closing(ctx, i);
        }
        self.start_launch(ctx);
    }

    // ---- The start ----

    /// The launch could not start: answered, Nano comes back and says so, unless a module did (`say` false).
    fn fail_start(&mut self, ctx: &Context, why: &str, say: bool) {
        // Nano went before the start: it reads no answer.
        if say {
            let trouble = self.active.trouble.as_ref().map(String::as_bytes);
            let kind = trouble.unwrap_or(&self.active.spec.kind);
            launch_failed_notice(ctx, &failed_kind(ctx, kind));
        }
        clear(ctx, LAUNCH_NEXT_KIND_KEY);
        ctx.kmsg(format!(
            "launch of {} failed: {why}",
            self.active.spec.definition
        ));
        self.answer(ctx, &format!("error:{why}"));
        hang_up(ctx, &mut self.active);
        self.release_lease(ctx);
        let (n, cgroup) = (self.active.n, self.active.cgroup);
        if cgroup {
            let _ = self.tree.kill(&self.tree.launch_dir(n));
        }
        self.drop_cgroup(ctx, n, cgroup);
        self.active.drop_programs(ctx);
        self.clear_keys(ctx);
        self.take_active();
        self.update_ports(ctx);
        self.nano_back(ctx);
    }

    /// The start of a new launch: its files, the cgroups, then the stage or the game.
    fn start_launch(&mut self, ctx: &Context) {
        let game = self.active.spec.game_info();
        if !std::mem::replace(&mut self.active.files_ready, true) && !ctx.launch_files_ready(&game)
        {
            self.phase = Phase::WaitingForFiles;
            ctx.log(format!(
                "the launch of {} waits for its files",
                self.active.spec.definition
            ));
            return ctx.prepare_launch_files(&game); // on_launch_files comes after this call
        }
        self.phase = Phase::Starting;
        if let Err(why) = self.start_programs(ctx, &game) {
            self.fail_start(ctx, &why, true);
        }
    }

    fn start_programs(&mut self, ctx: &Context, game: &GameInfo) -> Result<(), String> {
        let n = self.next_n;
        self.next_n += 1;
        self.active.n = n;
        if self.cgroups {
            // The launch's game cgroup is delegated to nano, whose stage freezes and kills it.
            let nano = (users::UID_NANO, users::GID_NANO);
            let made = self.tree.make_launch(n, Some(nano));
            made.map_err(|why| format!("cgroup: {why}"))?;
            self.active.cgroup = true;
        }
        self.set_game_keys(ctx);
        self.active.with_stage = Self::stage_installed(ctx);
        ctx.launch_screen(&self.active.spec.output);
        // Nano has let go of the card: a module may take it for this launch's children now (DUAL-1's display leases,
        // the main screen's for the game, the second's for the overlay).
        for given in ctx.launch_fds(game) {
            match given.to {
                LaunchFdFor::Game => self.active.given = Some(given.fd),
                LaunchFdFor::Overlay => self.active.overlay = Some(given.fd),
            }
        }
        if !self.active.with_stage && self.active.spec.display == "wayland" {
            return Err("a wayland definition needs thimsy-stage".into());
        }
        self.decide_keep(ctx); // Keep Running: this module's own lease for the game, when it is kept
        if self.active.with_stage {
            self.start_stage(ctx)?;
            let wait = match software_gpu(ctx) {
                true => SPAWN_WAIT_SOFTWARE_MS,
                false => SPAWN_WAIT_MS,
            };
            ctx.set_timer_in(TIMER_SPAWN_WAIT, wait);
        } else {
            // The direct path: no stage in this image.
            self.spawn_game(ctx, [None, None, None])?;
            self.phase = Phase::Running;
        }
        self.answer(ctx, "ok");
        Ok(())
    }

    /// The stage asks for its game. `named`: which of 0, 1 and 2 the descriptors are.
    fn on_spawn(&mut self, ctx: &Context, named: &[usize], fds: Vec<OwnedFd>) {
        let next = self.phase == Phase::StartingNext;
        if !(self.phase == Phase::Starting || next) || self.active.game_spawned {
            self.active.say(ONE_GAME);
            return;
        }
        if fds.len() != named.len() {
            let (names, descriptors) = (named.len(), fds.len());
            self.active.say(format!(
                "spawn-failed {names} names, {descriptors} descriptors"
            ));
            return;
        }
        let mut stdio = [None, None, None];
        for (number, fd) in named.iter().zip(fds) {
            stdio[*number] = Some(fd);
        }
        if next {
            if let Some(spec) = self.active.next.take() {
                self.active.spec = spec;
            }
            self.active.state_saved = false; // the game before it wrote its own state, not this one's
            self.set_game_keys(ctx); // its package too: Keep Running is asked per app, not per launch
            ctx.launch_screen(&self.active.spec.output);
        }
        let game = match self.spawn_game(ctx, stdio) {
            Ok(game) => game,
            Err(why) => {
                self.active.say(format!("spawn-failed {why}"));
                ctx.log(format!("the stage's game did not start: {why}"));
                self.answer_next(ctx, &format!("error:{why}"));
                return; // the stage decides: it exits (status 4 for a switch), and the launch ends
            }
        };
        ctx.cancel_timer(TIMER_SPAWN_WAIT);
        ctx.cancel_timer(TIMER_STAGE);
        self.phase = Phase::Running;
        // The stage watches the game with its pidfd (the session is the parent and reaps it).
        let pidfd = open_pidfd(game).ok();
        let pidfd = pidfd.as_ref().map(OwnedFd::as_raw_fd);
        let told = self.active.tell(format!("spawned {game}"), pidfd.as_slice());
        if let Err(e) = told {
            let why = strerror(code(&e));
            ctx.log(format!("cannot tell the stage the game's pid: {why}"));
        }
        self.answer_next(ctx, "ok");
    }

    // ---- The keys ----

    /// The running launch's keys (padd's Chords and Router read the pids; the overlay and padd the rest): at a start,
    /// and again when a parked launch comes back.
    fn set_game_keys(&self, ctx: &Context) {
        let a = &self.active;
        set(ctx, GAME_DEFINITION_KEY, &a.spec.definition);
        change(ctx, GAME_KIND_KEY, &a.spec.kind);
        change(ctx, GAME_BROWSER_KEY, if a.spec.browser { "1" } else { "" });
        change(ctx, GAME_PACKAGE_KEY, a.spec.named_package());
        for (key, pid) in [(STAGE_PID_KEY, a.stage), (GAME_PID_KEY, a.game)] {
            if let Some(pid) = pid {
                set(ctx, key, pid.to_string());
            }
        }
    }

    fn clear_keys(&self, ctx: &Context) {
        let a = &self.active;
        for (key, pid) in [(STAGE_PID_KEY, a.stage), (GAME_PID_KEY, a.game)] {
            if pid.is_some_and(|pid| get(ctx, key) == pid.to_string().as_bytes()) {
                set(ctx, key, "");
            }
        }
        if a.stage.is_none() {
            clear(ctx, STAGE_PID_KEY);
        }
        clear(ctx, GAME_DEFINITION_KEY);
        clear(ctx, GAME_KIND_KEY);
        clear(ctx, GAME_BROWSER_KEY);
        clear(ctx, GAME_PACKAGE_KEY);
        // Its stage clears it, but not one that crashed or was killed: a kept game that comes back next would run on
        // under every menu.
        clear(ctx, crate::core::launch_end::GAME_CLOSING_KEY);
    }
}

impl Module for Launch {
    fn name(&self) -> &'static str {
        "Launch"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb("launch")
            .verb("next")
            .verb(BROWSER_CURSOR_VERB)
            .watch(NANO_ON_CARD_KEY)
            .watch(MOUSE_SAID_KEY)
            .sleep_step(SleepPhase::PreSuspend, FREEZE_RANK, "freeze")
            .sleep_step(SleepPhase::PostWake, THAW_RANK, "thaw");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        self.tree = CgroupTree::new(ctx.path(CGROUP_MOUNT), ctx.fake_hw());
        let mounted = self.tree.ensure_mounted(&ctx.path("/proc/self/mounts"));
        let made = mounted.and_then(|()| self.tree.make_base());
        self.cgroups = made.is_ok();
        if let Err(why) = made {
            // CONFIG_CGROUPS is a critical option (kernel-critical.d/cgroup.conf), so this is a kernel or init that
            // does not match the image: launches still run, ended through their groups.
            ctx.kmsg(format!(
                "no launch cgroups ({why}): games run without one; helpers that leave the game's group survive it"
            ));
        }
        self.clean_leftovers(ctx);
        // Told even when nothing is left: the session took a launch that it found at its start for a port's.
        self.port_runs = !self.stuck.is_empty();
        ctx.port_runs(self.port_runs);
        // Keep Running (parity item 19): whether this image keeps apps behind the home, for padd's Back hold, which
        // must agree with the Quick Menu's Cap::KeepRunning (the same marker and cutoff).
        let marker = ctx.sysfs().exists(KEEP_RUNNING_MARKER);
        let keeps = keep_running_here(marker, &read_meminfo(ctx));
        set(ctx, KEEP_RUNNING_KEY, if keeps { "1" } else { "0" });
        // A Nano that this session found running
        self.on_key_changed(ctx, NANO_ON_CARD_KEY, &get(ctx, NANO_ON_CARD_KEY));
        true
    }

    fn stop(&mut self, ctx: &Context) {
        self.then = None;
        ctx.cancel_timer(TIMER_PICTURE);
        clear(ctx, LEFT_PICTURE_KEY);
        self.held = None;
        self.stop_parked(ctx);
        self.update_ports(ctx);
        self.unwatch_pressure(ctx);
        match self.phase {
            Phase::Idle => return,
            Phase::WaitingForNano => ctx.cancel_launch(),
            Phase::WaitingForReplace | Phase::WaitingForFiles => {}
            _ => {
                // The session stops (rcK, or a stop before a respawn): the launch ends with it, so a session started
                // later finds the card free. Bounded wait, then the cgroups go if they are empty.
                self.answer_next(ctx, "error:the session is stopping");
                let (n, cgroup) = (self.active.n, self.active.cgroup);
                ctx.log(format!("the session stops: ending launch {n}"));
                self.kill(ctx, &self.active);
                hang_up(ctx, &mut self.active);
                if cgroup {
                    self.wait_until_empty(n, monotonic_ms() + 500);
                }
                self.drop_cgroup(ctx, n, cgroup);
                self.give_card_back(ctx);
                self.clear_keys(ctx);
                self.take_active();
                return self.update_ports(ctx);
            }
        }
        self.answer(ctx, "error:the session is stopping");
        self.take_active();
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        match &*request.name {
            "next" => self.on_next(ctx, request),
            BROWSER_CURSOR_VERB => {
                let runs = self.phase == Phase::Running && self.active.spec.browser;
                on_browser_cursor(ctx, runs, &request.arg)
            }
            _ => self.on_launch(ctx, request),
        }
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        match (key, value) {
            // padd's Mouse Mode over a game or app; a notice, so it is in Nano's language.
            (MOUSE_SAID_KEY, b"on" | b"off") if self.phase == Phase::Running => {
                write_notice(ctx, "mouse_mode", value, TOAST_MS);
            }
            (NANO_ON_CARD_KEY, b"1") => self.hold_card(ctx),
            _ => {}
        }
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        match id {
            TIMER_NANO_EXIT if self.phase == Phase::WaitingForNano => {
                // A worker of its menu may wait for a share that has stopped answering. Its exit starts the launch.
                if ctx.kill_nano() {
                    ctx.log("Nano did not exit in time after its launch request: it is killed, and the launch starts");
                } else {
                    ctx.set_timer_in(TIMER_NANO_EXIT, NANO_CORE_LOOK_MS);
                }
            }
            TIMER_REPLACE => self.replace_now(ctx),
            TIMER_PARKED_REAP => self.check_parked(ctx),
            TIMER_THEN => {
                // Neither the park nor the close came: the game runs on, and its end is an end again.
                if self.then.take().is_some() {
                    ctx.log("the running launch was not parked: the launch waiting for it is dropped");
                    self.write_spec_back(ctx);
                }
            }
            TIMER_MEM_POLL => self.poll_memory(ctx),
            TIMER_SPAWN_WAIT if self.phase == Phase::Starting => {
                ctx.kmsg(format!(
                    "thimsy-stage asked for no game in time: ending launch {}",
                    self.active.n
                ));
                self.end_launch(ctx, "the stage started no game");
            }
            TIMER_STAGE => {
                // The stage hangs: only its exit would have ended the launch and brought Nano back.
                if matches!(self.phase, Phase::Between | Phase::StartingNext) {
                    self.active.switch_failed = true;
                }
                ctx.kmsg(format!(
                    "thimsy-stage did not end launch {} in time: the session does",
                    self.active.n
                ));
                self.end_launch(ctx, "the stage hangs");
            }
            TIMER_REAP => self.check_ended(ctx),
            TIMER_PICTURE => self.drop_picture(ctx),
            _ => {}
        }
    }

    fn on_fd_ready(&mut self, ctx: &Context, fd: RawFd, _id: i32) {
        // By descriptor: a parked launch's channel keeps its watch when it comes back, and the reverse.
        if self.psi.as_ref().is_some_and(|psi| psi.as_raw_fd() == fd) {
            self.on_pressure(ctx, "memory pressure (PSI)");
        } else if self.active.end() == Some(fd) {
            self.read_channel(ctx);
        } else if let Some(i) = self.parked.iter().position(|p| p.end() == Some(fd)) {
            self.read_parked(ctx, i);
        }
    }

    fn on_launch_ready(&mut self, ctx: &Context) {
        if self.phase != Phase::WaitingForNano {
            return self.nano_back(ctx); // nothing to start: Nano must not stay held
        }
        ctx.cancel_timer(TIMER_NANO_EXIT);
        if self.active.resume {
            return if self.active.can_come_back() {
                self.resume(ctx);
            } else {
                self.start_instead_of_resume(ctx);
            };
        }
        if let Some(n) = self.active.replaces
            && self.parked_index(n).is_some()
        {
            // The parked launch's ladder still runs: Nano stays down, and the launch starts at its end.
            self.phase = Phase::WaitingForReplace;
            return ctx.log(format!(
                "Nano has gone; the launch of {} waits for parked launch {n} to end",
                self.active.spec.definition
            ));
        }
        self.active.replaces = None;
        ctx.cancel_timer(TIMER_REPLACE);
        self.start_launch(ctx);
    }

    fn on_launch_files(&mut self, ctx: &Context, result: Result<(), String>) {
        if self.phase != Phase::WaitingForFiles {
            return;
        }
        match result {
            Ok(()) => self.start_launch(ctx),
            // The module has said why, which fail_start's own notice would replace.
            Err(why) => self.fail_start(ctx, &why, false),
        }
    }

    fn close_game(&mut self, ctx: &Context, now: bool) -> Closing {
        self.close_all(ctx, now)
    }

    fn launch_open(&mut self, _ctx: &Context) -> bool {
        self.phase != Phase::Idle || !self.parked.is_empty()
    }

    fn game_environment(&mut self, ctx: &Context, game: &GameInfo, env: &mut Env) {
        let a = &self.active;
        let with_stage = self.phase != Phase::Idle && a.with_stage;
        add_environment(ctx, game, with_stage, a.keep, env);
    }

    /// A parked launch has its own namespace too. One whose cgroup is not there has at least its first process's.
    fn cover_drive(&mut self, ctx: &Context, drive: &[u8], on: bool) {
        if !ctx.sysfs().exists(programs::LIST_FILE) {
            return;
        }
        if ctx.fake_hw() {
            let how = if on { "on" } else { "off" };
            return ctx.log(format!("covers {how} {}", show(drive)));
        }
        let launches = std::iter::once(&self.active).chain(&self.parked);
        let pids = launches.flat_map(|a| match a.cgroup {
            true => self.tree.procs(&self.tree.game_dir(a.n)),
            false => a.game.into_iter().collect(),
        });
        cover_drive_of(&pids.collect::<Vec<_>>(), &ctx.path(drive), on);
    }

    fn on_sleep_step(&mut self, ctx: &Context, _phase: SleepPhase, id: &str) {
        match id {
            "freeze" => self.freeze(ctx),
            _ => self.thaw(ctx),
        }
    }
}
