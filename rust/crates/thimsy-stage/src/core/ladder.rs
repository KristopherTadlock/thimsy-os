// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The close ladder (docs/linux/overlay.md section 8, "Game ignores the graceful close").
//!
//!   close       Graceful: QUIT on RetroArch's stdin, or SIGTERM to the game's process group (SDL turns it into SDL_QUIT;
//!               ports' scripts and their children get it too).
//!               The grace (3 s, or launch.json's close_grace_ms) later, Term: SIGCONT and SIGTERM to the group (the
//!               session's old quit-game step, for a game that ignored QUIT).
//!               3 s later, Killed: cgroup.kill (SIGKILL to every process of the game's cgroup, helpers that left the
//!               group included), or SIGKILL to the group when the launch has no cgroup.
//!               QUIT is sent again 1 s and 2 s after the first, in Graceful alone: with RetroArch's quit_press_twice on
//!               (its own default) the first press only shows "press again" and quits nothing (CU-AUTOSAVE-OFF-3; Android
//!               repeats its key too).
//!   close save  `close` at a power off with Quick Resume on (CU-AUTOSAVE-OFF-2): RetroArch gets THIMSY_SAVE_ON_QUIT
//!               before the QUIT, so this quit writes the auto state. One that a close asked to end already still gets it,
//!               once. As `close` for every other game.
//!   close now   Close Game / Close App (OA-80): Killed at once. No QUIT, exit key or SIGTERM, so the game does not save.
//!               But a program that writes the end of a finished save only as it ends (launch.json's close_clean: Flycast)
//!               is asked first, as Android's ThimsyCleanClose does (CU-CLOSE58-1): Clean is SIGCONT and SIGTERM to the
//!               group, then the kill once the launch has used no processor time worth a clock tick for 1.5 s, or 6 s after
//!               it was asked, whatever it does. A `close` already under way counts as the asking.
//!   main exit   the game's main process ended by itself: Killed at once, so helpers go with it.
//!
//! While the game is frozen (hold: the session's sleep) none of these waits runs: the program cannot work, so the time
//! does not count and nothing is killed for it. They go on at the thaw.
//!
//! Killed waits 10 s for the cgroup to empty, then GaveUp: the stage logs and exits, and the session's guard 4 takes over
//! (section 8, "Game is unkillable"). The gate in the game's hook is lifted before `close` (nanoplat::GamePause's stopping
//! or abandon, and the hook itself on the overlay's hide); the stage cannot reach the gate, so it never waits for it.

use thimsy_base::process::{SIGCONT, SIGKILL, SIGTERM};

use super::{Act, Acts, Ms, NEVER, retroarch};

#[derive(Clone, Copy)]
pub struct LadderConfig {
    pub grace: Ms,
    pub term: Ms,
    pub unkillable: Ms,
    /// RetroArch: between one QUIT and the next, [`QUITS`] in all
    pub quit_again: Ms,
    /// `close now` asks first (LaunchInfo::close_clean)
    pub clean: bool,
    /// ThimsyCleanClose.IDLE_MS
    pub clean_idle: Ms,
    /// ThimsyCleanClose.MAX_WAIT_MS
    pub clean_total: Ms,
    /// How often the processor time is read, in Clean alone
    pub clean_poll: Ms,
}

impl Default for LadderConfig {
    fn default() -> Self {
        Self {
            grace: 3000,
            term: 3000,
            unkillable: 10000,
            quit_again: 1000,
            clean: false,
            clean_idle: 1500,
            clean_total: 6000,
            clean_poll: 100,
        }
    }
}

/// The processor time that counts as work: one clock tick, what Android's /proc/<pid>/stat can show. A program that only
/// idles in its loop does not reach it at every reading.
pub const WORK_USEC: i64 = 10000;

const QUITS: i32 = 3;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Step {
    Idle,
    Graceful,
    Term,
    Clean,
    Killed,
    GaveUp,
    Done,
}

impl Step {
    pub fn name(self) -> &'static str {
        match self {
            Self::Idle => "idle",
            Self::Graceful => "graceful",
            Self::Term => "term",
            Self::Clean => "clean",
            Self::Killed => "killed",
            Self::GaveUp => "gave-up",
            Self::Done => "done",
        }
    }
}

