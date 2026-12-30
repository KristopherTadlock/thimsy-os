// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! How a launch ends: its stage's and its game's exits, the session's kill, the clean-up; and what a sleep and a
//! power-off ask of its stage.

use nano_rules::auto_state;
use thimsy_base::process::{SIGCONT, SIGKILL, SIGTERM, Status, send_signal};
use thimsy_base::show;
use thimsy_base::sys::{ESRCH, POLLIN, PollFd, monotonic_ms, poll_fds};

use super::channel::*;
use super::*;
use crate::core::launch_end::{END_LOG_BYTES, END_LOG_LINES, GAME_CLOSING_KEY, last_lines};
use crate::io::proc::{cmdline, log_since};
use crate::io::sys::has_ended;

/// Quick Resume (parity-07): the user's switch (on unless "0"), Nano's prime, and the record that its state was saved
/// at the power off (nano_rules::auto_state::SAVED_RECORD)
const QUICK_RESUME_KEY: &str = "persist.gammaos.nano.quick_resume";
pub const PRIME_KEY: &str = "persist.gammaos.nano.qr_prepared";
pub const SAVED_KEY: &str = "persist.thimsy.qr.closed";
/// "1" for a RetroArch launch with Quick Resume on (nano/platform/linux/Launcher.cpp), "0" otherwise: only then does a
/// power off ask for a state ([`CLOSE_SAVE`]) and record it.
pub const AUTOSAVE_KEY: &str = "sys.thimsy.launch.autosave";

/// overlay.md 6: the stage's answer to freeze or thaw
const SLEEP_ANSWER_MS: Ms = 500;
/// The longest that a sleep waits for a switch's next game: the stage's own timer
const NEXT_GAME_MS: Ms = 20_000;
/// The stage's last word on a launch it is to end: its game has gone (it kills what is left in the cgroup and gives up
/// on that after 10 s). A stage that hangs would leave the screen black for good, so the session ends the launch then.
pub const STAGE_END_MS: Ms = 20_000;
/// While a launch's processes die
pub(super) const REAP_POLL_MS: Ms = 100;
/// After [`REAP_WARN_MS`]
const REAP_SLOW_POLL_MS: Ms = 1000;
/// overlay.md 8: an unkillable game
const REAP_WARN_MS: Ms = 10_000;

/// thimsy-stage's ladder (core/ladder.rs) after its grace, which is the launch's close_grace_ms: SIGTERM, then
/// cgroup.kill
const STAGE_TERM_MS: Ms = 3000;
/// For the cgroup to empty; all of the wait after "close now"
pub const STAGE_KILL_MS: Ms = 1000;

/// How long a power-off waits once the stage has the close.
pub const fn stage_close_wait(grace: Ms) -> Ms {
    grace + STAGE_TERM_MS + STAGE_KILL_MS
}

/// Where the session gives up on a ladder: that wait and a margin.
///   - Keep Running: a replace waits this long for the parked launch's ladder, then kills what is left and starts the
///     new launch.
///   - `next:park`: the running launch's park comes within the stage's 500 ms, its close (when the freeze failed)
///     within the ladder; past this the launch that waited is dropped.
pub const fn close_limit(grace: Ms) -> Ms {
    stage_close_wait(grace) + 3000
}

/// The stage's answer to a freeze or a thaw
#[derive(Clone, Copy, PartialEq, Eq)]
enum Answered {
    Done,
    Failed,
    Nothing,
}

/// Waits for the channel to have something to read; false at the end of the time.
fn readable(channel: RawFd, wait: Ms) -> bool {
    let mut fds = [PollFd {
        fd: channel,
        events: POLLIN,
        revents: 0,
    }];
    poll_fds(&mut fds, wait as i32).is_ok_and(|n| n > 0)
}

/// The stage is nano's and the game is not, so the stage may not signal it: it asks for the signal here. The process is
/// always the one that this module started and has not reaped, never one the message names, so the request can reach
/// nothing else.
pub(super) fn signal_game(ctx: &Context, a: &Active, signal: c_int) {
    let Some(game) = a.game else {
        let name = match signal {
            SIGTERM => "Terminated",
            SIGCONT => "Continued",
            _ => "Killed",
        };
        return ctx.log(format!("the stage asked for {name}, but no game runs"));
    };
    if send_signal(-game, signal) == Err(ESRCH) {
        let _ = send_signal(game, signal);
    }
}

