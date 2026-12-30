// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use thimsy_base::process::{SIGCONT, SIGKILL, SIGTERM};

use crate::core::ladder::{Ladder, LadderConfig, Step};
use crate::core::{Act, Acts, Ms, NEVER};

/// How many of the actions are of a kind.
macro_rules! count {
    ($acts:expr, $($kind:tt)+) => {
        $acts.iter().filter(|act| matches!(act, $($kind)+)).count()
    };
}
pub(super) use count;

/// How often a command was written to RetroArch.
pub(super) fn written(acts: &[Act], command: &str) -> usize {
    count!(acts, Act::WriteRa(text) if text == command)
}

fn ladder(retroarch: bool, have_cgroup: bool) -> Ladder {
    Ladder::new(LadderConfig::default(), retroarch, have_cgroup)
}

#[test]
fn retroarch_gets_quit_then_sigterm_after_3s_then_the_kill_after_3s_more() {
    let mut l = ladder(true, true);
    let a = l.close(1000);
    assert_eq!(written(&a, "QUIT"), 1);
    assert_eq!(count!(a, Act::SignalGame(_)), 0);
    assert_eq!(count!(l.on_tick(3999), Act::SignalGame(_)), 0);
    assert_eq!(l.next_deadline(), 4000);
    let a = l.on_tick(4000);
    assert_eq!(l.step(), Step::Term);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert_eq!(count!(a, Act::SignalGame(SIGCONT)), 1);
    assert_eq!(count!(a, Act::SignalGame(SIGTERM)), 1);
    assert_eq!(count!(a, Act::CgroupKill), 0);
    let a = l.on_tick(7000);
    assert_eq!(l.step(), Step::Killed);
    assert_eq!(count!(a, Act::CgroupKill), 1);
    assert_eq!(l.next_deadline(), 17000);
}

/// CU-AUTOSAVE-OFF-3: with quit_press_twice on, the first QUIT only shows "press again"; a second one within
/// RetroArch's 3 s quits.
#[test]
fn retroarch_gets_quit_again_one_and_two_seconds_later() {
    let mut l = ladder(true, true);
    l.close(1000);
    assert_eq!(l.next_deadline(), 2000);
    assert!(l.on_tick(1999).is_empty());
    assert_eq!(written(&l.on_tick(2000), "QUIT"), 1);
    assert_eq!(l.next_deadline(), 3000);
    assert_eq!(written(&l.on_tick(3000), "QUIT"), 1);
    assert_eq!(l.next_deadline(), 4000); // no fourth
    assert!(l.on_tick(3500).is_empty());
}

#[test]
fn no_quit_again_once_retroarch_has_ended() {
    let mut l = ladder(true, true);
    l.close(0);
    l.main_exited(500);
    assert!(l.on_tick(1000).is_empty());
}

#[test]
fn other_games_are_asked_once() {
    let mut l = ladder(false, true);
    l.close(0);
    assert_eq!(l.next_deadline(), 3000);
    assert!(l.on_tick(2500).is_empty());
}

#[test]
fn quit_again_waits_while_the_game_is_frozen() {
    let mut l = ladder(true, true);
    l.close(0);
    l.hold(500, true);
    assert!(l.on_tick(5000).is_empty());
    l.hold(10500, false);
    assert_eq!(l.next_deadline(), 11000);
    assert_eq!(written(&l.on_tick(11000), "QUIT"), 1);
}

/// CU-AUTOSAVE-OFF-2: the state is asked for before the quit, or the quit would not know of it.
#[test]
fn close_save_asks_for_the_state_before_quit() {
    let mut l = ladder(true, true);
    let a = l.close_save(0);
    let index = |command: &str| {
        a.iter()
            .position(|act| matches!(act, Act::WriteRa(text) if text == command))
    };
    let save = index("THIMSY_SAVE_ON_QUIT").expect("the state is asked for");
    let quit = index("QUIT").expect("QUIT is written");
    assert!(save < quit);
    assert_eq!(l.step(), Step::Graceful);
    assert_eq!(written(&l.on_tick(1000), "THIMSY_SAVE_ON_QUIT"), 0);
    assert!(l.close_save(1100).is_empty()); // asked already
}

