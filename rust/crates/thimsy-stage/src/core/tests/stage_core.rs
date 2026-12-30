// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The core end to end, with a fake clock (overlay.md section 11, O1's unit tests).

use std::ops::{Deref, DerefMut};

use thimsy_base::process::{SIGKILL, SIGTERM};

use crate::core::Act::*;
use crate::core::ladder::Step;
use crate::core::launch_info::LaunchInfo;
use crate::core::output::is_external_connector;
use crate::core::protocol::{FromSession, Reasons, Verb};
use crate::core::retroarch::Status;
use crate::core::stage_core::*;
use crate::core::{Act, Acts, Ms, NEVER};

/// What a test looks for: one action, or a kind of them ([`any`], [`key`]).
trait What {
    fn is(&self, act: &Act) -> bool;
}

impl What for Act {
    fn is(&self, act: &Act) -> bool {
        self == act
    }
}

impl<F: Fn(&Act) -> bool> What for F {
    fn is(&self, act: &Act) -> bool {
        self(act)
    }
}

/// Every action of a kind, whatever it carries.
mod any {
    use super::Act;

    pub fn write_ra(act: &Act) -> bool {
        matches!(act, Act::WriteRa(_))
    }

    pub fn signal_game(act: &Act) -> bool {
        matches!(act, Act::SignalGame(_))
    }

    pub fn freeze(act: &Act) -> bool {
        matches!(act, Act::CgroupFreeze(_))
    }

    pub fn signal_overlay(act: &Act) -> bool {
        matches!(act, Act::SignalOverlay(_))
    }

    pub fn signal_rescue(act: &Act) -> bool {
        matches!(act, Act::SignalRescue(_))
    }

    pub fn set_key(act: &Act) -> bool {
        matches!(act, Act::SetKey(..))
    }

    pub fn channel(act: &Act) -> bool {
        matches!(act, Act::Channel(_))
    }

    pub fn miss(act: &Act) -> bool {
        matches!(act, Act::Miss(..))
    }

    pub fn exit(act: &Act) -> bool {
        matches!(act, Act::Exit(_))
    }

    pub fn reply(act: &Act) -> bool {
        matches!(act, Act::Reply(_))
    }
}

/// A key, whatever its value.
fn key(name: &str) -> impl Fn(&Act) -> bool {
    move |act| matches!(act, SetKey(key, _) if *key == name)
}

fn ra(command: &str) -> Act {
    WriteRa(command.into())
}

/// A packet to the session.
fn sent(packet: &str) -> Act {
    Channel(packet.into())
}

fn reply(text: &str) -> Act {
    Reply(text.into())
}

fn count(acts: &[Act], what: impl What) -> usize {
    acts.iter().filter(|act| what.is(act)).count()
}

/// There is exactly one.
#[track_caller]
fn one(acts: &[Act], what: impl What) {
    assert_eq!(count(acts, what), 1, "in {acts:?}");
}

#[track_caller]
fn none(acts: &[Act], what: impl What) {
    assert_eq!(count(acts, what), 0, "in {acts:?}");
}

/// Where the first one is. It must be there.
#[track_caller]
fn at(acts: &[Act], what: impl What) -> usize {
    let found = acts.iter().position(|act| what.is(act));
    found.unwrap_or_else(|| panic!("not in {acts:?}"))
}

/// Both are there, `first` before `then`.
#[track_caller]
fn before(acts: &[Act], first: impl What, then: impl What) -> bool {
    at(acts, first) < at(acts, then)
}

/// The first value a key is given.
#[track_caller]
fn value<'a>(acts: &'a [Act], name: &str) -> &'a str {
    match &acts[at(acts, key(name))] {
        SetKey(_, value) => std::str::from_utf8(value).unwrap(),
        _ => unreachable!(),
    }
}

/// The last value a list of acts gives a key; "-" when it sets none.
fn last_value(acts: &[Act], name: &str) -> String {
    let last = acts.iter().rev().find_map(|act| match act {
        SetKey(key, value) if *key == name => Some(String::from_utf8_lossy(value).into_owned()),
        _ => None,
    });
    last.unwrap_or_else(|| "-".into())
}

/// Every action that is not a log line.
fn effects(acts: Acts) -> Acts {
    acts.into_iter()
        .filter(|act| !matches!(act, Log(_)))
        .collect()
}

fn launch(definition: &str, kind: &str) -> LaunchInfo {
    LaunchInfo {
        definition: definition.into(),
        kind: kind.into(),
        ..LaunchInfo::default()
    }
}

fn setup_for(retroarch: bool) -> StageSetup {
    let launch = if retroarch {
        launch("retroarch", "retroarch")
    } else {
        launch("ppsspp", "standalone")
    };
    StageSetup {
        launch: LaunchInfo {
            rom: b"/storage/roms/psp/a.iso".to_vec(),
            ..launch
        },
        ..StageSetup::default()
    }
}

fn without_overlay(setup: StageSetup) -> StageSetup {
    StageSetup {
        overlay: false,
        ..setup
    }
}

/// A core, and what it hears on its two sockets.
struct Stage(StageCore);

impl Deref for Stage {
    type Target = StageCore;
    fn deref(&self) -> &StageCore {
        &self.0
    }
}

impl DerefMut for Stage {
    fn deref_mut(&mut self) -> &mut StageCore {
        &mut self.0
    }
}

impl Stage {
    /// Not started yet.
    fn new(setup: StageSetup) -> Self {
        Self(StageCore::new(StageConfig::default(), setup))
    }

    /// At t=0, its overlay as pid 50 and its game as pid 100 in its cgroup.
    fn running(retroarch: bool) -> Self {
        Self::new(setup_for(retroarch)).run_all()
    }

    fn with(setup: StageSetup) -> Self {
        Self::new(setup).run_all()
    }

    /// As `with`, and the shell can tell when the launch's output goes.
    fn watched(setup: StageSetup) -> Self {
        let mut stage = Self::new(setup);
        stage.set_watch_output(true);
        stage.run_all()
    }

    fn run_all(mut self) -> Self {
        self.start(0);
        self.overlay_started(0, Some(50));
        self.game_spawned(0, 100);
        self.cgroup_populated();
        self
    }

    /// A packet on stage.sock.
    fn answer(&mut self, now: Ms, packet: &str) -> Answer {
        self.verb(now, &Verb::parse(packet.as_bytes()), false)
    }

    fn sock(&mut self, now: Ms, packet: &str) -> Acts {
        self.answer(now, packet).acts
    }

    fn reply(&mut self, now: Ms, packet: &str) -> String {
        self.answer(now, packet).reply
    }

    /// A packet from the session.
    fn channel(&mut self, now: Ms, packet: &str) -> Acts {
        let FromSession::Verb(verb) = FromSession::parse(packet.as_bytes()) else {
            panic!("not a verb of the channel: {packet}");
        };
        self.verb(now, &verb, true).acts
    }

    fn has(&self, reason: Reasons) -> bool {
        self.run_state().reasons().any(reason)
    }

    fn held(&self) -> bool {
        self.run_state().held()
    }
}

#[test]
fn starts_the_overlay_parked_then_asks_for_the_game() {
    let mut c = Stage::new(setup_for(false));
    let a = c.start(0);
    assert!(before(&a, StartOverlay, SpawnGame));
    one(&a, key(KEY_STAGE_DISPLAY));
    assert_eq!(
        a[at(&a, any::set_key)],
        Act::set_key(KEY_STAGE_DISPLAY, "kms")
    );
    assert_eq!(c.state(), GameState::Starting);
    c.game_spawned(10, 100);
    assert_eq!(c.state(), GameState::Running);
    assert_eq!(c.game_pid(), 100);
}

#[test]
fn no_overlay_when_the_launch_has_none() {
    let mut c = Stage::new(without_overlay(setup_for(false)));
    let a = c.start(0);
    none(&a, StartOverlay);
    none(&a, DropHeartbeat);
    one(&a, SpawnGame);
}

fn software_setup() -> StageSetup {
    StageSetup {
        overlay_opens_card: true,
        ..setup_for(false)
    }
}

#[test]
fn with_a_software_driver_the_game_starts_once_the_overlay_has_left_the_card() {
    let mut c = Stage::new(software_setup());
    let a = c.start(0);
    one(&a, StartOverlay);
    none(&a, SpawnGame);
    none(&c.overlay_started(5, Some(50)), SpawnGame);
    none(&c.on_tick(5000), SpawnGame);
    one(&c.sock(5000, "card-free"), SpawnGame);
    // Each later overlay says it too.
    none(&c.sock(5001, "card-free"), SpawnGame);
    c.game_spawned(5010, 100);
    none(&c.on_tick(30000), SpawnGame);
    none(&c.sock(30001, "card-free"), SpawnGame);
}

#[test]
fn the_game_does_not_wait_forever_for_a_software_overlay() {
    let mut c = Stage::new(software_setup());
    c.start(0);
    c.overlay_started(0, Some(50));
    assert_eq!(c.next_deadline(), 20000);
    one(&c.on_tick(20000), SpawnGame);
    none(&c.on_tick(20001), SpawnGame);
}

#[test]
fn an_overlay_that_gives_up_lets_the_held_game_start() {
    let mut c = Stage::new(software_setup());
    c.start(0);
    let mut t = 0;
    let mut spawns = 0;
    for i in 0..5 {
        c.overlay_started(t, Some(50 + i));
        t += 1;
        spawns += count(&c.overlay_exited(t), SpawnGame);
        assert_eq!(spawns, usize::from(i == 4), "{i}");
        t += 4000;
        c.on_tick(t);
    }
}

#[test]
fn a_close_while_the_game_waits_starts_no_game() {
    for close in ["close", "close now"] {
        let mut c = Stage::new(software_setup());
        c.start(0);
        c.overlay_started(0, Some(50));
        let a = c.sock(100, close);
        assert_eq!(count(&a, any::signal_overlay), 1, "{close}");
        assert_eq!(count(&a, SpawnGame), 0, "{close}");
        assert_eq!(count(&c.sock(150, "card-free"), SpawnGame), 0, "{close}");
        let a = c.overlay_exited(200);
        assert!(count(&a, any::exit) > 0, "{close}");
        assert_eq!(c.state(), GameState::Gone, "{close}");
    }
}

#[test]
fn game_pause_messages_are_all_answered() {
    // nano/platform/linux/GamePause.cpp's verbs: pause, resume, close now.
    let mut r = Stage::running(true);
    assert_eq!(r.reply(0, "pause"), "ok");
    assert!(r.has(Reasons::MENU));
    assert_eq!(r.reply(100, "resume"), "ok");
    assert!(!r.held());
    assert_eq!(r.reply(200, "close now"), "ok");
}

#[test]
fn pause_on_retroarch_asks_then_toggles() {
    let mut r = Stage::running(true);
    let a = r.sock(0, "pause");
    one(&a, ra("GET_STATUS"));
    none(&a, any::freeze); // never the freezer for the menu
    let a = r.ra_status(30, Status::Playing);
    one(&a, ra("PAUSE_TOGGLE"));
    let a = r.sock(5000, "resume");
    one(&a, ra("GET_STATUS"));
    let a = r.ra_status(5030, Status::Paused);
    one(&a, ra("PAUSE_TOGGLE"));
}

#[test]
fn close_now_goes_straight_to_the_kill_with_no_quit_key_or_sigterm() {
    let mut r = Stage::running(true);
    r.sock(0, "pause");
    r.ra_status(30, Status::Playing);
    let a = r.sock(1000, "close now");
    one(&a, CgroupKill);
    none(&a, any::write_ra); // no QUIT, no PAUSE_TOGGLE back
    none(&a, any::signal_game); // no SIGTERM
    assert!(!r.held());
    // Nothing else is sent to the game while the cgroup empties.
    for t in (1000..10000).step_by(500) {
        let more = r.on_tick(t);
        none(&more, any::write_ra);
        none(&more, any::signal_game);
    }
}

#[test]
fn close_runs_the_ladder_and_thaws_a_sleeping_game_first() {
    let mut r = Stage::running(false);
    r.channel(0, "freeze sleep");
    let a = r.sock(100, "close");
    let thaw = at(&a, any::freeze);
    let term = at(&a, any::signal_game);
    assert_eq!(a[thaw], CgroupFreeze(false));
    assert!(thaw < term);
    assert_eq!(a[term], SignalGame(SIGTERM));
    let a = r.on_tick(3100);
    one(&a, SignalGame(SIGTERM));
    let a = r.on_tick(6100);
    one(&a, CgroupKill);
}

/// parity-07: a `close` from the session reports how it ended, before the stage exits.
#[test]
fn session_close_reports_closed_graceful_term_killed() {
    // Ended in the Graceful step.
    let mut r = Stage::running(true);
    r.channel(0, "close");
    let a = r.cgroup_emptied(100);
    one(&a, sent("closed graceful"));

    // Ended after SIGTERM.
    let mut r = Stage::running(true);
    r.channel(0, "close");
    r.on_tick(3100);
    let a = r.cgroup_emptied(3200);
    one(&a, sent("closed term"));

    // Ended after the kill.
    let mut r = Stage::running(true);
    r.channel(0, "close");
    r.on_tick(3100);
    r.on_tick(6200);
    let a = r.cgroup_emptied(6300);
    one(&a, sent("closed killed"));

    // close now sends none, from the session or not.
    let mut r = Stage::running(true);
    r.channel(0, "close now");
    let a = r.cgroup_emptied(100);
    none(&a, any::channel);

    // A close not from the session sends none.
    let mut r = Stage::running(true);
    r.sock(0, "close");
    let a = r.cgroup_emptied(100);
    none(&a, any::channel);
}