/// Closes the session's end of a launch's channel.
pub(super) fn hang_up(ctx: &Context, a: &mut Active) {
    if let Some(channel) = a.channel.take() {
        ctx.unwatch_fd(channel.as_raw_fd());
    }
}

impl Launch {
    // ---- What its stage says ----

    pub(super) fn read_channel(&mut self, ctx: &Context) {
        for _ in 0..PACKETS_AT_ONCE {
            let Some(end) = self.active.end() else { return };
            match receive(end) {
                Err(e) if is_dry(&e) => return,
                Ok(Some(packet)) => self.on_packet(ctx, packet),
                _ => return self.stage_hung_up(ctx),
            }
        }
    }

    /// Reads and handles every packet still queued on the channel, without waiting.
    fn drain_channel(&mut self, ctx: &Context) {
        while let Some(end) = self.active.end()
            && let Ok(Some(packet)) = receive(end)
        {
            self.on_packet(ctx, packet);
        }
    }

    fn stage_hung_up(&mut self, ctx: &Context) {
        ctx.log("the stage closed the launch channel");
        hang_up(ctx, &mut self.active);
    }

    /// The descriptors that come with a packet close with it.
    fn on_packet(&mut self, ctx: &Context, packet: Packet) {
        match parse_message(&packet.text) {
            Ok(message) => self.on_message(ctx, message, packet),
            Err(why) => ctx.log(format!("the stage sent a bad message: {why}")),
        }
    }

    fn on_message(&mut self, ctx: &Context, message: FromStage, packet: Packet) {
        let a = &mut self.active;
        match message {
            FromStage::Hello(CHANNEL_VERSION) => {}
            FromStage::Hello(version) => ctx.log(format!(
                "the stage speaks launch channel version {version}, the session {CHANNEL_VERSION}"
            )),
            FromStage::Spawn(named) => self.on_spawn(ctx, &named, packet.fds),
            FromStage::Between => self.on_between(ctx),
            FromStage::NextFailed(why) => self.on_next_failed(ctx, &why),
            FromStage::Signal(signal) => {
                // Not when it had ended already: the stage's kill of what is left of the game.
                if signal != SIGCONT && !a.game.is_some_and(has_ended) {
                    a.end.asked = true;
                }
                signal_game(ctx, a, signal);
            }
            FromStage::Closed { how, saved } => {
                a.state_saved = saved;
                let saved = if saved { ", its state saved" } else { "" };
                ctx.log(format!("the stage closed the game: {how}{saved}"));
            }
            FromStage::Frozen
            | FromStage::FreezeFailed(_)
            | FromStage::Thawed
            | FromStage::ThawFailed(_) => ctx.log(format!(
                "a late answer from the stage: {}",
                show(&packet.text)
            )),
            FromStage::Parked => self.park(ctx),
            FromStage::Unparked => ctx.log(format!(
                "launch {} is thawed and back on the screen",
                a.n
            )),
            FromStage::UnparkFailed(why) => {
                // The stage could not thaw it: it cannot come back, so it is closed (its ladder thaws).
                ctx.kmsg(format!(
                    "launch {} could not be thawed ({why}): it is closed",
                    a.n
                ));
                self.close_active(ctx, "unpark failed");
            }
        }
    }

    // ---- The ends of its programs ----