#[test]
fn an_ordinary_close_asks_for_no_state() {
    let mut l = ladder(true, true);
    let mut a = l.close(0);
    a.extend(l.on_tick(1000));
    a.extend(l.on_tick(3000));
    assert_eq!(written(&a, "THIMSY_SAVE_ON_QUIT"), 0);
}

/// Close Game or a switch, and power is held before RetroArch has quit.
#[test]
fn close_save_during_a_close_still_asks_for_the_state() {
    let mut l = ladder(true, true);
    l.close(0);
    let a = l.close_save(500);
    assert_eq!(written(&a, "THIMSY_SAVE_ON_QUIT"), 1);
    assert_eq!(written(&a, "QUIT"), 0); // its next one comes at 1 s
    assert_eq!(l.next_deadline(), 1000);
    let mut late = ladder(true, true);
    late.close(0);
    late.on_tick(3000);
    assert_eq!(written(&late.close_save(3100), "THIMSY_SAVE_ON_QUIT"), 1);
    let mut gone = ladder(true, true);
    gone.close_now(0);
    assert!(gone.close_save(100).is_empty());
}

#[test]
fn close_save_of_another_game_is_a_plain_close() {
    let mut l = ladder(false, true);
    let a = l.close_save(0);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert_eq!(count!(a, Act::SignalGame(SIGTERM)), 1);
}

#[test]
fn a_switchs_next_game_is_asked_for_its_own_state() {
    let mut l = ladder(true, true);
    l.close_save(0);
    l.reset(true, 3000, false);
    assert_eq!(l.next_deadline(), NEVER);
    assert_eq!(written(&l.close_save(100), "THIMSY_SAVE_ON_QUIT"), 1);
}

/// Joey64 writes its recovery state and copies its saves for up to 12 s after SIGTERM: its definition asks 15 s, and
/// nothing is killed before them.
#[test]
fn an_asked_grace_is_waited_before_the_second_step_and_the_kill() {
    let config = LadderConfig {
        grace: 15000,
        ..LadderConfig::default()
    };
    let mut l = Ladder::new(config, false, true);
    assert_eq!(l.close_ms(), 18000);
    let a = l.close(1000);
    assert_eq!(count!(a, Act::SignalGame(SIGTERM)), 1);
    assert_eq!(l.next_deadline(), 16000);
    assert!(l.on_tick(15999).is_empty());
    let a = l.on_tick(16000);
    assert_eq!(l.step(), Step::Term);
    assert_eq!(count!(a, Act::CgroupKill), 0);
    let a = l.on_tick(19000);
    assert_eq!(count!(a, Act::CgroupKill), 1);
}

#[test]
fn a_switchs_next_game_has_its_own_grace() {
    let mut l = ladder(true, true);
    assert_eq!(l.close_ms(), 6000);
    l.close(0);
    l.reset(false, 5000, false);
    assert_eq!(l.step(), Step::Idle);
    l.close(100);
    assert_eq!(l.next_deadline(), 5100);
}

#[test]
fn other_games_get_sigterm_first() {
    let mut l = ladder(false, true);
    let a = l.close(0);
    assert_eq!(count!(a, Act::SignalGame(SIGTERM)), 1);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
}

#[test]
fn close_now_is_the_kill_at_once_with_no_quit_key_or_sigterm() {
    let mut l = ladder(true, true);
    let a = l.close_now(500);
    assert_eq!(l.step(), Step::Killed);
    assert_eq!(count!(a, Act::CgroupKill), 1);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert_eq!(count!(a, Act::SignalGame(_)), 0);
}

#[test]
fn close_now_during_the_ladder_skips_the_rest() {
    let mut l = ladder(false, true);
    l.close(0);
    let a = l.close_now(1000);
    assert_eq!(count!(a, Act::CgroupKill), 1);
    assert_eq!(l.next_deadline(), 11000);
    // The graceful step's deadline is gone: no SIGTERM at 3 s.
    let a = l.on_tick(3000);
    assert_eq!(count!(a, Act::SignalGame(_)), 0);
}

#[test]
fn a_second_close_changes_nothing() {
    let mut l = ladder(false, true);
    l.close(0);
    assert!(l.close(2000).is_empty());
    assert_eq!(l.next_deadline(), 3000);
}

