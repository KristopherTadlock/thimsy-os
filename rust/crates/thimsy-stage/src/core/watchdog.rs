// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The stage's half of the heartbeat watch (docs/linux/overlay.md section 8, guard 2).
//!
//! While the menu is shown the overlay sends `heartbeat` on stage.sock every 500 ms; the first one arms the watch, and
//! `heartbeat off` (the menu hidden) disarms it. The timeout (2 s) without one while armed fires it: the stage removes the
//! overlay's reasons (RetroArch gets its PAUSE_TOGGLE back), kills the overlay, which drops its intercept lease with its
//! tap connection, and starts it again parked. While the session's sleep holds the game the watch does not fire at all
//! (the overlay idles with the panel off), and the thaw restarts it from zero, so a wake with the menu open never fires
//! it. A park's wait holds it the same way: refused, the watch goes on from zero; done, the stage disarms it.

use super::{Ms, NEVER};

pub struct Watchdog {
    timeout: Ms,
    armed: bool,
    asleep: bool,
    held: bool,
    last: Ms,
}

impl Watchdog {
    pub fn new(timeout: Ms) -> Self {
        Self {
            timeout,
            armed: false,
            asleep: false,
            held: false,
            last: 0,
        }
    }

    pub fn beat(&mut self, now: Ms) {
        self.armed = true;
        self.last = now;
    }

    pub fn disarm(&mut self) {
        self.armed = false;
    }

    /// The session's sleep: no firing while asleep; the wake counts as a fresh beat.
    pub fn set_asleep(&mut self, asleep: bool, now: Ms) {
        self.asleep = asleep;
        if !asleep {
            self.last = now;
        }
    }

    /// A park is awaited: no firing meanwhile, and its end counts as a fresh beat.
    pub fn hold(&mut self, on: bool, now: Ms) {
        self.held = on;
        if !on {
            self.last = now;
        }
    }

    pub fn armed(&self) -> bool {
        self.armed
    }

    pub fn due(&self, now: Ms) -> bool {
        now >= self.next_deadline()
    }

    pub fn next_deadline(&self) -> Ms {
        if self.armed && !self.asleep && !self.held {
            self.last + self.timeout
        } else {
            NEVER
        }
    }
}
