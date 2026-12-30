// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! When a child the stage keeps alive is started again (docs/linux/overlay.md section 8, "Overlay crashes while hidden").
//! One [`Respawner`] for each: `nano --overlay`, and thimsy-rescue (overlay.md 8.1).
//!
//!   A crash (an exit the stage did not ask for, or a start that failed) is restarted after 1 s, 2 s, then 4 s for every
//!   further one, counting the crashes of the last 60 s. The 5th crash within 60 s gives up: the child is not started
//!   again for this launch.
//!   An exit the stage asked for to restart the child (the heartbeat watchdog, overlay-reset) is restarted at once, and
//!   counts toward the 5 in a minute, so a child that hangs again and again gives up too.
//!   An exit while stopping (the game has gone) is not restarted.
//!   start_now() (overlay-reset, with no child to kill) ends a wait and takes a give-up back: the child is due at once,
//!   and after a give-up the crashes count from none again.
//!   hold(true) (thimsy-rescue's rescue_active) keeps a due restart waiting until hold(false).
//!   park(true) (Keep Running, parity item 19): the stage stops the child for a parked launch; its exit is no crash and
//!   nothing is restarted until park(false), when the stage starts it again.

use std::collections::VecDeque;

use super::{Ms, NEVER};

#[derive(Clone, Copy)]
pub struct RespawnConfig {
    pub window: Ms,
    pub max_crashes: usize,
    /// After the first crash, the second and every further one
    pub delays: [Ms; 3],
}

impl Default for RespawnConfig {
    fn default() -> Self {
        Self {
            window: 60000,
            max_crashes: 5,
            delays: [1000, 2000, 4000],
        }
    }
}

pub struct Respawner {
    config: RespawnConfig,
    crashes: VecDeque<Ms>,
    /// 0: none runs
    pid: i32,
    starting: bool,
    gave_up: bool,
    stopped: bool,
    held: bool,
    parked: bool,
    restart_at: Ms,
}

impl Respawner {
    pub fn new(config: RespawnConfig) -> Self {
        Self {
            config,
            crashes: VecDeque::new(),
            pid: 0,
            starting: false,
            gave_up: false,
            stopped: false,
            held: false,
            parked: false,
            restart_at: NEVER,
        }
    }

    /// The shell is starting it now (start or restart).
    pub fn starting(&mut self) {
        self.starting = true;
        self.restart_at = NEVER;
    }

    /// It runs as `pid`, or its start failed (None), which counts as a crash.
    pub fn started(&mut self, now: Ms, pid: Option<i32>) {
        self.starting = false;
        self.pid = pid.unwrap_or(0);
        if pid.is_none() && !self.stopped && !self.parked {
            self.crashed(now, false);
        }
    }

    /// It exited. `deliberate`: the stage killed it to restart it. True when it will be started again (restart_at()),
    /// false when not (stopping, or it gave up just now).
    pub fn exited(&mut self, now: Ms, deliberate: bool) -> bool {
        self.pid = 0;
        self.starting = false;
        // Stopped for a park it is no crash, and started again at the unpark.
        if self.parked || self.stopped || self.gave_up {
            self.restart_at = NEVER;
            return false;
        }
        self.crashed(now, deliberate)
    }

    fn crashed(&mut self, now: Ms, at_once: bool) -> bool {
        let window = self.config.window;
        while self.crashes.front().is_some_and(|at| now - at >= window) {
            self.crashes.pop_front();
        }
        self.crashes.push_back(now);
        let count = self.crashes.len();
        if count >= self.config.max_crashes {
            self.gave_up = true;
            self.restart_at = NEVER;
            return false;
        }
        let delays = &self.config.delays;
        self.restart_at = now
            + if at_once {
                0
            } else {
                delays[(count - 1).min(delays.len() - 1)]
            };
        true
    }

    /// Somebody asked for a child that is not there: due at once. No effect on one that runs or starts, nor while parked
    /// or stopped.
    pub fn start_now(&mut self, now: Ms) {
        if self.running() || self.starting || self.parked || self.stopped {
            return;
        }
        if self.gave_up {
            self.crashes.clear();
        }
        self.gave_up = false;
        self.restart_at = now;
    }

    /// The game has gone: nothing is restarted from now on.
    pub fn stop(&mut self) {
        self.stopped = true;
        self.restart_at = NEVER;
    }

    pub fn hold(&mut self, on: bool) {
        self.held = on;
    }

    pub fn park(&mut self, on: bool) {
        self.parked = on;
        if on {
            self.restart_at = NEVER;
        }
    }

    pub fn parked(&self) -> bool {
        self.parked
    }

    /// A restart is due at `now` (and not held).
    pub fn due(&self, now: Ms) -> bool {
        !self.stopped
            && !self.gave_up
            && !self.starting
            && !self.running()
            && now >= self.next_deadline()
    }

    pub fn next_deadline(&self) -> Ms {
        if self.held || self.parked {
            NEVER
        } else {
            self.restart_at
        }
    }

    pub fn pid(&self) -> i32 {
        self.pid
    }

    pub fn running(&self) -> bool {
        self.pid > 0
    }

    pub fn is_starting(&self) -> bool {
        self.starting
    }

    pub fn gave_up(&self) -> bool {
        self.gave_up
    }

    pub fn restart_at(&self) -> Ms {
        self.restart_at
    }

    /// The crashes counted in the window ending at `now`.
    #[cfg(test)]
    pub fn crashes_in_window(&self, now: Ms) -> usize {
        let window = self.config.window;
        self.crashes.iter().filter(|at| now - **at < window).count()
    }
}