/// The launch's own close_grace_ms (launch.json): a game that needs 12 s to save ends in the graceful step, and the
/// status line gives the ladder's length to the overlay's switch.
#[test]
fn the_launchs_grace_is_the_ladders() {
    let mut setup = setup_for(false);
    setup.launch.close_grace = 15000;
    let mut r = Stage::with(setup);
    assert!(r.reply(0, "status").contains(" close_ms=18000 "));
    let a = r.channel(0, "close");
    one(&a, SignalGame(SIGTERM));
    let a = r.on_tick(12000);
    none(&a, any::signal_game);
    none(&a, CgroupKill);
    r.game_exited(12100);
    let a = r.cgroup_emptied(12150);
    one(&a, sent("closed graceful"));
    let mut plain = Stage::running(false);
    assert!(plain.reply(0, "status").contains(" close_ms=6000 "));
}

/// parity-07: RetroArch quits on QUIT. Its main process's exit (the pidfd) comes before the cgroup empties, and the
/// ladder then kills what is left of the cgroup: the report is still the step the game ended in, not that sweep-up
/// kill.
#[test]
fn session_close_reports_the_step_the_main_process_ended_in() {
    // Ended on QUIT.
    let mut r = Stage::running(true);
    r.channel(0, "close");
    let k = r.game_exited(100);
    one(&k, CgroupKill); // the sweep-up
    none(&k, any::channel); // nothing until the cgroup is empty
    let a = r.cgroup_emptied(150);
    one(&a, sent("closed graceful"));
    none(&a, sent("closed killed"));

    // Ended on the SIGTERM.
    let mut r = Stage::running(true);
    r.channel(0, "close");
    r.on_tick(3100);
    r.game_exited(3200);
    let a = r.cgroup_emptied(3250);
    one(&a, sent("closed term"));

    // No cgroup: the main process's exit ends the launch at once.
    let mut r = Stage::with(StageSetup {
        have_cgroup: false,
        ..setup_for(true)
    });
    r.channel(0, "close");
    let a = r.game_exited(100);
    one(&a, sent("closed graceful"));

    // The game had ended before the session's close: nothing to report.
    let mut r = Stage::running(true);
    r.game_exited(50);
    r.channel(60, "close");
    let a = r.cgroup_emptied(100);
    none(&a, any::channel);
}

// ---- Quick Resume with Auto Save State off (CU-AUTOSAVE-OFF-2) ----

const SAVE_ON_QUIT: &str = "THIMSY_SAVE_ON_QUIT";

#[test]
fn close_save_reports_saved_only_when_retroarch_said_so() {
    for saved in [true, false] {
        let mut r = Stage::running(true);
        let a = r.channel(0, "close save");
        assert_eq!(count(&a, ra(SAVE_ON_QUIT)), 1, "{saved}");
        assert!(before(&a, ra(SAVE_ON_QUIT), ra("QUIT")), "{saved}");
        r.ra_state(saved);
        r.game_exited(400);
        let a = r.cgroup_emptied(450);
        let closed = if saved {
            "closed graceful saved"
        } else {
            "closed graceful"
        };
        assert_eq!(count(&a, sent(closed)), 1, "{saved}");
    }
    // An older RetroArch, or one that crashed at its quit: it says nothing.
    let mut r = Stage::running(true);
    r.channel(0, "close save");
    r.game_exited(400);
    one(&r.cgroup_emptied(450), sent("closed graceful"));

    // The state was written, and RetroArch then hung as it ended.
    let mut r = Stage::running(true);
    r.channel(0, "close save");
    r.ra_state(true);
    r.on_tick(3000);
    r.on_tick(6000);
    r.game_exited(6050);
    let a = r.cgroup_emptied(6100);
    one(&a, sent("closed killed saved"));
}

/// Quick Menu, CPU Quick Menu, sleep: RetroArch is held, and the request still goes out, with no toggle back.
#[test]
fn close_save_reaches_a_held_game() {
    for hold in ["pause", "pause clock", "pause rescue"] {
        let mut r = Stage::running(true);
        r.sock(0, hold);
        r.ra_status(30, Status::Playing);
        let a = r.channel(1000, "close save");
        assert_eq!(count(&a, ra(SAVE_ON_QUIT)), 1, "{hold}");
        assert_eq!(count(&a, ra("PAUSE_TOGGLE")), 0, "{hold}");
    }
    let mut r = Stage::running(true);
    r.channel(0, "freeze sleep");
    let a = r.channel(1000, "close save");
    assert!(before(&a, any::freeze, ra(SAVE_ON_QUIT)));
}

#[test]
fn no_other_close_asks_for_a_state() {
    for verb in ["close", "close now", "close keep"] {
        let mut r = Stage::running(true);
        assert_eq!(count(&r.sock(0, verb), ra(SAVE_ON_QUIT)), 0, "{verb}");
    }
    let mut session = Stage::running(true);
    none(&session.channel(0, "close"), ra(SAVE_ON_QUIT));
    let mut term = Stage::running(true);
    none(&term.terminate(0), ra(SAVE_ON_QUIT));
    let mut unplugged = Stage::watched(setup_for(true));
    unplugged.output_changed(0, true);
    unplugged.output_changed(1000, false);
    let a = unplugged.on_tick(3000);
    one(&a, ra("QUIT"));
    none(&a, ra(SAVE_ON_QUIT));
}

/// Power held while the game closes already: a switch, an unplugged screen, the session's own close.
#[test]
fn close_save_during_another_close_still_gets_the_state() {
    for first in ["close", "close keep"] {
        let mut r = Stage::running(true);
        r.sock(0, first);
        let a = r.channel(100, "close save");
        assert_eq!(count(&a, ra(SAVE_ON_QUIT)), 1, "{first}");
        r.ra_state(true);
        r.game_exited(1200);
        let a = r.cgroup_emptied(1250);
        assert_eq!(count(&a, sent("closed graceful saved")), 1, "{first}");
        assert_eq!(r.state(), GameState::Gone, "{first}");
    }
}

#[test]
fn close_save_before_the_spawn_waits_for_it() {
    for close_first in [false, true] {
        let mut c = Stage::new(setup_for(true));
        c.start(0);
        if close_first {
            c.sock(5, "close");
        }
        let a = c.channel(10, "close save");
        assert_eq!(count(&a, any::write_ra), 0, "{close_first}");
        let a = c.game_spawned(20, 100);
        assert_eq!(count(&a, ra(SAVE_ON_QUIT)), 1, "{close_first}");
        assert_eq!(count(&a, ra("QUIT")), 1, "{close_first}");
    }
}

/// The user's own Auto Save State writes one at the switch: the next game must not count it as its own.
#[test]
fn a_saved_line_is_the_old_games_alone() {
    let mut r = Stage::running(true);
    r.sock(0, "close keep");
    r.ra_state(true);
    r.game_exited(200);
    r.cgroup_emptied(300);
    assert_eq!(r.state(), GameState::Between);
    r.next_game(launch("retroarch", "retroarch"), 0);
    r.game_spawned(1100, 200);
    r.channel(2000, "close save");
    r.game_exited(2500);
    one(&r.cgroup_emptied(2600), sent("closed graceful"));
}

#[test]
fn close_save_of_another_program_is_a_plain_close() {
    let mut r = Stage::running(false);
    let a = r.channel(0, "close save");
    one(&a, SignalGame(SIGTERM));
    none(&a, any::write_ra);
}

#[test]
fn a_close_before_the_spawn_waits_for_it() {
    let mut c = Stage::new(setup_for(false));
    c.start(0);
    let a = c.sock(10, "close now");
    none(&a, CgroupKill);
    let a = c.game_spawned(20, 100);
    one(&a, CgroupKill);
}

#[test]
fn the_game_ending_ends_the_launch() {
    let mut r = Stage::running(false);
    r.sock(100, "path a");
    let a = r.game_exited(1000);
    one(&a, CgroupKill); // its helpers go with it
    assert_eq!(r.state(), GameState::Ending);
    assert!(r.game_exited(1001).is_empty()); // the session's `exited` after the pidfd
    let a = r.cgroup_emptied(1100);
    one(&a, SignalOverlay(SIGTERM));
    none(&a, any::exit);
    let a = r.overlay_exited(1200);
    one(&a, Exit(EXIT_DONE));
    one(&a, key(KEY_STAGE_DISPLAY));
    assert!(r.done());
}

/// The session moves the game into its cgroup before it tells the stage the pid; where that write failed, the child
/// joins only once its jail is set up. The empty cgroup read in between is not the game's end.
#[test]
fn a_game_that_has_not_joined_its_cgroup_yet_has_not_ended() {
    let setup = || without_overlay(setup_for(false));
    let mut c = Stage::new(setup());
    c.start(0);
    c.game_spawned(10, 100);
    assert!(c.cgroup_emptied(10).is_empty());
    assert_eq!(c.state(), GameState::Running);
    c.cgroup_populated();
    one(&c.cgroup_emptied(5000), Exit(EXIT_DONE));

    // One that joined before `spawned` was read, and one that ended without ever joining.
    let mut early = Stage::new(setup());
    early.start(0);
    early.cgroup_populated();
    early.game_spawned(10, 100);
    one(&early.cgroup_emptied(20), Exit(EXIT_DONE));
    let mut never = Stage::new(setup());
    never.start(0);
    never.game_spawned(10, 100);
    never.game_exited(20);
    one(&never.cgroup_emptied(20), Exit(EXIT_DONE));
}

#[test]
fn a_switchs_next_game_may_join_late_too() {
    let mut r = Stage::running(false);
    r.sock(0, "close keep");
    r.game_exited(100);
    r.cgroup_emptied(100);
    r.next_game(launch("ppsspp", "standalone"), 0);
    r.game_spawned(210, 200);
    assert!(r.cgroup_emptied(210).is_empty());
    assert_eq!(r.state(), GameState::Running);
}

/// Close Game before the game is in its cgroup: that cgroup.kill met nobody, so it is written again.
#[test]
fn a_game_that_joins_after_the_kill_is_killed_too() {
    let mut c = Stage::new(setup_for(false));
    c.start(0);
    c.overlay_started(0, Some(50));
    c.game_spawned(10, 100);
    one(&c.sock(20, "close now"), CgroupKill);
    one(&c.cgroup_populated(), CgroupKill);
    assert!(c.cgroup_populated().is_empty());
}

#[test]
fn an_overlay_that_ignores_sigterm_is_killed_and_the_stage_still_exits() {
    let mut r = Stage::running(false);
    r.cgroup_emptied(0);
    let a = r.on_tick(1000);
    one(&a, SignalOverlay(SIGKILL));
    let a = r.on_tick(2000);
    one(&a, any::exit);
}

#[test]
fn an_unkillable_game_is_given_up_with_status_3() {
    let mut r = Stage::running(false);
    r.sock(0, "close now");
    let a = r.on_tick(10000);
    one(&a, SignalOverlay(SIGTERM));
    let a = r.overlay_exited(10100);
    one(&a, Exit(EXIT_UNKILLABLE));
}

#[test]
fn a_spawn_that_fails_ends_the_stage() {
    let mut c = Stage::new(without_overlay(setup_for(false)));
    c.start(0);
    let a = c.spawn_failed(10, "no such definition");
    one(&a, Exit(EXIT_SPAWN_FAILED));
}

#[test]
fn the_watchdog_fires_after_two_seconds_without_a_heartbeat() {
    let mut r = Stage::running(true);
    r.sock(0, "pause");
    r.ra_status(30, Status::Playing);
    r.sock(100, "heartbeat");
    r.sock(600, "heartbeat");
    assert!(effects(r.on_tick(2599)).is_empty());
    let a = r.on_tick(2600);
    one(&a, SignalOverlay(SIGKILL));
    assert!(!r.held());
    one(&a, ra("GET_STATUS")); // RetroArch gets its PAUSE_TOGGLE back
    assert!(!r.watchdog().armed());
    // The overlay's death was asked for: started again at once.
    r.overlay_exited(2650);
    let a = r.on_tick(2650);
    one(&a, StartOverlay);
    assert_eq!(r.state(), GameState::Running); // the game keeps running
}

#[test]
fn heartbeat_off_stops_the_watch() {
    let mut r = Stage::running(false);
    r.sock(0, "heartbeat");
    r.sock(400, "heartbeat off");
    none(&r.on_tick(10000), any::signal_overlay);
}

#[test]
fn the_watchdog_does_not_fire_across_a_sleep_and_the_wake_keeps_the_menu() {
    let mut r = Stage::running(true);
    r.sock(0, "pause");
    r.ra_status(30, Status::Playing);
    r.sock(500, "heartbeat");
    let a = r.channel(1000, "freeze sleep");
    one(&a, CgroupFreeze(true));
    one(&a, sent("frozen sleep"));
    // Long after the 2 s, still asleep: nothing fires.
    none(&r.on_tick(500000), any::signal_overlay);
    let a = r.channel(500000, "thaw sleep");
    one(&a, CgroupFreeze(false));
    one(&a, sent("thawed sleep"));
    assert!(r.has(Reasons::MENU)); // the gate stays until the menu closes
    none(&a, any::write_ra); // no PAUSE_TOGGLE at the wake
    none(&r.on_tick(501999), any::signal_overlay); // restarted from zero
    r.sock(501500, "heartbeat");
    none(&r.on_tick(503000), any::signal_overlay);
}

#[test]
fn freeze_and_thaw_from_stage_sock_are_refused() {
    let mut r = Stage::running(false);
    // Verb::parse refuses them already; a forged one is refused by the core too.
    let a = r.verb(0, &Verb::FreezeSleep, false);
    assert!(a.reply.starts_with("error"));
    none(&a.acts, any::freeze);
}

