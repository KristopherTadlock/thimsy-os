// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! BootEnd: Nano's page faults at the menu's first frame, once a boot, and the end of the start's quick RCU, which no
//! start may leave on.

use crate::modules::boot_end::*;
use crate::modules::perf::MENU_SHOWN_KEY;
use crate::testing::Rig;

/// Nano's line as Linux writes it; the tenth number after the name is the major faults.
const STAT: &str =
    "266 (thimsy-nano) S 201 266 266 0 -1 4194560 9000 12 345 6 80 40 0 0 20 0 21 0 150 0\n";

/// Not started
fn rig() -> Rig {
    let rig = Rig::of(make(), "{}");
    rig.write("/run/thimsy/nano.pid", "266\n");
    rig.write("/proc/266/stat", STAT);
    rig.write(RCU_EXPEDITED, "1\n"); // S00base's
    rig
}

fn started() -> Rig {
    let rig = rig();
    rig.start();
    rig
}

fn menu_shown(rig: &Rig, value: &str) {
    rig.set_key(MENU_SHOWN_KEY, value);
}

fn rcu(rig: &Rig) -> String {
    rig.read(RCU_EXPEDITED)[..1].to_owned()
}

fn said(rig: &Rig, what: &str) -> usize {
    let logs = rig.logs.borrow();
    logs.iter().filter(|line| line.contains(what)).count()
}

#[test]
fn rules_major_faults() {
    let faults = |stat: &str| major_faults(stat.as_bytes());
    assert_eq!(faults(STAT), Some(345));
    assert_eq!(faults("9 (a b) c) R 1 2 3 4 5 6 7 8 0"), Some(0)); // brackets in the name
    assert_eq!(faults("9 (nano) R 1 2 3"), None); // cut short
    assert_eq!(faults("9 (nano) R 1 2 3 4 5 6 7 8 x"), None);
    assert_eq!(faults(""), None);
}

#[test]
fn says_nanos_faults_once_at_the_menu() {
    let rig = started();
    menu_shown(&rig, "0");
    assert_eq!(said(&rig, "the menu is on the screen"), 0);
    menu_shown(&rig, "1");
    let all = "the menu is on the screen; Nano waited for the card 345 times";
    assert_eq!(said(&rig, all), 1);
    menu_shown(&rig, "0");
    menu_shown(&rig, "1");
    assert_eq!(said(&rig, "the menu is on the screen"), 1);
}

#[test]
fn a_nano_that_has_gone_is_no_number() {
    let rig = started();
    rig.write("/run/thimsy/nano.pid", "267\n");
    menu_shown(&rig, "1");
    assert_eq!(said(&rig, "waited for the card"), 0);
    assert_eq!(said(&rig, "the menu is on the screen"), 1);
}

#[test]
fn the_menu_ends_the_quick_rcu() {
    let rig = started();
    rig.advance(GIVE_UP - 1);
    menu_shown(&rig, "0");
    assert_eq!(rcu(&rig), "1");
    menu_shown(&rig, "1");
    assert_eq!(rcu(&rig), "0");
    rig.write(RCU_EXPEDITED, "1\n"); // someone's own, later: not ours to touch
    rig.advance(10 * GIVE_UP);
    assert_eq!(rcu(&rig), "1");
}

#[test]
fn without_a_menu_the_quick_rcu_ends_by_itself() {
    let rig = started(); // the charge screen, or no Nano
    rig.advance(GIVE_UP);
    assert_eq!(rcu(&rig), "0");
}

#[test]
fn a_session_started_again_after_the_menu_ends_it_at_once() {
    let rig = rig();
    menu_shown(&rig, "1"); // the session before it died in between
    rig.start();
    assert_eq!(rcu(&rig), "0");
}

#[test]
fn a_session_started_again_says_nothing() {
    let rig = rig();
    menu_shown(&rig, "1");
    rig.start();
    menu_shown(&rig, "0");
    menu_shown(&rig, "1");
    assert_eq!(said(&rig, "the menu is on the screen"), 0);
}
