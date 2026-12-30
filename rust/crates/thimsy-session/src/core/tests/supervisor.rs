// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use thimsy_base::process::{SIGCONT, SIGKILL, SIGTERM};

use crate::core::supervisor::*;
use crate::core::{Ms, NEVER};

/// Nano runs as pid 100 from 0 on.
fn started(deferred_ran: bool) -> Supervisor {
    let mut s = Supervisor::default();
    assert_eq!(s.start(0, deferred_ran, true), [Action::SpawnNano]);
    s.nano_started(0, Some(100));
    s
}

fn signal(pgid: i32, signal: i32) -> Action {
    Action::SignalGroup { pgid, signal }
}

/// The tick at `at` starts Nano, which runs as `pid` from then on.
fn nano_starts(s: &mut Supervisor, at: Ms, pid: i32) {
    assert!(s.on_tick(at).contains(&Action::SpawnNano), "at {at}");
    s.nano_started(at, Some(pid));
}

/// Nano ends by a crash.
fn crash(s: &mut Supervisor, at: Ms) {
    assert_eq!(s.nano_exited(at, None, false), None);
}

/// Nano ends for a launch, and no game runs.
fn launch_over(s: &mut Supervisor, at: Ms) {
    assert_eq!(s.nano_exited(at, None, true), None);
}

#[test]
fn starts_nano_at_once_and_padd_when_it_is_not_running() {
    let mut s = Supervisor::default();
    let both = [Action::SpawnNano, Action::SpawnPadd];
    assert_eq!(s.start(0, false, false), both);
    let mut s = Supervisor::default();
    assert!(!s.start(0, false, true).contains(&Action::SpawnPadd));
}

#[test]
fn nano_crashes_back_off_and_a_long_run_resets_it() {
    let mut s = started(false);
    s.first_frame(0); // no deferred-services fallback timer in the way
    let mut t = 0;
    for want in [1000, 2000, 4000, 8000, 16000, 30000, 30000] {
        t += 500; // crashed half a second after starting
        crash(&mut s, t);
        assert_eq!(s.nano_backoff(), want);
        assert_eq!(s.next_deadline(), t + want);
        assert_eq!(s.on_tick(t + want - 1), []);
        t += want;
        nano_starts(&mut s, t, 200);
    }
    // Ran for a minute: started again at once, and the back-off starts over.
    t += 60000;
    s.nano_exited(t, None, false);
    assert_eq!(s.nano_backoff(), 0);
    nano_starts(&mut s, t, 201);
    s.nano_exited(t + 100, None, false);
    assert_eq!(s.nano_backoff(), 1000);
}

/// CU-NANO-HEAP-2: a crash before the launch was asked for counts as any crash, and so does one of the Nano that was to
/// hand it over; one after the request starts the launch.
#[test]
fn a_crash_on_the_way_to_a_launch() {
    let mut s = started(false);
    s.first_frame(0);
    crash(&mut s, 60000);
    nano_starts(&mut s, 60000, 101); // it had run for long: at once
    crash(&mut s, 60050);
    assert_eq!(s.nano_backoff(), 1000);
    nano_starts(&mut s, 61050, 102);
    assert_eq!(s.launch_requested(), None);
    let end = s.nano_exited(61110, None, false);
    assert_eq!(end, Some(Action::BeginLaunch));
}

#[test]
fn a_failed_spawn_counts_as_a_crash() {
    let mut s = Supervisor::default();
    s.start(0, false, true);
    s.nano_started(0, None);
    assert!(!s.nano_running());
    assert_eq!(s.next_deadline(), 1000);
}

#[test]
fn nano_leaving_a_game_running_comes_back_when_the_game_ends() {
    let mut s = started(false);
    s.first_frame(0);
    let end = s.nano_exited(1000, Some(555), false);
    assert_eq!(end, Some(Action::WatchGame(555)));
    assert!(s.waiting_for_game());
    assert_eq!(s.on_tick(100000), []); // nothing while the game runs
    assert_eq!(s.game_exited(200000), Some(Action::SpawnNano));
    assert!(!s.waiting_for_game());
    s.nano_started(200000, Some(300));
    assert!(s.nano_running());
}

