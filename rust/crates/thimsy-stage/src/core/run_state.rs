// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The game's run state (docs/linux/overlay.md section 6, 2A.5): the stage is its only owner.
//!
//! A set of reasons to stop the game:
//!   menu   a raise the user summoned over it (the Quick Menu, Applications, the button map, the power-hold menu): the
//!          hook's gate holds the frame (the overlay closes it), and RetroArch also gets PAUSE_TOGGLE. Never the cgroup
//!          freezer, which would freeze the hook's thread.
//!   clock  the PSP clock's Freeze App Under Clock: held the same way as menu.
//!   sleep  the session's sleep: the cgroup freezer (cgroup.freeze 1), thawed when it is removed.
//!   rescue thimsy-rescue's CPU Quick Menu: held the same way as menu, in a reason of its own, so the overlay's exit (which
//!          drops menu and clock) leaves it, and the rescue's exit drops it.
//!   park   Keep Running: the freezer behind the home.
//!
//! RetroArch (retroarch.rs, OA-73): when menu, clock or rescue is first held, GET_STATUS on stdin; PAUSE_TOGGLE only when it
//! answers PLAYING (a game the player paused stays paused). When the last of them goes, GET_STATUS again; PAUSE_TOGGLE back
//! only when the stage toggled it and it is still PAUSED. A question waits 500 ms for its answer; none counts as "no
//! answer": no toggle at the pause, and at the resume the question is asked again up to 3 times before the stage forgets
//! its toggle. Answers are matched to questions in order, so a late answer to a question that timed out is dropped. While
//! frozen nothing is asked (RetroArch cannot answer); the thaw asks what is still open.
//!
//! A wake from sleep with either overlay open leaves menu in place: the thaw touches only sleep. A close drops menu, clock
//! and rescue with no PAUSE_TOGGLE back (RetroArch quits paused) and thaws.

use super::protocol::Reasons;
use super::retroarch::{self, Status};
use super::{Act, Acts, Ms, NEVER};

#[derive(Clone, Copy)]
pub struct RunStateConfig {
    pub status: Ms,
    pub resume_retries: i32,
}

impl Default for RunStateConfig {
    fn default() -> Self {
        Self {
            status: 500,
            resume_retries: 3,
        }
    }
}

pub struct RunState {
    config: RunStateConfig,
    retroarch: bool,
    reasons: Reasons,
    /// The stage sent PAUSE_TOGGLE and has not toggled back
    toggled: bool,
    /// The held() the last decision was made for
    settled: bool,
    querying: bool,
    query_deadline: Ms,
    /// GET_STATUS questions written
    sent: u64,
    /// Answers read
    answered: u64,
    /// The question being waited for (its number)
    active: u64,
    resume_tries: i32,
    /// PLAYING answers in a row at the resume of a game the stage paused
    playing_answers: i32,
}

impl RunState {
    pub fn new(config: RunStateConfig, retroarch: bool) -> Self {
        Self {
            config,
            retroarch,
            reasons: Reasons::NONE,
            toggled: false,
            settled: false,
            querying: false,
            query_deadline: NEVER,
            sent: 0,
            answered: 0,
            active: 0,
            resume_tries: 0,
            playing_answers: 0,
        }
    }

    fn stop_asking(&mut self) {
        self.querying = false;
        self.query_deadline = NEVER;
    }

    pub fn add(&mut self, now: Ms, reason: Reasons) -> Acts {
        let mut out = vec![];
        let (was_frozen, was_held) = (self.frozen(), self.held());
        self.reasons = self.reasons.with(reason);
        if self.frozen() && !was_frozen {
            out.push(Act::log(if reason.any(Reasons::PARK) {
                "run state: park, the game's cgroup is frozen"
            } else {
                "run state: sleep, the game's cgroup is frozen"
            }));
            out.push(Act::CgroupFreeze(true));
            self.stop_asking(); // a frozen RetroArch cannot answer: the question is asked again at the thaw
        }
        if self.held() && !was_held {
            out.push(Act::log(format!(
                "run state: {}, the game is held",
                reason.only(Reasons::HOLDS)
            )));
        }
        out.extend(self.evaluate(now));
        out
    }

    pub fn remove(&mut self, now: Ms, reason: Reasons) -> Acts {
        let mut out = vec![];
        let (was_frozen, was_held) = (self.frozen(), self.held());
        self.reasons = self.reasons.without(reason);
        if was_frozen && !self.frozen() {
            out.push(Act::log("run state: thawed"));
            out.push(Act::CgroupFreeze(false));
        }
        if was_held && !self.held() {
            out.push(Act::log("run state: no longer held"));
        }
        self.resume_tries = 0;
        out.extend(self.evaluate(now));
        out
    }

