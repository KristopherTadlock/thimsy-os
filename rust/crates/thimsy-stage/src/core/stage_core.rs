// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-stage's core (docs/linux/overlay.md sections 4.4, 6 and 8; IMPLEMENTATION.md F.3): one launch, from the spawn to
//! the stage's exit. The shell (stage.rs) reports what happened, and the core answers with actions.
//!
//!   start         the overlay is started parked, then `spawn` goes to the session; the stage writes
//!                 sys.thimsy.stage.display. With Mesa's software driver (QEMU) the overlay's EGL opens the card itself and
//!                 is its DRM master for a moment, and a game that opens it then can never be: `spawn` waits for the
//!                 overlay's `card-free`, for the overlay being given up, or for StageConfig::card_free (CU-FIRST-BOOT-3).
//!   the game      Starting until the session answers `spawned`, then Running. Its main process ending kills what is left
//!                 of its cgroup (ladder.rs); the cgroup emptying ends the launch: the overlay gets SIGTERM, then SIGKILL
//!                 after StageConfig::overlay_stop, and the stage exits 0 (1 when the spawn failed, 3 when the game would
//!                 not die, 5 when it ended by itself as it started, without a frame: never_drew, CU-ARCD-APPS-PM-2).
//!   closing       `close` runs the ladder, `close now` kills at once (ladder.rs), or asks first and waits while the
//!                 program works where launch.json says close_clean (CU-CLOSE58-1). A close that comes before `spawned`
//!                 waits for it. Both drop the overlay's reasons first, with no PAUSE_TOGGLE back, and one that asks also
//!                 thaws a frozen game so it can read QUIT or SIGTERM. A `close keep` during that asking joins it: a launch
//!                 asked for meanwhile waits for the end and then starts.
//!   run state     `pause` and `resume` (menu, clock), and the session's `freeze sleep` and `thaw sleep` (run_state.rs).
//!                 The answer to freeze and thaw goes back on the channel.
//!   the overlay   restarted by respawn.rs's rule; when it gives up, sys.thimsy.overlay.path=none, so padd's hotkey tap
//!                 opens the emulator's own menu (4.5). Any exit of the overlay removes its reasons (menu, clock), so
//!                 RetroArch gets its PAUSE_TOGGLE back.
//!   the rescue    thimsy-rescue, the CPU Quick Menu (overlay.md 8.1, RESCUE), started beside the overlay and restarted by
//!                 the same rule in a slot of its own. While it says its menu is up (`rescue-active 1`, as it sets
//!                 sys.gammaos.nano.rescue_active) the overlay's restart waits; at the rescue's exit the stage clears the
//!                 key, which nothing else would do for one that died with its menu up. The launch's end stops it with the
//!                 overlay. Its hold on the game is its own reason (`pause rescue`): the overlay's exit or reset leaves it,
//!                 and the rescue's exit drops it. The stage is the rescue's init, so it keeps the service state the overlay
//!                 reads (KEY_RESCUE_SVC).
//!   heartbeat     watchdog.rs; when it fires, or at padd's `overlay-reset`, the overlay's reasons go, the overlay is killed
//!                 and started again at once. The game keeps running. An overlay-reset also starts one that waits after a
//!                 crash or was given up.
//!   path          the hook's path, kept for `status`; `path none` emits the miss record (Act::Miss).
//!   unplug        output.rs: an external output gone for 2 s runs `close`. Not while parked: the game is on no screen
//!                 then, and its unpark names the one it comes back on.
//!   park          Keep Running (parity item 19): the overlay's `park` adds the run-state reason park (the cgroup freezer)
//!                 and is answered `ok` once cgroup.events reads frozen 1, or `error frozen` after PARK_FREEZE (the reason
//!                 is dropped, the game thaws). Parked: the overlay and thimsy-rescue are stopped (SIGTERM, SIGKILL after
//!                 overlay_stop), the watchdog is off, stage.sock is not served (another launch's stage serves it), the
//!                 session is told `parked`. `thaw sleep` leaves the game frozen; `close` thaws it for its ladder. The
//!                 session's `unpark` (with the game's new lease) serves stage.sock again, thaws the game, restarts both
//!                 children and answers `unparked`; the game's plane hook asks `lease` for the lease and moves the game onto
//!                 it.
//!   a move        an `unpark` that names another output than the one the game was on. The hook says `lease shown` once the
//!                 game's picture is there. `lease refused`, no word within MOVE_STEPS seconds of the game running, or the
//!                 game ending meanwhile: the launch closes by its ladder (the game saves) and ends with status 4, the
//!                 home's notice.
//!   the gate      a program that is asked to end must run to do it, and the plane hook holds it under a menu. The overlay
//!                 lets it go itself before its Close Game and at a shutdown. The CPU Quick Menu stays up at a power
//!                 action, and the stuck overlay under it keeps its own hold; at the stage's own closes (an unplugged
//!                 output, SIGTERM) nobody told the overlay. There the stage ends the menu, and the hook lets the game go
//!                 with the menu's socket (end_menus, CU-CLOSE58-6). A Quick Menu opened after the game was asked opens
//!                 without holding it: the overlay reads KEY_GAME_CLOSING. The CPU Quick Menu always holds the game, so it
//!                 is ended again.
//!   SIGTERM       the stage's own: `close`; a second one: `close now`.

use thimsy_base::process::{SIGKILL, SIGTERM};
use thimsy_base::show;

use super::ladder::{Ladder, LadderConfig, Step};
use super::launch_info::LaunchInfo;
use super::miss_record::miss_key;
use super::output::{UnplugWatch, is_external_connector};
use super::protocol::{Lease, Reasons, Screen, Verb, closed_message};
use super::respawn::{RespawnConfig, Respawner};
use super::retroarch::Status;
use super::run_state::{RunState, RunStateConfig};
use super::watchdog::Watchdog;
use super::{Act, Acts, Ms, NEVER};

pub const KEY_STAGE_DISPLAY: &str = "sys.thimsy.stage.display";
pub const KEY_OVERLAY_PATH: &str = "sys.thimsy.overlay.path";
pub const KEY_OVERLAY_LAYOUT: &str = "sys.thimsy.overlay.layout";
/// Written by thimsy-rescue (NanoRescueCore's setRescueActive) and read by the overlay; the stage only clears it when no
/// rescue can (at start, and when the rescue exits).
pub const KEY_RESCUE_ACTIVE: &str = "sys.gammaos.nano.rescue_active";
/// Android init's state of the nano-rescue service, which the overlay reads before it leaves a raise to the CPU Quick Menu
/// (NanoMenuOverlay.cpp, overlayRescueRunning). The stage is thimsy-rescue's init on Linux, so it keeps the key, as
/// thimsy-session keeps the scraper's (W37-docs-1): "stopped" at its own start and at the rescue's exit, "running" from the
/// fork.
pub const KEY_RESCUE_SVC: &str = "init.svc.nano-rescue";
/// The launch guard's Linux signal (nano-144 launchhang-7, C3; DECISIONS.md CU-W40-C3): the stage's start on CLOCK_BOOTTIME
/// (the clock Nano's elapsedRealtime reads), and the launch's definition once the game's first frame reached the plane hook
/// ("" until then). Nano's Linux LaunchWatch (nano/platform/linux/LaunchWatch.cpp) reads them with
/// sys.thimsy.game.definition.
pub const KEY_GAME_START_MS: &str = "sys.thimsy.game.start_ms";
pub const KEY_GAME_DRAWN: &str = "sys.thimsy.game.drawn";
/// "1" from when the game is asked to end until it is gone: a menu raised meanwhile leaves the game running
/// (nano/platform/linux/GamePause.cpp), or it could not save before the ladder kills it.
pub const KEY_GAME_CLOSING: &str = "sys.thimsy.game.closing";
/// The number of the summon that is asked for: libthimsy/include/thimsy/padd_protocol.h's kSummonKey and kShowOverlayKey.
pub const KEY_SUMMON: &str = "sys.gammaos.nano.qs_summon";
pub const KEY_SHOW_OVERLAY: &str = "sys.gammaos.nano.show_overlay";