/// linux-host-impls-6: Nano exits after every launch. A launch that left no game running (it could not start, or the
/// game ended at once) is not a crash: Nano comes back at once and the back-off that crashes built up is reset.
#[test]
fn nano_exiting_for_a_launch_is_not_a_crash() {
    let mut s = started(false);
    s.first_frame(0);
    crash(&mut s, 500); // half a second in
    assert_eq!(s.nano_backoff(), 1000);
    nano_starts(&mut s, 1500, 200);
    // Short launches, up to the free restarts
    for t in [3000, 4500, 6000] {
        launch_over(&mut s, t);
        assert_eq!(s.nano_backoff(), 0);
        assert_eq!(s.next_deadline(), t);
        nano_starts(&mut s, t, 300);
    }
    // A game still running wins: Nano waits for it, whatever the status.
    let end = s.nano_exited(20000, Some(555), true);
    assert_eq!(end, Some(Action::WatchGame(555)));
    assert_eq!(s.on_tick(25000), []);
    assert_eq!(s.game_exited(26000), Some(Action::SpawnNano));
    s.nano_started(26000, Some(400));
    crash(&mut s, 26100); // and a short run that is not a launch's end is a crash again
    assert_eq!(s.nano_backoff(), 1000);
}

#[test]
fn deferred_services_run_once_at_the_first_frame() {
    let mut s = started(false);
    assert_eq!(s.first_frame(800), Some(Action::RunDeferred));
    assert_eq!(s.first_frame(900), None);
    assert!(!s.on_tick(100000).contains(&Action::RunDeferred));
}

#[test]
fn deferred_services_run_anyway_when_no_frame_comes() {
    let mut s = started(false);
    assert_eq!(s.next_deadline(), 30000);
    assert_eq!(s.on_tick(29999), []);
    assert_eq!(s.on_tick(30000), [Action::RunDeferred]);
    assert_eq!(s.first_frame(31000), None);
}

#[test]
fn a_respawned_session_does_not_run_deferred_services_again() {
    let mut s = started(true);
    assert_eq!(s.first_frame(10), None);
    assert!(!s.on_tick(100000).contains(&Action::RunDeferred));
}

#[test]
fn quit_terminates_then_kills() {
    let mut s = started(false);
    let quit = [signal(4242, SIGCONT), signal(4242, SIGTERM)];
    assert_eq!(s.quit_game(1000, 4242), quit);
    assert_eq!(s.on_tick(3999), []);
    assert_eq!(s.on_tick(4000), [signal(4242, SIGKILL)]);
    assert_eq!(s.quit_game(5000, 0), []);
    assert_eq!(s.quit_game(5000, 1), []);
}

#[test]
fn scrape_starts_once_while_running() {
    let mut s = started(false);
    assert_eq!(s.scrape_requested(), Some(Action::SpawnScrape));
    assert_eq!(s.scrape_requested(), None); // still starting
    s.scrape_started(Some(700));
    assert_eq!(s.scrape_requested(), None); // running: it reads the queue itself
    s.scrape_exited();
    assert_eq!(s.scrape_requested(), Some(Action::SpawnScrape));
}

#[test]
fn padd_is_restarted_with_back_off() {
    let mut s = started(false);
    s.padd_exited(100);
    assert_eq!(s.on_tick(1099), []);
    assert_eq!(s.on_tick(1100), [Action::SpawnPadd]);
    s.padd_started(1100, Some(50));
    s.padd_exited(1200);
    assert_eq!(s.on_tick(3199), []);
    assert_eq!(s.on_tick(3200), [Action::SpawnPadd]);
}

#[test]
fn nothing_starts_after_shutdown() {
    let mut s = started(false);
    s.shutdown();
    s.nano_exited(100, None, false);
    s.padd_exited(100);
    assert_eq!(s.on_tick(1000000), []);
    assert_eq!(s.scrape_requested(), None);
    assert_eq!(s.first_frame(10), None);
    assert_eq!(s.next_deadline(), NEVER);
}