#[test]
fn overlay_reset_is_the_watchdogs_action_and_keeps_the_game() {
    let mut r = Stage::running(false);
    r.sock(0, "pause");
    let a = r.sock(100, "overlay-reset");
    one(&a, SignalOverlay(SIGKILL));
    assert!(!r.held());
    none(&a, any::signal_game);
    none(&a, CgroupKill);
}

#[test]
fn a_crashed_overlay_drops_its_reasons_and_is_restarted_after_a_second() {
    let mut r = Stage::running(true);
    r.sock(0, "pause");
    r.ra_status(30, Status::Playing);
    let a = r.overlay_exited(1000);
    assert!(!r.held());
    one(&a, ra("GET_STATUS"));
    none(&r.on_tick(1999), StartOverlay);
    one(&r.on_tick(2000), StartOverlay);
}

#[test]
fn an_overlay_that_keeps_crashing_is_given_up_and_the_path_is_none() {
    let mut r = Stage::running(false);
    let mut t = 1000;
    let mut a = vec![];
    for i in 0..5 {
        a = r.overlay_exited(t);
        if i < 4 {
            t = r.overlay().restart_at();
            assert_eq!(count(&r.on_tick(t), StartOverlay), 1, "{i}");
            r.overlay_started(t, Some(60 + i));
            t += 100;
        }
    }
    assert!(r.overlay().gave_up());
    one(&a, key(KEY_OVERLAY_PATH));
    assert_eq!(value(&a, KEY_OVERLAY_PATH), "none");
    none(&r.on_tick(t + 100000), StartOverlay);
    assert_eq!(r.state(), GameState::Running);
}

#[test]
fn path_none_emits_the_miss_record_once() {
    let mut r = Stage::running(false);
    let a = r.sock(0, "path none static binary");
    one(&a, any::miss);
    let Miss(name, why) = &a[at(&a, any::miss)] else {
        unreachable!()
    };
    assert!(
        name.starts_with("persist.thimsy.overlay.miss.ppsspp."),
        "{name}"
    );
    assert_eq!(why, "static binary");
    none(&r.sock(10, "path none static binary"), any::miss);
    assert_eq!(r.path(), "none");
    none(&r.sock(20, "path a"), any::miss);
}

#[test]
fn ra_commands_only_for_retroarch() {
    let mut retroarch = Stage::running(true);
    let a = retroarch.sock(0, "ra SAVE_STATE");
    one(&a, ra("SAVE_STATE"));
    let mut other = Stage::running(false);
    assert!(other.reply(0, "ra SAVE_STATE").starts_with("error"));
}

#[test]
fn an_unplugged_external_output_closes_the_game_after_two_seconds() {
    let mut r = Stage::watched(setup_for(false));
    r.output_changed(0, true);
    r.output_changed(1000, false);
    none(&r.on_tick(2999), any::signal_game);
    let a = r.on_tick(3000);
    one(&a, SignalGame(SIGTERM));
}

#[test]
fn sigterm_closes_then_a_second_closes_now() {
    let mut r = Stage::running(true);
    let a = r.terminate(0);
    one(&a, ra("QUIT"));
    let a = r.terminate(100);
    one(&a, CgroupKill);
}

#[test]
fn status_line() {
    let mut r = Stage::running(true);
    r.sock(0, "pause");
    let s = r.reply(10, "status");
    assert!(s.starts_with("status "), "{s}");
    for part in [
        "state=running",
        "game=100",
        "reasons=menu",
        "ra=1",
        "overlay=50",
    ] {
        assert!(s.contains(part), "{part} in {s}");
    }
}

#[test]
fn no_timer_while_nothing_is_pending() {
    let r = Stage::running(false);
    assert_eq!(r.next_deadline(), NEVER); // no per-frame or idle wake-ups
}

/// One timer of the core's: how it is set, when it is due, and what it does then.
struct Timer {
    name: &'static str,
    retroarch: bool,
    set_up: fn(&mut Stage),
    due: Ms,
    does: fn(&Act) -> bool,
}

impl Timer {
    fn new(name: &'static str, set_up: fn(&mut Stage), due: Ms, does: fn(&Act) -> bool) -> Self {
        Self {
            name,
            retroarch: false,
            set_up,
            due,
            does,
        }
    }
}

/// The shell sleeps until next_deadline(): a timer missing there never fires, and one that stays due after its tick
/// keeps the stage spinning. Each timer the core has, alone: reported for its moment, nothing done a millisecond
/// earlier, done then, and no longer due.
#[test]
fn every_timer_wakes_the_stage_once_at_its_moment() {
    let sigterm_to_the_game = |act: &Act| *act == SignalGame(SIGTERM);
    let sigterm_to_the_overlay = |act: &Act| *act == SignalOverlay(SIGTERM);
    let sigkill_to_the_overlay = |act: &Act| *act == SignalOverlay(SIGKILL);
    let timers = [
        Timer::new(
            "the ladder's grace",
            |c| {
                c.sock(100, "close");
            },
            3100,
            sigterm_to_the_game,
        ),
        Timer::new(
            "the ladder's SIGTERM",
            |c| {
                c.sock(100, "close");
                c.on_tick(3100);
            },
            6100,
            |act| *act == CgroupKill,
        ),
        Timer::new(
            "an unkillable game",
            |c| {
                c.sock(100, "close now");
            },
            10100,
            sigterm_to_the_overlay,
        ),
        Timer::new(
            "a switch that never comes",
            |c| {
                c.sock(0, "close keep");
                c.game_exited(100);
                c.cgroup_emptied(100);
            },
            20100,
            sigterm_to_the_overlay,
        ),
        Timer::new(
            "a hung menu",
            |c| {
                c.sock(100, "heartbeat");
            },
            2100,
            sigkill_to_the_overlay,
        ),
        Timer::new(
            "the overlay's restart",
            |c| {
                c.overlay_exited(100);
            },
            1100,
            |act| *act == StartOverlay,
        ),
        Timer::new(
            "the rescue's restart",
            |c| {
                c.rescue_exited(100);
            },
            1100,
            |act| *act == StartRescue,
        ),
        Timer::new(
            "an unplugged screen",
            |c| c.output_changed(100, false),
            2100,
            sigterm_to_the_game,
        ),
        Timer {
            retroarch: true,
            ..Timer::new(
                "RetroArch's answer at the resume",
                |c| {
                    c.sock(100, "pause");
                    c.ra_status(130, Status::Playing);
                    c.sock(5000, "resume");
                },
                5500,
                any::write_ra,
            )
        },
        Timer::new(
            "the next look at a park's freeze",
            |c| {
                c.sock(100, "park");
            },
            150,
            |act| *act == CheckCgroup,
        ),
        Timer::new(
            "a park that does not freeze",
            |c| {
                c.sock(100, "park");
                c.on_tick(590);
            },
            600,
            any::reply,
        ),
        Timer::new(
            "a child that outlives the park",
            |c| {
                c.sock(100, "park");
                c.cgroup_frozen(100, true);
            },
            1100,
            sigkill_to_the_overlay,
        ),
        Timer::new(
            "a child that outlives the launch",
            |c| {
                c.cgroup_emptied(100);
            },
            1100,
            sigkill_to_the_overlay,
        ),
        Timer::new(
            "a child that never goes",
            |c| {
                c.sock(50, "path a"); // it drew, or its end would be a start that failed
                c.cgroup_emptied(100);
                c.on_tick(1100);
            },
            2100,
            |act| *act == Exit(0),
        ),
    ];
    for t in timers {
        let name = t.name;
        let mut r = Stage::watched(StageSetup {
            rescue: true,
            ..setup_for(t.retroarch)
        });
        r.rescue_started(0, Some(70));
        assert_eq!(r.next_deadline(), NEVER, "{name}");
        (t.set_up)(&mut r);
        assert_eq!(r.next_deadline(), t.due, "{name}");
        assert!(effects(r.on_tick(t.due - 1)).is_empty(), "{name}");
        assert_eq!(count(&r.on_tick(t.due), t.does), 1, "{name}");
        assert!(r.next_deadline() > t.due, "{name}");
    }
}

/// The screen comes back or goes for good with the next game (next_game reads it again): between games the unplug
/// closes nothing, and the time it was due must not keep the stage awake until the switch.
#[test]
fn an_unplug_between_games_neither_closes_nor_spins() {
    let mut r = Stage::watched(setup_for(false));
    r.sock(0, "close keep");
    r.game_exited(100);
    r.cgroup_emptied(100);
    r.output_changed(1000, false);
    assert!(effects(r.on_tick(3000)).is_empty());
    assert_eq!(r.next_deadline(), 20100);
}

#[test]
fn a_refused_verb_is_answered() {
    let mut r = Stage::running(false);
    assert!(r.reply(0, "dance").starts_with("error "));
}

// RESCUE (overlay.md 8.1, D13c): thimsy-rescue beside the overlay.

fn with_rescue() -> StageSetup {
    StageSetup {
        rescue: true,
        ..setup_for(false)
    }
}

/// At t=0, with the overlay as pid 50, thimsy-rescue as pid 70 and the game as pid 100.
fn rescued() -> Stage {
    let mut stage = Stage::with(with_rescue());
    stage.rescue_started(0, Some(70));
    stage
}

#[test]
fn the_rescue_starts_beside_the_overlay_and_clears_a_stale_key() {
    let mut c = Stage::new(with_rescue());
    let a = c.start(0);
    assert!(before(&a, StartOverlay, StartRescue));
    assert!(before(&a, StartRescue, SpawnGame));
    one(&a, key(KEY_RESCUE_ACTIVE));
    assert_eq!(value(&a, KEY_RESCUE_ACTIVE), "0");
    // Still the first key.
    assert_eq!(at(&a, any::set_key), at(&a, key(KEY_STAGE_DISPLAY)));
}

/// The last game's overlay left its heartbeat: thimsy-rescue would call the new one, still starting, dead.
#[test]
fn a_launch_starts_without_the_last_overlays_heartbeat() {
    let mut c = Stage::new(with_rescue());
    let a = c.start(0);
    one(&a, DropHeartbeat);
    assert!(before(&a, DropHeartbeat, StartOverlay));
    assert!(before(&a, DropHeartbeat, StartRescue));
}

/// One of the two started again: a crashed overlay still reads as dead, and a new rescue finds the heartbeat of the
/// overlay that runs.
#[test]
fn a_child_started_again_leaves_the_heartbeat() {
    let mut r = rescued();
    let mut all = r.overlay_exited(1000);
    let tick = r.on_tick(2000);
    one(&tick, StartOverlay);
    all.extend(tick);
    all.extend(r.overlay_started(2000, Some(51)));
    all.extend(r.sock(3000, "overlay-reset"));
    all.extend(r.overlay_exited(3010));
    let tick = r.on_tick(3010);
    one(&tick, StartOverlay);
    all.extend(tick);
    all.extend(r.overlay_started(3010, Some(52)));
    all.extend(r.rescue_exited(4000));
    let tick = r.on_tick(5000);
    one(&tick, StartRescue);
    all.extend(tick);
    none(&all, DropHeartbeat);
}

#[test]
fn no_rescue_without_the_overlay_or_when_the_launch_has_none() {
    let mut no_rescue = Stage::new(setup_for(false));
    none(&no_rescue.start(0), StartRescue);
    let mut no_overlay = Stage::new(without_overlay(with_rescue()));
    let a = no_overlay.start(0);
    none(&a, StartRescue);
    none(&a, key(KEY_RESCUE_ACTIVE));
}

#[test]
fn the_overlays_restart_waits_while_the_cpu_menu_is_up() {
    let mut r = rescued();
    assert_eq!(r.reply(0, "rescue-active 1"), "ok");
    assert!(r.rescue_active());
    r.overlay_exited(100); // a crash: due at 1100, held
    none(&r.on_tick(1100), StartOverlay);
    none(&r.on_tick(60000), StartOverlay);
    assert_eq!(r.next_deadline(), NEVER); // no timer while it waits
    r.sock(60500, "rescue-active 0");
    assert!(!r.rescue_active());
    one(&r.on_tick(60500), StartOverlay);
}

#[test]
fn a_kill_the_rescue_asked_for_also_waits_for_its_menu_to_close() {
    let mut r = rescued();
    r.sock(0, "rescue-active 1");
    let a = r.sock(10, "overlay-reset"); // Actions::restartOverlay
    one(&a, SignalOverlay(SIGKILL));
    r.overlay_exited(20);
    none(&r.on_tick(20), StartOverlay);
    r.sock(5000, "rescue-active 0");
    one(&r.on_tick(5000), StartOverlay);
}

#[test]
fn a_rescue_that_dies_with_its_menu_up_clears_the_key_and_the_hold() {
    let mut r = rescued();
    r.sock(0, "rescue-active 1");
    r.overlay_exited(10); // held
    let a = r.rescue_exited(500);
    one(&a, key(KEY_RESCUE_ACTIVE));
    assert_eq!(value(&a, KEY_RESCUE_ACTIVE), "0");
    assert!(!r.rescue_active());
    let a = r.on_tick(1010);
    one(&a, StartOverlay); // the overlay's restart goes on
    none(&a, StartRescue); // the rescue's comes 1 s after its exit
    one(&r.on_tick(1500), StartRescue);
}

/// The rescue writes rescue_active=1 before it tells the stage. One that dies in between leaves the key at 1, and with
/// it the overlay would leave every raise to a menu that is not there.
#[test]
fn a_rescue_that_dies_before_it_said_its_menu_is_up_leaves_no_key_either() {
    let mut r = rescued();
    let a = r.rescue_exited(500);
    one(&a, key(KEY_RESCUE_ACTIVE));
    assert_eq!(value(&a, KEY_RESCUE_ACTIVE), "0");
    one(&r.on_tick(1500), StartRescue);
}