    pub(super) fn stage_exited(&mut self, ctx: &Context, pid: i32, how: Status) {
        if self.active.stage != Some(pid) {
            if let Some(i) = self.parked.iter().position(|p| p.stage == Some(pid)) {
                self.parked_stage_exited(ctx, i, pid, how);
            }
            return;
        }
        self.active.stage = None;
        if get(ctx, STAGE_PID_KEY) == pid.to_string().as_bytes() {
            set(ctx, STAGE_PID_KEY, "");
        }
        let ended = how_ended(how);
        ctx.log(format!("thimsy-stage {pid} ended ({ended})"));
        // What the stage sent before it exited and is still queued (its `closed <how>`, parity-07): the channel's
        // readiness and the stage's SIGCHLD come from one epoll_wait in no set order.
        let n = self.active.n;
        self.drain_channel(ctx);
        if self.phase == Phase::Idle || self.active.n != n {
            return; // never parked by it: park keeps nothing without a stage
        }
        match how {
            Status::Exited(4) => self.active.switch_failed = true,
            Status::Exited(5) => self.active.end.never_drew = true,
            _ => {}
        }
        self.answer_next(ctx, "error:the stage ended");
        hang_up(ctx, &mut self.active);
        if self.phase == Phase::Ending {
            self.check_ended(ctx);
        } else {
            self.end_launch(ctx, "the stage ended");
        }
    }

    /// A parked launch's stage: its launch ends without Nano starting again (Nano runs).
    fn parked_stage_exited(&mut self, ctx: &Context, i: usize, pid: i32, how: Status) {
        let p = &mut self.parked[i];
        p.stage = None;
        let (n, ended) = (p.n, how_ended(how));
        ctx.log(format!(
            "parked launch {n}'s thimsy-stage {pid} ended ({ended})"
        ));
        hang_up(ctx, p);
        // A frozen game with no stage left would stay frozen for ever: it goes with its stage.
        let p = &self.parked[i];
        if p.game.is_some() || p.cgroup && self.populated(&self.tree.launch_dir(n)) {
            self.kill_parked(ctx, i, "its stage ended");
        }
        self.check_parked(ctx);
    }

    pub(super) fn game_exited(&mut self, ctx: &Context, pid: i32, how: Status) {
        if self.active.game != Some(pid) {
            if let Some(i) = self.parked.iter().position(|p| p.game == Some(pid)) {
                self.parked_game_exited(ctx, i, pid, how);
            }
            return;
        }
        let a = &mut self.active;
        a.game = None;
        a.end.status = Some(how);
        a.end.ran = ctx.now() - a.game_since;
        // The session ended the launch, unless that was the stage's word that this program had ended.
        if self.phase == Phase::Ending && !a.end.never_drew || get(ctx, GAME_CLOSING_KEY) == b"1" {
            a.end.asked = true;
        }
        if get(ctx, GAME_PID_KEY) == pid.to_string().as_bytes() {
            set(ctx, GAME_PID_KEY, "");
        }
        let ended = how_ended(how);
        ctx.log(format!("the game {pid} ended ({ended})"));
        // Before the stage knows: what it shows between two games, and the next game, light the panel by a plain mode
        // set. Not while another process of the game's may still draw.
        let n = self.active.n;
        if !(self.active.cgroup && self.populated(&self.tree.game_dir(n))) {
            self.upright_planes(ctx);
        }
        self.active.say(exited_message(pid, how));
        if self.phase == Phase::Ending {
            self.check_ended(ctx);
        } else if !self.active.with_stage {
            self.end_launch(ctx, "the game ended");
        } else if self.phase == Phase::Running {
            // The stage ends the launch: it kills the game's cgroup and exits, or says `between`.
            ctx.set_timer_in(TIMER_STAGE, STAGE_END_MS);
        }
    }

    fn parked_game_exited(&mut self, ctx: &Context, i: usize, pid: i32, how: Status) {
        let p = &mut self.parked[i];
        p.game = None;
        let (n, ended) = (p.n, how_ended(how));
        ctx.log(format!("parked launch {n}'s game {pid} ended ({ended})"));
        // Its stage sees the cgroup empty and exits; the launch is reaped then. Until it has, there is nothing to bring
        // back: a launch of the app waits for the end and starts it anew.
        p.say(exited_message(pid, how));
        if !std::mem::replace(&mut p.closing, true) {
            self.publish_parked(ctx);
        }
        self.check_parked(ctx);
    }

    // ---- The session's own end of a launch ----

    /// Whether a process is in a cgroup or below it. One that cannot be read has gone.
    pub(super) fn populated(&self, cgroup: &[u8]) -> bool {
        let events = self.tree.events(cgroup);
        events.is_some_and(|events| events.populated)
    }