/// A game asked to quit twice is killed QUIT_KILL after the first request, not the last.
#[test]
fn asking_a_game_to_quit_again_does_not_put_its_kill_off() {
    let mut s = started(true);
    s.quit_game(1000, 4242);
    assert_eq!(s.quit_game(3500, 4242).len(), 2);
    assert_eq!(s.on_tick(4000), [signal(4242, SIGKILL)]);
    assert_eq!(s.on_tick(7000), []);
}

/// A Nano that hangs in its SIGTERM is killed, so the restart it was asked for still comes.
#[test]
fn a_nano_that_ignores_the_restart_is_killed() {
    let mut s = started(true);
    assert_eq!(s.nano_pid(), Some(100));
    assert_eq!(s.restart_nano(5000), Some(signal(100, SIGTERM)));
    s.restart_nano(8000); // asked again: the time of the first request counts
    assert_eq!(s.on_tick(9999), []);
    assert_eq!(s.on_tick(10000), [signal(100, SIGKILL)]);
    s.nano_exited(10010, None, false);
    nano_starts(&mut s, 10010, 777);
    assert_eq!(s.on_tick(20000), []); // the new one is left alone
}

/// Nano asked for a launch, then a restart was asked for (eMMC nodes that appeared late): the launch starts, and the
/// Nano after it needs no second restart.
#[test]
fn a_restart_does_not_drop_the_pending_launch() {
    let mut s = started(true);
    s.first_frame(2000);
    assert_eq!(s.launch_requested(), None);
    assert_eq!(s.restart_nano(20010), Some(signal(100, SIGTERM)));
    let end = s.nano_exited(20100, None, false);
    assert_eq!(end, Some(Action::BeginLaunch));
    assert_eq!(s.on_tick(30000), []);
    assert_eq!(s.launch_ended(60000), Some(Action::SpawnNano));
    s.nano_started(60000, Some(300));
    s.nano_exited(100000, None, true); // no restart is left over: a launch cycle as any
    assert_eq!(s.nano_backoff(), 0);
}

#[test]
fn restart_nano_stops_it_and_starts_it_at_once() {
    let mut s = started(false);
    assert_eq!(s.restart_nano(5000), Some(signal(100, SIGTERM)));
    s.nano_exited(5100, None, false);
    assert_eq!(s.on_tick(5100), [Action::SpawnNano]);
}

/// REV4-2 left a launch that fails at Nano's start on every run free to restart Nano at once forever. Quick launch
/// cycles (shorter than LAUNCH_LOOP_WINDOW) are free up to LAUNCH_LOOP_FREE_RESTARTS in a row, then wait the crash
/// back-off; a long cycle ends the run and resets the back-off.
#[test]
fn a_launch_loop_backs_off() {
    let mut s = started(false);
    s.first_frame(0);
    let mut t = 0;
    for quick in 1..=3 {
        // Free: Nano at once
        t += 500;
        launch_over(&mut s, t);
        assert_eq!(s.quick_launches(), quick);
        assert_eq!(s.nano_backoff(), 0);
        nano_starts(&mut s, t, 200);
    }
    for want in [1000, 2000, 4000, 8000, 16000, 30000, 30000] {
        t += 500;
        launch_over(&mut s, t);
        assert_eq!(s.nano_backoff(), want);
        assert_eq!(s.next_deadline(), t + want);
        assert_eq!(s.on_tick(t + want - 1), []);
        t += want;
        nano_starts(&mut s, t, 300);
    }
    // A run as long as the window (the user browsed, then launched): at once, the run over.
    t += 10000;
    launch_over(&mut s, t);
    assert_eq!(s.quick_launches(), 0);
    assert_eq!(s.nano_backoff(), 0);
    assert_eq!(s.on_tick(t), [Action::SpawnNano]);
}