/// With no rescue to say 0 again, a 1 would keep the overlay from ever starting again.
#[test]
fn no_rescue_no_hold_on_the_overlays_restart() {
    let mut r = rescued();
    r.rescue_exited(100);
    assert_eq!(r.reply(110, "rescue-active 1"), "error no rescue");
    r.overlay_exited(200);
    one(&r.on_tick(1200), StartOverlay);
}

/// The stage is thimsy-rescue's init: it keeps the service state the overlay reads before it leaves a raise to the CPU
/// Quick Menu (init.svc.nano-rescue, Android init's key).
#[test]
fn the_rescues_service_state_follows_its_process() {
    let mut c = Stage::new(with_rescue());
    let a = c.start(0);
    one(&a, key(KEY_RESCUE_SVC)); // a stale "running" is cleared
    assert_eq!(value(&a, KEY_RESCUE_SVC), "stopped");
    assert!(before(&a, key(KEY_RESCUE_SVC), StartOverlay));
    c.overlay_started(0, Some(50));
    let a = c.rescue_started(5, Some(70));
    one(&a, key(KEY_RESCUE_SVC));
    assert_eq!(value(&a, KEY_RESCUE_SVC), "running");
    c.game_spawned(10, 100);
    let a = c.rescue_exited(500);
    one(&a, key(KEY_RESCUE_SVC));
    assert_eq!(value(&a, KEY_RESCUE_SVC), "stopped");
    let a = c.on_tick(1500); // the restart
    none(&a, key(KEY_RESCUE_SVC)); // not running until it is forked
    let a = c.rescue_started(1510, Some(71));
    assert_eq!(value(&a, KEY_RESCUE_SVC), "running");
}

#[test]
fn a_rescue_that_could_not_start_is_not_called_running() {
    let mut c = Stage::new(with_rescue());
    c.start(0);
    c.overlay_started(0, Some(50));
    none(&c.rescue_started(5, None), key(KEY_RESCUE_SVC));
}

#[test]
fn the_service_state_is_stopped_without_a_rescue_and_unwritten_without_an_overlay() {
    let mut no_rescue = Stage::new(setup_for(false)); // the overlay, no rescue
    let a = no_rescue.start(0);
    one(&a, key(KEY_RESCUE_SVC));
    assert_eq!(value(&a, KEY_RESCUE_SVC), "stopped");
    let mut no_overlay = Stage::new(without_overlay(with_rescue())); // nothing reads it
    none(&no_overlay.start(0), key(KEY_RESCUE_SVC));
}

#[test]
fn a_stage_that_stops_waiting_for_the_rescue_writes_it_stopped() {
    let mut r = rescued();
    r.sock(0, "close now");
    r.game_exited(10);
    r.overlay_exited(20);
    let mut a = vec![];
    for t in (100..=20000).step_by(100) {
        if r.done() {
            break;
        }
        a.extend(r.on_tick(t)); // the rescue never exits
    }
    assert!(r.done());
    one(&a, key(KEY_RESCUE_SVC));
    assert_eq!(value(&a, KEY_RESCUE_SVC), "stopped");
}

/// The rescue's hold is a reason of its own (`pause rescue`): the overlay's reasons go with the overlay, the rescue's
/// with the rescue.
#[test]
fn the_overlays_exit_leaves_the_rescues_hold() {
    let mut r = rescued();
    r.sock(0, "rescue-active 1");
    assert_eq!(r.reply(0, "pause rescue"), "ok");
    r.sock(0, "pause"); // the hung overlay's own menu
    r.overlay_exited(10);
    assert!(!r.has(Reasons::MENU));
    assert!(r.has(Reasons::RESCUE));
    assert!(r.held()); // the game stays held under the CPU menu
    assert_eq!(r.reply(600, "resume rescue"), "ok");
    assert!(!r.held());
}

#[test]
fn an_overlay_reset_leaves_the_rescues_hold() {
    let mut r = rescued();
    r.sock(0, "rescue-active 1");
    r.sock(0, "pause rescue");
    r.sock(0, "pause clock");
    let a = r.sock(10, "overlay-reset");
    one(&a, SignalOverlay(SIGKILL));
    assert!(!r.has(Reasons::CLOCK));
    assert!(r.has(Reasons::RESCUE));
}

#[test]
fn the_rescues_resume_leaves_the_overlays_hold() {
    let mut r = rescued();
    r.sock(0, "pause");
    r.sock(0, "pause rescue");
    r.sock(100, "resume rescue");
    assert!(r.has(Reasons::MENU));
    r.sock(200, "resume");
    assert!(!r.held());
}

#[test]
fn a_rescue_that_dies_holding_the_game_drops_its_hold_only() {
    let mut r = rescued();
    r.sock(0, "rescue-active 1");
    r.sock(0, "pause rescue");
    r.sock(0, "pause clock");
    r.rescue_exited(500);
    assert!(!r.has(Reasons::RESCUE));
    assert!(r.has(Reasons::CLOCK)); // the overlay's stays
    r.sock(600, "resume clock");
    assert!(!r.held());
}

#[test]
fn retroarch_gets_its_toggle_back_when_the_rescue_dies_holding_it() {
    let mut r = Stage::with(StageSetup {
        rescue: true,
        ..setup_for(true)
    });
    r.rescue_started(0, Some(70));
    let a = r.sock(0, "pause rescue");
    one(&a, ra("GET_STATUS"));
    let a = r.ra_status(30, Status::Playing);
    one(&a, ra("PAUSE_TOGGLE"));
    let a = r.rescue_exited(5000);
    one(&a, ra("GET_STATUS"));
    let a = r.ra_status(5030, Status::Paused);
    one(&a, ra("PAUSE_TOGGLE"));
}

#[test]
fn a_rescue_that_keeps_crashing_is_given_up_and_the_overlay_stays() {
    let mut r = rescued();
    let mut t = 1000;
    for i in 0..5 {
        r.rescue_exited(t);
        if i < 4 {
            t = r.rescue().restart_at();
            assert_eq!(count(&r.on_tick(t), StartRescue), 1, "{i}");
            r.rescue_started(t, Some(80 + i));
            t += 100;
        }
    }
    assert!(r.rescue().gave_up());
    none(&r.on_tick(t + 100000), StartRescue);
    assert_eq!(r.overlay().pid(), 50);
    assert_eq!(r.path(), "unknown"); // the GPU menu's path is untouched
    assert!(r.reply(t, "status").contains("rescue-gave-up=1"));
}

#[test]
fn the_launchs_end_stops_both_and_waits_for_both() {
    let mut r = rescued();
    r.sock(0, "path a");
    let a = r.cgroup_emptied(0);
    one(&a, SignalOverlay(SIGTERM));
    one(&a, SignalRescue(SIGTERM));
    none(&r.overlay_exited(100), any::exit);
    none(&r.on_tick(200), StartRescue); // nothing restarts now
    let a = r.rescue_exited(300);
    one(&a, Exit(EXIT_DONE));
}

#[test]
fn a_rescue_that_ignores_sigterm_is_killed_and_the_key_is_cleared_at_the_exit() {
    let mut r = rescued();
    r.sock(0, "rescue-active 1");
    r.cgroup_emptied(0);
    r.overlay_exited(10);
    let a = r.on_tick(1000);
    one(&a, SignalRescue(SIGKILL));
    let a = r.on_tick(2000); // its exit never showed
    one(&a, any::exit);
    one(&a, key(KEY_RESCUE_ACTIVE));
}

#[test]
fn a_rescue_fork_that_ends_after_the_launch_is_stopped() {
    let mut c = Stage::new(with_rescue());
    c.start(0);
    c.overlay_started(0, Some(50));
    c.game_spawned(0, 100);
    c.cgroup_populated();
    let a = c.cgroup_emptied(10); // the rescue's fork result is still to come
    none(&a, any::signal_rescue);
    none(&a, any::exit);
    let a = c.rescue_started(20, Some(70));
    one(&a, SignalRescue(SIGTERM));
    c.overlay_exited(30);
    one(&c.rescue_exited(40), any::exit);
}

#[test]
fn rescue_active_takes_only_zero_or_one() {
    let mut r = rescued();
    assert!(r.reply(0, "rescue-active").starts_with("error "));
    assert!(r.reply(0, "rescue-active 2").starts_with("error "));
    assert_eq!(r.reply(0, "rescue-active 1"), "ok");
    assert_eq!(r.reply(0, "rescue-active 0"), "ok");
}

#[test]
fn status_names_the_rescue() {
    let mut r = rescued();
    r.sock(0, "rescue-active 1");
    let s = r.reply(10, "status");
    assert!(s.contains("rescue=70"), "{s}");
    assert!(s.contains("rescue-active=1"), "{s}");
    let mut plain = Stage::running(false);
    assert!(!plain.reply(10, "status").contains("rescue="));
}

// ---- The launch guard's Linux signal (nano-144 launchhang-7, C3; DECISIONS.md CU-W40-C3) ----

#[test]
fn the_launch_guard_keys_are_the_ones_nano_reads() {
    // nano/platform/linux/LaunchWatch.cpp reads these names; a rename on one side alone breaks the guard.
    assert_eq!(KEY_GAME_DRAWN, "sys.thimsy.game.drawn");
    assert_eq!(KEY_GAME_START_MS, "sys.thimsy.game.start_ms");
    // GamePause.h's kClosingKey, padd's kGameClosingKey.
    assert_eq!(KEY_GAME_CLOSING, "sys.thimsy.game.closing");
    // The core keeps the word to itself, so it is told apart by what it does: "no-hook" alone is no frame.
    let mut r = Stage::running(false);
    r.sock(0, "path none no-hook");
    assert!(!r.drawn());
    r.sock(0, "path none no-hooks");
    assert!(r.drawn());
}

#[test]
fn start_clears_the_first_frame_and_writes_the_start() {
    let mut c = Stage::new(StageSetup {
        boot_ms: 123456,
        ..setup_for(false)
    });
    let a = c.start(0);
    one(&a, key(KEY_GAME_DRAWN));
    assert_eq!(value(&a, KEY_GAME_DRAWN), "");
    one(&a, key(KEY_GAME_START_MS));
    assert_eq!(value(&a, KEY_GAME_START_MS), "123456");
    assert!(before(&a, key(KEY_GAME_START_MS), SpawnGame));
    assert!(!c.drawn());
}

#[test]
fn no_start_is_written_without_a_boot_clock() {
    let mut c = Stage::new(setup_for(false)); // boot_ms 0
    let a = c.start(0);
    none(&a, key(KEY_GAME_START_MS));
    one(&a, key(KEY_GAME_DRAWN));
}

#[test]
fn the_hooks_first_path_is_the_games_first_frame_once() {
    let mut r = Stage::running(false);
    let a = r.sock(100, "path a");
    one(&a, key(KEY_GAME_DRAWN));
    assert_eq!(value(&a, KEY_GAME_DRAWN), "ppsspp"); // the launch's definition
    assert!(r.drawn());
    none(&r.sock(200, "path b"), key(KEY_GAME_DRAWN));
    none(&r.sock(300, "path a"), key(KEY_GAME_DRAWN));
}

#[test]
fn the_hooks_path_none_still_means_it_drew() {
    // The hook connects only after it attached at a flip, so even its `path none` follows a frame.
    let mut r = Stage::running(false);
    let a = r.sock(100, "path none static binary");
    one(&a, key(KEY_GAME_DRAWN));
    assert!(r.drawn());
}

#[test]
fn the_overlays_no_hook_report_is_not_a_frame() {
    let mut r = Stage::running(false);
    let a = r.sock(10000, "path none no-hook");
    none(&a, key(KEY_GAME_DRAWN));
    assert!(!r.drawn());
    // A hook that connects late still counts.
    let a = r.sock(12000, "path a");
    one(&a, key(KEY_GAME_DRAWN));
    assert!(r.drawn());
}

#[test]
fn the_exit_clears_the_launch_guard_keys() {
    let mut r = Stage::with(StageSetup {
        boot_ms: 5000,
        ..setup_for(false)
    });
    r.sock(100, "path a");
    r.game_exited(1000);
    r.cgroup_emptied(1100);
    let a = r.overlay_exited(1200);
    one(&a, Exit(EXIT_DONE));
    one(&a, key(KEY_GAME_DRAWN));
    assert_eq!(value(&a, KEY_GAME_DRAWN), "");
    one(&a, key(KEY_GAME_START_MS));
    assert_eq!(value(&a, KEY_GAME_START_MS), "");
}

// CU-ARCD-APPS-PM-2: the user is told of a program that ended by itself and never showed anything.

fn status_after_the_end(r: &mut Stage, ended: Ms) -> Option<i32> {
    r.game_exited(ended);
    r.cgroup_emptied(ended + 10);
    let a = r.overlay_exited(ended + 20);
    a.iter().find_map(|act| match act {
        Exit(status) => Some(*status),
        _ => None,
    })
}

#[test]
fn a_game_that_ends_without_a_frame_did_not_start() {
    // The time after which Nano gives up a start, nano/NanoLaunchGuard.h's.
    let guard = include_str!("../../../../../../nano/NanoLaunchGuard.h");
    let start_watch = StageConfig::default().start_watch;
    let line = format!("constexpr int64_t kStartWatchMs = {start_watch};");
    assert!(guard.contains(&line));
    for retroarch in [false, true] {
        let mut r = Stage::running(retroarch);
        assert_eq!(status_after_the_end(&mut r, 2000), Some(EXIT_NEVER_DREW));
    }
    // The overlay's own word that no hook came is no frame.
    let mut unhooked = Stage::running(false);
    unhooked.sock(20000, "path none no-hook");
    assert_eq!(
        status_after_the_end(&mut unhooked, 21000),
        Some(EXIT_NEVER_DREW)
    );
    // A slow start whose frame the overlay still waits for.
    let mut slow = Stage::running(false);
    assert_eq!(
        status_after_the_end(&mut slow, 45000),
        Some(EXIT_NEVER_DREW)
    );
}