pub struct Ladder {
    config: LadderConfig,
    retroarch: bool,
    have_cgroup: bool,
    step: Step,
    deadline: Ms,
    /// How many QUITs were sent
    quits: i32,
    /// Graceful: the next one
    quit_again_at: Ms,
    /// THIMSY_SAVE_ON_QUIT was sent
    save_asked: bool,
    /// When the program was first asked to end
    asked_at: Ms,
    /// Clean: when it last did some work
    worked_at: Ms,
    /// Clean: the processor time at worked_at; None: not read yet
    work_mark: Option<i64>,
    /// Frozen, and since when
    held_since: Option<Ms>,
}

impl Ladder {
    /// `retroarch`: the game takes commands on its stdin.
    pub fn new(config: LadderConfig, retroarch: bool, have_cgroup: bool) -> Self {
        Self {
            config,
            retroarch,
            have_cgroup,
            step: Step::Idle,
            deadline: NEVER,
            quits: 0,
            quit_again_at: NEVER,
            save_asked: false,
            asked_at: 0,
            worked_at: 0,
            work_mark: None,
            held_since: None,
        }
    }

    /// `close`: starts the ladder; a close while one runs changes nothing.
    pub fn close(&mut self, now: Ms) -> Acts {
        if self.step != Step::Idle {
            return vec![];
        }
        self.step = Step::Graceful;
        self.asked_at = now;
        self.deadline = now + self.config.grace;
        if self.retroarch {
            self.quits = 1;
            self.quit_again_at = now + self.config.quit_again;
            vec![
                Act::log("close: QUIT on RetroArch's stdin"),
                Act::WriteRa("QUIT".into()),
            ]
        } else {
            vec![
                Act::log("close: SIGTERM to the game's process group"),
                Act::SignalGame(SIGTERM),
            ]
        }
    }

    /// `close save`: the same, and RetroArch writes its auto state at this quit.
    pub fn close_save(&mut self, now: Ms) -> Acts {
        let mut out = vec![];
        let reads = matches!(self.step, Step::Idle | Step::Graceful | Step::Term);
        if self.retroarch && reads && !self.save_asked {
            self.save_asked = true;
            out.push(Act::log(
                "close save: RetroArch writes its auto state at this quit",
            ));
            out.push(Act::WriteRa(retroarch::SAVE_ON_QUIT.into())); // before the QUIT: read in order
        }
        out.extend(self.close(now));
        out
    }

    fn kill(&mut self, now: Ms, why: &str) -> Acts {
        self.step = Step::Killed;
        self.deadline = now + self.config.unkillable;
        if self.have_cgroup {
            vec![Act::log(format!("{why}: cgroup.kill")), Act::CgroupKill]
        } else {
            vec![
                Act::log(format!(
                    "{why}: SIGKILL to the game's process group (no cgroup)"
                )),
                Act::SignalGame(SIGKILL),
            ]
        }
    }

    fn over(&self) -> bool {
        matches!(self.step, Step::Killed | Step::GaveUp | Step::Done)
    }

    /// `close now`: straight to the kill, from any step before it; to Clean for a clean launch, where a second one changes
    /// nothing.
    pub fn close_now(&mut self, now: Ms) -> Acts {
        if self.over() {
            return vec![];
        }
        if !self.clean() {
            return self.kill(now, "close now (Close Game: no QUIT, key or SIGTERM)");
        }
        if self.step == Step::Clean {
            return vec![];
        }
        let asked = self.step != Step::Idle; // `close` sent its SIGTERM already
        if !asked {
            self.asked_at = now;
        }
        if now - self.asked_at >= self.config.clean_total {
            return self.kill(now, "close now: still running after its SIGTERM");
        }
        self.step = Step::Clean;
        self.worked_at = now;
        self.work_mark = None;
        self.deadline = now + self.config.clean_poll;
        let mut out = vec![Act::ReadWork]; // the mark, before the program starts to end
        if asked {
            out.push(Act::log(
                "close now: the game was asked to end already; waited for while it works",
            ));
        } else {
            out.push(Act::log(
                "close now: it writes the end of a save as it ends; SIGCONT and SIGTERM to the group, waited for while \
                 it works",
            ));
            out.push(Act::SignalGame(SIGCONT));
            out.push(Act::SignalGame(SIGTERM));
        }
        out
    }

    /// Clean's reading (Act::ReadWork): the processor time the launch has used, in microseconds; None when it cannot be
    /// read, and then only the total limit ends the wait.
    pub fn work(&mut self, now: Ms, cpu_usec: Option<i64>) -> Acts {
        if self.step != Step::Clean || self.held_since.is_some() {
            return vec![];
        }
        let Some(used) = cpu_usec else {
            self.work_mark = None;
            self.worked_at = now; // nothing says it is idle
            return vec![];
        };
        match self.work_mark {
            None => self.work_mark = Some(used),
            Some(mark) if used - mark >= WORK_USEC => {
                self.work_mark = Some(used);
                self.worked_at = now;
            }
            Some(_) => {}
        }
        if now - self.worked_at >= self.config.clean_idle {
            return self.kill(now, "close now: asked to end, and it does nothing");
        }
        vec![]
    }