/// The overlay's own `path none no-hook`: no hook connected by first_frame_timeout_s, so no frame. Any other `path` comes
/// from the hook, which connects at the game's first flip.
const NO_HOOK: &str = "no-hook";

/// The park's wait for cgroup.events to read frozen 1 (the design's 500 ms)
pub const PARK_FREEZE: Ms = 500;
/// How often the freeze is read while it is awaited, beside cgroup.events' inotify
pub const PARK_POLL: Ms = 50;
/// How long a game that comes back on another screen has to show there, in steps of its own running time
pub const MOVE_STEP: Ms = 1000;
pub const MOVE_STEPS: i32 = 10;

pub const EXIT_DONE: i32 = 0;
pub const EXIT_SPAWN_FAILED: i32 = 1;
pub const EXIT_UNKILLABLE: i32 = 3;
/// A switch after the old game closed did not start the new one, or a game that came back could not move to the other screen.
pub const EXIT_SWITCH_FAILED: i32 = 4;
/// The game ended by itself, soon after its start, without one frame.
pub const EXIT_NEVER_DREW: i32 = 5;

#[derive(Clone, Copy)]
pub struct StageConfig {
    pub ladder: LadderConfig,
    pub respawn: RespawnConfig,
    pub run_state: RunStateConfig,
    pub heartbeat: Ms,
    pub overlay_stop: Ms,
    pub unplug: Ms,
    /// The longest wait for `card-free` (softpipe under TCG is slow to start); the session waits longer (modules/launch.rs,
    /// SPAWN_WAIT_SOFTWARE_MS)
    pub card_free: Ms,
    /// Between: how long a switch may take before the launch ends (status 4)
    pub between: Ms,
    /// A game that ends by itself within this time without a frame did not start (status 5), or later while the overlay
    /// still waits for that frame: the time after which Nano gives up a start that still runs (nano/NanoLaunchGuard.h,
    /// kStartWatchMs).
    pub start_watch: Ms,
}

impl Default for StageConfig {
    fn default() -> Self {
        Self {
            ladder: LadderConfig::default(),
            respawn: RespawnConfig::default(),
            run_state: RunStateConfig::default(),
            heartbeat: 2000,
            overlay_stop: 1000,
            unplug: 2000,
            card_free: 20000,
            between: 20000,
            start_watch: 30000,
        }
    }
}

#[derive(Clone)]
pub struct StageSetup {
    pub launch: LaunchInfo,
    /// The game's cgroup is there (else signals to its group only)
    pub have_cgroup: bool,
    /// Start and keep `nano --overlay`
    pub overlay: bool,
    /// Start and keep `thimsy-rescue` beside it (only with the overlay)
    pub rescue: bool,
    /// Mesa's software driver: the overlay's EGL opens the card
    pub overlay_opens_card: bool,
    pub display: String,
    /// The stage's start on CLOCK_BOOTTIME (KEY_GAME_START_MS); 0: not written
    pub boot_ms: i64,
}

