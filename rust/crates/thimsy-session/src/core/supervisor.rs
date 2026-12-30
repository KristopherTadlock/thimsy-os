// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What runs, and when (IMPLEMENTATION F.1). The loop reports what happened, the supervisor answers with actions; time
//! comes in as "now".
//!
//!   Nano      started at once. When it exits it is started again: at once if it ran for at least [`MIN_UPTIME`], else
//!             after a back-off that doubles from [`BACKOFF_START`] to [`BACKOFF_MAX`]. If it exits while the game it
//!             launched still runs (as Android's home exits when it starts a game), it is started again when that game
//!             ends. If it says it exited for a launch (exit status 0) and no game runs (the game ended at once, or the
//!             launch could not start), it is started again at once, the back-off reset. Either way subject to the
//!             launch-loop hold-back: a launch cycle is quick when it is shorter than [`LAUNCH_LOOP_WINDOW`] (Nano's
//!             start to the moment it is to start again, the game's run included) and Nano's first frame was on screen
//!             less than [`LAUNCH_LOOP_ACT`] before it exited for the launch, or never (no one had time to choose: an
//!             auto-launch, not a user trying games). After [`LAUNCH_LOOP_FREE_RESTARTS`] quick cycles in a row the
//!             next ones wait the same back-off as crashes. A cycle that is not quick, or a restart asked for
//!             ([`Supervisor::restart_nano`]), ends the run of quick ones. Crashes do not count. The loop tells
//!             [`Supervisor::first_frame`] each Nano's first frame (the session sets sys.thimsy.nano.first_frame to 0
//!             before each start).
//!   deferred  "rcD start" once per boot: at Nano's first frame (sys.thimsy.nano.first_frame=1), or
//!             [`DEFERRED_FALLBACK`] after Nano was first started if no first frame came, so a broken Nano still gets
//!             SSH and the drives. Never twice: a respawned session that finds the marker of an earlier run starts with
//!             it done.
//!   padd      S01padd starts thimsy-padd once; if it is not running when the session starts, or when it dies, the
//!             session starts it, with the same back-off rule.
//!   scrape    thimsy-nano-scrape on request (sys.gammaos.nano.scrape_run, or "scrape"), as gammaos-nano.rc's oneshot
//!             service: a request while it runs does nothing (it reads the queue itself).
//!   quit      the game's group gets SIGCONT (it may be stopped) and SIGTERM, then SIGKILL after [`QUIT_KILL`]. Asked
//!             again meanwhile, the SIGKILL keeps its time.
//!   restart   restart-nano sends Nano SIGTERM, and SIGKILL after [`RESTART_KILL`] if it is still there.
//!   shutdown  after poweroff or reboot is asked for, nothing is started again.
//!   launch    a launch the session starts itself (SESSION-LAUNCH; overlay.md 4.4; the Launch module). Nano writes
//!             /run/thimsy/launch.json and the request "launch", then exits. The request marks a launch pending
//!             ([`Supervisor::launch_requested`]); when Nano then exits, whatever its status, Nano is held instead of
//!             started again and BeginLaunch tells the session that the card is free, so the module starts the stage.
//!             If Nano has already gone when the request is read, BeginLaunch comes at once. Nano is started again when
//!             the module says the launch has ended ([`Supervisor::launch_ended`]), subject to the launch-loop
//!             hold-back as after a game Nano left running. A pending launch is dropped ([`Supervisor::cancel_launch`],
//!             or Nano leaving a game of its own, a shutdown) and Nano then restarts as it would have. A restart-nano
//!             asked for while one is pending does not drop it: the launch starts, and the Nano after it is the fresh
//!             one that was asked for. A Nano that crashes before it could ask is started again by the back-off, as
//!             after any crash; what it had queued is the next Nano's to ask for (core/launch_again.rs).
//!             restart-nano while a launch runs is ignored: the launch's game holds the card.
//!             A launch that a module holds before [`Supervisor::start`] (the Charge module's charge screen,
//!             CU-CHARGE-SCREEN-3) keeps Nano from starting at all: start spawns no Nano, and neither the deferred
//!             services' fallback nor a first frame comes until the launch ends and Nano starts.

use thimsy_base::process::{SIGCONT, SIGKILL, SIGTERM};

use super::{Ms, NEVER};

