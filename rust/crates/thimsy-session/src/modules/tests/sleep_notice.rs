// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! SleepNotice: one banner at the start that found out that a deep sleep did not wake, until Nano has shown it, and
//! none at any other start.

use crate::modules::battery::{PROMPT_DIR, TOAST_KEY, notice_json};
use crate::modules::sleep_notice::*;
use crate::testing::{Rig, text};

/// Started, with this word of the deep sleep's failure.
fn rig(failed: &str) -> Rig {
    let rig = Rig::of(make(), "{}");
    rig.set(DEEP_FAILED_KEY, failed);
    rig.start();
    rig
}

fn banner(rig: &Rig) -> String {
    rig.read(&format!("{PROMPT_DIR}/toast.json"))
}

fn ours(generation: i64) -> String {
    text(notice_json(generation, "deep_sleep_failed", "", 10000))
}

#[test]
fn says_once_that_the_device_did_not_wake() {
    let rig = rig("1");
    assert_eq!(rig.value(TOAST_KEY), "1");
    assert_eq!(banner(&rig), ours(1));
    assert_eq!(rig.value(DEEP_FAILED_KEY), "1"); // no home has looked
    for _ in 0..10 {
        rig.advance(AGAIN);
    }
    assert_eq!(rig.value(TOAST_KEY), "1"); // it waits, and is not written again
    rig.set_key(SHOWN_KEY, "1");
    assert_eq!(rig.value(DEEP_FAILED_KEY), "told");
    rig.set(TOAST_KEY, "2"); // a later banner
    for _ in 0..10 {
        rig.advance(AGAIN);
    }
    assert_eq!(rig.value(TOAST_KEY), "2");
}

/// The battery ran low in the hang, or the card is full: that notice came before the home was up.
#[test]
fn another_notice_in_its_place_does_not_lose_it() {
    let rig = rig("1");
    rig.set(TOAST_KEY, "2");
    rig.set_key(SHOWN_KEY, "2"); // storage_low, say
    assert_eq!(rig.value(DEEP_FAILED_KEY), "1");
    rig.advance(AGAIN - 1);
    assert_eq!(rig.value(TOAST_KEY), "2"); // its time to be read
    rig.advance(1);
    assert_eq!(rig.value(TOAST_KEY), "3");
    assert_eq!(banner(&rig), ours(3));
    rig.set_key(SHOWN_KEY, "3");
    assert_eq!(rig.value(DEEP_FAILED_KEY), "told");
}

#[test]
fn a_session_started_again_does_not_repeat_it() {
    assert_eq!(rig("told").value(TOAST_KEY), "");
}

#[test]
fn nothing_at_an_ordinary_start() {
    let rig = rig("");
    rig.set_key(SHOWN_KEY, "1");
    rig.advance(AGAIN);
    assert_eq!(rig.value(TOAST_KEY), "");
    assert_eq!(rig.value(DEEP_FAILED_KEY), "");
}
