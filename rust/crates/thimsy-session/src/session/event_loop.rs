// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The loop: it sleeps until a descriptor is ready or the next deadline is due, and nothing runs in between.

use std::io;
use std::os::fd::RawFd;
use std::time::Duration;

use thimsy_base::process::{SIGCHLD, SIGTERM, Wait, read_signal, send_signal, wait_child};
use thimsy_base::sys::{EINTR, code, monotonic_ms, strerror};

use super::Session;
use super::children::Child;
use crate::core::{Ms, NEVER};

/// The longest wait
const MOST: Ms = 60_000;

/// What a descriptor of the loop's is.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum Source {
    Signals,
    /// The store's run directory, and what else is watched with it (watches.rs)
    Store,
    Uevents,
    /// An event node
    Input,
    /// The pidfd of a padd that is no child
    Padd,
    /// The pidfd of a game that Nano left running
    Game,
    Module,
}

impl Session {
    /// Has the loop wait for a descriptor; with `priority_only` for its priority data alone.
    pub(super) fn wait_for(
        &self,
        fd: RawFd,
        source: Source,
        priority_only: bool,
    ) -> io::Result<()> {
        if priority_only {
            self.poll.add_priority(fd)?;
        } else {
            self.poll.add(fd)?;
        }
        self.sources.borrow_mut().insert(fd, source);
        Ok(())
    }

    pub(super) fn wait_no_more(&self, fd: RawFd) {
        self.poll.remove(fd);
        self.sources.borrow_mut().remove(&fd);
    }

    pub(super) fn run(&self) -> i32 {
        while !self.quit.get() {
            self.tick();
            let held = self.keys.held.take();
            if !held.is_empty() {
                self.on_key_events(held);
            }
            let now = monotonic_ms();
            let timeout = self.next_deadline(now).saturating_sub(now).clamp(0, MOST);
            let ready = match self.poll.wait(timeout as i32) {
                Ok(ready) => ready,
                Err(e) if code(&e) == EINTR => continue,
                Err(e) => {
                    self.log(format!("epoll_wait: {}", strerror(code(&e))));
                    return 1;
                }
            };
            // What each is now: one that is closed while the others are handled may leave its number to another.
            let what = |fd| Some((self.sources.borrow().get(&fd).copied()?, fd));
            let ready: Vec<_> = ready.iter().filter_map(|r| what(r.fd)).collect();
            for (source, fd) in ready {
                match source {
                    Source::Signals => self.on_signals(),
                    Source::Store => self.drain_store(),
                    Source::Uevents => self.drain_uevents(),
                    Source::Input => self.input_ready(fd),
                    Source::Padd => self.padd_has_ended(),
                    Source::Game => self.game_pidfd_ready(),
                    Source::Module => self.modules.fd_ready(fd),
                }
            }
        }
        self.stop();
        0
    }

    fn on_signals(&self) {
        let mut child = false;
        while let Some(signal) = read_signal(&self.signals) {
            if signal == SIGCHLD {
                child = true;
            } else {
                self.log(format!("signal {signal}: stopping"));
                self.quit.set(true);
            }
        }
        if child {
            self.reap();
        }
    }

    fn next_deadline(&self, now: Ms) -> Ms {
        let waits = self.sleep.again.get()
            || self.sleep.look_at_doze.get()
            || !self.keys.held.borrow().is_empty();
        if waits {
            return now;
        }
        [
            self.keys.machine.borrow().next_deadline(),
            self.keys.power_watch.borrow().next_deadline(),
            self.supervisor.borrow().next_deadline(),
            self.levels.next_deadline(),
            self.inputs.nodes.borrow().next_deadline(),
            self.shutdown.next_deadline(),
            self.modules.next_deadline(),
            self.look_at_game(),
            self.look_for_deferred_at(),
        ]
        .into_iter()
        .fold(NEVER, Ms::min)
    }

    fn tick(&self) {
        let now = monotonic_ms();
        self.look_for_deferred(now);
        if now >= self.inputs.nodes.borrow().next_deadline() {
            self.update_input_nodes(false);
        }
        self.tick_keys(now);
        self.tick_power_watch(now);
        self.supervise(|s| s.on_tick(now));
        self.tick_shutdown(now);
        self.tick_sleep();
        self.flush_levels(now);
        self.look_for_game(now);
        self.modules.tick(); // the modules' timers that are due
    }

    /// The modules stop what they started; Nano and the scraper get SIGTERM; Nano has 2 s.
    fn stop(&self) {
        self.modules.stop();
        self.supervisor.borrow_mut().shutdown();
        for (pid, child) in &*self.children.borrow() {
            if matches!(
                child,
                Child::Nano | Child::Scrape | Child::Check(_) | Child::NtfsMount(_)
            ) {
                let _ = send_signal(-pid, SIGTERM);
            }
        }
        let nano = self.supervisor.borrow().nano_pid();
        if let Some(nano) = nano {
            for _ in 0..40 {
                if matches!(wait_child(nano, Wait::Now), Ok(Some(_))) {
                    break;
                }
                std::thread::sleep(Duration::from_millis(50));
            }
        }
        self.log("thimsy-session stopped");
    }
}