pub const MIN_UPTIME: Ms = 30_000;
pub const BACKOFF_START: Ms = 1000;
pub const BACKOFF_MAX: Ms = 30_000;
pub const DEFERRED_FALLBACK: Ms = 30_000;
pub const QUIT_KILL: Ms = 3000;
pub const RESTART_KILL: Ms = 5000;
pub const LAUNCH_LOOP_WINDOW: Ms = 10_000;
pub const LAUNCH_LOOP_ACT: Ms = 2000;
pub const LAUNCH_LOOP_FREE_RESTARTS: u32 = 3;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Action {
    SpawnNano,
    SpawnPadd,
    SpawnScrape,
    RunDeferred,
    SignalGroup {
        pgid: i32,
        signal: i32,
    },
    /// Tell [`Supervisor::game_exited`] when this process ends.
    WatchGame(i32),
    /// Nano has gone and is held: the pending launch may start ([`Supervisor::launch_ended`] ends it).
    BeginLaunch,
}

/// A program that is started again when it ends.
#[derive(Debug)]
struct Service {
    pid: Option<i32>,
    /// Its spawn action is out, and its result has not come yet.
    starting: bool,
    started_at: Ms,
    backoff: Ms,
    restart_at: Ms,
}

impl Default for Service {
    fn default() -> Self {
        Self {
            pid: None,
            starting: false,
            started_at: 0,
            backoff: 0,
            restart_at: NEVER,
        }
    }
}

impl Service {
    fn there(&self) -> bool {
        self.starting || self.pid.is_some()
    }

    fn started(&mut self, now: Ms, pid: Option<i32>) {
        self.starting = false;
        self.started_at = now;
        self.pid = pid;
        if pid.is_none() {
            self.crashed(now);
        }
    }

    /// Its next start after an end that was not asked for.
    fn crashed(&mut self, now: Ms) {
        self.pid = None;
        if now - self.started_at >= MIN_UPTIME {
            self.backoff = 0;
        } else {
            self.back_off();
        }
        self.restart_at = now + self.backoff;
    }

    fn back_off(&mut self) {
        self.backoff = match self.backoff {
            0 => BACKOFF_START,
            backoff => (backoff * 2).min(BACKOFF_MAX),
        };
    }

    fn next_start(&self) -> Ms {
        if self.there() { NEVER } else { self.restart_at }
    }