    /// A close: menu, clock and rescue dropped with no PAUSE_TOGGLE back; `thaw`: also leave the freezer.
    pub fn drop_holds(&mut self, thaw: bool) -> Acts {
        let mut out = vec![];
        if self.held() {
            out.push(Act::log(
                "run state: holds dropped for the close (no PAUSE_TOGGLE back)",
            ));
        }
        self.reasons = self.reasons.without(Reasons::HOLDS);
        self.toggled = false;
        self.settled = false;
        self.stop_asking();
        if thaw && self.frozen() {
            self.reasons = self.reasons.without(Reasons::FREEZERS);
            out.push(Act::log("run state: thawed for the close"));
            out.push(Act::CgroupFreeze(false));
        }
        out
    }

    fn evaluate(&mut self, now: Ms) -> Acts {
        if !self.retroarch || self.frozen() || self.querying {
            return vec![];
        }
        let want = self.held();
        if want == self.settled {
            return vec![];
        }
        if !want && !self.toggled {
            // Nothing of the stage's to undo.
            self.settled = false;
            return vec![];
        }
        self.querying = true;
        self.sent += 1;
        self.active = self.sent;
        self.query_deadline = now + self.config.status;
        vec![Act::WriteRa("GET_STATUS".into())]
    }

    fn decide(&mut self, status: Status) -> Acts {
        let mut out = vec![];
        let want = self.held();
        let name = status.name();
        if want && !self.toggled {
            if retroarch::toggle_at_pause(status) {
                out.push(Act::log(format!("RetroArch {name}: PAUSE_TOGGLE")));
                out.push(Act::WriteRa("PAUSE_TOGGLE".into()));
                self.toggled = true;
            } else {
                out.push(Act::log(format!("RetroArch {name}: not toggled")));
            }
        } else if !want && self.toggled {
            if retroarch::toggle_at_resume(true, status) {
                out.push(Act::log("RetroArch PAUSED by the stage: PAUSE_TOGGLE back"));
                out.push(Act::WriteRa("PAUSE_TOGGLE".into()));
            } else {
                out.push(Act::log(format!(
                    "RetroArch {name} at the resume: not toggled back (the player changed it)"
                )));
            }
            self.toggled = false;
        }
        self.settled = want;
        out
    }

    /// A GET_STATUS answer from RetroArch's stdout.
    pub fn ra_status(&mut self, now: Ms, status: Status) -> Acts {
        self.answered += 1;
        if !self.querying || self.answered != self.active {
            return vec![]; // a late answer to an older question
        }
        self.stop_asking();
        self.resume_tries = 0;
        if !self.held() && self.toggled && status == Status::Playing {
            self.playing_answers += 1;
            if self.playing_answers < retroarch::PLAYING_ANSWERS {
                // It may not have acted on the stage's PAUSE_TOGGLE yet: asked again.
                return self.evaluate(now);
            }
        }
        self.playing_answers = 0;
        let mut out = self.decide(status);
        out.extend(self.evaluate(now));
        out
    }

    pub fn on_tick(&mut self, now: Ms) -> Acts {
        if !self.querying || now < self.query_deadline {
            return vec![];
        }
        self.stop_asking();
        let mut out = vec![];
        if !self.held() && self.toggled {
            self.resume_tries += 1;
            if self.resume_tries < self.config.resume_retries {
                // RetroArch may be busy (loading, or still behind the gate): ask again rather than leave it paused.
                out.push(Act::log(
                    "RetroArch did not answer GET_STATUS at the resume; asking again",
                ));
                out.extend(self.evaluate(now));
                return out;
            }
        }
        self.resume_tries = 0;
        out.push(Act::log(
            "RetroArch did not answer GET_STATUS within the wait",
        ));
        out.extend(self.decide(Status::NoAnswer));
        out.extend(self.evaluate(now));
        out
    }

    /// A switch's next game: its own RetroArch-ness; holds and toggle state do not leak. Sleep stays (the freezer is the
    /// cgroup's, and a sleep in Between must still thaw the new game).
    pub fn reset_for_next(&mut self, retroarch: bool) {
        let reasons = self.reasons.only(Reasons::SLEEP);
        *self = Self {
            reasons,
            ..Self::new(self.config, retroarch)
        };
    }

    pub fn next_deadline(&self) -> Ms {
        self.query_deadline
    }

    pub fn reasons(&self) -> Reasons {
        self.reasons
    }

    pub fn held(&self) -> bool {
        self.reasons.any(Reasons::HOLDS)
    }

    pub fn frozen(&self) -> bool {
        self.reasons.any(Reasons::FREEZERS)
    }

    pub fn ra_toggled(&self) -> bool {
        self.toggled
    }

    #[cfg(test)]
    pub fn querying(&self) -> bool {
        self.querying
    }
}