    /// Kills everything in a launch (cgroup.kill, else the groups by SIGKILL).
    pub(super) fn kill(&self, ctx: &Context, a: &Active) {
        let n = a.n;
        if a.cgroup {
            match self.tree.kill(&self.tree.launch_dir(n)) {
                Ok(()) => {
                    ctx.log(format!("cgroup.kill on launch-{n}"));
                    if !ctx.fake_hw() {
                        return; // the fake tree kills nothing: the groups below do
                    }
                }
                Err(why) => {
                    // Before 5.14 there is no cgroup.kill: each process that the cgroups list. A frozen process takes
                    // SIGKILL too.
                    ctx.log(format!(
                        "cgroup.kill: {why}; killing the launch's processes one by one"
                    ));
                    self.kill_each(n);
                }
            }
        }
        // The groups too (each was started in its own session); a no-op when they are gone.
        for pid in [a.game, a.stage].into_iter().flatten() {
            let _ = send_signal(-pid, SIGKILL);
        }
    }

    pub(super) fn kill_each(&self, n: i32) {
        let tree = &self.tree;
        for cgroup in [tree.game_dir(n), tree.stage_dir(n), tree.launch_dir(n)] {
            for pid in tree.procs(&cgroup) {
                let _ = send_signal(pid, SIGKILL);
            }
        }
    }

    pub(super) fn end_launch(&mut self, ctx: &Context, why: &str) {
        if !matches!(
            self.phase,
            Phase::Starting | Phase::Running | Phase::Between | Phase::StartingNext
        ) {
            return;
        }
        ctx.log(format!("launch {} ends: {why}", self.active.n));
        // Its game never ran and Nano has long gone, so the home says it did not start. Not for a power-off.
        if self.phase == Phase::Starting && get(ctx, SHUTDOWN_KEY) != b"1" {
            self.active.switch_failed = true;
        }
        self.phase = Phase::Ending;
        ctx.cancel_timer(TIMER_SPAWN_WAIT);
        ctx.cancel_timer(TIMER_STAGE);
        let error = format!("error:{why}");
        self.answer(ctx, &error); // only when the stage ended before the request was answered
        self.answer_next(ctx, &error);
        self.kill(ctx, &self.active);
        self.active.ending_since = ctx.now();
        self.check_ended(ctx);
    }

    pub(super) fn check_ended(&mut self, ctx: &Context) {
        if self.phase != Phase::Ending {
            return;
        }
        let a = &self.active;
        // A cgroup that cannot be read has gone (as in check_parked): Nano does not wait for it for ever.
        let cgroup = a.cgroup.then(|| self.tree.launch_dir(a.n));
        if a.game.is_none() && a.stage.is_none() && !cgroup.is_some_and(|c| self.populated(&c)) {
            ctx.cancel_timer(TIMER_REAP);
            return self.finish_launch(ctx);
        }
        let slow = ctx.now() - a.ending_since >= REAP_WARN_MS;
        if slow && !a.warned_slow {
            self.active.warned_slow = true;
            // overlay.md 8, "Game is unkillable": the home waits for the game's file of the card to close; OA-17's
            // forced reboot (the long power hold) is the way out.
            ctx.kmsg(format!(
                "launch {} still has processes after 10 s:{}; Nano waits for them",
                self.active.n,
                self.processes_left()
            ));
            self.kill(ctx, &self.active);
        }
        let again = if slow { REAP_SLOW_POLL_MS } else { REAP_POLL_MS };
        ctx.set_timer_in(TIMER_REAP, again);
    }

    /// " 123 (/usr/bin/game --full) 124 (...)", for the log
    fn processes_left(&self) -> String {
        let (tree, n) = (&self.tree, self.active.n);
        let cgroups = match self.active.cgroup {
            true => vec![tree.game_dir(n), tree.stage_dir(n)],
            false => Vec::new(),
        };
        let pids = cgroups.iter().flat_map(|cgroup| tree.procs(cgroup));
        let left: String = pids
            .map(|pid| format!(" {pid} ({})", show(&cmdline(pid, b""))))
            .collect();
        if left.is_empty() {
            " (unknown)".into()
        } else {
            left
        }
    }

