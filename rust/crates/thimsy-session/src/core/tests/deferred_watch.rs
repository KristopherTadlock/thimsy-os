// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A respawned session's give-up on an earlier session's rcD (DECISIONS.md CU-SESSION-ROWS-1): 300 s after
//! deferred-start's stamp as Nano counts it, clamped to [0, 300 s], the respawn's own 300 s when the stamp gives no
//! clock to count from.

use crate::core::deferred_watch::*;

const FULL: i64 = 300_000;

fn left(stamp: &str, now: f64) -> i64 {
    deferred_give_up_in(stamp.as_bytes(), now)
}

#[test]
fn stamp_long_past_gives_up_at_once() {
    assert_eq!(left("12.5\n", 400.0), 0);
}

#[test]
fn stamp_exactly_300s_ago_gives_up_at_once() {
    assert_eq!(left("100\n", 400.0), 0);
}

#[test]
fn stamp_100s_ago_leaves_200s() {
    assert_eq!(left("100\n", 200.0), 200_000);
}

/// thimsy_mark writes /proc/uptime's first field, hundredths of a second.
#[test]
fn fractions_count_to_the_millisecond() {
    assert_eq!(left("12.50\n", 112.75), 199_750);
}

#[test]
fn stamp_written_now_leaves_the_full_300s() {
    assert_eq!(left("250", 250.0), FULL);
}

/// thimsy_mark's ">" write truncates first: a torn breadcrumb reads empty.
#[test]
fn empty_stamp_falls_back_to_the_respawns_300s() {
    assert_eq!(left("", 1000.0), FULL);
}

#[test]
fn newline_only_falls_back() {
    assert_eq!(left("\n", 1000.0), FULL);
}

#[test]
fn garbage_falls_back() {
    assert_eq!(left("abc", 1000.0), FULL);
}

#[test]
fn negative_stamp_falls_back() {
    assert_eq!(left("-1", 1000.0), FULL);
}

#[test]
fn not_a_number_falls_back() {
    assert_eq!(left("nan", 1000.0), FULL);
}

/// A clock read before the stamp was written, or a wrong value: never longer than a stamp written now would wait.
#[test]
fn future_stamp_is_clamped_to_300s() {
    assert_eq!(left("500", 100.0), FULL);
}

#[test]
fn huge_stamp_is_clamped_to_300s() {
    assert_eq!(left("1e30", 100.0), FULL);
}

#[test]
fn infinite_stamp_is_clamped_to_300s() {
    assert_eq!(left("inf", 100.0), FULL);
}

#[test]
fn now_not_finite_falls_back() {
    assert_eq!(left("100", f64::INFINITY), FULL);
    assert_eq!(left("100", f64::NAN), FULL);
}

#[test]
fn always_in_range() {
    let stamps = [
        "0", "1", "299.99", "300", "300.01", "1e300", "-inf", "+inf", "0x10", " 42",
    ];
    for stamp in stamps {
        for now in [0.0, 0.5, 299.0, 301.0, 1e9] {
            assert!((0..=FULL).contains(&left(stamp, now)), "{stamp} {now}");
        }
    }
}
