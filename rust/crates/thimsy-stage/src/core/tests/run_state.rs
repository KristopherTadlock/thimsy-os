// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use super::ladder::{count, written};
use crate::core::protocol::Reasons;
use crate::core::retroarch::{PLAYING_ANSWERS, Status};
use crate::core::run_state::{RunState, RunStateConfig};
use crate::core::{Act, Ms, NEVER};

const MENU: Reasons = Reasons::MENU;
const CLOCK: Reasons = Reasons::CLOCK;
const SLEEP: Reasons = Reasons::SLEEP;
const PARK: Reasons = Reasons::PARK;

fn run_state(retroarch: bool) -> RunState {
    RunState::new(RunStateConfig::default(), retroarch)
}

fn parked(rs: &RunState) -> bool {
    rs.reasons().any(PARK)
}

#[test]
fn menu_never_touches_the_freezer() {
    let mut rs = run_state(false);
    let a = rs.add(0, MENU);
    assert_eq!(count!(a, Act::CgroupFreeze(_)), 0);
    assert!(rs.held());
    let a = rs.remove(10, MENU);
    assert_eq!(count!(a, Act::CgroupFreeze(_)), 0);
    assert!(!rs.held());
}

#[test]
fn a_game_that_is_not_retroarch_gets_no_commands() {
    let mut rs = run_state(false);
    let mut a = rs.add(0, MENU);
    a.extend(rs.remove(10, MENU));
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert_eq!(rs.next_deadline(), NEVER);
}

#[test]
fn retroarch_playing_is_toggled_at_the_pause_and_back_at_the_resume() {
    let mut rs = run_state(true);
    let a = rs.add(0, MENU);
    assert_eq!(written(&a, "GET_STATUS"), 1);
    assert_eq!(written(&a, "PAUSE_TOGGLE"), 0); // not before the answer
    assert_eq!(rs.next_deadline(), 500);
    let a = rs.ra_status(40, Status::Playing);
    assert_eq!(written(&a, "PAUSE_TOGGLE"), 1);
    assert!(rs.ra_toggled());
    let a = rs.remove(5000, MENU);
    assert_eq!(written(&a, "GET_STATUS"), 1);
    let a = rs.ra_status(5030, Status::Paused);
    assert_eq!(written(&a, "PAUSE_TOGGLE"), 1);
    assert!(!rs.ra_toggled());
}

#[test]
fn a_game_the_player_paused_stays_paused() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    let a = rs.ra_status(30, Status::Paused);
    assert_eq!(written(&a, "PAUSE_TOGGLE"), 0);
    assert!(!rs.ra_toggled());
    // At the resume the stage has nothing to undo: no question, no toggle.
    let a = rs.remove(1000, MENU);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
}

#[test]
fn not_toggled_back_when_the_player_already_unpaused() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    rs.ra_status(30, Status::Playing);
    rs.remove(1000, MENU);
    for i in 1..PLAYING_ANSWERS {
        let more = rs.ra_status(1000 + 16 * Ms::from(i), Status::Playing);
        assert_eq!(written(&more, "GET_STATUS"), 1);
        assert_eq!(written(&more, "PAUSE_TOGGLE"), 0);
    }
    let a = rs.ra_status(1100, Status::Playing);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert!(!rs.ra_toggled());
    assert!(!rs.querying());
}

/// RG ARC-D, 2026-12-28: held at its flip under the menu, RetroArch reads the toggle and the question at the close
/// together, answers PLAYING and pauses. The game stayed paused with the menu gone.
#[test]
fn a_pause_retroarch_had_not_acted_on_yet_is_still_taken_back() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    rs.ra_status(30, Status::Playing);
    rs.remove(1000, MENU);
    let a = rs.ra_status(1010, Status::Playing); // answered before the toggle acted
    assert_eq!(written(&a, "GET_STATUS"), 1);
    assert!(rs.ra_toggled());
    let a = rs.ra_status(1026, Status::Paused);
    assert_eq!(written(&a, "PAUSE_TOGGLE"), 1);
    assert!(!rs.ra_toggled());
}

#[test]
fn the_menu_back_during_the_second_question_leaves_the_pause_alone() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    rs.ra_status(30, Status::Playing);
    rs.remove(1000, MENU);
    rs.ra_status(1010, Status::Playing);
    rs.add(1015, MENU);
    let a = rs.ra_status(1026, Status::Paused);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert!(rs.ra_toggled());
    let a = rs.remove(2000, MENU); // the next close asks from the start
    assert_eq!(written(&a, "GET_STATUS"), 1);
    let a = rs.ra_status(2010, Status::Paused);
    assert_eq!(written(&a, "PAUSE_TOGGLE"), 1);
}

#[test]
fn menu_and_clock_are_one_pause() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    rs.ra_status(30, Status::Playing);
    let a = rs.add(100, CLOCK);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    let a = rs.remove(200, MENU); // the clock still holds it
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert!(rs.held());
    let a = rs.remove(300, CLOCK);
    assert_eq!(written(&a, "GET_STATUS"), 1);
}

