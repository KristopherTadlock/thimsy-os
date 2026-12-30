// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! RetroArch's command rules, as nano/test/unit/NanoRetroArchCmd_test.cpp has them for Android's copy: GET_STATUS's
//! answer, and when PAUSE_TOGGLE is sent. The questions asked again at the close are run_state.rs's here.

use crate::core::retroarch::{Status, saved_state, toggle_at_pause, toggle_at_resume};

#[test]
fn parses_get_status() {
    assert_eq!(
        Status::parse(b"GET_STATUS PLAYING super_nes,Chrono Trigger,crc32=2d206bf7\n"),
        Status::Playing
    );
    assert_eq!(
        Status::parse(b"GET_STATUS PAUSED n64,Mario,crc32=0\n"),
        Status::Paused
    );
    assert_eq!(
        Status::parse(b"GET_STATUS CONTENTLESS"),
        Status::Contentless
    );
    assert_eq!(
        Status::parse(b"GET_STATUS CONTENTLESS\n"),
        Status::Contentless
    );
    assert_eq!(Status::parse(b""), Status::NoAnswer);
    assert_eq!(Status::parse(b"GET_STATUS"), Status::NoAnswer);
    assert_eq!(Status::parse(b"GET_STATUS RUNNING x"), Status::NoAnswer);
    assert_eq!(Status::parse(b"GET_STATUS PLAYINGX a,b"), Status::NoAnswer); // the word, not a prefix
    assert_eq!(Status::parse(b"VERSION 1.22.2"), Status::NoAnswer);
}

/// Only the whole line counts: a core's own message about a state is no saved state.
#[test]
fn parses_the_quits_state_line() {
    assert_eq!(saved_state(b"THIMSY_STATE saved"), Some(true));
    assert_eq!(saved_state(b"THIMSY_STATE saved\r\n"), Some(true));
    assert_eq!(saved_state(b"THIMSY_STATE none"), Some(false));
    assert_eq!(saved_state(b""), None);
    assert_eq!(saved_state(b"THIMSY_STATE"), None);
    assert_eq!(saved_state(b"THIMSY_STATE saved?"), None);
    assert_eq!(saved_state(b"core: THIMSY_STATE saved"), None);
    assert_eq!(
        saved_state(b"GET_STATUS PLAYING a,THIMSY_STATE saved"),
        None
    );
}

#[test]
fn a_player_paused_retroarch_stays_paused() {
    assert!(toggle_at_pause(Status::Playing));
    assert!(!toggle_at_pause(Status::Paused)); // the player paused it: left as it is
    assert!(!toggle_at_pause(Status::Contentless));
    assert!(!toggle_at_pause(Status::NoAnswer));
    assert!(toggle_at_resume(true, Status::Paused));
    assert!(!toggle_at_resume(false, Status::Paused)); // still the player's pause
    assert!(!toggle_at_resume(true, Status::Playing)); // already running: a toggle would pause it
    assert!(!toggle_at_resume(true, Status::NoAnswer));
}