    fn finish_launch(&mut self, ctx: &Context) {
        hang_up(ctx, &mut self.active);
        self.give_card_back(ctx); // every process is gone now
        self.drop_cgroup(ctx, self.active.n, self.active.cgroup);
        self.clear_keys(ctx);
        let then = self.then.take();
        if then.is_none() {
            self.record_quick_resume(ctx); // a switch's next game keeps the prime its launch set
        }
        ctx.kmsg(format!("launch {} ended", self.active.n));
        log_end(ctx, &self.active);
        let damaged = self.active.drop_programs(ctx);
        let ended = self.take_active();
        // A program that could not be mounted, or proved damaged as it ran: the user has to know which. Not at a
        // power-off, where nobody reads it before the next start.
        let trouble = ended.trouble.as_ref().or(damaged.as_ref());
        let trouble = trouble.filter(|_| get(ctx, SHUTDOWN_KEY) != b"1");
        self.update_ports(ctx);
        if let Some(then) = then {
            return self.start_then(ctx, then);
        }
        // A failed switch started nothing: what it was for is Nano's word. A program that ended is what it is.
        if let Some(trouble) = trouble {
            launch_failed_notice(ctx, trouble.as_bytes());
        } else if ended.switch_failed {
            launch_failed_notice(ctx, &failed_kind(ctx, &ended.spec.kind));
        } else if ended.end.did_not_start() {
            launch_failed_notice(ctx, &ended.spec.kind);
        }
        clear(ctx, LAUNCH_NEXT_KIND_KEY);
        self.nano_back(ctx);
    }

    /// What a program left on the card is put right, and the launch's lease goes back.
    pub(super) fn give_card_back(&mut self, ctx: &Context) {
        if self.active.lease.is_none() {
            self.upright_planes(ctx); // with a lease, release_lease does it
        }
        self.release_lease(ctx);
    }

    /// Quick Resume (parity-07; CU-AUTOSAVE-OFF-2): whether this launch's game is saved at a power off. RetroArch's own
    /// Auto Save State is off by default, so close_all asks for the state, and only then.
    fn saves_at_power_off(ctx: &Context) -> bool {
        let launched_with = get(ctx, AUTOSAVE_KEY) == b"1";
        auto_state::save_at_power_off(launched_with, get(ctx, QUICK_RESUME_KEY) != b"0")
    }

    /// Quick Resume (parity-07): Android's RootWindowContainer rule. A normal exit disarms the prime; a shutdown close
    /// that did not save disarms it too, so no older state is resumed. It saved only when RetroArch said so (the
    /// stage's `closed <how> saved`): then the prime stays armed and the record says its state was saved. Before Nano
    /// is back, so the home that starts next never sees a stale prime.
    fn record_quick_resume(&self, ctx: &Context) {
        let shutdown = get(ctx, SHUTDOWN_KEY) == b"1";
        if shutdown && self.active.state_saved && Self::saves_at_power_off(ctx) {
            set(ctx, SAVED_KEY, auto_state::SAVED_RECORD);
            ctx.log("Quick Resume: the close saved the game; the prime stays armed");
        } else {
            set(ctx, PRIME_KEY, "0");
        }
        clear(ctx, AUTOSAVE_KEY);
    }

    // ---- A power-off or reboot ----