impl Default for StageSetup {
    fn default() -> Self {
        Self {
            launch: LaunchInfo::default(),
            have_cgroup: true,
            overlay: true,
            rescue: false,
            overlay_opens_card: false,
            display: "kms".into(),
            boot_ms: 0,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum GameState {
    Starting,
    Running,
    Ending,
    Between,
    Gone,
}

impl GameState {
    pub fn name(self) -> &'static str {
        match self {
            Self::Starting => "starting",
            Self::Running => "running",
            Self::Ending => "ending",
            Self::Between => "between",
            Self::Gone => "gone",
        }
    }
}

/// A close that came before the game had started
#[derive(Clone, Copy, PartialEq, Eq)]
enum Pending {
    None,
    Close,
    CloseSave,
    CloseNow,
}

/// What a verb does, and stage.sock's answer packet (verbs from the channel answer with acts).
#[derive(Debug)]
pub struct Answer {
    pub acts: Acts,
    pub reply: String,
    /// park: no answer now; the shell keeps the connection for Act::Reply
    pub deferred: bool,
    /// lease: the reply carries the game's lease (the shell's descriptor)
    pub with_lease: bool,
}

impl Answer {
    fn new(reply: impl Into<String>, acts: Acts) -> Self {
        Self {
            acts,
            reply: reply.into(),
            deferred: false,
            with_lease: false,
        }
    }

    fn ok(acts: Acts) -> Self {
        Self::new("ok", acts)
    }

    fn error(why: &str) -> Self {
        Self::new(format!("error {why}"), vec![])
    }
}

pub struct StageCore {
    config: StageConfig,
    setup: StageSetup,
    ladder: Ladder,
    run_state: RunState,
    overlay: Respawner,
    rescue: Respawner,
    watchdog: Watchdog,
    unplug: UnplugWatch,
    state: GameState,
    pending: Pending,
    /// The game waits for `card-free`, until then
    game_held_until: Ms,
    game_pid: i32,
    main_exited: bool,
    /// This game's `spawned`
    game_since: Ms,
    /// The game has been seen in its cgroup (cgroup_populated)
    in_cgroup: bool,
    /// The stage killed the overlay to restart it
    kill_pending: bool,
    /// thimsy-rescue said its menu is up
    rescue_active: bool,
    /// KEY_RESCUE_SVC reads "running"
    rescue_svc_running: bool,
    /// The game's first frame reached the plane hook (the first `path` from it; KEY_GAME_DRAWN)
    drawn: bool,
    /// close keep: enter Between when the game is gone, not finish()
    keep_overlay: bool,
    /// A switch's next game: its spawn failure is status 4
    switched: bool,
    /// Between's deadline
    between_until: Ms,
    /// A `close` or `close save` from the session: finish() reports `closed <how>`. During a switch's `close keep` too: the
    /// game that is closing is the one Quick Resume's prime still names (Nano primes the next game only as it starts), so
    /// its graceful end is what the session records. In Between no game ends: nothing is reported.
    session_close: bool,
    /// This game's RetroArch said its auto state is written
    state_saved: bool,
    /// The ladder step the game ended in: at its main process's exit (game_exited, before the sweep-up kill), else when the
    /// cgroup emptied (finish)
    closed_step: Step,
    /// Frozen behind the home, the children stopped
    parked: bool,
    /// The launch keys (stage display, first frame, start) went at a park and are another launch's until the unpark, through
    /// a parked launch's close too: its exit clears none of them
    keys_given_up: bool,
    /// `park` asked, waiting for frozen 1
    park_pending: bool,
    /// `error frozen` then
    park_deadline: Ms,
    /// The next read of cgroup.events while the freeze is awaited
    park_poll_at: Ms,
    /// SIGKILL to a child that ignored the park's SIGTERM
    park_kill_at: Ms,
    /// The session passed a display lease with `unpark`: the shell holds it
    has_lease: bool,
    /// The last unpark's rotation, for the hook's `lease`; None: none named
    lease_rotation: Option<i32>,
    /// The steps a move has left; kept through a park
    move_left: i32,
    move_tick_at: Ms,
    /// finish(): waiting for the overlay and the rescue to exit
    stopping: bool,
    /// SIGKILL to a child (overlay, rescue) that ignored SIGTERM
    overlay_stop_at: Ms,
    /// Exit even if a child's exit never shows
    exit_at: Ms,
    exit_status: i32,
    terminations: i32,
    done: bool,
    path: &'static str,
}

impl StageCore {
    pub fn new(config: StageConfig, setup: StageSetup) -> Self {
        // The launch's own grace and clean close (its definition's close, in launch.json) in place of the default.
        let ladder = LadderConfig {
            grace: setup.launch.close_grace,
            clean: setup.launch.close_clean,
            ..config.ladder
        };
        let retroarch = setup.launch.retroarch();
        Self {
            ladder: Ladder::new(ladder, retroarch, setup.have_cgroup),
            run_state: RunState::new(config.run_state, retroarch),
            overlay: Respawner::new(config.respawn),
            rescue: Respawner::new(config.respawn),
            watchdog: Watchdog::new(config.heartbeat),
            unplug: UnplugWatch::new(false, config.unplug),
            config,
            setup,
            state: GameState::Starting,
            pending: Pending::None,
            game_held_until: NEVER,
            game_pid: 0,
            main_exited: false,
            game_since: NEVER,
            in_cgroup: false,
            kill_pending: false,
            rescue_active: false,
            rescue_svc_running: false,
            drawn: false,
            keep_overlay: false,
            switched: false,
            between_until: NEVER,
            session_close: false,
            state_saved: false,
            closed_step: Step::Idle,
            parked: false,
            keys_given_up: false,
            park_pending: false,
            park_deadline: NEVER,
            park_poll_at: NEVER,
            park_kill_at: NEVER,
            has_lease: false,
            lease_rotation: None,
            move_left: 0,
            move_tick_at: NEVER,
            stopping: false,
            overlay_stop_at: NEVER,
            exit_at: NEVER,
            exit_status: EXIT_DONE,
            terminations: 0,
            done: false,
            path: "unknown",
        }
    }

    pub fn start(&mut self, now: Ms) -> Acts {
        let mut out = vec![
            Act::log(format!(
                "launch of {} ({}{}{})",
                show(&self.setup.launch.definition),
                self.setup.display,
                if self.setup.launch.retroarch() {
                    ", RetroArch commands on stdin"
                } else {
                    ""
                },
                if self.setup.have_cgroup {
                    ""
                } else {
                    ", no cgroup"
                }
            )),
            Act::set_key(KEY_STAGE_DISPLAY, &*self.setup.display),
            // The launch guard's start (C3): nothing drawn yet, and when this launch began.
            Act::set_key(KEY_GAME_DRAWN, ""),
            // A "1" left by a stage that was killed would leave this game running under every menu.
            Act::set_key(KEY_GAME_CLOSING, ""),
        ];
        self.say_start(&mut out);
        // overlay.md 4.4 step 4: the overlay first, parked, then the game.
        if self.setup.overlay {
            // The overlay leaves a raise to the CPU Quick Menu only while this reads "running": a value left by a stage that
            // was killed would leave no menu at all.
            out.push(Act::set_key(KEY_RESCUE_SVC, "stopped"));
            out.extend(self.start_first_overlay());
        }
        if self.rescue_on() {
            // A key left at 1 (a stage that was killed with the CPU menu up) would keep the overlay down.
            out.push(Act::set_key(KEY_RESCUE_ACTIVE, "0"));
            out.extend(self.start_rescue());
        }
        if self.setup.overlay && self.setup.overlay_opens_card {
            self.game_held_until = now + self.config.card_free;
            out.push(Act::log(
                "software driver: the game waits until the overlay has given up the card",
            ));
            return out;
        }
        out.push(Act::SpawnGame);
        out
    }

    fn say_start(&self, out: &mut Acts) {
        if self.setup.boot_ms > 0 {
            out.push(Act::set_key(
                KEY_GAME_START_MS,
                self.setup.boot_ms.to_string(),
            ));
        }
    }

    /// The game, when it was waiting for the overlay (game_held_until).
    fn start_held_game(&mut self, why: &str) -> Acts {
        if self.game_held_until == NEVER {
            return vec![];
        }
        self.game_held_until = NEVER;
        vec![Act::log(format!("{why}: the game starts")), Act::SpawnGame]
    }

    fn start_overlay(&mut self) -> Acts {
        self.overlay.starting();
        vec![Act::StartOverlay]
    }

    /// The overlay of a launch's start or an unpark. The heartbeat file is still the last overlay's, whose process has ended:
    /// thimsy-rescue would take this one, still starting, for dead and open the CPU Quick Menu at a summon. Not for an
    /// overlay started again after a crash: until it is up it is dead.
    fn start_first_overlay(&mut self) -> Acts {
        let mut out = vec![Act::DropHeartbeat];
        out.extend(self.start_overlay());
        out
    }

    fn start_rescue(&mut self) -> Acts {
        self.rescue.starting();
        vec![Act::StartRescue]
    }

    fn rescue_on(&self) -> bool {
        self.setup.overlay && self.setup.rescue
    }

    /// Neither child runs or is being forked (finish() waits for that).
    fn children_gone(&self) -> bool {
        [&self.overlay, &self.rescue]
            .iter()
            .all(|child| !child.running() && !child.is_starting())
    }

    /// `signal` to every child that runs, each with its line in the log: `before` its name, `after` it.
    fn signal_children(&self, signal: i32, before: &str, after: &str, out: &mut Acts) -> bool {
        if self.overlay.running() {
            out.push(Act::log(format!("{before}the overlay{after}")));
            out.push(Act::SignalOverlay(signal));
        }
        if self.rescue.running() {
            out.push(Act::log(format!("{before}thimsy-rescue{after}")));
            out.push(Act::SignalRescue(signal));
        }
        self.overlay.running() || self.rescue.running()
    }

    /// finish(): SIGTERM to every child that runs; true when one does.
    fn stop_children(&mut self, now: Ms, out: &mut Acts) -> bool {
        let any = self.signal_children(SIGTERM, "the launch is over: SIGTERM to ", "", out);
        if any {
            self.overlay_stop_at = now + self.config.overlay_stop;
            self.exit_at = now + 2 * self.config.overlay_stop;
        }
        any
    }

    /// The overlay was given up: the game goes on without a menu.
    fn no_overlay(&mut self, why: &str, out: &mut Acts) {
        out.push(Act::log(format!(
            "the overlay {why} 5 times in a minute: not started again; the hotkey opens the emulator's own menu"
        )));
        out.push(Act::set_key(KEY_OVERLAY_PATH, "none"));
        self.path = "none";
        out.extend(self.start_held_game("no overlay"));
    }

    /// The overlay's fork: its pid, or None for a failure.
    pub fn overlay_started(&mut self, now: Ms, pid: Option<i32>) -> Acts {
        if self.done {
            return vec![];
        }
        self.overlay.started(now, pid);
        let mut out = vec![];
        if let Some(pid) = pid {
            if self.stopping {
                // Started while the launch ended (finish waited for the fork).
                self.stop_children(now, &mut out);
            } else {
                out.push(Act::log(format!("overlay started, pid {pid}")));
            }
            return out;
        }
        out.push(Act::log("the overlay could not be started"));
        if self.overlay.gave_up() {
            self.no_overlay("failed", &mut out);
        }
        if self.stopping && self.children_gone() {
            out.extend(self.exit_now());
        }
        out
    }

    pub fn overlay_exited(&mut self, now: Ms) -> Acts {
        if self.done {
            return vec![];
        }
        let deliberate = std::mem::take(&mut self.kill_pending);
        if self.stopping {
            self.overlay.exited(now, false);
            return if self.children_gone() {
                self.exit_now()
            } else {
                vec![]
            };
        }
        let mut out = vec![];
        if self.switching() {
            // The switch's menu is gone: nothing can start the new game, so the launch ends and the session starts the home
            // with the launch_failed notice (status 4). No respawn.
            self.overlay.exited(now, deliberate);
            out.push(Act::log(
                "the overlay exited between games: the switch failed",
            ));
            out.extend(self.finish(now, EXIT_SWITCH_FAILED));
            return out;
        }
        if self.keep_overlay {
            // It died while the old game was closing for its switch, and only that overlay knew the next one: the game still
            // ends by its ladder, then the launch does, not after 20 s of an empty Between.
            out.push(Act::log(
                "the overlay exited while a switch was closing the game: no next game comes",
            ));
            self.keep_overlay = false;
            self.exit_status = EXIT_SWITCH_FAILED;
        }
        self.watchdog.disarm();
        // A dead overlay holds nothing: its hook lifts the gate when the socket closes, and padd drops its intercept lease
        // with its tap connection (guard 3). The stage drops its reasons, and leaves thimsy-rescue's: its menu may be up over
        // the game.
        out.extend(self.run_state.remove(now, Reasons::OVERLAY));
        if self.overlay.exited(now, deliberate) {
            let what = if deliberate {
                "overlay killed for a restart"
            } else {
                "overlay exited"
            };
            let wait = self.overlay.restart_at() - now;
            out.push(Act::log(format!("{what}; started again in {wait} ms")));
        } else if self.overlay.gave_up() {
            self.no_overlay("exited", &mut out);
        }
        out
    }

    fn reset_overlay(&mut self, now: Ms, why: &str) -> Acts {
        let mut out = vec![Act::log(format!(
            "{why}: the overlay's reasons are dropped and it is started again"
        ))];
        self.watchdog.disarm();
        out.extend(self.run_state.remove(now, Reasons::OVERLAY));
        if self.overlay.running() {
            self.kill_pending = true;
            out.push(Act::SignalOverlay(SIGKILL));
        } else if self.setup.overlay {
            // Between two crashes, or given up: a player who asks for the menu gets another try at once.
            self.overlay.start_now(now);
        }
        out
    }

    /// thimsy-rescue's fork: its pid, or None for a failure.
    pub fn rescue_started(&mut self, now: Ms, pid: Option<i32>) -> Acts {
        if self.done {
            return vec![];
        }
        self.rescue.started(now, pid);
        if let Some(pid) = pid {
            let mut out = self.set_rescue_svc(true);
            if self.stopping {
                // Started while the launch ended (finish waited for the fork).
                self.stop_children(now, &mut out);
            } else {
                out.push(Act::log(format!("thimsy-rescue started, pid {pid}")));
            }
            return out;
        }
        let mut out = vec![Act::log("thimsy-rescue could not be started")];
        if self.rescue.gave_up() {
            out.push(Act::log(
                "thimsy-rescue failed 5 times in a minute: not started again; only the overlay's Quick Menu is left",
            ));
        }
        if self.stopping && self.children_gone() {
            out.extend(self.exit_now());
        }
        out
    }

    pub fn rescue_exited(&mut self, now: Ms) -> Acts {
        if self.done {
            return vec![];
        }
        // A rescue that died with its menu up left rescue_active at 1: nothing else clears it, and the overlay never raises
        // while it is set. Cleared whatever the stage heard: the rescue writes the key before it sends `rescue-active 1`.
        // After a park the key is the next launch's.
        let mut out = self.set_rescue_svc(false);
        if self.rescue_active {
            out.push(Act::log("thimsy-rescue exited with its menu up"));
            out.extend(self.set_rescue_active(false));
        }
        if !self.keys_given_up {
            out.push(Act::set_key(KEY_RESCUE_ACTIVE, "0"));
        }
        // A dead rescue holds nothing either: the game it paused under its menu would stay held with no menu to resume it from.
        if self.run_state.reasons().any(Reasons::RESCUE) {
            out.push(Act::log(
                "thimsy-rescue exited holding the game: its hold is dropped",
            ));
            out.extend(self.run_state.remove(now, Reasons::RESCUE));
        }
        if self.stopping {
            self.rescue.exited(now, false);
            if self.children_gone() {
                out.extend(self.exit_now());
            }
            return out;
        }
        if self.rescue.exited(now, false) {
            let wait = self.rescue.restart_at() - now;
            out.push(Act::log(format!(
                "thimsy-rescue exited; started again in {wait} ms"
            )));
        } else if self.rescue.gave_up() {
            out.push(Act::log(
                "thimsy-rescue exited 5 times in a minute: not started again; only the overlay's Quick Menu is left",
            ));
        }
        out
    }

    /// KEY_RESCUE_SVC follows the rescue's process; written only when it changes.
    fn set_rescue_svc(&mut self, running: bool) -> Acts {
        if running == self.rescue_svc_running {
            return vec![];
        }
        self.rescue_svc_running = running;
        let state = if running { "running" } else { "stopped" };
        vec![Act::set_key(KEY_RESCUE_SVC, state)]
    }

    /// The CPU Quick Menu is up (rescue-active) or down: the overlay's restart waits while it is up.
    fn set_rescue_active(&mut self, on: bool) -> Acts {
        if on == self.rescue_active {
            return vec![];
        }
        self.rescue_active = on;
        self.overlay.hold(on);
        vec![Act::log(if on {
            "the CPU Quick Menu is up: the overlay's restart waits for it"
        } else {
            "the CPU Quick Menu is down"
        })]
    }

    pub fn game_spawned(&mut self, now: Ms, pid: i32) -> Acts {
        if self.done || self.state != GameState::Starting {
            return vec![];
        }
        self.game_pid = pid;
        self.game_since = now;
        self.state = GameState::Running;
        let mut out = vec![Act::log(format!("game running, pid {pid}"))];
        out.extend(match std::mem::replace(&mut self.pending, Pending::None) {
            Pending::None => vec![],
            Pending::Close => self.close(now, false, false),
            Pending::CloseSave => self.close(now, false, true),
            Pending::CloseNow => self.close_now(now, false),
        });
        out
    }

    pub fn spawn_failed(&mut self, now: Ms, why: &str) -> Acts {
        if self.done || self.state != GameState::Starting {
            return vec![];
        }
        let mut out = vec![Act::log(format!(
            "the session could not start the game: {why}"
        ))];
        out.extend(self.finish(
            now,
            if self.switched {
                EXIT_SWITCH_FAILED
            } else {
                EXIT_SPAWN_FAILED
            },
        ));
        out
    }

    /// The main process ended (its pidfd, or the session's `exited`; the second report is ignored).
    pub fn game_exited(&mut self, now: Ms) -> Acts {
        if self.done
            || self.main_exited
            || !matches!(self.state, GameState::Running | GameState::Ending)
        {
            return vec![];
        }
        if self.moving() {
            self.exit_status = EXIT_SWITCH_FAILED; // it ended itself over its new screen
        }
        self.main_exited = true;
        // parity-07: the step the game's main process ended in, before main_exited() moves the ladder on to sweep up what is
        // left of the cgroup (that kill is not how the game ended).
        self.closed_step = self.ladder.step();
        if self.setup.have_cgroup {
            self.state = GameState::Ending;
            return self.ladder.main_exited(now);
        }
        let mut out = self.ladder.main_exited(now);
        out.extend(self.game_gone(now));
        out
    }

    /// cgroup.events says populated 1: the game has joined its cgroup. The session moves it in before it tells the stage the
    /// game's pid (CU-FIRST-BOOT-13); where that write failed, the child joins by itself, after its own set-up (the jail's
    /// mounts).
    pub fn cgroup_populated(&mut self) -> Acts {
        // In Starting too: the game may be in before the session's `spawned` is read.
        if self.done || self.in_cgroup {
            return vec![];
        }
        self.in_cgroup = true;
        if self.state == GameState::Gone || self.ladder.step() != Step::Killed {
            return vec![];
        }
        vec![
            Act::log("the game joined its cgroup after the kill: cgroup.kill again"),
            Act::CgroupKill,
        ]
    }

    /// cgroup.events says populated 0. Before cgroup_populated and with the game's main process alive that is a game still on
    /// its way in, not one that ended.
    pub fn cgroup_emptied(&mut self, now: Ms) -> Acts {
        if self.done || !matches!(self.state, GameState::Running | GameState::Ending) {
            return vec![];
        }
        if !self.in_cgroup && !self.main_exited {
            return vec![]; // the game has not joined yet
        }
        if self.moving() {
            self.exit_status = EXIT_SWITCH_FAILED; // as in game_exited, which may come second
        }
        let mut out = vec![Act::log("the game's cgroup is empty")];
        out.extend(self.game_gone(now));
        out
    }

    /// Nothing is left of the game: the next one, or the launch's end.
    fn game_gone(&mut self, now: Ms) -> Acts {
        if self.keep_overlay {
            self.enter_between(now)
        } else {
            self.finish(now, self.exit_status)
        }
    }

    fn enter_between(&mut self, now: Ms) -> Acts {
        self.keep_overlay = false;
        // The old game is gone (its cgroup emptied, or its main process ended with no cgroup): its ladder is over. Left in
        // Killed, its unkillable deadline (10 s) would fire in Between and end the launch as unkillable (status 3) before the
        // 20 s switch timer; next_game resets it.
        self.ladder.finished();
        self.state = GameState::Between;
        self.between_until = now + self.config.between;
        self.forget_game();
        self.game_since = NEVER;
        let mut out = self.run_state.drop_holds(false);
        out.push(Act::log(
            "between games: the overlay is kept for the switch",
        ));
        for key in [
            KEY_GAME_DRAWN,
            KEY_GAME_START_MS,
            KEY_GAME_CLOSING,
            KEY_OVERLAY_PATH,
            KEY_OVERLAY_LAYOUT,
        ] {
            out.push(Act::set_key(key, ""));
        }
        out.push(Act::channel("between"));
        out
    }

    fn forget_game(&mut self) {
        self.game_pid = 0;
        self.main_exited = false;
        self.state_saved = false;
        self.drawn = false;
        self.path = "unknown";
    }

    /// The session's `next` in Between, with launch.json read again by the shell (`boot_ms`: its start time for
    /// KEY_GAME_START_MS, 0 to leave it). Refuses only a different display mode.
    pub fn next_game(&mut self, info: LaunchInfo, boot_ms: i64) -> Acts {
        if self.done || self.state != GameState::Between {
            return vec![Act::channel("next-failed not-between")];
        }
        if info.display != self.setup.display.as_bytes() {
            return vec![
                Act::log(format!(
                    "next refused: display {}, the launch is {}",
                    show(&info.display),
                    self.setup.display
                )),
                Act::channel("next-failed display"),
            ];
        }
        if boot_ms > 0 {
            self.setup.boot_ms = boot_ms;
        }
        self.switched = true;
        self.move_left = 0;
        self.between_until = NEVER;
        self.state = GameState::Starting;
        self.forget_game();
        self.in_cgroup = false;
        self.ladder
            .reset(info.retroarch(), info.close_grace, info.close_clean);
        self.run_state.reset_for_next(info.retroarch());
        self.unplug.reset(is_external_connector(&info.output));
        let mut out = vec![
            Act::log(format!(
                "next game: {} (rotation {})",
                show(&info.definition),
                info.rotation
            )),
            Act::set_key(KEY_GAME_DRAWN, ""),
        ];
        self.setup.launch = info;
        self.say_start(&mut out);
        out.push(Act::set_key(KEY_OVERLAY_PATH, ""));
        out.push(Act::set_key(KEY_OVERLAY_LAYOUT, ""));
        if self.rescue.parked() {
            // Ended with the old game (end_menus): the new one has its CPU Quick Menu too.
            self.rescue.park(false);
            if self.rescue_on() && Self::may_start(&self.rescue) {
                out.extend(self.start_rescue());
            }
        }
        out.push(Act::SpawnGame);
        out
    }

    fn may_start(child: &Respawner) -> bool {
        !child.running() && !child.is_starting() && !child.gave_up()
    }

    /// Before the program is asked to end: kills the menus that hold it in the hook's gate (the CPU Quick Menu, and the
    /// overlay when it holds the game under that or at a close of the stage's own). They are not started again for this game.
    /// Call it before the holds are dropped.
    fn end_menus(&mut self, own: bool, out: &mut Acts) {
        let holds = self.run_state.reasons().any(Reasons::OVERLAY);
        if !self.rescue_active && !(own && holds) {
            return;
        }
        out.push(Act::log(
            "the game is asked to end: the menu that holds it goes first",
        ));
        // The summon first: with the CPU Quick Menu gone the overlay would answer it, and hold the game again.
        out.push(Act::set_key(KEY_SUMMON, "0"));
        out.push(Act::set_key(KEY_SHOW_OVERLAY, "0"));
        if holds {
            self.watchdog.disarm();
            self.overlay.park(true); // no crash, and not started again
            if self.overlay.running() {
                out.push(Act::SignalOverlay(SIGKILL));
            }
        }
        if self.rescue_active {
            self.rescue.park(true);
            if self.rescue.running() {
                out.push(Act::SignalRescue(SIGKILL));
            }
        }
    }

    /// KEY_GAME_CLOSING, before anything else of a close.
    fn say_closing(&self, out: &mut Acts) {
        // Since a park the keys are the next launch's, which is not the one that closes.
        if !self.keys_given_up {
            out.push(Act::set_key(KEY_GAME_CLOSING, "1"));
        }
    }

    /// `own`: the stage closes the game by itself, so the overlay does not know (an unplugged output, a move to another screen
    /// that failed, SIGTERM). `save`: `close save`.
    fn close(&mut self, now: Ms, own: bool, save: bool) -> Acts {
        if self.state == GameState::Between {
            return self.finish(now, EXIT_SWITCH_FAILED);
        }
        self.keep_overlay = false;
        match self.state {
            GameState::Starting if self.game_held_until != NEVER => self.finish(now, EXIT_DONE),
            GameState::Starting => {
                if self.pending == Pending::None || (save && self.pending == Pending::Close) {
                    self.pending = if save {
                        Pending::CloseSave
                    } else {
                        Pending::Close
                    };
                }
                vec![Act::log("close before the game started: done once it has")]
            }
            GameState::Running => {
                let mut out = vec![];
                if self.park_pending {
                    out.extend(self.park_failed(now, "error the game is closing"));
                }
                self.say_closing(&mut out);
                self.end_menus(own, &mut out);
                if self.parked {
                    out.push(Act::log("a parked launch closes: thawed for its ladder"));
                }
                self.parked = false; // drop_holds thaws it: QUIT or SIGTERM must reach it
                out.extend(self.run_state.drop_holds(true));
                self.ladder.hold(now, false);
                out.extend(if save {
                    self.ladder.close_save(now)
                } else {
                    self.ladder.close(now)
                });
                out
            }
            _ => vec![],
        }
    }

    fn close_now(&mut self, now: Ms, own: bool) -> Acts {
        if self.state == GameState::Between {
            return self.finish(now, EXIT_SWITCH_FAILED);
        }
        // giveUp after a switch start that never drew: home with the launch_failed notice (status 4).
        if self.switched && !self.drawn {
            self.exit_status = EXIT_SWITCH_FAILED;
        }
        self.keep_overlay = false;
        match self.state {
            GameState::Starting if self.game_held_until != NEVER => self.finish(now, EXIT_DONE),
            GameState::Starting => {
                self.pending = Pending::CloseNow;
                vec![Act::log(
                    "close now before the game started: done once it has",
                )]
            }
            GameState::Running | GameState::Ending => {
                let mut out = vec![];
                if self.park_pending {
                    out.extend(self.park_failed(now, "error the game is closing"));
                }
                self.say_closing(&mut out);
                let asks = self.ladder.clean();
                if asks {
                    self.end_menus(own, &mut out); // a kill needs nobody's leave
                }
                self.parked = false;
                // cgroup.kill kills a frozen cgroup too; a program that is asked first must run to end itself.
                out.extend(self.run_state.drop_holds(asks));
                self.ladder.hold(now, false);
                out.extend(self.ladder.close_now(now));
                out
            }
            _ => vec![],
        }
    }

    fn close_keep(&mut self, now: Ms) -> Answer {
        // Only a running game with no close already under way can be switched away from; one that Close Game asked to end is
        // waited for, and the switch goes on once it has.
        let joins = self.ladder.step() == Step::Clean;
        if self.state != GameState::Running || (self.ladder.running() && !joins) {
            return Answer::error("no game");
        }
        self.keep_overlay = true;
        if joins {
            self.exit_status = EXIT_DONE;
            return Answer::ok(vec![Act::log(
                "close keep: the game is ending itself; the next one starts once it has",
            )]);
        }
        let mut out = vec![];
        self.say_closing(&mut out);
        out.extend(self.run_state.drop_holds(true));
        self.ladder.hold(now, false);
        out.extend(self.ladder.close(now));
        Answer::ok(out)
    }

    /// The game ended by itself (nobody asked) without a frame, soon after its start. The overlay reports the first frame (the
    /// hook talks to it), so without a running one nothing is known. It still waits for that frame while the path is unknown
    /// (first_frame_timeout_s, 60 s for PortMaster, which unpacks itself first); after its "no-hook" a program may have shown
    /// what no hook saw.
    fn never_drew(&self, now: Ms) -> bool {
        self.game_since != NEVER
            && (now - self.game_since < self.config.start_watch || self.path == "unknown")
            && !self.drawn
            && !self.parked
            && self.closed_step == Step::Idle
            && self.overlay.running()
    }

    /// The launch is over (or given up): stop the overlay and the rescue, then exit with `status`.
    fn finish(&mut self, now: Ms, status: i32) -> Acts {
        if self.stopping || self.done {
            return vec![];
        }
        if !self.main_exited {
            self.closed_step = self.ladder.step(); // else game_exited() kept it
        }
        self.exit_status = if status == EXIT_DONE && self.never_drew(now) {
            EXIT_NEVER_DREW
        } else {
            status
        };
        self.between_until = NEVER;
        self.game_held_until = NEVER;
        self.keep_overlay = false;
        self.state = GameState::Gone;
        self.stopping = true;
        if status != EXIT_UNKILLABLE {
            self.ladder.finished();
        }
        self.run_state.drop_holds(false);
        self.watchdog.disarm();
        self.overlay.stop();
        self.rescue.stop();
        let mut out = vec![];
        if std::mem::take(&mut self.session_close) {
            // parity-07: report how the session's close ended: the ladder step the game's main process ended in, read before
            // the sweep-up kill and before finished() resets it.
            out.extend(closed_message(self.closed_step, self.state_saved).map(Act::Channel));
        }
        if self.stop_children(now, &mut out) {
            return out;
        }
        if !self.children_gone() {
            // A fork's result is still to come (overlay_started, rescue_started).
            self.exit_at = now + self.config.overlay_stop;
            return out;
        }
        out.extend(self.exit_now());
        out
    }

    fn exit_now(&mut self) -> Acts {
        if self.done {
            return vec![];
        }
        self.done = true;
        self.overlay_stop_at = NEVER;
        self.exit_at = NEVER;
        let mut out = vec![];
        // The launch is over (C3): no first frame or start stays behind for the next launch to read. Since a park these keys
        // are the next launch's: a parked launch that ends leaves them alone.
        if !self.keys_given_up {
            self.clear_launch_keys(&mut out);
            out.push(Act::set_key(KEY_GAME_CLOSING, ""));
            // A menu that ended with its game (the way home: it stays up until then) leaves its request. The home would take it
            // for an app in front of it and wait, and the next game would start under it.
            if self.setup.overlay {
                out.push(Act::set_key(KEY_SUMMON, "0"));
                out.push(Act::set_key(KEY_SHOW_OVERLAY, "0"));
            }
        }
        if std::mem::take(&mut self.rescue_active) {
            // The stage stopped waiting for the rescue to exit.
            out.push(Act::set_key(KEY_RESCUE_ACTIVE, "0"));
        }
        out.extend(self.set_rescue_svc(false));
        out.push(Act::log(format!(
            "stage exits, status {}",
            self.exit_status
        )));
        out.push(Act::Exit(self.exit_status));
        out
    }

    fn clear_launch_keys(&self, out: &mut Acts) {
        out.push(Act::set_key(KEY_STAGE_DISPLAY, ""));
        out.push(Act::set_key(KEY_GAME_DRAWN, ""));
        if self.setup.boot_ms > 0 {
            out.push(Act::set_key(KEY_GAME_START_MS, ""));
        }
    }

    /// Between two games, or a switch's next one has not started yet: without the overlay the switch has failed.
    fn switching(&self) -> bool {
        self.state == GameState::Between || (self.switched && self.state == GameState::Starting)
    }

    pub fn verb(&mut self, now: Ms, verb: &Verb, from_channel: bool) -> Answer {
        if self.done {
            return Answer::error("the stage is exiting");
        }
        match verb {
            Verb::Pause(reason) => {
                if !matches!(self.state, GameState::Starting | GameState::Running) {
                    return Answer::error("no game");
                }
                // Asked to end, RetroArch must not be toggled into its pause by a menu: it would not save.
                if reason.any(Reasons::OVERLAY) && self.ladder.running() {
                    return Answer::error("the game is closing");
                }
                Answer::ok(self.run_state.add(now, *reason))
            }
            Verb::Resume(reason) => Answer::ok(self.run_state.remove(now, *reason)),
            Verb::Close | Verb::CloseSave => {
                // parity-07: report how it ended. Not one Close Game asked for (Clean): it is no save to go on with.
                if from_channel && self.ladder.step() != Step::Clean {
                    self.session_close = true;
                }
                Answer::ok(self.close(now, false, *verb == Verb::CloseSave))
            }
            Verb::CloseNow => {
                self.session_close = false; // `close now` sends no `closed` (it does not save)
                Answer::ok(self.close_now(now, false))
            }
            Verb::CloseKeep => self.close_keep(now),
            // The shell reads launch.json again and calls next_game(); the verb alone starts nothing.
            Verb::Next => Answer::error("next needs launch.json"),
            Verb::Ra(_) if !self.setup.launch.retroarch() => {
                Answer::error("the game is not RetroArch")
            }
            Verb::Ra(_) if self.state != GameState::Running => Answer::error("no game"),
            Verb::Ra(command) => Answer::ok(vec![
                Act::log(format!("ra {command}")),
                Act::WriteRa(command.clone()),
            ]),
            Verb::Heartbeat => {
                // The overlay beats on while it waits for the park's answer, and its `heartbeat off` finds no stage.sock any
                // more: a watch armed here would keep a parked stage awake and kill the overlay of the unpark.
                if self.parked || self.park_pending {
                    return Answer::ok(vec![]);
                }
                let armed = self.watchdog.armed();
                self.watchdog.beat(now);
                Answer::ok(if armed {
                    vec![]
                } else {
                    vec![Act::log("heartbeat: the menu is shown, the watch is armed")]
                })
            }
            Verb::HeartbeatOff => {
                let armed = self.watchdog.armed();
                self.watchdog.disarm();
                Answer::ok(if armed {
                    vec![Act::log("heartbeat off: the menu is hidden")]
                } else {
                    vec![]
                })
            }
            Verb::CardFree => Answer::ok(self.start_held_game("the overlay has given up the card")),
            // No respawn between games (overlay_exited): a reset ends the switch the same way.
            Verb::OverlayReset if self.switching() => {
                Answer::ok(self.finish(now, EXIT_SWITCH_FAILED))
            }
            Verb::OverlayReset => Answer::ok(self.reset_overlay(now, "overlay-reset")),
            // No rescue would ever say 0.
            Verb::RescueActive(true) if !self.rescue.running() => Answer::error("no rescue"),
            Verb::RescueActive(on) => {
                let mut out = self.set_rescue_active(*on);
                // Opened over a game that was asked to end: it would hold it in the gate (end_menus).
                if self.rescue_active && self.ladder.waiting() {
                    self.end_menus(false, &mut out);
                }
                Answer::ok(out)
            }
            Verb::Path(path, why) => Answer::ok(self.hook_path(path, why)),
            Verb::Status => Answer::new(self.status(), vec![]),
            Verb::Park => self.park(now),
            Verb::Lease(word) => self.lease(now, *word),
            Verb::Unpark(_) if !from_channel => Answer::error("unpark comes from the session only"),
            Verb::Unpark(screen) => Answer::ok(self.unpark(now, screen.as_ref())),
            Verb::FreezeSleep if !from_channel => {
                Answer::error("freeze comes from the session only")
            }
            Verb::FreezeSleep => {
                let mut out = self.run_state.add(now, Reasons::SLEEP);
                self.ladder.hold(now, true);
                self.watchdog.set_asleep(true, now);
                out.push(Act::channel("frozen sleep"));
                Answer::ok(out)
            }
            Verb::ThawSleep if !from_channel => Answer::error("thaw comes from the session only"),
            Verb::ThawSleep => {
                let mut out = self.run_state.remove(now, Reasons::SLEEP);
                self.ladder.hold(now, false);
                self.watchdog.set_asleep(false, now);
                out.push(Act::channel("thawed sleep"));
                Answer::ok(out)
            }
            Verb::Invalid(why) => Answer::error(why),
        }
    }

    fn hook_path(&mut self, path: &'static str, why: &str) -> Acts {
        if self.state == GameState::Between {
            return vec![]; // no game: nothing drew
        }
        let mut out = vec![];
        // The hook connects at the game's first flip, so its first `path` is the game's first frame: the launch guard's "drew"
        // (C3). The overlay's own no-hook report is not.
        if !self.drawn && !(path == "none" && why == NO_HOOK) {
            self.drawn = true;
            out.push(Act::log("the game's first frame reached the hook"));
            out.push(Act::set_key(KEY_GAME_DRAWN, &*self.setup.launch.definition));
        }
        if path != self.path {
            out.push(Act::log(if why.is_empty() {
                format!("the menu's path: {path}")
            } else {
                format!("the menu's path: {path} ({why})")
            }));
            if path == "none"
                && let Some(key) = miss_key(&self.setup.launch)
            {
                let why = if why.is_empty() { "path none" } else { why };
                out.push(Act::Miss(key, why.into()));
            }
        }
        self.path = path;
        out
    }

    /// Keep Running (parity item 19): the overlay's way home freezes the game. The answer waits for the freezer
    /// (cgroup_frozen), so the overlay hides only over a frozen game.
    fn park(&mut self, now: Ms) -> Answer {
        if self.state != GameState::Running || self.ladder.step() != Step::Idle {
            return Answer::error("no game");
        }
        if !self.setup.have_cgroup {
            return Answer::error("no cgroup");
        }
        if self.parked || self.park_pending {
            return Answer::error("already parked");
        }
        self.park_pending = true;
        self.park_deadline = now + PARK_FREEZE;
        self.park_poll_at = now + PARK_POLL;
        self.watchdog.hold(true, now);
        let mut out = vec![Act::log("park: the game is frozen behind the home")];
        out.extend(self.run_state.add(now, Reasons::PARK));
        out.push(Act::CheckCgroup); // the fake tree, and a fast kernel, are frozen at once
        Answer {
            deferred: true,
            ..Answer::new("", out)
        }
    }

    fn lease(&mut self, now: Ms, word: Lease) -> Answer {
        if !self.has_lease || self.parked {
            return Answer::error("no lease");
        }
        match word {
            Lease::Ask => Answer {
                with_lease: true,
                ..Answer::new(
                    match self.lease_rotation {
                        Some(rotation) => format!("lease {rotation}"),
                        None => "lease".into(),
                    },
                    vec![],
                )
            },
            Lease::Shown => {
                let moved = self.move_left > 0;
                self.move_left = 0;
                Answer::ok(if moved {
                    vec![Act::log("the game shows on its new screen")]
                } else {
                    vec![]
                })
            }
            Lease::Refused => Answer::ok(
                if self.state == GameState::Running && self.ladder.step() == Step::Idle {
                    self.move_failed(now, "the plane hook cannot show it there")
                } else {
                    vec![]
                },
            ),
        }
    }

    fn unpark(&mut self, now: Ms, screen: Option<&Screen>) -> Acts {
        if !self.parked {
            return vec![Act::channel("unpark-failed not parked")];
        }
        self.parked = false;
        self.keys_given_up = false;
        self.park_kill_at = NEVER;
        self.overlay.park(false);
        self.rescue.park(false);
        // Still moving from an earlier unpark: parked again before the game had shown there.
        let mut moves = self.move_left > 0;
        if let Some(screen) = screen {
            moves |= screen.output != self.setup.launch.output;
            self.setup.launch.output.clone_from(&screen.output);
            self.lease_rotation = Some(screen.rotation);
        }
        let output = &self.setup.launch.output;
        let mut out = vec![];
        if moves {
            self.move_left = MOVE_STEPS;
            self.move_tick_at = now + MOVE_STEP;
            out.push(Act::log(if output.is_empty() {
                "the game moves to the built-in screen".into()
            } else {
                format!("the game moves to {}", show(output))
            }));
        } else {
            self.move_left = 0;
            self.move_tick_at = NEVER;
        }
        self.unplug.reset(is_external_connector(output));
        // stage.sock first: the game's hook asks it for the lease as soon as the game runs.
        out.push(Act::ServeSock(true));
        out.push(Act::set_key(KEY_STAGE_DISPLAY, &*self.setup.display));
        if self.drawn {
            out.push(Act::set_key(KEY_GAME_DRAWN, &*self.setup.launch.definition));
        }
        // The sleep's hold too: a sleep that met the park left it here, and its thaw went to no launch (the session wakes the
        // one in front only). The device is awake, or nobody could start the game.
        out.extend(self.run_state.remove(now, Reasons::FREEZERS));
        self.watchdog.set_asleep(false, now);
        if self.setup.overlay && Self::may_start(&self.overlay) {
            out.extend(self.start_first_overlay());
        }
        if self.rescue_on() && Self::may_start(&self.rescue) {
            out.extend(self.start_rescue());
        }
        out.push(Act::log(
            "unpark: the game is thawed and its overlay started again",
        ));
        out.push(Act::channel("unparked"));
        out
    }

    /// cgroup.events' frozen value, each time the shell reads it (a park waits for true).
    pub fn cgroup_frozen(&mut self, now: Ms, frozen: bool) -> Acts {
        if self.done || !self.park_pending || !frozen {
            return vec![];
        }
        self.park_done(now)
    }

    /// The answer to Act::ReadWork: the processor time the launch has used (Ladder::work).
    pub fn game_work(&mut self, now: Ms, cpu_usec: Option<i64>) -> Acts {
        if self.done || self.state != GameState::Running {
            return vec![];
        }
        self.ladder.work(now, cpu_usec)
    }

    fn park_waits_no_more(&mut self, now: Ms) {
        self.park_pending = false;
        self.park_deadline = NEVER;
        self.park_poll_at = NEVER;
        self.watchdog.hold(false, now);
    }

    /// The freeze took: the overlay hears `ok` and hides; the children are stopped, stage.sock is given up for the next
    /// launch's stage, the launch keys go, and the session is told.
    fn park_done(&mut self, now: Ms) -> Acts {
        self.watchdog.disarm(); // the overlay goes
        self.park_waits_no_more(now);
        self.parked = true;
        self.keys_given_up = true;
        self.unplug.reset(false); // nothing of it is on a screen: the unpark names the next one
        let mut out = vec![
            Act::Reply("ok".into()),
            Act::log("parked: the game's cgroup is frozen; the overlay and the rescue stop"),
        ];
        self.overlay.park(true);
        self.rescue.park(true);
        if self.overlay.running() {
            out.push(Act::SignalOverlay(SIGTERM));
        }
        if self.rescue.running() {
            out.push(Act::SignalRescue(SIGTERM));
        }
        if self.overlay.running() || self.rescue.running() {
            self.park_kill_at = now + self.config.overlay_stop;
        }
        out.push(Act::ServeSock(false));
        self.clear_launch_keys(&mut out);
        // The rescue's keys too, now: at its exit the next launch's rescue may run already.
        if self.rescue_active {
            out.extend(self.set_rescue_active(false));
            out.push(Act::set_key(KEY_RESCUE_ACTIVE, "0"));
        }
        out.extend(self.set_rescue_svc(false));
        out.push(Act::channel("parked"));
        out
    }

    fn park_failed(&mut self, now: Ms, why: &str) -> Acts {
        // The menu is still up. What kept the game from freezing (the GPU's driver) may have hung the overlay too.
        self.park_waits_no_more(now);
        let mut out = vec![Act::log(format!("park failed ({why}): the game runs on"))];
        out.extend(self.run_state.remove(now, Reasons::PARK));
        out.push(Act::Reply(why.into()));
        out
    }

    /// The game came back on another screen, runs, and has not shown there yet.
    fn moving(&self) -> bool {
        self.move_left > 0
            && self.state == GameState::Running
            && !self.parked
            && self.ladder.step() == Step::Idle
    }

    /// The game saves as at any close; status 4 has the session bring the home up with its notice. The stage's own close: the
    /// overlay does not know of it, and a menu it just opened would hold the game in the gate.
    fn move_failed(&mut self, now: Ms, why: &str) -> Acts {
        self.move_left = 0;
        self.exit_status = EXIT_SWITCH_FAILED;
        let mut out = vec![Act::log(format!(
            "the game cannot move to the other screen ({why}): closing it"
        ))];
        out.extend(self.close(now, true, false));
        out
    }

    pub fn ra_status(&mut self, now: Ms, status: Status) -> Acts {
        if self.done {
            return vec![];
        }
        self.run_state.ra_status(now, status)
    }

    /// Before start(): whether the shell can tell when the launch's output goes.
    pub fn set_watch_output(&mut self, on: bool) {
        self.unplug.reset(on);
    }

    /// What RetroArch said of the state its quit wrote (retroarch::saved_state). Before game_exited().
    pub fn ra_state(&mut self, saved: bool) {
        self.state_saved = saved;
    }

    pub fn output_changed(&mut self, now: Ms, connected: bool) {
        if !self.done && self.state != GameState::Gone {
            self.unplug.changed(now, connected);
        }
    }

    /// SIGTERM or SIGINT to the stage.
    pub fn terminate(&mut self, now: Ms) -> Acts {
        if self.done {
            return vec![];
        }
        self.terminations += 1;
        let (what, then) = match self.state {
            GameState::Starting => (
                "SIGTERM before the game started: the stage exits (the session cleans the cgroup)",
                self.finish(now, self.exit_status),
            ),
            GameState::Between => (
                "SIGTERM between games: the switch ends",
                self.finish(now, EXIT_SWITCH_FAILED),
            ),
            _ if self.terminations == 1 => {
                ("SIGTERM: closing the game", self.close(now, true, false))
            }
            _ => (
                "SIGTERM again: closing the game now",
                self.close_now(now, true),
            ),
        };
        let mut out = vec![Act::log(what)];
        out.extend(then);
        out
    }

    pub fn on_tick(&mut self, now: Ms) -> Acts {
        if self.done {
            return vec![];
        }
        let mut out = vec![];
        if self.stopping {
            if now >= self.overlay_stop_at {
                self.overlay_stop_at = NEVER;
                self.signal_children(SIGKILL, "", " ignored SIGTERM: SIGKILL", &mut out);
            }
            if now >= self.exit_at {
                out.extend(self.exit_now());
            }
            return out;
        }
        let before = self.ladder.step();
        out.extend(self.ladder.on_tick(now));
        if before != Step::GaveUp && self.ladder.step() == Step::GaveUp {
            out.extend(self.finish(now, EXIT_UNKILLABLE));
            return out;
        }
        out.extend(self.run_state.on_tick(now));
        if now >= self.game_held_until {
            let why = format!("no card-free in {} s", self.config.card_free / 1000);
            out.extend(self.start_held_game(&why));
        }
        if self.state == GameState::Between && now >= self.between_until {
            out.push(Act::log("between games for 20 s: the switch failed"));
            out.extend(self.finish(now, EXIT_SWITCH_FAILED));
            return out;
        }
        if self.park_pending && now >= self.park_deadline {
            out.extend(self.park_failed(now, "error frozen"));
        } else if self.park_pending && now >= self.park_poll_at {
            self.park_poll_at = now + PARK_POLL;
            out.push(Act::CheckCgroup);
        }
        if now >= self.park_kill_at {
            self.park_kill_at = NEVER;
            self.signal_children(
                SIGKILL,
                "",
                " ignored the park's SIGTERM: SIGKILL",
                &mut out,
            );
        }
        if self.watchdog.due(now) {
            if self.switching() {
                out.extend(self.finish(now, EXIT_SWITCH_FAILED));
                return out;
            }
            out.extend(self.reset_overlay(now, "no heartbeat for 2 s while the menu is shown"));
        }
        if self.overlay.due(now) {
            out.extend(self.start_overlay());
        }
        if self.rescue.due(now) {
            out.extend(self.start_rescue());
        }
        if self.moving() && now >= self.move_tick_at {
            self.move_tick_at = now + MOVE_STEP;
            // Held (a menu over it, a sleep, a park) it draws nothing: only its own time counts.
            if self.run_state.reasons() == Reasons::NONE {
                self.move_left -= 1;
                if self.move_left == 0 {
                    out.extend(self.move_failed(now, "no picture in time"));
                }
            }
        }
        if self.watches_unplug() && self.unplug.fire(now) {
            out.push(Act::log(
                "the game's output has been disconnected for 2 s: closing the game",
            ));
            out.extend(self.close(now, true, false));
        }
        out
    }

    /// Not while a park is awaited: done, it drops the watch; refused, the unplug closes the game then.
    fn watches_unplug(&self) -> bool {
        self.state != GameState::Between && !self.park_pending
    }

    pub fn next_deadline(&self) -> Ms {
        if self.done {
            return NEVER;
        }
        if self.stopping {
            return self.overlay_stop_at.min(self.exit_at);
        }
        let when = |waits: bool, deadline: Ms| if waits { deadline } else { NEVER };
        [
            self.ladder.next_deadline(),
            self.between_until,
            self.game_held_until,
            self.run_state.next_deadline(),
            self.watchdog.next_deadline(),
            self.overlay.next_deadline(),
            self.rescue.next_deadline(),
            when(self.watches_unplug(), self.unplug.next_deadline()),
            when(self.moving(), self.move_tick_at),
            when(self.park_pending, self.park_deadline.min(self.park_poll_at)),
            self.park_kill_at,
        ]
        .into_iter()
        .min()
        .unwrap_or(NEVER)
    }

    pub fn status(&self) -> String {
        let mut s = format!(
            "status state={} game={} reasons={} ra={} toggled={} ladder={} close_ms={} overlay={}",
            self.state.name(),
            self.game_pid,
            self.run_state.reasons(),
            i32::from(self.setup.launch.retroarch()),
            i32::from(self.run_state.ra_toggled()),
            self.ladder.step().name(),
            self.ladder.close_ms(),
            self.overlay.pid(),
        );
        if self.overlay.gave_up() {
            s += " overlay-gave-up=1";
        }
        if self.rescue_on() {
            s += &format!(" rescue={}", self.rescue.pid());
            if self.rescue.gave_up() {
                s += " rescue-gave-up=1";
            }
            if self.rescue_active {
                s += " rescue-active=1";
            }
        }
        s += &format!(" path={}", self.path);
        s += if self.watchdog.armed() {
            " heartbeat=armed"
        } else {
            " heartbeat=off"
        };
        if self.parked {
            s += " parked=1";
        } else if self.park_pending {
            s += " parked=pending";
        }
        s
    }

    pub fn between(&self) -> bool {
        self.state == GameState::Between
    }

    pub fn parked(&self) -> bool {
        self.parked
    }

    pub fn set_has_lease(&mut self, on: bool) {
        self.has_lease = on;
    }
}

/// What the tests look at.
#[cfg(test)]
impl StageCore {
    pub fn state(&self) -> GameState {
        self.state
    }

    pub fn done(&self) -> bool {
        self.done
    }

    pub fn game_pid(&self) -> i32 {
        self.game_pid
    }

    pub fn launch(&self) -> &LaunchInfo {
        &self.setup.launch
    }

    pub fn run_state(&self) -> &RunState {
        &self.run_state
    }

    pub fn ladder(&self) -> &Ladder {
        &self.ladder
    }

    pub fn overlay(&self) -> &Respawner {
        &self.overlay
    }

    pub fn rescue(&self) -> &Respawner {
        &self.rescue
    }

    pub fn rescue_active(&self) -> bool {
        self.rescue_active
    }

    pub fn drawn(&self) -> bool {
        self.drawn
    }

    pub fn watchdog(&self) -> &Watchdog {
        &self.watchdog
    }

    pub fn path(&self) -> &str {
        self.path
    }

    pub fn park_pending(&self) -> bool {
        self.park_pending
    }
}