#[test]
fn the_main_process_ending_kills_the_rest_of_the_cgroup() {
    let mut l = ladder(false, true);
    let a = l.main_exited(100);
    assert_eq!(count!(a, Act::CgroupKill), 1);
    assert!(l.main_exited(200).is_empty());
}

#[test]
fn without_a_cgroup_the_group_gets_sigkill() {
    let mut l = ladder(false, false);
    let a = l.close_now(0);
    assert_eq!(count!(a, Act::CgroupKill), 0);
    assert_eq!(count!(a, Act::SignalGame(SIGKILL)), 1);
}

#[test]
fn an_unkillable_game_is_given_up_after_10s() {
    let mut l = ladder(false, true);
    l.close_now(0);
    assert!(l.on_tick(9999).is_empty());
    l.on_tick(10000);
    assert_eq!(l.step(), Step::GaveUp);
    assert_eq!(l.next_deadline(), NEVER);
}

#[test]
fn finished_stops_every_timer() {
    let mut l = ladder(true, true);
    l.close(0);
    l.finished();
    assert_eq!(l.next_deadline(), NEVER);
    assert!(l.on_tick(100000).is_empty());
    assert!(l.close_now(100000).is_empty());
}

// ---- The clean close (CU-CLOSE58-1; Android's ThimsyCleanClose): Flycast's `close now` ----

fn clean_ladder() -> Ladder {
    let config = LadderConfig {
        grace: 5000, // Flycast's
        clean: true,
        ..LadderConfig::default()
    };
    Ladder::new(config, false, true)
}

/// Runs the ladder's ticks to `until`, answering each reading with cpu_usec(now). Returns when the kill came.
fn killed_at(
    l: &mut Ladder,
    from: Ms,
    until: Ms,
    cpu_usec: impl Fn(Ms) -> Option<i64>,
) -> Option<Ms> {
    for t in (from..=until).step_by(10) {
        let mut a: Acts = l.on_tick(t);
        if count!(a, Act::ReadWork) > 0 {
            a.extend(l.work(t, cpu_usec(t)));
        }
        if count!(a, Act::CgroupKill) > 0 {
            return Some(t);
        }
        assert_eq!(count!(a, Act::SignalGame(_)), 0, "asked twice, at {t}");
    }
    None
}

#[test]
fn close_now_asks_the_program_to_end_and_does_not_kill_it() {
    let mut l = clean_ladder();
    let a = l.close_now(1000);
    assert_eq!(l.step(), Step::Clean);
    assert!(l.running());
    assert_eq!(count!(a, Act::SignalGame(SIGCONT)), 1);
    assert_eq!(count!(a, Act::SignalGame(SIGTERM)), 1);
    assert_eq!(count!(a, Act::CgroupKill), 0);
    assert_eq!(count!(a, Act::ReadWork), 1);
}

#[test]
fn one_that_ends_at_once_is_swept_up_at_once() {
    let mut l = clean_ladder();
    l.close_now(0);
    let a = l.main_exited(80); // a child it forked, still running, goes with it
    assert_eq!(l.step(), Step::Killed);
    assert_eq!(count!(a, Act::CgroupKill), 1);
    assert!(l.work(100, Some(5_000_000)).is_empty()); // a reading that comes late changes nothing
}

#[test]
fn one_that_writes_for_three_seconds_is_waited_for() {
    let mut l = clean_ladder();
    l.close_now(0);
    l.work(0, Some(500_000));
    let at = killed_at(&mut l, 10, 3000, |t| Some(500_000 + t * 300)); // 30 % of a core
    assert_eq!(at, None);
    assert_eq!(l.step(), Step::Clean);
    assert_eq!(count!(l.main_exited(3010), Act::CgroupKill), 1);
}

#[test]
fn one_that_does_nothing_is_killed_after_one_and_a_half_seconds() {
    let mut l = clean_ladder();
    l.close_now(0);
    l.work(0, Some(500_000));
    let at = killed_at(&mut l, 10, 7000, |_| Some(500_000));
    assert_eq!(at, Some(1500));
}

#[test]
fn the_idle_limit_counts_from_its_last_work() {
    let mut l = clean_ladder();
    l.close_now(0);
    l.work(0, Some(0));
    let at = killed_at(&mut l, 10, 7000, |t| Some(t.min(2000) * 1000));
    assert_eq!(at, Some(3500));
}

