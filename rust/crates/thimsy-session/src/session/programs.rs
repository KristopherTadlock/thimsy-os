// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The supervisor's actions: the programs that it has started and signalled, and the game that it has watched.

use std::os::fd::AsRawFd;
use std::rc::Rc;

use thimsy_base::process::{open_pidfd, send_signal};
use thimsy_base::sys::monotonic_ms;

use super::children::Child;
use super::event_loop::Source;
use super::nano::{KEY_SCRAPE_SERVICE, LeftGame, PADD_PID_FILE};
use super::start::DEFERRED_MARKER;
use super::{LOG_DIR, Session};
use crate::core::accounts::UserLimits;
use crate::core::launch_views::nano_home_environment;
use crate::core::module::{Env, SpawnSpec};
use crate::core::supervisor::{Action, Supervisor};
use crate::core::{Ms, NEVER};
use crate::io::privileges::drop_to_user;
use crate::io::proc::alive;

/// Between two looks for a game without a pidfd
const GAME_LOOK: Ms = 1000;

impl Session {
    /// Tells the supervisor something and does what it answers.
    pub(super) fn supervise<A: IntoIterator<Item = Action>>(
        &self,
        tell: impl FnOnce(&mut Supervisor) -> A,
    ) {
        let actions = tell(&mut self.supervisor.borrow_mut());
        for action in actions {
            let now = monotonic_ms();
            match action {
                Action::SpawnNano => self.start_nano(now),
                Action::SpawnPadd => self.start_padd(now),
                Action::SpawnScrape => self.start_scraper(),
                Action::RunDeferred => self.start_deferred(),
                Action::SignalGroup { pgid, signal } if pgid > 1 => {
                    self.log(format!("signal {signal} to group {pgid}"));
                    let _ = send_signal(-pgid, signal);
                }
                Action::SignalGroup { .. } => {}
                Action::WatchGame(pid) => self.watch_left_game(now, pid),
                Action::BeginLaunch => {
                    self.nano.launch_again.set(None);
                    self.log("Nano has gone: the launch starts");
                    self.modules.launch_ready();
                }
            }
        }
    }

    fn start_padd(&self, now: Ms) {
        let spec = SpawnSpec {
            log_file: self.path(format!("{LOG_DIR}/padd.log")),
            ..SpawnSpec::new([self.options.tool(&self.options.padd)])
        };
        let pid = self.spawn_child(spec, Child::Padd);
        if let Some(pid) = pid {
            self.nano.padd_pid.set(Some(pid));
            let _ = self.write_run_file(PADD_PID_FILE, format!("{pid}\n"));
            self.log(format!("thimsy-padd started ({pid})"));
        }
        self.supervisor.borrow_mut().padd_started(now, pid);
    }

    /// The end of a padd that is no child of the session's.
    pub(super) fn watch_padd(&self, pid: i32) {
        if let Ok(end) = open_pidfd(pid) {
            let _ = self.wait_for(end.as_raw_fd(), Source::Padd, false);
            self.nano.padd_end.replace(Some(end));
        }
    }

    pub(super) fn padd_has_ended(&self) {
        if let Some(end) = self.nano.padd_end.take() {
            self.wait_no_more(end.as_raw_fd());
        }
        self.nano.padd_pid.set(None);
        self.log("thimsy-padd (started by S01padd) exited");
        self.supervisor.borrow_mut().padd_exited(monotonic_ms());
    }

    fn start_scraper(&self) {
        let mut env = Env::default();
        for entry in nano_home_environment(&self.options.root) {
            env.set_entry(&entry);
        }
        self.add_proxy_environment(&mut env); // its libcurl reads the proxy variables (CU-W40-D15-1)
        let mut spec = SpawnSpec {
            env: env.entries(),
            log_file: self.path(format!("{LOG_DIR}/scrape.log")),
            nice: 10,
            oom_score_adj: 800,
            ioprio_idle: true,
            ..SpawnSpec::new([self.options.tool(&self.options.scrape)])
        };
        // The same user as Nano (nonroot_nano_plan.md 4.2), without Nano's real-time limits. Nothing is dropped on fake
        // hardware (the E2E, as the test's own user).
        if !self.options.fake_hw {
            let mut creds = self.nano_creds("the scraper");
            creds.limits = UserLimits::default();
            spec.pre_exec = Some(Rc::new(move || drop_to_user(&creds)));
        }
        let pid = self.spawn_child(spec, Child::Scrape);
        if let Some(pid) = pid {
            self.log(format!("scraper started ({pid})"));
        }
        let state = if pid.is_some() { "running" } else { "stopped" };
        self.set(KEY_SCRAPE_SERVICE, state);
        self.supervisor.borrow_mut().scrape_started(pid);
    }

    fn start_deferred(&self) {
        let _ = self.write_run_file(DEFERRED_MARKER, "1\n");
        let spec = SpawnSpec {
            log_file: self.path(format!("{LOG_DIR}/deferred.log")),
            ..SpawnSpec::new([self.path("/etc/init.d/rcD"), b"start".into()])
        };
        if self.spawn_child(spec, Child::Deferred).is_none() {
            // No rcD will finish: nothing is coming to announce the drives, so a reader waiting for the first scan must
            // not wait for a reap that never comes.
            self.set_deferred_done();
        }
        self.kmsg("deferred services starting");
    }

    fn watch_left_game(&self, now: Ms, pid: i32) {
        self.stop_watching_game();
        self.log(format!(
            "Nano left game {pid} running; it starts again when the game ends"
        ));
        let end = open_pidfd(pid).ok();
        if let Some(end) = &end {
            let _ = self.wait_for(end.as_raw_fd(), Source::Game, false);
        }
        let watched = end.is_some();
        let look_at = if watched { NEVER } else { now + GAME_LOOK };
        self.nano.game.replace(Some(LeftGame { pid, end, look_at }));
        if !watched && !alive(pid) {
            self.left_game_ended(now);
        }
    }

    fn stop_watching_game(&self) {
        let game = self.nano.game.borrow();
        if let Some(end) = game.as_ref().and_then(|game| game.end.as_ref()) {
            self.wait_no_more(end.as_raw_fd());
        }
    }

    /// The pidfd says that the game is over.
    pub(super) fn game_pidfd_ready(&self) {
        self.stop_watching_game();
        self.log("the game Nano left running ended");
        self.left_game_ended(monotonic_ms());
    }

    /// Without a pidfd: looks whether the game still runs.
    pub(super) fn look_for_game(&self, now: Ms) {
        if now < self.look_at_game() {
            return;
        }
        let runs = {
            let mut game = self.nano.game.borrow_mut();
            let game = game.as_mut().filter(|game| alive(game.pid));
            game.map(|game| game.look_at = now + GAME_LOOK).is_some()
        };
        if !runs {
            self.left_game_ended(now);
        }
    }
}