    /// The session closes everything. The game in front, by its stage's close ladder (STAGE-2, W40-D1): only when a
    /// stage runs it and its channel is open; otherwise the session signals the game itself. And, Keep Running (section
    /// 7), every parked launch by its own ladder beside it, so the wait is the longest ladder's; `close` thaws it
    /// first.
    pub(super) fn close_all(&mut self, ctx: &Context, now: bool) -> Closing {
        let mut closing = Closing::default();
        let wait_for = |closing: &mut Closing, spec: &Spec| {
            let wait = match now {
                true => STAGE_KILL_MS,
                false => stage_close_wait(spec.close_grace),
            };
            closing.wait = closing.wait.max(wait);
        };
        self.then = None; // nothing starts after this
        // Nano has not gone yet: the launch it asked for does not start, and an app on its way back to the screen
        // closes with the other parked ones.
        if self.phase == Phase::WaitingForNano {
            self.drop_waiting(ctx, "the session closes everything");
        }
        if matches!(self.phase, Phase::WaitingForReplace | Phase::WaitingForFiles) {
            // The launch that waits for a parked one's ladder, or for its files, does not start any more; the ladder
            // goes on.
            self.answer(ctx, "error:the session closes everything");
            ctx.cancel_timer(TIMER_REPLACE);
            self.take_active();
            self.nano_back(ctx);
        }
        let mut closed = 0;
        for i in 0..self.parked.len() {
            wait_for(&mut closing, &self.parked[i].spec);
            // One that closes already (a launch replaces it, or Nano asked) is only waited for: it may be saving.
            if self.parked[i].closing && !now {
                continue;
            }
            let why = match now {
                true => "the session closes everything now",
                false => "power-off or reboot",
            };
            self.close_parked(ctx, i, now, why);
            closed += 1;
        }
        if closed > 0 {
            ctx.log(format!("power: closing {closed} parked launch(es)"));
        }
        if !matches!(
            self.phase,
            Phase::Starting | Phase::Running | Phase::Between | Phase::StartingNext
        ) {
            return closing;
        }
        let a = &mut self.active;
        a.end.asked = true;
        if a.stage.is_none() || a.channel.is_none() {
            return closing;
        }
        let verb = match now {
            true => CLOSE_NOW,
            false if Self::saves_at_power_off(ctx) => CLOSE_SAVE,
            false => CLOSE,
        };
        if !a.say(verb) {
            ctx.log(format!(
                "the launch channel took no \"{verb}\": the session closes the game itself"
            ));
            return closing;
        }
        closing.running = true;
        ctx.log(format!("asked the stage to {verb} launch {}", a.n));
        wait_for(&mut closing, &a.spec);
        if self.phase == Phase::StartingNext
            && let Some(next) = &a.next
        {
            wait_for(&mut closing, next); // the stage may have the next game already
        }
        closing
    }

    // ---- A sleep ----

    /// Before the game's SIGSTOP: the stage freezes the game, or the session does when it does not.
    pub(super) fn freeze(&mut self, ctx: &Context) {
        self.await_next_game(ctx);
        if !matches!(self.phase, Phase::Starting | Phase::Running) {
            return;
        }
        let game = self.game_cgroup();
        self.active.frozen_here = false;
        self.active.silent_at_freeze = false;
        if self.active.say("freeze sleep") {
            let answered = self.sleep_answer(ctx, |message| match message {
                FromStage::Frozen => Some(Answered::Done),
                FromStage::FreezeFailed(_) => Some(Answered::Failed),
                _ => None,
            });
            match answered {
                Answered::Done => return,
                Answered::Failed => {
                    ctx.log("the stage could not freeze the game: the session does");
                }
                Answered::Nothing => {
                    ctx.log("the stage did not answer freeze sleep in 500 ms: the session freezes the game");
                }
            }
            self.active.silent_at_freeze = answered == Answered::Nothing;
        }
        if let Some(game) = game.filter(|_| self.active.game_spawned) {
            match self.tree.freeze(&game, true) {
                Ok(()) => self.active.frozen_here = true,
                Err(why) => ctx.log(format!("freezing the game's cgroup: {why}")),
            }
        }
    }

    /// After the wake
    pub(super) fn thaw(&mut self, ctx: &Context) {
        self.await_next_game(ctx);
        // The old game may have gone while its freeze was answered (`between` before `frozen sleep`): the stage then
        // holds the sleep's reason for the next game, so a wake between two games thaws too.
        if !matches!(self.phase, Phase::Starting | Phase::Running | Phase::Between) {
            return;
        }
        let game = self.game_cgroup();
        if std::mem::take(&mut self.active.frozen_here) {
            self.thaw_here(ctx, game.as_deref());
        }
        if self.active.say("thaw sleep") {
            let answered = self.sleep_answer(ctx, |message| match message {
                FromStage::Thawed => Some(Answered::Done),
                FromStage::ThawFailed(_) => Some(Answered::Failed),
                _ => None,
            });
            // Failed or unanswered in 500 ms: the session thaws the cgroup itself (harmless if the stage thaws it
            // later), so a stuck stage does not keep the game frozen after the wake.
            if answered != Answered::Done && self.active.game_spawned {
                self.thaw_here(ctx, game.as_deref());
            }
            if answered == Answered::Nothing && self.active.silent_at_freeze {
                // overlay.md 6 and 8, guard 4: a stage that answers neither is hung.
                ctx.kmsg(format!(
                    "the stage answered neither freeze nor thaw: ending launch {}",
                    self.active.n
                ));
                self.kill(ctx, &self.active);
            }
        }
        self.active.silent_at_freeze = false;
    }

