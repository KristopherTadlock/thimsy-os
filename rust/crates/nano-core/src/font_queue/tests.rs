// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What nano/test/unit/NanoFontQueue_test.cpp does not ask.

use super::*;

fn queue(max_ranges: usize) -> Queue {
    Queue::new(Rules {
        max_ranges,
        gap: 10,
        read_at_most: 100,
        retry_ms: vec![5, 20],
    })
}

fn bytes(file: i32, a: u32, b: u32) -> Ask {
    Ask {
        kind: Kind::Bytes,
        file,
        a,
        b,
    }
}

#[test]
fn what_lies_near_is_read_together_on_both_sides() {
    let mut q = queue(9);
    let asks = [
        bytes(0, 50, 5),
        bytes(0, 60, 5),
        bytes(0, 30, 11),
        bytes(0, 18, 1),
    ];
    for ask in asks {
        assert_eq!(q.ask(ask, Want::Screen, 0), Answer::Queued);
    }
    q.ask(bytes(1, 56, 1), Want::Screen, 0);
    assert_eq!(q.take(), [asks[2], asks[0], asks[1]]);
    assert_eq!(q.take(), [asks[3]]);
    assert_eq!((q.take(), q.waiting()), (vec![bytes(1, 56, 1)], 0));
    assert_eq!(q.take(), []);
}

#[test]
fn ranges_at_the_end_of_the_numbers() {
    let mut q = queue(9);
    let last = bytes(0, u32::MAX, u32::MAX);
    q.ask(last, Want::Screen, 0);
    q.ask(bytes(0, u32::MAX - 3, 1), Want::Screen, 0);
    assert_eq!(q.take(), [last]);
}

#[test]
fn there_is_room_again_after_a_read() {
    let mut q = queue(2);
    q.ask(bytes(0, 0, 1), Want::Screen, 0);
    q.ask(bytes(0, 500, 1), Want::Ahead, 0);
    assert_eq!(q.ask(bytes(0, 900, 1), Want::Ahead, 0), Answer::Full);
    // The one read ahead makes room, and then nothing does.
    assert_eq!(q.ask(bytes(0, 900, 1), Want::Screen, 0), Answer::Queued);
    assert_eq!(q.ask(bytes(0, 950, 1), Want::Screen, 0), Answer::Full);
    q.take();
    assert_eq!(q.ask(bytes(0, 950, 1), Want::Screen, 0), Answer::Queued);
}

#[test]
fn a_read_that_nobody_asked_for_may_end() {
    let mut q = queue(1);
    q.done(bytes(0, 0, 1), Outcome::Failed, 7);
    assert_eq!(q.next_try(7), i64::MAX);
    assert_eq!(q.ask(bytes(0, 0, 1), Want::Screen, 8), Answer::Later);
    assert_eq!(q.next_try(8), 12);
    // Room for one failure only: the older one is forgotten.
    q.done(bytes(0, 9, 1), Outcome::Failed, i64::MAX);
    assert_eq!(q.ask(bytes(0, 0, 1), Want::Screen, 8), Answer::Queued);
}

#[test]
fn the_least_missed_goes_first() {
    let held = |what, bytes, used_ms| Holding {
        what,
        bytes,
        used_ms,
    };
    let all = [
        held(3, 10, 0),
        held(0, 10, 5),
        held(0, 10, 1),
        held(0, 0, 0),
        held(0, 10, 99),
    ];
    assert_eq!(to_let_go(&all, 100, 15, 10), [2, 1, 0]);
    assert_eq!(to_let_go(&all, 100, 25, 10), [2, 1]);
    assert_eq!(to_let_go(&all, 100, 40, 10), []);
    assert_eq!(to_let_go(&all, i64::MIN, 0, 10), []);
}
