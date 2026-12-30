// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The end of the device's run: a power-off or a reboot in order, the forced one of a 12 s Power hold, and the
//! emergency when a shutdown does not end (core/power_watch.rs).

use std::cell::Cell;

use thimsy_base::process::{SIGTERM, send_signal};
use thimsy_base::sys::{boot_ms, monotonic_ms, strerror};

use super::children::{Child, End};
use super::{Session, TOOLS_LOG};
use crate::core::module::SpawnSpec;
use crate::core::power_watch::{EMERGENCY, PowerStep, shutdown_line};
use crate::core::{Ms, NEVER};
use crate::io::power_off::{emergency_power_off, start_shutdown_guard};
use crate::io::sys;

/// Set first by every shutdown the session runs (OA-17), before the game is closed.
pub(super) const KEY_SHUTDOWN_STARTED: &str = "sys.thimsy.shutdown_started";
/// Which end it is, for Nano's words: "1" a restart, "0" a power-off. Written before the flag above.
const KEY_SHUTDOWN_RESTART: &str = "sys.thimsy.shutdown_restart";
/// Nano's own flag, which its shutdown sets before it saves and closes a game: a shutdown under way.
const KEY_NANO_SHUTDOWN_STARTED: &str = "sys.gammaos.shutdown_started";
/// The longest the orderly shutdown waits for the game to end: the quit's SIGKILL comes at 3 s.
const GAME_CLOSE_WAIT: Ms = 4000;
const LOOK: Ms = 100;
/// For rcK (CU-SHUTDOWN): "poweroff" or "reboot", and when it was asked for and when nothing was open any more
/// ([`shutdown_line`]). With it rcK ends the device itself, without init's own two waits of 1 s, and says how long each
/// step took. In boot/, root's own folder.
const SHUTDOWN_FILE: &str = "/run/thimsy/boot/shutdown";
/// Fake hardware: where the emergency power-off is recorded instead of done.
const EMERGENCY_MARKER: &str = "/run/thimsy/session/emergency";
/// BusyBox init's signal for a power-off; SIGTERM is its reboot.
const SIGUSR2: i32 = 12;

/// What a shutdown ends in.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(super) enum Goal {
    #[default]
    PowerOff,
    Reboot,
}

impl Goal {
    /// BusyBox's program, and the word for the log
    fn name(self) -> &'static str {
        match self {
            Self::PowerOff => "poweroff",
            Self::Reboot => "reboot",
        }
    }
}

/// The orderly shutdown while it waits for what is open to end
#[derive(Clone, Copy)]
struct Waiting {
    until: Ms,
    look_at: Ms,
}

#[derive(Default)]
pub(super) struct Shutdown {
    goal: Cell<Goal>,
    /// When the first step was taken (boot_ms)
    asked: Cell<Option<Ms>>,
    waiting: Cell<Option<Waiting>>,
    /// BusyBox poweroff or reboot, while it runs
    tool: Cell<Option<i32>>,
    /// The forked 60 s guard (a device only)
    guard: Cell<Option<i32>>,
    emergency_done: Cell<bool>,
}

impl Shutdown {
    pub fn next_deadline(&self) -> Ms {
        self.waiting.get().map_or(NEVER, |w| w.look_at)
    }
}

impl Session {
    /// Every power-off and reboot the session runs (OA-17, CU-SESSION-POWER): the shutdown flag first, then the game
    /// closed ([`Self::close_game`]), with every app parked behind the home closed by its own ladder beside it (Keep
    /// Running; at the home too, where no game is in front), and what a module has to finish waited for
    /// (Module::before_shutdown: an update's commit), then sync and BusyBox poweroff or reboot (init then runs rcK,
    /// which ends the device: SHUTDOWN_FILE). Nothing is started again from the first step on. `why`: when nobody asked
    /// for it in words.
    pub(super) fn shut_down(&self, goal: Goal, why: Option<&str>) {
        let what = goal.name();
        if self.supervisor.borrow().shutting_down() {
            return;
        }
        self.shutdown.asked.set(Some(boot_ms()));
        self.supervisor.borrow_mut().shutdown();
        let restart = if goal == Goal::Reboot { "1" } else { "0" };
        self.set(KEY_SHUTDOWN_RESTART, restart);
        self.set(KEY_SHUTDOWN_STARTED, "1");
        let why = why.map_or(String::new(), |why| format!(" ({why})"));
        self.kmsg(format!("{what} requested{why}"));
        self.shutdown.goal.set(goal);
        let game = self.game_group();
        let mut wait = self.modules.before_shutdown();
        if wait > 0 {
            self.log(format!(
                "a module has something to finish before the {what}"
            ));
        }
        // A launch with no game in front counts too: apps parked behind the home save as they close, and a stage
        // between two games ends its launch.
        if game.is_some() || self.modules.launch_open() {
            self.log(match game {
                Some(game) => format!("closing the game (group {game}) before the {what}"),
                None => format!("closing the open launches before the {what}"),
            });
            wait = wait.max(self.close_game(game));
        }
        if wait > 0 {
            let now = monotonic_ms();
            self.shutdown.waiting.set(Some(Waiting {
                until: now + wait,
                look_at: now + LOOK,
            }));
            return;
        }
        self.finish_shutdown();
    }

