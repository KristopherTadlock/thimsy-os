// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A Nano that crashed with a launch queued: which note the next Nano may act on.

use crate::core::launch_again::*;

#[test]
fn only_the_dead_nanos_own_note_and_only_for_a_while() {
    let text = br#"{"version": 1, "pid": 236, "queued_ms": 3918733, "rom": "/r/a.bin"}"#;
    let p = pending_launch_of(text, 236, false).expect("a note");
    assert_eq!((p.pid, p.queued_at), (236, 3918733));
    assert!(p.stands(3918733));
    assert!(p.stands(3918733 + LAUNCH_AGAIN));
    assert!(!p.stands(3918733 + LAUNCH_AGAIN + 1)); // the back-off held the next Nano too long
    assert!(!p.stands(3918732)); // noted later than now: another boot's
    assert_eq!(pending_launch_of(text, 237, false), None); // an earlier Nano's
    assert_eq!(pending_launch_of(text, 0, false), None);
    for bad in [
        "",
        "{",
        "[]",
        r#"{"version": 2, "pid": 236, "queued_ms": 1}"#,
        r#"{"version": 1, "pid": 236}"#,
        r#"{"version": 1, "pid": "236", "queued_ms": 1}"#,
        r#"{"version": 1, "pid": 236, "queued_ms": -1}"#,
    ] {
        let note = pending_launch_of(bad.as_bytes(), 236, false);
        assert_eq!(note, None, "{bad}");
    }
    // A file name with bytes that are no UTF-8, as Nano writes it.
    let latin = b"{\"version\": 1, \"pid\": 236, \"queued_ms\": 1, \"rom\": \"/r/Pok\xe9mon.gba\"}";
    assert!(pending_launch_of(latin, 236, false).is_some());
}

#[test]
fn the_time_the_core_took_is_allowed_for() {
    let text = br#"{"version": 1, "pid": 236, "queued_ms": 1000}"#;
    let stands = |wrote_core, after| {
        let note = pending_launch_of(text, 236, wrote_core).expect("a note");
        note.stands(1000 + after)
    };
    assert!(!stands(false, LAUNCH_AGAIN + 1));
    assert!(stands(true, LAUNCH_AGAIN_CORE));
    assert!(!stands(true, LAUNCH_AGAIN_CORE + 1));
}

#[test]
fn a_core_being_written_is_seen() {
    let status =
        |dumping| format!("Name:\tthimsy-nano\nCoreDumping:\t{dumping}\nTHP_enabled:\t1\n");
    assert!(writing_core(status(1).as_bytes()));
    assert!(!writing_core(status(0).as_bytes()));
    assert!(!writing_core(b""));
}