/// A game that ends soon after Nano started (it crashed at its start, say) makes a quick cycle too: Nano is started
/// again by on_tick after the back-off, not by game_exited at once.
#[test]
fn a_game_that_ends_at_once_counts_as_a_quick_cycle() {
    let mut s = started(false);
    s.first_frame(0);
    let mut t = 0;
    let watched = |game| Some(Action::WatchGame(game));
    for _ in 0..3 {
        t += 400;
        assert_eq!(s.nano_exited(t, Some(555), true), watched(555));
        t += 100;
        assert_eq!(s.game_exited(t), Some(Action::SpawnNano));
        s.nano_started(t, Some(200));
    }
    t += 400;
    assert_eq!(s.nano_exited(t, Some(555), true), watched(555));
    t += 100;
    assert_eq!(s.game_exited(t), None);
    assert!(!s.waiting_for_game());
    assert_eq!(s.nano_backoff(), 1000);
    assert_eq!(s.next_deadline(), t + 1000);
    assert_eq!(s.on_tick(t + 999), []);
    nano_starts(&mut s, t + 1000, 300);
    // A game played for a while: Nano at once when it ends, and the run of quick cycles is over.
    t += 1000;
    assert_eq!(s.nano_exited(t + 400, Some(556), true), watched(556));
    assert_eq!(s.game_exited(t + 600000), Some(Action::SpawnNano));
    assert_eq!(s.quick_launches(), 0);
    assert_eq!(s.nano_backoff(), 0);
}

/// A restart asked for (restart-nano) starts over: the next quick cycles are free.
#[test]
fn a_restart_request_ends_a_launch_loop() {
    let mut s = started(false);
    s.first_frame(0);
    let mut t = 0;
    for _ in 0..4 {
        t += 500;
        s.nano_exited(t, None, true);
        t += s.nano_backoff();
        nano_starts(&mut s, t, 200);
    }
    assert_eq!(s.quick_launches(), 4);
    assert_eq!(s.restart_nano(t + 100), Some(signal(200, SIGTERM)));
    assert_eq!(s.quick_launches(), 0);
    s.nano_exited(t + 200, None, false);
    nano_starts(&mut s, t + 200, 300);
    s.nano_exited(t + 700, None, true);
    assert_eq!(s.quick_launches(), 1);
    assert_eq!(s.next_deadline(), t + 700);
}

/// w5-linux-6: a user trying games that fail at once (a missing core, a bad ROM) has the menu on screen for a few
/// seconds before each launch: never held back, however quick the cycles. Only a cycle in which Nano was on screen
/// under LAUNCH_LOOP_ACT (or never) is quick.
#[test]
fn a_user_trying_games_that_fail_is_not_held_back() {
    let mut s = started(true);
    let mut t = 0;
    for _ in 0..8 {
        s.first_frame(t + 1500); // Nano's menu up 1.5 s after its start
        t += 1500 + 2500; // the user picks a game 2.5 s later; it fails at once
        launch_over(&mut s, t);
        assert_eq!(s.quick_launches(), 0);
        assert_eq!(s.nano_backoff(), 0);
        nano_starts(&mut s, t, 200);
    }
    // The same with a game that ends at once.
    for _ in 0..8 {
        s.first_frame(t + 1500);
        t += 4000;
        let end = s.nano_exited(t, Some(555), true);
        assert_eq!(end, Some(Action::WatchGame(555)));
        t += 200;
        assert_eq!(s.game_exited(t), Some(Action::SpawnNano));
        s.nano_started(t, Some(300));
    }
    assert_eq!(s.quick_launches(), 0);
}

/// An auto-launch: Nano asks for the launch as soon as its menu is up, or before.
#[test]
fn a_launch_right_after_the_first_frame_is_quick() {
    let mut s = started(true);
    let mut t = 0;
    for quick in 1..=3 {
        s.first_frame(t + 1500);
        t += 1500 + 300;
        launch_over(&mut s, t);
        assert_eq!(s.quick_launches(), quick);
        nano_starts(&mut s, t, 200);
    }
    s.first_frame(t + 1500);
    t += 1500 + 1999;
    launch_over(&mut s, t);
    assert_eq!(s.nano_backoff(), 1000);
    assert_eq!(s.next_deadline(), t + 1000);
    // A first frame of an earlier Nano does not count for the next one: it was never on screen.
    nano_starts(&mut s, t + 1000, 300);
    launch_over(&mut s, t + 1500);
    assert_eq!(s.nano_backoff(), 2000);
    // A first frame while no Nano runs is not taken for the next one's.
    s.first_frame(t + 2000);
    nano_starts(&mut s, t + 3500, 301);
    launch_over(&mut s, t + 9000);
    assert_eq!(s.nano_backoff(), 4000);
}