    /// The active launch's game's, when it has one. Read before the stage is asked: a park may put another launch in
    /// front.
    fn game_cgroup(&self) -> Option<Vec<u8>> {
        let a = &self.active;
        a.cgroup.then(|| self.tree.game_dir(a.n))
    }

    fn thaw_here(&self, ctx: &Context, game: Option<&[u8]>) {
        if let Some(Err(why)) = game.map(|game| self.tree.freeze(game, false)) {
            ctx.log(format!("thawing the game's cgroup: {why}"));
        }
    }

    /// A switch's next game was asked of the stage: its spawn is on the way, so the sleep waits for it (or for the
    /// launch's end; 20 s at most, the stage's own timer) and then freezes the new game as any other. Between two
    /// games, before Nano asked, nothing is on the way: Nano's `next` is served by this same loop, so waiting for it
    /// here would only run into the stage's timer. The console sleeps at once and the switch goes on after the wake
    /// (CU-GROUP-PARITY-A-1).
    fn await_next_game(&mut self, ctx: &Context) {
        let until = monotonic_ms() + NEXT_GAME_MS;
        while self.phase == Phase::StartingNext
            && let Some(end) = self.active.end()
        {
            let left = until - monotonic_ms();
            if left <= 0 {
                return;
            }
            if !readable(end, left.min(250)) {
                continue;
            }
            match receive(end) {
                Ok(Some(packet)) => self.on_packet(ctx, packet),
                Ok(None) => return hang_up(ctx, &mut self.active),
                Err(_) => return,
            }
        }
    }

    /// Reads the channel until the answer to a freeze or thaw comes, or [`SLEEP_ANSWER_MS`] pass: a sleep step must
    /// stay under a second (core/module.rs). Other messages are handled as they come.
    fn sleep_answer(
        &mut self,
        ctx: &Context,
        answer: impl Fn(&FromStage) -> Option<Answered>,
    ) -> Answered {
        let until = monotonic_ms() + SLEEP_ANSWER_MS;
        while let Some(end) = self.active.end() {
            let left = until - monotonic_ms();
            if left <= 0 || !readable(end, left) {
                break;
            }
            let packet = match receive(end) {
                Err(e) if is_dry(&e) => continue,
                Ok(Some(packet)) => packet,
                _ => {
                    self.stage_hung_up(ctx);
                    break;
                }
            };
            let answered = parse_message(&packet.text).ok().and_then(|m| answer(&m));
            if let Some(answered) = answered {
                if answered == Answered::Failed {
                    ctx.log(format!("the stage: {}", show(&packet.text)));
                }
                return answered;
            }
            self.on_packet(ctx, packet);
        }
        Answered::Nothing
    }
}

/// Why a program that ended at once or with an error did: its last words are in game.log between everything else that
/// ran (CU-ARCD-APPS-PM-2).
fn log_end(ctx: &Context, a: &Active) {
    let Some(how) = a.end.status.filter(|_| a.end.logs_reason()) else {
        return;
    };
    let (id, ran, ended) = (&a.spec.definition, a.end.ran, how_ended(how));
    let drew = if a.end.never_drew { ", without a frame" } else { "" };
    ctx.log(format!(
        "{id} ended by itself after {ran} ms ({ended}){drew}, its last lines:"
    ));
    let log = log_since(&ctx.path(GAME_LOG), a.game_log_at, END_LOG_BYTES);
    for line in last_lines(&log, END_LOG_LINES) {
        ctx.log(format!("  | {}", show(&line)));
    }
}