/// Less than a clock tick in all is no work, as Android's reading cannot show it.
#[test]
fn a_few_microseconds_are_no_work() {
    let mut l = clean_ladder();
    l.close_now(0);
    l.work(0, Some(0));
    assert_eq!(killed_at(&mut l, 10, 7000, Some), Some(1500));
}

/// A hung program that spins looks busy: the total limit covers it.
#[test]
fn one_that_spins_is_killed_after_six_seconds() {
    let mut l = clean_ladder();
    l.close_now(0);
    l.work(0, Some(0));
    let at = killed_at(&mut l, 10, 7000, |t| Some(t * 1000));
    assert_eq!(at, Some(6000));
}

#[test]
fn one_whose_work_cannot_be_read_has_the_total_limit_alone() {
    let mut l = clean_ladder();
    l.close_now(0);
    l.work(0, None);
    assert_eq!(killed_at(&mut l, 10, 7000, |_| None), Some(6000));
}

#[test]
fn a_second_close_now_and_a_close_wait_for_the_first() {
    let mut l = clean_ladder();
    l.close_now(0);
    l.work(0, Some(0));
    assert!(l.close_now(1000).is_empty());
    assert!(l.close(1200).is_empty()); // a power-off meanwhile
    assert_eq!(l.step(), Step::Clean);
    let at = killed_at(&mut l, 1200, 7000, |_| Some(0));
    assert_eq!(at, Some(1500)); // counted from the first
}

#[test]
fn close_now_during_a_close_counts_its_sigterm_as_the_asking() {
    let mut l = clean_ladder();
    l.close(0);
    let a = l.close_now(2000);
    assert_eq!(count!(a, Act::SignalGame(_)), 0); // it has its SIGTERM
    assert_eq!(count!(a, Act::CgroupKill), 0);
    assert_eq!(l.step(), Step::Clean);
    l.work(2000, Some(0));
    let at = killed_at(&mut l, 2010, 9000, |t| Some(t * 1000));
    assert_eq!(at, Some(6000)); // six seconds from the `close`
}

#[test]
fn close_now_six_seconds_into_a_close_is_the_kill() {
    let mut l = clean_ladder();
    l.close(0);
    l.on_tick(5000);
    assert_eq!(l.step(), Step::Term);
    assert_eq!(count!(l.close_now(6500), Act::CgroupKill), 1);
}

#[test]
fn the_time_it_is_frozen_does_not_count() {
    let mut l = clean_ladder();
    l.close_now(0);
    l.work(0, Some(0));
    l.hold(1000, true);
    assert_eq!(l.next_deadline(), NEVER);
    assert!(l.on_tick(60000).is_empty());
    assert!(l.work(60000, Some(0)).is_empty());
    l.hold(100000, false);
    let at = killed_at(&mut l, 100000, 110000, |_| Some(0));
    assert_eq!(at, Some(100500)); // 1 s was gone before it
}

#[test]
fn a_frozen_games_ladder_stands_still_too() {
    let mut l = ladder(false, true);
    l.close(0);
    l.hold(1000, true);
    assert!(l.on_tick(50000).is_empty());
    l.hold(50000, false);
    assert_eq!(l.next_deadline(), 52000);
    // Not the wait for the kill, which a frozen game takes too.
    l.on_tick(52000);
    l.on_tick(55000);
    assert_eq!(l.step(), Step::Killed);
    l.hold(55000, true);
    assert_eq!(l.next_deadline(), 65000);
}

/// OA-80: RetroArch's Close Game saves nothing, whatever a definition says.
#[test]
fn never_for_retroarch() {
    let config = LadderConfig {
        clean: true,
        ..LadderConfig::default()
    };
    let mut l = Ladder::new(config, true, true);
    assert!(!l.clean());
    assert_eq!(count!(l.close_now(0), Act::CgroupKill), 1);
}

#[test]
fn a_switchs_next_game_has_its_own() {
    let mut l = clean_ladder();
    l.reset(false, 3000, false);
    assert_eq!(count!(l.close_now(0), Act::CgroupKill), 1);
    l.reset(false, 5000, true);
    assert_eq!(count!(l.close_now(0), Act::SignalGame(SIGTERM)), 1);
}