/// CHARGE-SCREEN (CU-CHARGE-SCREEN-3): a module holds Nano before the session starts it (the charge screen). No Nano
/// and no deferred services until the module ends its launch; then Nano starts at once, and its first frame runs the
/// deferred services.
#[test]
fn a_launch_held_before_the_start_keeps_nano_and_the_deferred_services_back() {
    let mut s = Supervisor::default();
    assert_eq!(s.launch_requested(), Some(Action::BeginLaunch));
    assert_eq!(s.start(0, false, false), [Action::SpawnPadd]);
    s.padd_started(0, Some(50));
    assert!(s.launch_active());
    // Minutes of charging: nothing starts, and the deferred services' fallback never comes.
    for t in (1000..=600000).step_by(1000) {
        assert_eq!(s.on_tick(t), []);
    }
    assert_eq!(s.next_deadline(), NEVER);
    // A restart asked for meanwhile is ignored.
    assert_eq!(s.restart_nano(600500), None);
    // Power held: the module ends its launch, and Nano starts at once.
    assert_eq!(s.launch_ended(601000), Some(Action::SpawnNano));
    s.nano_started(601000, Some(100));
    assert!(!s.launch_active());
    assert_eq!(s.first_frame(602000), Some(Action::RunDeferred));
}

#[test]
fn a_start_with_no_held_launch_still_starts_nano() {
    let mut s = Supervisor::default();
    s.cancel_launch(); // nothing pending: no effect
    assert_eq!(s.start(0, false, true), [Action::SpawnNano]);
}

/// A launch held and ended before the start (a module that ended it at once) has started Nano already: start spawns no
/// second one.
#[test]
fn a_launch_ended_before_the_start_starts_one_nano() {
    let mut s = Supervisor::default();
    assert_eq!(s.launch_requested(), Some(Action::BeginLaunch));
    assert_eq!(s.launch_ended(0), Some(Action::SpawnNano));
    assert_eq!(s.start(0, false, true), []);
    s.nano_started(0, Some(100));
    assert_eq!(s.start(10, false, true), []);
}

/// A Nano that cannot run (a missing library) crashes again and again: SSH and the drives come 30 s after its first
/// start, not after its last.
#[test]
fn a_nano_that_keeps_crashing_still_gets_the_deferred_services() {
    let mut s = started(false);
    let mut t = 0;
    for next in [1500, 4000, 8500, 17000] {
        crash(&mut s, t + 500);
        assert_eq!(s.next_deadline(), next);
        nano_starts(&mut s, next, 200);
        t = next;
    }
    crash(&mut s, 17500); // the next start is at 33500
    assert_eq!(s.next_deadline(), 30000);
    assert_eq!(s.on_tick(29999), []);
    assert_eq!(s.on_tick(30000), [Action::RunDeferred]);
    assert_eq!(s.next_deadline(), 33500);
    // And never a second time.
    assert_eq!(s.on_tick(33500), [Action::SpawnNano]);
}

/// The session sleeps until next_deadline, up to a minute: a timer missing from it leaves a hung game or Nano, or the
/// controls, waiting that long.
#[test]
fn the_next_deadline_is_the_earliest_of_every_timer() {
    let mut s = started(true);
    assert_eq!(s.next_deadline(), NEVER);
    s.quit_game(1000, 4242);
    assert_eq!(s.next_deadline(), 4000);
    s.padd_exited(1500);
    assert_eq!(s.next_deadline(), 2500);
    s.restart_nano(1600);
    assert_eq!(s.next_deadline(), 2500);
    assert_eq!(s.on_tick(2500), [Action::SpawnPadd]);
    s.padd_started(2500, Some(50));
    assert_eq!(s.next_deadline(), 4000);
    assert_eq!(s.on_tick(4000), [signal(4242, SIGKILL)]);
    assert_eq!(s.next_deadline(), 6600);
    assert_eq!(s.on_tick(6600), [signal(100, SIGKILL)]);
    assert_eq!(s.next_deadline(), NEVER);
}