#[test]
fn a_game_that_drew_was_asked_or_ran_a_while_did_start() {
    let mut drew = Stage::running(false);
    drew.sock(100, "path a");
    assert_eq!(status_after_the_end(&mut drew, 2000), Some(EXIT_DONE));
    let mut closed = Stage::running(false);
    closed.sock(1500, "close");
    assert_eq!(status_after_the_end(&mut closed, 2000), Some(EXIT_DONE));
    let mut killed = Stage::running(false);
    killed.sock(1500, "close now");
    assert_eq!(status_after_the_end(&mut killed, 2000), Some(EXIT_DONE));
    let mut power = Stage::running(false);
    power.channel(1500, "close");
    assert_eq!(status_after_the_end(&mut power, 2000), Some(EXIT_DONE));
    // A program with no hook, played and closed in its own menu.
    let mut unseen = Stage::running(false);
    unseen.sock(20000, "path none no-hook");
    assert_eq!(status_after_the_end(&mut unseen, 30000), Some(EXIT_DONE));
}

/// The overlay reports the frame, so without one the stage does not know.
#[test]
fn without_an_overlay_an_end_says_nothing_of_a_frame() {
    let mut c = Stage::new(without_overlay(setup_for(false)));
    c.start(0);
    c.game_spawned(0, 100);
    c.game_exited(1000);
    one(&c.cgroup_emptied(1010), Exit(EXIT_DONE));
}

// ---- Parity item 4: close keep, Between, next ----

fn between_stage(retroarch: bool) -> Stage {
    let mut r = Stage::running(retroarch);
    r.sock(0, "pause");
    r.sock(100, "close keep");
    r.game_exited(200);
    r.cgroup_emptied(300);
    r
}

#[test]
fn close_keep_runs_the_save_ladder_and_keeps_the_overlay() {
    let mut r = Stage::running(true);
    let a = r.sock(0, "close keep");
    one(&a, ra("QUIT"));
    none(&a, any::signal_overlay);
    let a = r.on_tick(3000);
    one(&a, SignalGame(SIGTERM));
    let a = r.on_tick(6000);
    one(&a, CgroupKill);
    r.game_exited(6100);
    let a = r.cgroup_emptied(6200);
    assert_eq!(r.state(), GameState::Between);
    none(&a, any::signal_overlay);
    one(&a, sent("between"));
}

#[test]
fn between_clears_drawn_and_start_ms() {
    let mut r = Stage::running(true);
    r.sock(0, "path a");
    assert!(r.drawn());
    r.sock(100, "close keep");
    r.game_exited(200);
    let a = r.cgroup_emptied(300);
    assert!(!r.drawn());
    one(&a, key(KEY_GAME_DRAWN));
    assert_eq!(value(&a, KEY_GAME_DRAWN), "");
    one(&a, key(KEY_GAME_START_MS));
    assert_eq!(value(&a, KEY_GAME_START_MS), "");
    one(&a, key(KEY_OVERLAY_PATH));
    one(&a, key(KEY_OVERLAY_LAYOUT));
    assert!(r.reply(400, "status").contains("state=between"));
}

#[test]
fn next_reads_the_new_launch_and_spawns() {
    let mut r = between_stage(true);
    let info = LaunchInfo {
        display: b"kms".to_vec(),
        close_grace: 15000,
        ..launch("ppsspp", "standalone")
    };
    let a = r.next_game(info, 9999);
    assert_eq!(r.state(), GameState::Starting);
    one(&a, SpawnGame);
    one(&a, key(KEY_GAME_START_MS));
    assert_eq!(value(&a, KEY_GAME_START_MS), "9999");
    assert_eq!(r.ladder().step(), Step::Idle);
    r.game_spawned(1100, 200);
    assert_eq!(r.state(), GameState::Running);
    // The new game's close is SIGTERM, not RetroArch QUIT: the ladder and the run state were reset.
    let a = r.sock(1200, "close");
    one(&a, SignalGame(SIGTERM));
    none(&a, ra("QUIT"));
    // Its own grace too.
    assert_eq!(r.ladder().next_deadline(), 1200 + 15000);
}

/// A port started over a game that no hook reaches: played and ended in its own menu, it did start.
#[test]
fn a_switchs_program_that_no_hook_reaches_did_start() {
    for reported in [true, false] {
        let mut r = between_stage(false);
        r.next_game(launch("portmaster", "port"), 0);
        r.game_spawned(1100, 200);
        r.cgroup_populated();
        if reported {
            r.sock(61000, "path none no-hook");
        }
        let status = if reported { EXIT_DONE } else { EXIT_NEVER_DREW };
        assert_eq!(status_after_the_end(&mut r, 600000), Some(status));
    }
}

#[test]
fn next_takes_the_new_rotation() {
    let mut r = between_stage(false);
    let info = LaunchInfo {
        rotation: 90,
        ..launch("ppsspp", "standalone")
    };
    r.next_game(info, 0);
    assert_eq!(r.launch().rotation, 90);
}

#[test]
fn next_with_another_display_mode_is_refused() {
    let mut r = between_stage(false);
    let info = LaunchInfo {
        display: b"wayland".to_vec(),
        ..launch("x", "")
    };
    let a = r.next_game(info, 0);
    assert_eq!(r.state(), GameState::Between);
    one(&a, sent("next-failed display"));
    none(&a, SpawnGame);
}

#[test]
fn overlay_exit_in_between_ends_the_launch_with_status_4() {
    let mut r = between_stage(false);
    let a = r.overlay_exited(1000);
    one(&a, Exit(EXIT_SWITCH_FAILED));
    none(&a, StartOverlay);
}

/// The old game's ladder ended with it: its unkillable deadline (Killed + 10 s) does not fire in Between, so only the
/// 20 s switch timer ends a switch that never got its next game.
#[test]
fn between_outlives_the_old_games_kill_deadline() {
    let mut r = between_stage(false);
    let a = r.on_tick(200 + 10000 + 1);
    none(&a, any::exit);
    none(&a, any::signal_overlay);
    assert_eq!(r.state(), GameState::Between);
    r.on_tick(300 + 15000);
    assert_eq!(r.state(), GameState::Between);
}

#[test]
fn between_timer_ends_the_launch() {
    let mut r = between_stage(false);
    let a = r.on_tick(300 + 20000);
    // The overlay still runs: SIGTERM first, exit after it goes.
    one(&a, SignalOverlay(SIGTERM));
    let a = r.overlay_exited(300 + 20100);
    one(&a, Exit(EXIT_SWITCH_FAILED));
}

/// The overlay that asked for the switch dies while the old game is still saving: no `next` can come, so the launch
/// ends with that game, not after 20 s of a black screen.
#[test]
fn an_overlay_that_dies_during_close_keep_ends_the_launch_with_the_old_game() {
    let mut r = Stage::running(false);
    r.sock(0, "close keep");
    let a = r.overlay_exited(50);
    none(&a, any::signal_game); // the game keeps its time to save
    none(&a, CgroupKill);
    r.game_exited(100);
    let a = r.cgroup_emptied(150);
    none(&a, sent("between"));
    one(&a, Exit(EXIT_SWITCH_FAILED));
}

#[test]
fn close_keep_with_no_game_is_refused() {
    let mut c = Stage::new(setup_for(false));
    c.start(0);
    assert_eq!(c.reply(0, "close keep"), "error no game");
    let mut r = between_stage(false);
    assert_eq!(r.reply(1000, "close keep"), "error no game");
    assert_eq!(r.reply(1000, "pause"), "error no game");
}

/// Power held while a switch closes the old game: the session's `close` ends the switch, and reports how that game
/// ended. Quick Resume's prime is still that game's (Nano primes the next one as it starts).
#[test]
fn a_session_close_during_close_keep_reports_the_old_game() {
    // Before the old game has quit.
    let mut r = Stage::running(true);
    r.sock(0, "close keep");
    r.channel(100, "close");
    r.game_exited(200);
    let a = r.cgroup_emptied(300);
    assert_eq!(r.state(), GameState::Gone);
    none(&a, sent("between"));
    one(&a, sent("closed graceful"));
    one(&a, SignalOverlay(SIGTERM));

    // Between its main process's exit and its cgroup emptying.
    let mut r = Stage::running(true);
    r.sock(0, "close keep");
    r.game_exited(200);
    r.channel(250, "close");
    let a = r.cgroup_emptied(300);
    assert_eq!(r.state(), GameState::Gone);
    one(&a, sent("closed graceful"));

    // The old game needed SIGTERM: not a saved close.
    let mut r = Stage::running(true);
    r.sock(0, "close keep");
    r.on_tick(3100);
    r.channel(3150, "close");
    r.game_exited(3200);
    let a = r.cgroup_emptied(3300);
    none(&a, sent("closed graceful"));
    one(&a, sent("closed term"));
}

/// Between games none is running: the session's `close` ends the launch and there is no end to report.
#[test]
fn a_session_close_in_between_reports_nothing() {
    let mut r = between_stage(true);
    let a = r.channel(1000, "close");
    assert_eq!(r.state(), GameState::Gone);
    for m in ["closed graceful", "closed term", "closed killed"] {
        assert_eq!(count(&a, sent(m)), 0, "{m}");
    }
}

/// After the switch the report is the new game's own.
#[test]
fn a_session_close_after_a_switch_reports_the_new_game() {
    let mut r = between_stage(true);
    let info = LaunchInfo {
        display: b"kms".to_vec(),
        ..launch("retroarch", "retroarch")
    };
    r.next_game(info, 0);
    r.game_spawned(1100, 200);
    r.channel(1200, "close");
    r.on_tick(1200 + 3100);
    r.game_exited(4400);
    let a = r.cgroup_emptied(4500);
    one(&a, sent("closed term"));
    none(&a, sent("closed graceful"));
}

#[test]
fn next_while_running_is_refused_and_leaves_the_game() {
    // The shell asks the core first (stage.rs): a `next` outside Between reads no launch.json and touches neither the
    // game's pipes nor its ladder.
    let mut r = Stage::running(true);
    let a = r.next_game(launch("ppsspp", "standalone"), 0);
    one(&a, sent("next-failed not-between"));
    none(&a, SpawnGame);
    assert_eq!(r.state(), GameState::Running);
    assert_eq!(r.launch().definition, b"retroarch");
    assert!(!r.between());
    // The running game still closes as RetroArch, with QUIT.
    let a = r.sock(200, "close");
    one(&a, ra("QUIT"));
}

#[test]
fn close_keep_sends_quit_and_holds_no_reason_for_the_gate() {
    // The overlay opens the hook's gate (GamePause::stopping) once the stage took `close keep`: the stage's part is the
    // save ladder's QUIT with the menu's reason dropped, and no PAUSE_TOGGLE back (RetroArch quits paused), so the QUIT
    // queued on its stdin is read as soon as the gate opens.
    let mut r = Stage::running(true);
    r.sock(0, "pause");
    let a = r.sock(100, "close keep");
    one(&a, ra("QUIT"));
    none(&a, ra("PAUSE_TOGGLE"));
    assert!(!r.reply(150, "status").contains("reasons=menu"));
    assert_eq!(r.reply(160, "close keep"), "error no game"); // a second one while the ladder runs
}

// ---- A menu raised while the game is asked to end (the 3 s way home) ----

#[test]
fn every_close_says_so_first() {
    for how in ["close", "close save", "close now", "close keep"] {
        for retroarch in [true, false] {
            let mut r = Stage::running(retroarch);
            // `close save` is the session's alone, on the channel.
            let a = if how == "close save" {
                r.channel(100, how)
            } else {
                r.sock(100, how)
            };
            assert_eq!(last_value(&a, KEY_GAME_CLOSING), "1", "{how}");
            let kill: fn(&Act) -> bool = |act| *act == CgroupKill;
            for asks in [any::write_ra, any::signal_game, kill] {
                if count(&a, asks) > 0 {
                    assert!(before(&a, key(KEY_GAME_CLOSING), asks), "{how}");
                }
            }
        }
    }
    let mut c = Stage::new(setup_for(true));
    assert_eq!(last_value(&c.start(0), KEY_GAME_CLOSING), "");
}

#[test]
fn a_menu_raised_while_the_game_closes_does_not_pause_it() {
    let mut r = Stage::running(true);
    one(&r.sock(100, "close"), ra("QUIT"));
    assert_eq!(r.reply(150, "pause"), "error the game is closing");
    none(&r.sock(160, "pause clock"), ra("PAUSE_TOGGLE"));
    assert!(!r.held());
    // Once it has gone the keys are clean for the home and the next launch: the menu that stayed up as the home would
    // else be raised over them.
    let mut end = r.game_exited(400);
    end.extend(r.cgroup_emptied(410));
    end.extend(r.overlay_exited(450));
    one(&end, any::exit);
    assert_eq!(last_value(&end, KEY_GAME_CLOSING), "");
    assert_eq!(last_value(&end, "sys.gammaos.nano.show_overlay"), "0");
    assert_eq!(last_value(&end, "sys.gammaos.nano.qs_summon"), "0");
}

// ---- Keep Running (parity item 19): the park ----
// The stages here run the overlay (pid 50), thimsy-rescue (pid 70) and the game (pid 100).