#[test]
fn sleep_freezes_and_the_wake_leaves_the_menu_in_place() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    rs.ra_status(30, Status::Playing);
    let a = rs.add(1000, SLEEP);
    assert_eq!(count!(a, Act::CgroupFreeze(true)), 1);
    assert!(rs.frozen());
    let a = rs.remove(60000, SLEEP);
    assert_eq!(count!(a, Act::CgroupFreeze(false)), 1);
    assert!(rs.reasons().any(MENU)); // the gate stays until the menu closes
    assert!(rs.ra_toggled());
    assert_eq!(count!(a, Act::WriteRa(_)), 0); // nothing to ask: still held and toggled
}

#[test]
fn nothing_is_asked_while_frozen_and_the_thaw_asks() {
    let mut rs = run_state(true);
    rs.add(0, SLEEP);
    let a = rs.add(100, MENU);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert_eq!(rs.next_deadline(), NEVER);
    let a = rs.remove(5000, SLEEP);
    assert_eq!(written(&a, "GET_STATUS"), 1);
}

#[test]
fn a_freeze_cancels_a_question_and_a_late_answer_is_dropped() {
    let mut rs = run_state(true);
    rs.add(0, MENU); // question 1
    rs.add(10, SLEEP); // cancelled
    assert!(!rs.querying());
    let a = rs.remove(5000, SLEEP); // question 2
    assert_eq!(written(&a, "GET_STATUS"), 1);
    // RetroArch answers both, in order: the first answer is the cancelled question's.
    let a = rs.ra_status(5010, Status::Paused);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert!(rs.querying());
    let a = rs.ra_status(5020, Status::Playing);
    assert_eq!(written(&a, "PAUSE_TOGGLE"), 1);
}

#[test]
fn no_answer_at_the_pause_means_no_toggle() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    let a = rs.on_tick(500);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert!(!rs.ra_toggled());
    assert_eq!(rs.next_deadline(), NEVER);
    // The answer that comes after the wait is dropped.
    let a = rs.ra_status(800, Status::Playing);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    let a = rs.remove(2000, MENU);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
}

#[test]
fn no_answer_at_the_resume_is_asked_again_then_forgotten() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    rs.ra_status(30, Status::Playing);
    rs.remove(1000, MENU); // question at 1000
    let a = rs.on_tick(1500); // no answer: asked again
    assert_eq!(written(&a, "GET_STATUS"), 1);
    let a = rs.on_tick(2000); // and again
    assert_eq!(written(&a, "GET_STATUS"), 1);
    let a = rs.on_tick(2500); // the third wait: forgotten, not toggled blind
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert!(!rs.ra_toggled());
    assert_eq!(rs.next_deadline(), NEVER);
}

#[test]
fn a_resume_before_the_answer_never_toggles() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    rs.remove(10, MENU);
    let a = rs.ra_status(20, Status::Playing);
    assert_eq!(count!(a, Act::WriteRa(_)), 0);
    assert!(!rs.ra_toggled());
}

#[test]
fn a_close_drops_the_holds_with_no_toggle_back_and_thaws() {
    let mut rs = run_state(true);
    rs.add(0, MENU);
    rs.ra_status(30, Status::Playing);
    rs.add(100, SLEEP);
    let a = rs.drop_holds(true);
    assert_eq!(count!(a, Act::WriteRa(_)), 0); // RetroArch quits paused
    assert_eq!(count!(a, Act::CgroupFreeze(false)), 1);
    assert_eq!(rs.reasons(), Reasons::NONE);
    assert!(!rs.ra_toggled());
}

#[test]
fn close_now_leaves_the_freezer_alone() {
    let mut rs = run_state(true);
    rs.add(0, SLEEP);
    let a = rs.drop_holds(false);
    assert_eq!(count!(a, Act::CgroupFreeze(_)), 0);
    assert!(rs.frozen());
}

/// Keep Running (parity item 19): a park is the freezer, like a sleep; a sleep's thaw leaves a parked game frozen, only
/// the unpark thaws it, and close's drop_holds thaws it for its ladder.
#[test]
fn park_freezes_and_only_its_own_removal_thaws_it() {
    let mut rs = run_state(false);
    let a = rs.add(0, PARK);
    assert_eq!(count!(a, Act::CgroupFreeze(true)), 1);
    assert!(rs.frozen());
    assert!(parked(&rs));
    assert_eq!(count!(rs.add(1, SLEEP), Act::CgroupFreeze(_)), 0);
    assert_eq!(count!(rs.remove(2, SLEEP), Act::CgroupFreeze(_)), 0);
    assert!(rs.frozen());
    let a = rs.remove(3, PARK);
    assert_eq!(count!(a, Act::CgroupFreeze(false)), 1);
    assert!(!rs.frozen());
    assert!(!parked(&rs));
    rs.add(4, PARK);
    let a = rs.drop_holds(true);
    assert_eq!(count!(a, Act::CgroupFreeze(false)), 1);
    assert!(!parked(&rs));
    assert!(!rs.frozen());
    // A sleep, then a park: one freeze; the wake leaves the park in place.
    let mut rs2 = run_state(true);
    assert_eq!(count!(rs2.add(0, SLEEP), Act::CgroupFreeze(true)), 1);
    assert_eq!(count!(rs2.add(1, PARK), Act::CgroupFreeze(_)), 0);
    assert_eq!(count!(rs2.remove(2, SLEEP), Act::CgroupFreeze(_)), 0);
    assert!(rs2.frozen());
}