/// Power off over a game: the session closes the game after shutdown(), so a game that ignores that is still killed in
/// time, and no Nano starts when the launch ends.
#[test]
fn a_power_off_over_a_game_still_ends_it_and_starts_no_nano() {
    let mut s = started(true);
    s.first_frame(1000);
    assert_eq!(s.launch_requested(), None);
    let end = s.nano_exited(20100, None, true);
    assert_eq!(end, Some(Action::BeginLaunch));
    s.shutdown();
    assert_eq!(s.quit_game(21000, 4242).len(), 2);
    assert_eq!(s.launch_ended(22000), None);
    assert_eq!(s.next_deadline(), 24000);
    assert_eq!(s.on_tick(24000), [signal(4242, SIGKILL)]);
    assert_eq!(s.next_deadline(), NEVER);
    assert_eq!(s.on_tick(100000), []);
}

// ---- A launch holds Nano --------------------------------------------------------------------------------------------

#[test]
fn nano_is_held_from_its_exit_until_the_launch_ends() {
    let mut s = started(true);
    s.first_frame(1000);
    assert_eq!(s.launch_requested(), None);
    assert!(s.launch_pending());
    let end = s.nano_exited(20100, None, true);
    assert_eq!(end, Some(Action::BeginLaunch));
    assert!(s.launch_active());
    assert!(!s.launch_pending());
    assert_eq!(s.next_deadline(), NEVER);
    assert_eq!(s.on_tick(60000), []); // not while the launch runs
    assert_eq!(s.game_exited(60000), None); // a WatchGame end does not end it
    assert_eq!(s.restart_nano(60000), None); // the game holds the card
    assert_eq!(s.launch_ended(70000), Some(Action::SpawnNano));
    assert!(!s.launch_active());
}

#[test]
fn a_request_after_nano_has_gone_begins_at_once() {
    let mut s = started(true);
    // Nano's exit was read first: it is to start again at once, but has not yet.
    s.nano_exited(5000, None, true);
    assert_eq!(s.launch_requested(), Some(Action::BeginLaunch));
    assert!(!s.on_tick(5002).contains(&Action::SpawnNano));
}

#[test]
fn a_game_nano_started_itself_wins_and_cancel_restores_the_old_exit() {
    let mut s = started(true);
    s.launch_requested();
    let end = s.nano_exited(1100, Some(4242), true);
    assert_eq!(end, Some(Action::WatchGame(4242)));
    assert!(!s.launch_pending());
    assert!(!s.launch_active());
    // While that game runs, no launch is taken.
    assert_eq!(s.launch_requested(), None);
    assert!(!s.launch_pending());

    let mut t = started(true);
    t.launch_requested();
    t.cancel_launch();
    assert_eq!(t.nano_exited(1100, None, true), None);
    assert_eq!(t.on_tick(1100), [Action::SpawnNano]); // the exit-0 restart, as before
}

#[test]
fn the_launch_loop_hold_back_applies_and_shutdown_refuses() {
    let mut s = started(true);
    // Four quick auto-launch cycles (Nano never on screen): the fourth waits the back-off.
    for i in 0..4 {
        let t = 30 * i;
        s.launch_requested();
        s.nano_exited(t + 20, None, true);
        let ended = s.launch_ended(t + 30);
        if i < 3 {
            assert_eq!(ended, Some(Action::SpawnNano), "{i}");
            s.nano_started(t + 30, Some(200));
        } else {
            assert_eq!(ended, None);
            assert_eq!(s.next_deadline(), t + 30 + 1000);
        }
    }
    let mut d = started(true);
    d.shutdown();
    assert_eq!(d.launch_requested(), None);
    assert!(!d.launch_pending());
    assert_eq!(d.nano_exited(20, None, true), None);
}