#[test]
fn a_park_is_answered_only_once_the_game_is_frozen() {
    let mut c = rescued();
    let a = c.answer(10, "park");
    assert!(a.deferred); // the overlay waits for the freezer
    one(&a.acts, CgroupFreeze(true));
    one(&a.acts, CheckCgroup);
    none(&a.acts, any::reply);
    none(&a.acts, any::signal_overlay);
    assert!(c.park_pending());
    assert_eq!(c.next_deadline(), 10 + PARK_POLL);
    one(&c.on_tick(10 + PARK_POLL), CheckCgroup);
    assert!(c.cgroup_frozen(70, false).is_empty()); // not yet
    let f = c.cgroup_frozen(80, true);
    one(&f, reply("ok"));
    // Answered first, then the children stopped, stage.sock given up, the keys cleared, the session told.
    assert!(before(&f, any::reply, any::signal_overlay));
    one(&f, SignalOverlay(SIGTERM));
    one(&f, SignalRescue(SIGTERM));
    one(&f, ServeSock(false));
    one(&f, key(KEY_STAGE_DISPLAY));
    one(&f, sent("parked"));
    assert!(c.parked());
    assert!(!c.park_pending());
    assert_eq!(c.reply(90, "park"), "error already parked");
    // The children exit: no crash, nothing restarted, the watchdog silent while parked.
    c.overlay_exited(100);
    c.rescue_exited(100);
    assert_eq!(c.overlay().crashes_in_window(100), 0);
    let t = c.on_tick(80 + StageConfig::default().overlay_stop);
    none(&t, any::signal_overlay); // gone already: nothing to kill
    assert_eq!(c.next_deadline(), NEVER);
    let t = c.on_tick(60000);
    none(&t, StartOverlay);
    none(&t, StartRescue);
    none(&t, any::signal_overlay);
    assert_eq!(c.reply(60000, "lease"), "error no lease");
    // A sleep and a wake leave it frozen.
    none(&c.channel(61000, "freeze sleep"), any::freeze);
    none(&c.channel(62000, "thaw sleep"), any::freeze);
    assert!(c.run_state().frozen());

    // The unpark: stage.sock first, then the thaw, the children started again, the session told.
    c.set_has_lease(true);
    let u = c.channel(70000, "unpark");
    one(&u, ServeSock(true));
    assert!(before(&u, ServeSock(true), any::freeze));
    one(&u, CgroupFreeze(false));
    one(&u, StartOverlay);
    one(&u, StartRescue);
    // Another game's overlay, or this one's before the park, left its heartbeat.
    one(&u, DropHeartbeat);
    assert!(before(&u, DropHeartbeat, StartOverlay));
    assert!(before(&u, DropHeartbeat, StartRescue));
    one(&u, sent("unparked"));
    assert!(!c.parked());
    let l = c.answer(70010, "lease");
    assert_eq!(l.reply, "lease");
    assert!(l.with_lease);
    let again = c.channel(70020, "unpark");
    one(&again, sent("unpark-failed not parked"));
}

/// The menu is still up while the overlay waits for the park's answer, so its heartbeats go on, one of them perhaps
/// read just after the freeze. Its `heartbeat off` never comes: stage.sock is given up.
#[test]
fn heartbeats_around_a_park_arm_nothing() {
    let mut c = rescued();
    c.sock(0, "heartbeat");
    c.sock(100, "park");
    assert_eq!(c.reply(120, "heartbeat"), "ok");
    c.cgroup_frozen(150, true);
    assert_eq!(c.reply(151, "heartbeat"), "ok");
    c.overlay_exited(200);
    c.rescue_exited(200);
    c.on_tick(1150);
    assert_eq!(c.next_deadline(), NEVER); // the parked stage sleeps
    c.channel(60000, "unpark");
    c.overlay_started(60000, Some(51));
    c.rescue_started(60000, Some(71));
    assert!(effects(c.on_tick(60000)).is_empty()); // the new overlay is left alone
    assert_eq!(c.next_deadline(), NEVER);
    c.sock(61000, "heartbeat"); // its own menu is watched again
    one(&c.on_tick(63000), SignalOverlay(SIGKILL));
}

#[test]
fn a_park_that_does_not_freeze_in_500_ms_is_refused_and_the_game_runs_on() {
    let mut c = rescued();
    c.sock(10, "park");
    let t = c.on_tick(10 + PARK_FREEZE);
    one(&t, reply("error frozen"));
    one(&t, CgroupFreeze(false));
    none(&t, sent("parked"));
    none(&t, any::signal_overlay); // the overlay stays: the way home closes the game
    assert!(!c.park_pending());
    assert!(!c.parked());
    assert!(!c.run_state().frozen());
}

/// The next launch's stage may run before the parked one's rescue has gone (`next:park`): the rescue's keys are the
/// next launch's by then, and its overlay reads them to know whether a CPU menu can take a raise.
#[test]
fn a_parked_launchs_rescue_leaves_the_next_launchs_keys() {
    let mut c = rescued();
    c.sock(0, "rescue-active 1");
    c.sock(10, "park");
    let f = c.cgroup_frozen(20, true);
    one(&f, key(KEY_RESCUE_SVC));
    assert_eq!(value(&f, KEY_RESCUE_SVC), "stopped");
    one(&f, key(KEY_RESCUE_ACTIVE));
    assert_eq!(value(&f, KEY_RESCUE_ACTIVE), "0");
    assert!(before(&f, key(KEY_RESCUE_SVC), sent("parked")));
    none(&c.rescue_exited(100), any::set_key);
}

#[test]
fn a_child_that_ignores_the_parks_sigterm_is_killed_after_a_second() {
    let mut c = rescued();
    c.sock(0, "park");
    c.cgroup_frozen(20, true);
    let stop = StageConfig::default().overlay_stop;
    assert_eq!(c.next_deadline(), 20 + stop);
    let t = c.on_tick(20 + stop);
    one(&t, SignalOverlay(SIGKILL));
    one(&t, SignalRescue(SIGKILL));
}

#[test]
fn a_park_is_refused_without_a_running_game_or_a_cgroup() {
    let mut starting = Stage::new(setup_for(false));
    starting.start(0);
    assert_eq!(starting.reply(5, "park"), "error no game");
    let mut r = Stage::with(StageSetup {
        have_cgroup: false,
        ..setup_for(false)
    });
    let a = r.answer(5, "park");
    assert_eq!(a.reply, "error no cgroup");
    assert!(!a.deferred);
}

#[test]
fn a_parked_launch_closes_thawed_through_its_ladder() {
    let mut c = rescued();
    c.sock(0, "park");
    c.cgroup_frozen(10, true);
    let a = c.channel(100, "close");
    one(&a, CgroupFreeze(false)); // thawed so QUIT or SIGTERM reaches it
    assert!(!c.parked());
    assert_ne!(c.ladder().step(), Step::Idle);
}

/// The launch keys go with the park and are the next launch's from then on: a parked launch that ends (its game killed
/// for want of memory, or closed for a replace) clears none of them, or the running game's display, first frame and
/// start would be gone. After an unpark they are its own again.
#[test]
fn a_parked_launch_that_ends_leaves_the_next_launchs_keys() {
    #[derive(Clone, Copy, Debug, PartialEq)]
    enum Way {
        Dies,
        Closes,
        ComesBack,
    }
    for way in [Way::Dies, Way::Closes, Way::ComesBack] {
        let mut c = Stage::with(StageSetup {
            boot_ms: 5000,
            ..with_rescue()
        });
        c.rescue_started(0, Some(70));
        c.sock(0, "park");
        let p = c.cgroup_frozen(10, true);
        assert_eq!(count(&p, key(KEY_STAGE_DISPLAY)), 1, "{way:?}"); // cleared once, at the park
        assert_eq!(count(&p, key(KEY_GAME_DRAWN)), 1, "{way:?}");
        assert_eq!(count(&p, key(KEY_GAME_START_MS)), 1, "{way:?}");
        assert_eq!(count(&p, key(KEY_GAME_CLOSING)), 0, "{way:?}");
        c.overlay_exited(20);
        c.rescue_exited(20);
        let mut end = vec![];
        if way == Way::Closes {
            end.extend(c.channel(100, "close"));
        }
        if way == Way::ComesBack {
            c.channel(100, "unpark");
            c.overlay_started(110, Some(51));
            c.rescue_started(110, Some(71));
        }
        end.extend(c.game_exited(200));
        end.extend(c.cgroup_emptied(210));
        if way == Way::ComesBack {
            end.extend(c.overlay_exited(220));
            end.extend(c.rescue_exited(220));
        }
        assert_eq!(count(&end, any::exit), 1, "{way:?}");
        let cleared = usize::from(way == Way::ComesBack);
        for name in [KEY_STAGE_DISPLAY, KEY_GAME_DRAWN, KEY_GAME_START_MS] {
            assert_eq!(count(&end, key(name)), cleared, "{way:?}: {name}");
        }
    }
}

// ---- How a launch ends, and what each verb does to whom ----

#[test]
fn the_exit_statuses_are_the_ones_the_session_reads() {
    // thimsy-session's Launch.cpp reads the numbers (4: the home with the launch_failed notice).
    assert_eq!(EXIT_DONE, 0);
    assert_eq!(EXIT_SPAWN_FAILED, 1);
    assert_eq!(EXIT_UNKILLABLE, 3);
    assert_eq!(EXIT_SWITCH_FAILED, 4);
}