    /// The stage's ladder through the modules (STAGE-2, W40-D1), the parked launches' too; with no stage, the game's
    /// process group gets SIGCONT and SIGTERM, and SIGKILL 3 s later. How long the shutdown waits: at most the launch's
    /// close_grace_ms and 4 s, or with no stage GAME_CLOSE_WAIT. It goes on once no launch is open
    /// (ModuleHost::launch_open), not when the game alone has gone: the stage reports how the close ended after that,
    /// and the Launch module writes Quick Resume's record from it at the launch's end (parity-07).
    fn close_game(&self, game: Option<i32>) -> Ms {
        let closing = self.modules.close_game(false);
        if closing.running {
            return closing.wait;
        }
        // No stage closes the running game (a parked launch's wait may still be longer).
        if let Some(game) = game {
            self.supervise(|s| s.quit_game(monotonic_ms(), game));
        }
        closing.wait.max(GAME_CLOSE_WAIT)
    }

    pub(super) fn tick_shutdown(&self, now: Ms) {
        let Some(waiting) = self.shutdown.waiting.get() else {
            return;
        };
        // At each wake: the end of a game is one, so no look is waited out.
        let nothing_open = self.game_group().is_none()
            && !self.modules.launch_open()
            && !self.modules.holds_shutdown();
        if nothing_open {
            self.log("nothing is open any more: going on with the shutdown");
        } else if now >= waiting.until {
            self.log("not everything ended in time: going on with the shutdown");
        } else {
            if now >= waiting.look_at {
                let look_at = now + LOOK;
                self.shutdown
                    .waiting
                    .set(Some(Waiting { look_at, ..waiting }));
            }
            return;
        }
        self.finish_shutdown();
    }

    fn finish_shutdown(&self) {
        self.shutdown.waiting.set(None);
        let what = self.shutdown.goal.get().name();
        let closed = boot_ms();
        self.flush_levels(NEVER); // a level stepped in the last second is kept
        let asked = self.shutdown.asked.get().unwrap_or(closed);
        let _ = self.write_run_file(SHUTDOWN_FILE, shutdown_line(what, asked, closed));
        sys::sync_all(); // the card first: a shutdown that stalls later has lost nothing written so far
        let spec = SpawnSpec {
            log_file: self.path(TOOLS_LOG),
            ..SpawnSpec::new([self.options.tool(what.as_bytes())])
        };
        let tool = self.spawn_child(spec, Child::Tool);
        self.shutdown.tool.set(tool);
        if tool.is_none() {
            self.ask_init_to_end("it did not start");
        }
    }

    pub(super) fn tool_has_ended(&self, pid: i32, end: End) {
        if self.shutdown.tool.get() == Some(pid) {
            self.shutdown.tool.set(None);
            if !end.is_success() {
                self.ask_init_to_end(&end.to_string());
            }
        }
    }

    /// BusyBox's poweroff and reboot only signal init. When the program could not (no memory for it, a card that
    /// stopped answering), the session sends init the same signal: nothing starts again after the shutdown's first
    /// step, so the device would stay up with a black screen.
    fn ask_init_to_end(&self, why: &str) {
        let goal = self.shutdown.goal.get();
        self.kmsg(format!(
            "{} failed ({why}): asking init itself",
            goal.name()
        ));
        if self.options.fake_hw || !self.options.root.is_empty() {
            return;
        }
        let signal = match goal {
            Goal::Reboot => SIGTERM,
            Goal::PowerOff => SIGUSR2,
        };
        if let Err(why) = send_signal(1, signal) {
            self.log(format!("signal init: {}", strerror(why)));
        }
    }

    /// 12 s into a hold and no shutdown under way (OA-17): power off at once, without the game's wait.
    fn force_shutdown(&self) {
        self.supervisor.borrow_mut().shutdown();
        self.set(KEY_SHUTDOWN_RESTART, "0");
        self.set(KEY_SHUTDOWN_STARTED, "1");
        self.kmsg("power held 12 s and no shutdown under way: powering off now");
        self.shutdown.goal.set(Goal::PowerOff);
        self.finish_shutdown();
    }

    /// The session's (it stops restarting things from its first step), its flag, or Nano's (set before Nano saves and
    /// closes a game).
    pub(super) fn shutdown_is_underway(&self) -> bool {
        self.supervisor.borrow().shutting_down()
            || self.is(KEY_SHUTDOWN_STARTED, "1")
            || matches!(&self.get(KEY_NANO_SHUTDOWN_STARTED)[..], b"1" | b"true")
    }

    pub(super) fn on_power_step(&self, step: PowerStep) {
        let fake = self.options.fake_hw;
        match step {
            PowerStep::Orderly => self.shut_down(Goal::PowerOff, Some("power held 7 s")),
            PowerStep::Forced => self.force_shutdown(),
            PowerStep::Guard if fake => self.log(
                "power hold: an emergency power-off follows in 60 s if the shutdown has not ended",
            ),
            PowerStep::Guard => {
                if self.shutdown.guard.get().is_none() {
                    let guard = start_shutdown_guard(EMERGENCY, false).ok();
                    self.shutdown.guard.set(guard);
                    if guard.is_none() {
                        self.log(
                            "cannot fork the shutdown guard: the session's own deadline stays",
                        );
                    }
                }
            }
            PowerStep::Emergency => {
                if self.shutdown.emergency_done.replace(true) {
                    return;
                }
                self.kmsg("a shutdown under way for 60 s has not ended: emergency power-off");
                if fake {
                    let _ = self.write_run_file(EMERGENCY_MARKER, "1\n");
                } else {
                    emergency_power_off(false);
                }
            }
        }
    }
}