    /// Its time to start has come: it is to be spawned now.
    fn starts(&mut self, now: Ms) -> bool {
        let due = now >= self.next_start();
        if due {
            self.restart_at = NEVER;
            self.starting = true;
        }
        due
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
enum Launch {
    #[default]
    None,
    /// A launch request waits for Nano's exit.
    Pending,
    /// Nano is held for a launch the session started (BeginLaunch).
    Active,
}

#[derive(Debug)]
pub struct Supervisor {
    nano: Service,
    waiting_for_game: bool,
    launch: Launch,
    restart_requested: bool,
    /// A Nano that ignores the restart's SIGTERM gets SIGKILL then.
    restart_kill_at: Ms,
    /// Quick launch cycles in a row
    quick_launches: u32,
    /// The running Nano's first frame
    nano_shown_at: Option<Ms>,
    /// How long the last Nano to exit was on screen before it did (0: never)
    launch_act: Ms,
    first_nano_start: Option<Ms>,
    deferred_done: bool,
    padd: Service,
    scrape_pid: Option<i32>,
    scrape_starting: bool,
    /// The game asked to quit: its group, and when it gets SIGKILL
    quit: Option<(i32, Ms)>,
    shutdown: bool,
}

impl Default for Supervisor {
    fn default() -> Self {
        Self {
            nano: Service::default(),
            waiting_for_game: false,
            launch: Launch::None,
            restart_requested: false,
            restart_kill_at: NEVER,
            quick_launches: 0,
            nano_shown_at: None,
            launch_act: 0,
            first_nano_start: None,
            deferred_done: false,
            padd: Service::default(),
            scrape_pid: None,
            scrape_starting: false,
            quit: None,
            shutdown: false,
        }
    }
}

impl Supervisor {
    /// `deferred_already_ran`: an earlier session of this boot ran rcD; `padd_alive`: thimsy-padd runs.
    pub fn start(&mut self, now: Ms, deferred_already_ran: bool, padd_alive: bool) -> Vec<Action> {
        let mut out = Vec::new();
        self.deferred_done = deferred_already_ran;
        // A module that held Nano before the start (the Charge module's charge screen, CU-CHARGE-SCREEN-3) keeps it
        // held: Nano starts when that launch ends. A launch that already ended before the start has started Nano
        // itself: no second one.
        if self.launch != Launch::Active && !self.nano.there() {
            self.nano.starting = true;
            out.push(Action::SpawnNano);
        }
        self.padd.started_at = now;
        if !padd_alive {
            self.padd.starting = true;
            out.push(Action::SpawnPadd);
        }
        out
    }

    /// The result of SpawnNano; None, that it could not start, counts as a crash.
    pub fn nano_started(&mut self, now: Ms, pid: Option<i32>) {
        self.nano.started(now, pid);
        self.nano_shown_at = None;
        if pid.is_some() {
            self.first_nano_start.get_or_insert(now);
        }
    }

    pub fn padd_started(&mut self, now: Ms, pid: Option<i32>) {
        self.padd.started(now, pid);
    }

    pub fn scrape_started(&mut self, pid: Option<i32>) {
        self.scrape_starting = false;
        self.scrape_pid = pid;
    }

    /// `game`: the pid of the game Nano launched, if it still runs. `launch_over`: Nano exited for a launch (status 0),
    /// not a crash.
    pub fn nano_exited(&mut self, now: Ms, game: Option<i32>, launch_over: bool) -> Option<Action> {
        self.nano.pid = None;
        self.launch_act = self.nano_shown_at.map_or(0, |shown| now - shown);
        let launch = self.launch == Launch::Pending;
        self.cancel_launch();
        let restart = std::mem::take(&mut self.restart_requested);
        self.restart_kill_at = NEVER;
        if self.shutdown {
            return None;
        }
        // A game Nano left, or its launch, comes before a restart asked for meanwhile: the card is the game's, and the
        // Nano that starts after it is a fresh one anyway.
        if let Some(game) = game {
            self.waiting_for_game = true;
            self.nano.restart_at = NEVER;
            return Some(Action::WatchGame(game));
        }
        // The session's launch: whatever the exit status, the card is free now.
        if launch {
            return Some(self.begin_launch());
        }
        if restart {
            self.nano.restart_at = now;
        } else if launch_over {
            self.end_launch_cycle(now);
        } else {
            self.nano.crashed(now);
        }
        None
    }

    /// A launch cycle of Nano's ended with no game running: when Nano starts again (at once, or after the back-off once
    /// quick cycles repeat).
    fn end_launch_cycle(&mut self, now: Ms) {
        // A user picking games that fail at once has Nano on screen for seconds before each launch; an auto-launch does
        // not.
        let slow =
            now - self.nano.started_at >= LAUNCH_LOOP_WINDOW || self.launch_act >= LAUNCH_LOOP_ACT;
        self.quick_launches = if slow {
            0
        } else {
            self.quick_launches.saturating_add(1)
        };
        if self.quick_launches <= LAUNCH_LOOP_FREE_RESTARTS {
            self.nano.backoff = 0;
        } else {
            self.nano.back_off();
        }
        self.nano.restart_at = now + self.nano.backoff;
    }

    /// Holds Nano for the pending launch.
    fn begin_launch(&mut self) -> Action {
        self.launch = Launch::Active;
        self.waiting_for_game = true;
        self.nano.restart_at = NEVER;
        Action::BeginLaunch
    }

    /// The game Nano waited for (its own, or the session's launch) has ended: Nano is started again.
    fn end_wait(&mut self, now: Ms) -> Option<Action> {
        self.waiting_for_game = false;
        if self.shutdown || self.nano.there() {
            return None;
        }
        self.end_launch_cycle(now);
        // Without a back-off now; else on_tick starts it.
        self.nano.starts(now).then_some(Action::SpawnNano)
    }

    /// A game that Nano left running has ended; the session's own launch ends through [`Self::launch_ended`].
    pub fn game_exited(&mut self, now: Ms) -> Option<Action> {
        if !self.waiting_for_game || self.launch == Launch::Active {
            return None;
        }
        self.end_wait(now)
    }

    /// A launch request arrived. Nothing happens when shutting down, or when a launch is already pending or running, or
    /// Nano left a game of its own running (the session refuses those first). BeginLaunch at once when Nano has already
    /// gone, else when it exits.
    pub fn launch_requested(&mut self) -> Option<Action> {
        if self.shutdown || self.launch != Launch::None || self.waiting_for_game {
            return None;
        }
        if self.nano.there() {
            self.launch = Launch::Pending;
            return None;
        }
        // Nano's exit was seen before its request: it has not been started again yet, so hold it now.
        Some(self.begin_launch())
    }

    /// The pending launch will not start (refused, or a power-off came first): Nano's exit is handled as before.
    pub fn cancel_launch(&mut self) {
        if self.launch == Launch::Pending {
            self.launch = Launch::None;
        }
    }

    /// The launch BeginLaunch started is over: Nano is started again, as after a game ends.
    pub fn launch_ended(&mut self, now: Ms) -> Option<Action> {
        if self.launch != Launch::Active {
            return None;
        }
        self.launch = Launch::None;
        self.end_wait(now)
    }

    pub fn padd_exited(&mut self, now: Ms) {
        self.padd.pid = None;
        if !self.shutdown {
            self.padd.crashed(now);
        }
    }

    pub fn scrape_exited(&mut self) {
        self.scrape_pid = None;
    }

    /// Nano's first frame: the deferred services (once), and when this Nano was first on screen.
    pub fn first_frame(&mut self, now: Ms) -> Option<Action> {
        if self.nano_running() {
            self.nano_shown_at.get_or_insert(now);
        }
        if self.deferred_done || self.shutdown {
            return None;
        }
        self.deferred_done = true;
        Some(Action::RunDeferred)
    }

    pub fn scrape_requested(&mut self) -> Option<Action> {
        if self.shutdown || self.scrape_starting || self.scrape_running() {
            return None;
        }
        self.scrape_starting = true;
        Some(Action::SpawnScrape)
    }

    pub fn quit_game(&mut self, now: Ms, pgid: i32) -> Vec<Action> {
        if pgid <= 1 {
            return Vec::new();
        }
        // Asked again for the same game, the SIGKILL still comes QUIT_KILL after the first request.
        if self.quit.is_none_or(|(asked, _)| asked != pgid) {
            self.quit = Some((pgid, now + QUIT_KILL));
        }
        let signals = [SIGCONT, SIGTERM].into_iter();
        signals
            .map(|signal| Action::SignalGroup { pgid, signal })
            .collect()
    }

    /// Nano is stopped and started again at once.
    pub fn restart_nano(&mut self, now: Ms) -> Option<Action> {
        // The launch's game holds the card: Nano could not show anything until it ends.
        if self.shutdown || self.launch == Launch::Active {
            return None;
        }
        self.quick_launches = 0;
        if let Some(pgid) = self.nano.pid {
            self.restart_requested = true;
            if self.restart_kill_at == NEVER {
                self.restart_kill_at = now + RESTART_KILL;
            }
            return Some(Action::SignalGroup {
                pgid,
                signal: SIGTERM,
            });
        }
        if !self.nano.starting {
            self.waiting_for_game = false;
            self.nano.backoff = 0;
            self.nano.restart_at = now;
        }
        None
    }

    pub fn shutdown(&mut self) {
        self.shutdown = true;
    }

    pub fn on_tick(&mut self, now: Ms) -> Vec<Action> {
        let mut out = Vec::new();
        if !self.shutdown {
            if !self.waiting_for_game && self.nano.starts(now) {
                out.push(Action::SpawnNano);
            }
            if self.padd.starts(now) {
                out.push(Action::SpawnPadd);
            }
            if now >= self.deferred_at() {
                self.deferred_done = true;
                out.push(Action::RunDeferred);
            }
        }
        if let Some((pgid, at)) = self.quit
            && now >= at
        {
            self.quit = None;
            out.push(Action::SignalGroup {
                pgid,
                signal: SIGKILL,
            });
        }
        if let Some(pgid) = self.nano.pid
            && !self.shutdown
            && now >= self.restart_kill_at
        {
            self.restart_kill_at = NEVER;
            out.push(Action::SignalGroup {
                pgid,
                signal: SIGKILL,
            });
        }
        out
    }

    /// When the deferred services run without a first frame.
    fn deferred_at(&self) -> Ms {
        match self.first_nano_start {
            Some(start) if !self.deferred_done => start + DEFERRED_FALLBACK,
            _ => NEVER,
        }
    }

    pub fn next_deadline(&self) -> Ms {
        let quit = self.quit.map_or(NEVER, |(_, at)| at);
        if self.shutdown {
            return quit;
        }
        let nano = if self.waiting_for_game {
            NEVER
        } else {
            self.nano.next_start()
        };
        let kill = if self.nano_running() {
            self.restart_kill_at
        } else {
            NEVER
        };
        nano.min(self.padd.next_start())
            .min(self.deferred_at())
            .min(quit)
            .min(kill)
    }

    pub fn nano_running(&self) -> bool {
        self.nano.pid.is_some()
    }

    pub fn nano_pid(&self) -> Option<i32> {
        self.nano.pid
    }

    /// The scraper runs (started, not yet exited): a sleep dozes until it ends (W37-screen).
    pub fn scrape_running(&self) -> bool {
        self.scrape_pid.is_some()
    }

    pub fn launch_pending(&self) -> bool {
        self.launch == Launch::Pending
    }

    pub fn launch_active(&self) -> bool {
        self.launch == Launch::Active
    }

    pub fn shutting_down(&self) -> bool {
        self.shutdown
    }

    pub fn waiting_for_game(&self) -> bool {
        self.waiting_for_game
    }

    pub fn nano_backoff(&self) -> Ms {
        self.nano.backoff
    }

    pub fn quick_launches(&self) -> u32 {
        self.quick_launches
    }
}