/// Once the old game of a switch is gone the player sees nothing until the next one draws: every way the switch can
/// fail ends the launch with status 4, so the home comes back and says so.
#[test]
fn every_failed_switch_ends_the_launch_with_status_4() {
    fn next(c: &mut Stage) {
        c.next_game(launch("ppsspp", "standalone"), 0);
    }
    type Way = (&'static str, fn(&mut Stage));
    let ways: [Way; 8] = [
        ("close", |c| {
            c.sock(1000, "close");
        }),
        ("close now", |c| {
            c.sock(1000, "close now");
        }),
        ("SIGTERM", |c| {
            c.terminate(1000);
        }),
        ("overlay-reset", |c| {
            c.sock(1000, "overlay-reset");
        }),
        ("a hung menu", |c| {
            c.sock(1000, "heartbeat");
            c.on_tick(3000);
        }),
        ("the next game does not start", |c| {
            next(c);
            c.spawn_failed(1100, "no such definition");
        }),
        ("overlay-reset before the next game started", |c| {
            next(c);
            c.sock(1100, "overlay-reset");
        }),
        ("close now before the next game drew", |c| {
            next(c);
            c.game_spawned(1100, 200);
            c.cgroup_populated();
            c.sock(8000, "close now");
            c.game_exited(8010);
            c.cgroup_emptied(8020);
        }),
    ];
    for (name, fail) in ways {
        let mut r = between_stage(false);
        fail(&mut r);
        assert_eq!(r.state(), GameState::Gone, "{name}");
        let a = r.overlay_exited(9000);
        assert_eq!(count(&a, Exit(EXIT_SWITCH_FAILED)), 1, "{name}");
    }
}

#[test]
fn a_path_in_between_is_not_the_next_games_frame() {
    let mut r = between_stage(false);
    none(&r.sock(1000, "path a"), any::set_key);
    assert!(!r.drawn());
}

#[test]
fn a_failed_spawn_waits_for_the_overlay_to_go() {
    let mut c = Stage::new(setup_for(false));
    c.start(0);
    c.overlay_started(0, Some(50));
    let a = c.spawn_failed(10, "no such definition");
    one(&a, SignalOverlay(SIGTERM));
    none(&a, any::exit);
    one(&c.overlay_exited(20), Exit(EXIT_SPAWN_FAILED));
}

#[test]
fn sigterm_before_the_game_started_ends_the_launch() {
    let mut c = Stage::new(setup_for(false));
    c.start(0);
    c.overlay_started(0, Some(50));
    one(&c.terminate(10), SignalOverlay(SIGTERM));
    one(&c.overlay_exited(20), Exit(EXIT_DONE));
}

/// A program that is missing or cannot run is given up like one that crashes, and the hotkey then opens the emulator's
/// own menu (path none).
#[test]
fn children_that_never_start_are_given_up() {
    let mut c = Stage::new(with_rescue());
    c.start(0);
    let mut a = vec![];
    let mut t = 0;
    for i in 0..5 {
        a = c.overlay_started(t, None);
        c.rescue_started(t, None);
        if i == 4 {
            break;
        }
        t = c.overlay().restart_at();
        let again = c.on_tick(t);
        assert_eq!(count(&again, StartOverlay), 1, "{i}");
        assert_eq!(count(&again, StartRescue), 1, "{i}");
    }
    assert!(c.overlay().gave_up());
    assert!(c.rescue().gave_up());
    one(&a, key(KEY_OVERLAY_PATH));
    assert_eq!(value(&a, KEY_OVERLAY_PATH), "none");
    assert_eq!(c.next_deadline(), NEVER);
}

#[test]
fn a_close_before_the_game_started_is_done_once_it_has() {
    let mut c = Stage::new(setup_for(false));
    c.start(0);
    c.overlay_started(0, Some(50));
    none(&c.sock(5, "close"), any::signal_game);
    one(&c.game_spawned(10, 100), SignalGame(SIGTERM));
}

/// The one signal or kill each close is meant to send, and nothing beside it but the word to Nano.
#[test]
fn a_close_does_one_thing_to_the_game() {
    let mut gentle = Stage::running(false);
    let a = effects(gentle.sock(0, "close"));
    assert_eq!(a.len(), 2);
    one(&a, key(KEY_GAME_CLOSING));
    one(&a, SignalGame(SIGTERM));
    let mut hard = Stage::running(false);
    let a = effects(hard.sock(0, "close now"));
    assert_eq!(a.len(), 2);
    one(&a, key(KEY_GAME_CLOSING));
    one(&a, CgroupKill);
}

/// `close now` does not save, so a session `close` it cuts short is not reported as one that ended.
#[test]
fn a_close_now_after_the_sessions_close_reports_nothing() {
    let mut r = Stage::running(true);
    r.channel(0, "close");
    r.sock(100, "close now");
    r.game_exited(200);
    let a = r.cgroup_emptied(300);
    assert_eq!(r.state(), GameState::Gone);
    none(&a, any::channel);
}

/// The overlay sits in its wait for the park's answer: a close that overtakes the freeze gives it one, and the game is
/// thawed before its SIGTERM.
#[test]
fn a_close_during_a_parks_wait_answers_the_park() {
    let mut c = rescued();
    c.sock(10, "park");
    let a = c.channel(20, "close");
    one(&a, reply("error the game is closing"));
    one(&a, CgroupFreeze(false));
    one(&a, SignalGame(SIGTERM));
    assert!(before(&a, any::freeze, any::signal_game));
    assert!(c.cgroup_frozen(30, true).is_empty()); // the freeze it no longer waits for
    assert!(!c.parked());
    none(&c.on_tick(600), any::reply);
}

#[test]
fn an_unpark_from_stage_sock_is_refused() {
    let mut c = rescued();
    c.sock(0, "park");
    c.cgroup_frozen(10, true);
    // Forged: Verb::parse knows no such verb.
    let a = c.verb(100, &Verb::Unpark(None), false);
    assert!(a.reply.starts_with("error"));
    assert!(a.acts.is_empty());
    assert!(c.parked());
}

// ---- Keep Running and the TV: the launch comes back on another screen ----

/// A kept game on `output` ("" for the built-in screen) that has drawn, parked at 0 and its children gone.
fn moved(output: &str) -> Stage {
    let mut setup = with_rescue();
    setup.launch.output = output.into();
    let mut r = if is_external_connector(output.as_bytes()) {
        Stage::watched(setup)
    } else {
        Stage::with(setup)
    };
    r.rescue_started(0, Some(70));
    r.sock(0, "path a");
    r.sock(0, "park");
    r.cgroup_frozen(0, true);
    r.overlay_exited(0);
    r.rescue_exited(0);
    r.on_tick(1000); // the look at whether they went
    r.set_has_lease(true);
    r
}

impl Stage {
    /// Every tick until `until`, as the shell's loop makes them; what they did.
    fn run(&mut self, until: Ms) -> Acts {
        let mut all = vec![];
        while self.next_deadline() <= until {
            let now = self.next_deadline();
            all.extend(self.on_tick(now));
        }
        all
    }

    /// The children of an unpark at `now` are up, so no timer but the move's and the unplug's is left.
    fn unpark(&mut self, now: Ms, packet: &str) {
        self.channel(now, packet);
        self.overlay_started(now, Some(51));
        self.rescue_started(now, Some(71));
    }
}

#[test]
fn an_unplug_while_parked_closes_nothing() {
    let mut r = moved("HDMI-A-1");
    r.output_changed(2000, false);
    assert_eq!(r.next_deadline(), NEVER);
    assert!(effects(r.on_tick(60000)).is_empty());
    assert!(r.parked());
}

fn on_the_tv() -> StageSetup {
    let mut setup = setup_for(false);
    setup.launch.output = b"HDMI-A-1".to_vec();
    setup
}

#[test]
fn an_unplug_just_before_the_park_is_forgotten_by_it() {
    let mut r = Stage::watched(on_the_tv());
    r.output_changed(100, false); // due at 2100
    r.sock(2090, "park");
    none(&r.on_tick(2100), any::signal_game); // the freeze is awaited
    r.cgroup_frozen(2110, true);
    r.overlay_exited(2120);
    r.on_tick(3110);
    assert_eq!(r.next_deadline(), NEVER);
    assert!(r.parked());
}

#[test]
fn an_unplug_is_still_due_after_a_park_that_failed() {
    let mut r = Stage::watched(on_the_tv());
    r.output_changed(100, false);
    r.sock(2000, "park");
    let a = r.on_tick(2000 + PARK_FREEZE); // the game is on the gone screen still
    one(&a, reply("error frozen"));
    one(&a, SignalGame(SIGTERM));
}

#[test]
fn a_game_from_the_tv_comes_back_on_the_built_in_screen_unwatched() {
    let mut r = moved("HDMI-A-1");
    r.unpark(1000, "unpark - 90");
    assert!(!r.parked());
    let a = r.answer(1010, "lease");
    assert_eq!(a.reply, "lease 90");
    assert!(a.with_lease);
    assert_eq!(r.reply(1050, "lease shown"), "ok");
    r.output_changed(1100, false); // the TV's state says nothing about it any more
    assert_eq!(r.next_deadline(), NEVER);
}

#[test]
fn a_game_from_the_built_in_screen_is_watched_on_the_tv() {
    let mut r = moved("");
    r.unpark(1000, "unpark HDMI-A-1 0");
    r.sock(1050, "lease shown");
    r.output_changed(1060, true);
    assert_eq!(r.next_deadline(), NEVER);
    r.output_changed(5000, false);
    assert_eq!(r.next_deadline(), 7000);
    one(&r.on_tick(7000), SignalGame(SIGTERM));
    r.game_exited(7100);
    r.cgroup_emptied(7100);
    r.overlay_exited(7110);
    one(&r.rescue_exited(7120), Exit(EXIT_DONE)); // as at any unplug
}

#[test]
fn a_tv_that_goes_as_the_game_comes_back_is_an_unplug() {
    let mut r = moved("");
    r.unpark(1000, "unpark HDMI-A-1 0");
    r.output_changed(1000, false); // the shell's first look
    none(&r.run(2999), any::signal_game);
    one(&r.on_tick(3000), SignalGame(SIGTERM));
}

#[test]
fn a_game_the_hook_cannot_move_is_closed_with_its_save_and_the_notice() {
    let mut r = moved("HDMI-A-1");
    r.unpark(1000, "unpark - 0");
    let a = r.sock(1100, "lease refused");
    one(&a, SignalGame(SIGTERM)); // the ladder's first step
    r.game_exited(1500);
    r.cgroup_emptied(1500);
    r.overlay_exited(1510);
    one(&r.rescue_exited(1520), Exit(EXIT_SWITCH_FAILED));
}

/// The time a move has, in all.
const MOVE: Ms = MOVE_STEPS as Ms * MOVE_STEP;

#[test]
fn a_moved_game_that_shows_nothing_is_closed_after_its_time() {
    let mut r = moved("HDMI-A-1");
    r.unpark(1000, "unpark - 0");
    none(&r.run(1000 + MOVE - 1), any::signal_game);
    one(&r.on_tick(1000 + MOVE), SignalGame(SIGTERM));
}

#[test]
fn a_moved_game_held_under_a_menu_loses_no_time() {
    let mut r = moved("HDMI-A-1");
    r.unpark(1000, "unpark - 0");
    r.run(3000); // two of its steps
    r.sock(3100, "pause menu");
    none(&r.run(60000), any::signal_game);
    r.sock(60500, "resume menu");
    let left = MOVE - 2 * MOVE_STEP;
    none(&r.run(60000 + left - 1), any::signal_game);
    one(&r.run(60000 + left), SignalGame(SIGTERM));
}

#[test]
fn a_moved_game_that_ends_before_it_shows_leaves_the_notice() {
    let mut r = moved("HDMI-A-1");
    r.unpark(1000, "unpark - 0");
    r.game_exited(1500);
    r.cgroup_emptied(1500);
    r.overlay_exited(1510);
    one(&r.rescue_exited(1520), Exit(EXIT_SWITCH_FAILED));
}

#[test]
fn a_move_cut_short_by_a_park_is_still_a_move_at_the_next_unpark() {
    let mut r = moved("HDMI-A-1");
    r.unpark(1000, "unpark - 0");
    r.sock(1100, "park");
    r.cgroup_frozen(1100, true);
    r.overlay_exited(1110);
    r.rescue_exited(1110);
    r.run(2100);
    assert_eq!(r.next_deadline(), NEVER); // no time runs while it is parked
    r.unpark(50000, "unpark"); // the same screen as the last time
    assert_eq!(r.reply(50010, "lease"), "lease 0");
    one(&r.run(50000 + MOVE), SignalGame(SIGTERM));
}

#[test]
fn a_game_that_stays_on_its_screen_is_not_timed() {
    let mut r = moved("HDMI-A-1");
    r.unpark(1000, "unpark HDMI-A-1 0");
    assert_eq!(r.next_deadline(), NEVER);
    r.game_exited(1500);
    r.cgroup_emptied(1500);
    r.overlay_exited(1510);
    one(&r.rescue_exited(1520), Exit(EXIT_DONE));
}

// ---- A reset with no overlay to kill ----

/// The 10 s hold is the player's last way to the Quick Menu: it must work above all when the overlay is not there, in
/// the wait after a crash and once it was given up.
#[test]
fn an_overlay_reset_starts_an_overlay_that_waits_after_a_crash() {
    let mut r = Stage::running(false);
    r.overlay_exited(1000); // due at 2000
    let a = r.sock(1200, "overlay-reset");
    none(&a, any::signal_overlay);
    assert_eq!(r.next_deadline(), 1200);
    one(&r.on_tick(1200), StartOverlay);
}

#[test]
fn an_overlay_reset_starts_an_overlay_that_was_given_up() {
    let mut r = Stage::running(false);
    let mut t = 1000;
    for i in 0..5 {
        r.overlay_exited(t);
        if i == 4 {
            break;
        }
        t = r.overlay().restart_at();
        assert_eq!(count(&r.on_tick(t), StartOverlay), 1, "{i}");
        r.overlay_started(t, Some(60 + i));
        t += 100;
    }
    assert!(r.overlay().gave_up());
    r.sock(t + 100, "overlay-reset");
    one(&r.on_tick(t + 100), StartOverlay);
    r.overlay_started(t + 100, Some(70));
    assert!(r.overlay().running());
    assert!(!r.overlay().gave_up());
}

#[test]
fn an_overlay_reset_starts_none_for_a_launch_without_one() {
    let mut c = Stage::new(without_overlay(setup_for(false)));
    c.start(0);
    c.game_spawned(0, 100);
    c.cgroup_populated();
    c.sock(100, "overlay-reset");
    assert_eq!(c.next_deadline(), NEVER);
    none(&c.on_tick(100), StartOverlay);
}

// ---- A sleep that meets a park ----

/// Power pressed just as the player goes home: `freeze sleep` reaches the stage around its park, and the wake finds no
/// launch in front, so its thaw never comes. Started again, the game must run and its menu be watched.
#[test]
fn a_kept_game_that_slept_as_it_was_parked_comes_back_thawed() {
    for sleep_first in [true, false] {
        let mut c = rescued();
        c.sock(10, "park");
        if sleep_first {
            c.channel(20, "freeze sleep");
        }
        c.cgroup_frozen(30, true);
        if !sleep_first {
            c.channel(40, "freeze sleep");
        }
        assert!(c.parked(), "{sleep_first}");
        c.overlay_exited(100);
        c.rescue_exited(100);
        let u = c.channel(60000, "unpark");
        assert_eq!(count(&u, CgroupFreeze(false)), 1, "{sleep_first}");
        assert!(!c.run_state().frozen(), "{sleep_first}");
        c.overlay_started(60000, Some(51));
        c.rescue_started(60000, Some(71));
        c.sock(61000, "heartbeat");
        let t = c.on_tick(63000);
        assert_eq!(count(&t, SignalOverlay(SIGKILL)), 1, "{sleep_first}");
    }
}

// ---- The menu's watch after a park that failed ----

/// A GPU that hangs keeps the game from freezing and stops the overlay's heartbeat: the park is refused and no beat
/// arms the watch again, so the watch from before it must go on.
#[test]
fn a_menu_that_hangs_in_a_failed_park_is_still_reset() {
    let mut c = rescued();
    c.sock(0, "heartbeat");
    c.sock(100, "park");
    one(&c.on_tick(600), reply("error frozen"));
    assert_eq!(c.next_deadline(), 2600); // from zero
    one(&c.on_tick(2600), SignalOverlay(SIGKILL));
}

#[test]
fn a_menu_that_closes_in_a_failed_park_is_not_watched() {
    let mut c = rescued();
    c.sock(0, "heartbeat");
    c.sock(100, "park");
    c.sock(200, "heartbeat off");
    one(&c.on_tick(600), reply("error frozen"));
    assert_eq!(c.next_deadline(), NEVER);
}

// ---- The clean close (CU-CLOSE58-1): Close Game over a program that writes a save's end as it ends ----

fn flycast_setup() -> StageSetup {
    let mut setup = setup_for(false);
    setup.launch.definition = b"flycast".to_vec();
    setup.launch.close_grace = 5000;
    setup.launch.close_clean = true;
    setup
}

fn flycast() -> Stage {
    Stage::with(flycast_setup())
}

#[test]
fn close_now_asks_and_the_games_end_ends_the_launch() {
    let mut r = flycast();
    r.sock(0, "pause");
    let a = r.sock(1000, "close now");
    one(&a, SignalGame(SIGTERM));
    none(&a, CgroupKill);
    assert!(!r.held());
    assert!(r.reply(1100, "status").contains("ladder=clean"));
    let a = r.game_exited(1200);
    one(&a, CgroupKill); // a child it forked goes with it
    r.cgroup_emptied(1210);
    let a = r.overlay_exited(1300);
    one(&a, Exit(EXIT_DONE));
}

#[test]
fn it_is_killed_once_it_does_nothing() {
    let mut r = flycast();
    r.sock(0, "close now");
    r.game_work(0, Some(1000000));
    assert!(r.next_deadline() <= 100);
    let mut reads = 0;
    let mut killed = None;
    for t in (100..=7000).step_by(100) {
        reads += count(&r.on_tick(t), ReadWork);
        if count(&r.game_work(t, Some(1000000)), CgroupKill) > 0 {
            killed = Some(t);
            break;
        }
    }
    assert_eq!(killed, Some(1500));
    assert_eq!(reads, 15);
    // The readings stop with it.
    none(&r.on_tick(2000), ReadWork);
}

#[test]
fn nothing_is_read_before_a_close() {
    let mut r = flycast();
    assert_eq!(r.next_deadline(), NEVER);
    r.sock(0, "close"); // nor in the ladder every program has
    none(&r.on_tick(5000), ReadWork);
}

#[test]
fn a_frozen_game_is_thawed_before_it_is_asked() {
    let mut r = flycast();
    r.channel(0, "freeze sleep");
    let a = r.sock(100, "close now");
    let thaw = at(&a, any::freeze);
    assert_eq!(a[thaw], CgroupFreeze(false));
    assert!(thaw < at(&a, any::signal_game));
}

#[test]
fn a_parked_one_is_thawed_before_it_is_asked() {
    for verb in ["close", "close now"] {
        let mut r = flycast();
        r.sock(0, "park");
        r.cgroup_frozen(10, true);
        assert!(r.parked(), "{verb}");
        let a = r.channel(100, verb);
        let thaw = at(&a, any::freeze);
        assert_eq!(a[thaw], CgroupFreeze(false), "{verb}");
        assert!(thaw < at(&a, any::signal_game), "{verb}");
        assert_eq!(count(&a, CgroupKill), 0, "{verb}");
        assert!(!r.parked(), "{verb}");
    }
}

#[test]
fn a_sleep_during_the_close_does_not_count() {
    let mut r = flycast();
    r.sock(0, "close now");
    r.game_work(0, Some(0));
    r.channel(1000, "freeze sleep");
    none(&r.on_tick(500000), CgroupKill);
    r.channel(500000, "thaw sleep");
    r.on_tick(500400);
    none(&r.game_work(500400, Some(0)), CgroupKill);
    r.on_tick(500500);
    one(&r.game_work(500500, Some(0)), CgroupKill);
}

#[test]
fn a_launch_asked_for_during_the_close_waits_for_it_and_then_starts() {
    let mut r = flycast();
    r.sock(0, "close now");
    assert_eq!(r.reply(500, "close keep"), "ok");
    assert_eq!(r.ladder().step(), Step::Clean); // the same close goes on
    assert_eq!(r.state(), GameState::Running);
    r.game_exited(900);
    let a = r.cgroup_emptied(910);
    assert_eq!(r.state(), GameState::Between);
    one(&a, sent("between"));
    let a = r.next_game(launch("ppsspp", "standalone"), 0);
    one(&a, SpawnGame);
    r.game_spawned(1100, 200);
    // The next one is stopped at once: the clean close was Flycast's.
    one(&r.sock(1200, "close now"), CgroupKill);
}

#[test]
fn a_power_off_during_the_close_waits_for_it_and_reports_no_save() {
    let mut r = flycast();
    r.sock(0, "close now");
    let a = r.channel(500, "close"); // Session::power()
    none(&a, any::signal_game);
    none(&a, CgroupKill);
    r.game_exited(900);
    for act in r.cgroup_emptied(910) {
        if let Channel(text) = act {
            assert!(!text.starts_with("closed"), "{text}");
        }
    }
}

#[test]
fn a_close_now_before_the_spawn_is_the_clean_one() {
    let mut c = Stage::new(flycast_setup());
    c.start(0);
    c.sock(10, "close now");
    let a = c.game_spawned(20, 100);
    one(&a, SignalGame(SIGTERM));
    none(&a, CgroupKill);
}

// ---- A menu over a game that is asked to end (CU-CLOSE58-6): the plane hook holds the game in its swap until the
// menu's socket closes, so the menus end before the request is sent. ----

/// A game with thimsy-rescue beside the overlay; `clean`: it is Flycast.
fn menus(retroarch: bool, clean: bool) -> Stage {
    let setup = if clean {
        flycast_setup()
    } else {
        setup_for(retroarch)
    };
    let mut stage = Stage::with(StageSetup {
        rescue: true,
        ..setup
    });
    stage.rescue_started(0, Some(70));
    stage
}

/// The CPU Quick Menu opens as thimsy-rescue's core opens it; stuck: over an overlay that holds the game.
fn open(stage: &mut Stage, stuck: bool) {
    if stuck {
        stage.sock(0, "pause");
    }
    stage.sock(10, "rescue-active 1");
    stage.sock(10, "pause rescue");
}

/// Both menus' ends and the summon's come before the request `ask`.
#[track_caller]
fn assert_menus_end_first(a: &[Act], overlay_too: bool, ask: impl What) {
    let rescue = at(a, any::signal_rescue);
    let asked = at(a, ask);
    let show = at(a, key("sys.gammaos.nano.show_overlay"));
    at(a, key("sys.gammaos.nano.qs_summon"));
    let overlays = usize::from(overlay_too);
    assert_eq!(count(a, SignalRescue(SIGKILL)), 1, "{overlay_too}");
    assert_eq!(count(a, SignalOverlay(SIGKILL)), overlays, "{overlay_too}");
    assert_eq!(count(a, any::signal_overlay), overlays, "{overlay_too}");
    assert_eq!(value(a, "sys.gammaos.nano.show_overlay"), "0");
    assert_eq!(value(a, "sys.gammaos.nano.qs_summon"), "0");
    assert!(show < rescue, "{overlay_too}");
    assert!(rescue < asked, "{overlay_too}");
    if overlay_too {
        let overlay = at(a, any::signal_overlay);
        assert!(show < overlay);
        assert!(overlay < asked);
    }
    assert_eq!(count(a, CgroupKill), 0, "{overlay_too}");
}

/// Power Off and Restart in the CPU Quick Menu, power held for 7 s and an empty battery: Session::power()'s `close`.
/// The menu stays up by itself, and RetroArch and Flycast behind it could not read the request.
#[test]
fn a_power_action_ends_the_cpu_menu_before_the_game_is_asked() {
    for stuck in [false, true] {
        let mut fly = menus(false, true);
        open(&mut fly, stuck);
        assert_menus_end_first(&fly.channel(1000, "close"), stuck, any::signal_game);
        let mut retroarch = menus(true, false);
        open(&mut retroarch, stuck);
        assert_menus_end_first(&retroarch.channel(1000, "close"), stuck, ra("QUIT"));
    }
}

#[test]
fn close_game_in_the_cpu_menu_asks_flycast_with_no_menu_left() {
    for stuck in [false, true] {
        let mut r = menus(false, true);
        open(&mut r, stuck);
        assert_menus_end_first(&r.sock(1000, "close now"), stuck, any::signal_game);
        assert_eq!(r.ladder().step(), Step::Clean, "{stuck}");
    }
}

/// OA-80: every other program is stopped at once, whatever holds it; the menus go with the launch.
#[test]
fn a_kill_at_once_leaves_the_menus_to_the_launchs_end() {
    for retroarch in [false, true] {
        let mut r = menus(retroarch, false);
        open(&mut r, true);
        let a = r.sock(1000, "close now");
        one(&a, CgroupKill);
        none(&a, any::signal_overlay);
        none(&a, any::signal_rescue);
        one(&a, any::set_key); // the closing key alone: no menu key is touched
        one(&a, key(KEY_GAME_CLOSING));
    }
}

/// The overlay lets the game go itself before its Close Game and at a shutdown, where it still saves.
#[test]
fn the_overlays_own_menu_is_left_to_the_overlay() {
    for verb in ["close", "close now", "close keep"] {
        let mut r = menus(false, true);
        r.sock(0, "pause");
        let a = r.sock(1000, verb);
        assert_eq!(count(&a, SignalGame(SIGTERM)), 1, "{verb}");
        assert_eq!(count(&a, any::signal_overlay), 0, "{verb}");
        assert_eq!(count(&a, any::signal_rescue), 0, "{verb}");
        assert_eq!(count(&a, any::set_key), 1, "{verb}"); // the closing key alone: no menu key is touched
        assert_eq!(count(&a, key(KEY_GAME_CLOSING)), 1, "{verb}");
    }
}

/// The cable pulled, or SIGTERM to the stage, with the Quick Menu open: nobody told the overlay.
#[test]
fn an_output_unplugged_under_the_quick_menu_ends_it() {
    for menu in [false, true] {
        let mut r = Stage::watched(setup_for(true));
        r.output_changed(0, true);
        if menu {
            r.sock(500, "pause");
        }
        r.output_changed(1000, false);
        let a = r.on_tick(3000);
        one(&a, ra("QUIT"));
        assert_eq!(count(&a, SignalOverlay(SIGKILL)), usize::from(menu));
        if menu {
            assert!(before(&a, any::signal_overlay, ra("QUIT")));
        }
    }
}

#[test]
fn a_sigterm_to_the_stage_under_the_quick_menu_ends_it() {
    let mut r = flycast();
    r.sock(0, "pause");
    let a = r.terminate(100);
    one(&a, SignalOverlay(SIGKILL));
    assert!(before(&a, any::signal_overlay, any::signal_game));
}

/// Neither comes back over the game that is ending, and the launch ends as ever.
#[test]
fn the_ended_menus_stay_away_until_the_launch_ends() {
    let mut r = menus(false, true);
    open(&mut r, true);
    r.sock(1000, "close now");
    r.game_work(1000, Some(0));
    let mut all = r.overlay_exited(1010);
    all.extend(r.rescue_exited(1010));
    one(&all, key(KEY_RESCUE_ACTIVE));
    assert!(!r.rescue_active());
    for t in (1100..=6900).step_by(100) {
        all.extend(r.on_tick(t));
        r.game_work(t, Some(t * 1000)); // it is writing
    }
    none(&all, StartOverlay);
    none(&all, StartRescue);
    none(&all, CgroupKill);
    r.game_exited(6950);
    one(&r.cgroup_emptied(6960), Exit(EXIT_DONE));
}

/// A game started from the overlay while Flycast ends: the next game has a CPU Quick Menu again.
#[test]
fn the_next_game_of_a_switch_gets_the_cpu_menu_back() {
    let mut r = menus(false, true);
    open(&mut r, false);
    r.sock(1000, "close now");
    r.rescue_exited(1010);
    assert_eq!(r.reply(1100, "close keep"), "ok");
    r.game_exited(1200);
    r.cgroup_emptied(1210);
    assert_eq!(r.state(), GameState::Between);
    let a = r.next_game(launch("ppsspp", "standalone"), 0);
    one(&a, StartRescue);
}

/// The Quick Menu opened just as the hook refuses the move: the game must still read the request to end.
#[test]
fn a_move_that_fails_under_the_quick_menu_ends_it() {
    let mut r = moved("HDMI-A-1");
    r.unpark(1000, "unpark - 0");
    r.sock(1050, "pause menu");
    let a = r.sock(1100, "lease refused");
    one(&a, SignalGame(SIGTERM));
    one(&a, SignalOverlay(SIGKILL));
    assert!(before(&a, any::signal_overlay, any::signal_game));
}

/// The Quick Menu opened while the game saves: Nano holds no game whose key says that it is closing.
#[test]
fn nano_is_told_before_a_program_that_is_waited_for_is_asked() {
    for verb in ["close", "close now", "close keep"] {
        let mut r = flycast();
        let a = r.sock(0, verb);
        assert_eq!(value(&a, KEY_GAME_CLOSING), "1", "{verb}");
        assert!(
            before(&a, key(KEY_GAME_CLOSING), any::signal_game),
            "{verb}"
        );
    }
}

/// Left at 1, the next game would run on under every menu.
#[test]
fn the_closing_key_goes_once_a_switchs_old_game_is_gone() {
    let mut r = Stage::running(false);
    assert_eq!(last_value(&r.sock(0, "close keep"), KEY_GAME_CLOSING), "1");
    r.game_exited(100);
    let a = r.cgroup_emptied(110);
    assert_eq!(r.state(), GameState::Between);
    assert_eq!(last_value(&a, KEY_GAME_CLOSING), "");
}

/// A kept game closed behind another: the key is the front game's, which goes on being held.
#[test]
fn a_parked_games_close_leaves_the_closing_key_alone() {
    let mut r = flycast();
    r.sock(0, "park");
    r.cgroup_frozen(10, true);
    assert!(r.parked());
    r.overlay_exited(20);
    let mut all = r.channel(100, "close");
    one(&all, SignalGame(SIGTERM));
    all.extend(r.game_exited(200));
    all.extend(r.cgroup_emptied(210));
    one(&all, Exit(EXIT_DONE));
    none(&all, key(KEY_GAME_CLOSING));
}

/// The CPU Quick Menu holds the game by being shown, so one opened after the request ends as one that was open before
/// it; the Quick Menu, which does not hold it, is what the next press opens.
#[test]
fn a_cpu_menu_opened_over_a_game_that_is_ending_is_ended() {
    let mut r = menus(false, true);
    r.sock(0, "close now");
    let a = r.sock(500, "rescue-active 1");
    one(&a, SignalRescue(SIGKILL));
    none(&a, any::signal_overlay);
    let a = r.rescue_exited(510);
    one(&a, key(KEY_RESCUE_SVC));
    assert_eq!(value(&a, KEY_RESCUE_SVC), "stopped");
    assert!(!r.rescue_active());
    let mut open = menus(false, true); // no close: the menu stays
    let a = open.sock(500, "rescue-active 1");
    none(&a, any::signal_rescue);
}
