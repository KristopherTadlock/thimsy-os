// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! WriteBuffer (CU-W40-D8-6): Nano's request for the write buffer's size, applied to the fake root's /proc/sys/vm files
//! by the shared rules (the range, half as the background part, the background part first when going down), and the
//! answer Nano reads.

use nano_rules::write_buffer_cap::{
    CAP_APPLIED_KEY, CAP_REQUEST_KEY, DIRTY_BACKGROUND_BYTES, DIRTY_BYTES, IDLE_CAP, MAX_CAP,
    MIN_CAP,
};

use crate::modules::write_buffer::*;
use crate::testing::Rig;

#[test]
fn plan_going_up_the_limit_goes_first() {
    let plan = plan_for(b"16777216", Some(IDLE_CAP / 4));
    let want = [
        (DIRTY_BYTES, 16_777_216),
        (DIRTY_BACKGROUND_BYTES, 8_388_608),
    ];
    assert_eq!(plan, Ok(want));
}

#[test]
fn plan_going_down_the_background_part_goes_first() {
    let plan = plan_for(b"8388608", Some(IDLE_CAP));
    let want = [
        (DIRTY_BACKGROUND_BYTES, 4_194_304),
        (DIRTY_BYTES, 8_388_608),
    ];
    assert_eq!(plan, Ok(want));
}

#[test]
fn plan_an_unknown_size_now_is_treated_as_going_up() {
    let plan = plan_for(b"8388608", None).expect("a plan");
    assert_eq!(plan[0].0, DIRTY_BYTES);
}

#[test]
fn plan_only_a_size_in_range_is_applied() {
    let ok = |text: &str| plan_for(text.as_bytes(), None).is_ok();
    assert!(!ok(""));
    assert!(!ok("12M"));
    assert!(!ok("-1"));
    assert!(!ok(&(MIN_CAP - 1).to_string()));
    assert!(!ok(&(MAX_CAP + 1).to_string()));
    assert!(!ok("99999999999999999999999"));
    assert!(ok(&MIN_CAP.to_string()));
    assert!(ok(&MAX_CAP.to_string()));
}

/// The two files as S00base leaves them at boot (the idle size).
fn boot_values(r: &Rig) {
    r.write(DIRTY_BYTES, "33554432\n");
    r.write(DIRTY_BACKGROUND_BYTES, "16777216\n");
}

fn started() -> Rig {
    let r = Rig::of(make(), "{}");
    boot_values(&r);
    r.start();
    assert!(r.running("WriteBuffer"));
    r
}

/// No /proc/sys/vm files: the writes fail.
fn started_without_files() -> Rig {
    let r = Rig::of(make(), "{}");
    r.start();
    r
}

fn applied(r: &Rig) -> String {
    r.value(CAP_APPLIED_KEY)
}

#[test]
fn nothing_asked_changes_nothing() {
    let r = started();
    assert_eq!(r.read(DIRTY_BYTES), "33554432\n");
    assert_eq!(applied(&r), "");
}

#[test]
fn nanos_request_is_written_and_answered() {
    let r = started();
    r.set_key(CAP_REQUEST_KEY, "8388608");
    assert_eq!(r.read(DIRTY_BYTES), "8388608");
    assert_eq!(r.read(DIRTY_BACKGROUND_BYTES), "4194304");
    assert_eq!(applied(&r), "8388608");
    r.set_key(CAP_REQUEST_KEY, "33554432");
    assert_eq!(r.read(DIRTY_BYTES), "33554432");
    assert_eq!(r.read(DIRTY_BACKGROUND_BYTES), "16777216");
    assert_eq!(applied(&r), "33554432");
}

#[test]
fn a_request_standing_at_start_is_applied() {
    // The session restarted while Nano had a size asked: applied again.
    let r = Rig::of(make(), "{}");
    boot_values(&r);
    r.set(CAP_REQUEST_KEY, "12582912");
    r.start();
    assert_eq!(r.read(DIRTY_BYTES), "12582912");
    assert_eq!(applied(&r), "12582912");
}

#[test]
fn a_refused_request_leaves_the_files_alone() {
    let r = started();
    r.set_key(CAP_REQUEST_KEY, "1048576"); // 1 MiB, under the range
    assert_eq!(r.read(DIRTY_BYTES), "33554432\n");
    assert_eq!(applied(&r), "");
    assert!(r.logged("refused"));
}

#[test]
fn a_failed_write_is_answered_and_logged_once() {
    let r = started_without_files();
    r.set_key(CAP_REQUEST_KEY, "8388608");
    assert_eq!(applied(&r), "error:8388608");
    r.set_key(CAP_REQUEST_KEY, "12582912");
    assert_eq!(applied(&r), "error:12582912");
    let logs = r.logs.borrow().clone();
    assert_eq!(logs.iter().filter(|l| l.contains("cannot set")).count(), 1);
    // Once the files are there again, it works and the next failure is told again.
    boot_values(&r);
    r.set_key(CAP_REQUEST_KEY, "8388608");
    assert_eq!(applied(&r), "8388608");
}

#[test]
fn the_same_size_asked_again_after_a_failure_is_tried_again() {
    // Nano's retry (nano/platform/linux/WriteBuffer.cpp) writes the size it still wants, the same value: it must reach
    // the module, or one failed write is final until the size changes.
    let r = started_without_files();
    r.set_key(CAP_REQUEST_KEY, "8388608");
    assert_eq!(applied(&r), "error:8388608");
    r.set_key(CAP_REQUEST_KEY, "8388608"); // still failing: asked for again each time
    assert_eq!(applied(&r), "error:8388608");
    boot_values(&r);
    r.set_key(CAP_REQUEST_KEY, "8388608");
    assert_eq!(r.read(DIRTY_BYTES), "8388608");
    assert_eq!(r.read(DIRTY_BACKGROUND_BYTES), "4194304");
    assert_eq!(applied(&r), "8388608");
    // Applied: a write of the same value is no news again.
    r.write(DIRTY_BYTES, "33554432\n");
    r.set_key(CAP_REQUEST_KEY, "8388608");
    assert_eq!(r.read(DIRTY_BYTES), "33554432\n");
}