    /// The game is frozen (true) or runs again: the waits stand still meanwhile.
    pub fn hold(&mut self, now: Ms, frozen: bool) {
        if frozen {
            self.held_since.get_or_insert(now);
            return;
        }
        let Some(since) = self.held_since.take() else {
            return;
        };
        if !self.waiting() {
            return;
        }
        let stood = now - since;
        self.asked_at += stood;
        self.worked_at += stood;
        self.deadline += stood;
        if self.quit_again_at != NEVER {
            self.quit_again_at += stood;
        }
    }

    /// The game's main process ended: its leftovers are killed at once.
    pub fn main_exited(&mut self, now: Ms) -> Acts {
        if self.over() {
            return vec![];
        }
        if self.have_cgroup {
            return self.kill(now, "the game's main process ended");
        }
        // Nothing to sweep up without a cgroup: the group's other members get the same SIGKILL.
        self.step = Step::Killed;
        self.deadline = NEVER;
        vec![
            Act::log("the game's main process ended; SIGKILL to what is left of its group"),
            Act::SignalGame(SIGKILL),
        ]
    }

    /// The cgroup emptied (or, with no cgroup, the main process ended): the ladder is over.
    pub fn finished(&mut self) {
        self.step = Step::Done;
        self.deadline = NEVER;
    }

    /// A switch's next game: idle again, with its own graceful step and grace.
    pub fn reset(&mut self, retroarch: bool, grace: Ms, clean: bool) {
        self.retroarch = retroarch;
        self.config.grace = grace;
        self.config.clean = clean;
        self.step = Step::Idle;
        self.deadline = NEVER;
        self.quit_again_at = NEVER;
        self.save_asked = false;
    }

    /// From a close to the kill, when the game answers neither step.
    pub fn close_ms(&self) -> Ms {
        self.config.grace + self.config.term
    }

    pub fn on_tick(&mut self, now: Ms) -> Acts {
        if now < self.next_deadline() {
            return vec![];
        }
        match self.step {
            Step::Graceful if now < self.deadline => {
                self.quits += 1;
                self.quit_again_at = if self.quits < QUITS {
                    now + self.config.quit_again
                } else {
                    NEVER
                };
                vec![
                    Act::log("close: still there; QUIT again"),
                    Act::WriteRa("QUIT".into()),
                ]
            }
            Step::Graceful => {
                self.step = Step::Term;
                self.deadline = now + self.config.term;
                vec![
                    Act::log(
                        "close: no exit after the graceful step; SIGCONT and SIGTERM to the group",
                    ),
                    Act::SignalGame(SIGCONT),
                    Act::SignalGame(SIGTERM),
                ]
            }
            Step::Term => self.kill(now, "close: still running after SIGTERM"),
            Step::Clean if now - self.asked_at >= self.config.clean_total => {
                self.kill(now, "close now: still running after its SIGTERM")
            }
            Step::Clean => {
                self.deadline = now + self.config.clean_poll;
                vec![Act::ReadWork]
            }
            Step::Killed => {
                self.step = Step::GaveUp;
                self.deadline = NEVER;
                vec![Act::log(
                    "the game's cgroup did not empty after the kill: giving up (unkillable; the session's guard 4 and \
                     the forced power hold take over)",
                )]
            }
            Step::Idle | Step::GaveUp | Step::Done => {
                self.deadline = NEVER;
                vec![]
            }
        }
    }

    pub fn next_deadline(&self) -> Ms {
        if self.held_since.is_some() && self.waiting() {
            NEVER
        } else if self.step == Step::Graceful {
            self.deadline.min(self.quit_again_at)
        } else {
            self.deadline
        }
    }

    pub fn step(&self) -> Step {
        self.step
    }

    pub fn running(&self) -> bool {
        self.waiting() || self.step == Step::Killed
    }

    /// The program was asked to end and may still be at it.
    pub fn waiting(&self) -> bool {
        matches!(self.step, Step::Graceful | Step::Term | Step::Clean)
    }

    /// `close now` asks the program first.
    pub fn clean(&self) -> bool {
        self.config.clean && !self.retroarch
    }
}
