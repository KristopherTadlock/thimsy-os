// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The long power-button hold (OA-17, FEATURE-GAPS Q-3; DECISIONS.md CU-SESSION-POWER). Written from the decision's
//! text, not from Nano's nano-powerwatch (I5):
//!
//!   held 7 s     an orderly shutdown, whether Nano, a game or nothing is in front: the session sets
//!                sys.thimsy.shutdown_started first, closes the game (the stage's ladder, STAGE-2; SIGCONT and SIGTERM
//!                to the game's group with no stage), syncs and powers off (Session::power).
//!   held 12 s    still no shutdown under way (the orderly one never started, the flag never set): forced, the
//!                power-off asked of init at once, without waiting for the game.
//!   60 s later   a shutdown under way since the hold reached 7 s has not finished (a stuck driver, storage or
//!                service): emergency sync, read-only remount, and power off from the kernel. On a device a guard
//!                process forked when the shutdown is seen under way does it (io/power_off.rs), so a session that is
//!                stuck, or stopped by init before rcK ends, cannot keep it from happening; the session's own deadline
//!                is the second line. A frozen kernel is left to the power chip's long-press cut-off.
//!
//! A shutdown is under way once the session started one (its own flag), Nano started one (sys.gammaos.shutdown_started,
//! which Nano's shutdown writes before it saves and closes a game), or either power verb was taken. The 60 s count from
//! then.
//!
//! The loop gives the key's events (their CLOCK_MONOTONIC stamps) and, at each deadline, the key's state read from the
//! kernel (io/power_off.rs) and whether a shutdown is under way. Nothing is read between deadlines: no added wake-ups
//! while the key is up. The physical state covers a release the session missed; a node whose events the session never
//! sees (one another process grabs) is a Phase 0 check per device (TODO.md, SESSION-POWER), since only thimsy-charge
//! grabs the power key's node, while the charge screen runs (CU-CHARGE-SCREEN-3; Nano never grabs; thimsy-padd grabs
//! only pads). After a resume a hold seen before the suspend is over (CLOCK_MONOTONIC stops while suspended), as
//! nano-powerwatch treats a gap in its clock, unless a shutdown was already under way.

use super::{Ms, NEVER};

/// The orderly shutdown's hold
pub const ORDERLY: Ms = 7000;
/// No shutdown under way by then: forced
pub const FORCED: Ms = 12_000;
/// A shutdown under way this long: power off from the kernel
pub const EMERGENCY: Ms = 60_000;
/// Between the 7 s trigger and a shutdown seen under way only
pub const POLL: Ms = 250;

/// The power key, as the kernel has it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum KeyState {
    Down,
    Up,
    /// No node answered: fake hardware, or no power key node open.
    Unknown,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PowerStep {
    /// The hold reached 7 s and nothing is under way: start the orderly shutdown
    Orderly,
    /// 12 s, still nothing under way, the key held all along: power off at once
    Forced,
    /// A shutdown is under way after the trigger: start the 60 s guard
    Guard,
    /// The guard's time is up and the session still runs: emergency power-off
    Emergency,
}

impl PowerStep {
    pub fn name(self) -> &'static str {
        match self {
            Self::Orderly => "orderly",
            Self::Forced => "forced",
            Self::Guard => "guard",
            Self::Emergency => "emergency",
        }
    }
}

/// What rcK reads to end the device itself and to say how long the shutdown took (CU-SHUTDOWN):
/// "<verb> <asked> <closed>\n", the times (CLOCK_BOOTTIME, ms) as /proc/uptime writes them ("12.34").
pub fn shutdown_line(verb: &str, asked: Ms, closed: Ms) -> String {
    let [asked, closed] =
        [asked, closed].map(|time| format!("{}.{:02}", time / 1000, time % 1000 / 10));
    format!("{verb} {asked} {closed}\n")
}

#[derive(Clone, Copy, Debug, Default)]
enum State {
    #[default]
    Waiting,
    /// A hold that began then reached 7 s.
    Triggered(Ms),
    /// A shutdown has been seen under way since then.
    Underway(Ms),
    /// The emergency was asked for.
    Done(Ms),
}

#[derive(Debug, Default)]
pub struct PowerWatch {
    held_since: Option<Ms>,
    state: State,
    last_tick: Ms,
}

impl PowerWatch {
    /// A KEY_POWER press (`down`) or release from a node the session reads, stamped `at`. Autorepeat is not passed.
    /// Every press starts a hold, also after a release the session missed: a missed release never makes a later short
    /// press look long.
    pub fn on_key(&mut self, down: bool, at: Ms) {
        self.held_since = down.then_some(at);
    }

    /// The device resumed.
    pub fn note_resumed(&mut self, now: Ms) {
        self.last_tick = now;
        // A shutdown under way goes on being watched.
        if self.underway_since().is_none() {
            self.held_since = None;
            self.state = State::Waiting;
        }
    }

    /// Call when now >= next_deadline(). `physical`: the key's state from the kernel; `underway`: a shutdown has
    /// started (any of the three signs above).
    pub fn on_tick(&mut self, now: Ms, physical: KeyState, underway: bool) -> Vec<PowerStep> {
        self.last_tick = now;
        // The kernel's own state: a release the session did not see ends the hold.
        if physical == KeyState::Up {
            self.held_since = None;
        }
        let (state, steps) = match (self.state, self.held_since) {
            (State::Waiting, Some(since)) if now - since >= ORDERLY => {
                if underway {
                    // Nano (or a power verb) started one already: watch it.
                    (State::Underway(now), vec![PowerStep::Guard])
                } else {
                    (State::Triggered(since), vec![PowerStep::Orderly])
                }
            }
            (State::Triggered(_), _) if underway => (State::Underway(now), vec![PowerStep::Guard]),
            (State::Triggered(at), held) if now - at >= FORCED => {
                if held == Some(at) {
                    let steps = vec![PowerStep::Forced, PowerStep::Guard];
                    (State::Underway(now), steps)
                } else {
                    // Let go before then with nothing under way: start over.
                    (State::Waiting, Vec::new())
                }
            }
            (State::Underway(since), _) if now - since >= EMERGENCY => {
                (State::Done(since), vec![PowerStep::Emergency])
            }
            (state, _) => (state, Vec::new()),
        };
        self.state = state;
        steps
    }

    /// [`NEVER`] while the key is up and nothing was triggered.
    pub fn next_deadline(&self) -> Ms {
        match self.state {
            State::Waiting => self.held_since.map_or(NEVER, |since| since + ORDERLY),
            State::Triggered(at) => (self.last_tick + POLL).min(at + FORCED),
            State::Underway(since) => since + EMERGENCY,
            State::Done(_) => NEVER,
        }
    }

    pub fn held(&self) -> bool {
        self.held_since.is_some()
    }

    pub fn triggered(&self) -> bool {
        !matches!(self.state, State::Waiting)
    }

    pub fn underway_since(&self) -> Option<Ms> {
        match self.state {
            State::Underway(since) | State::Done(since) => Some(since),
            State::Waiting | State::Triggered(_) => None,
        }
    }
}
