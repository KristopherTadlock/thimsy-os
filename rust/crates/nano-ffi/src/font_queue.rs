// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoFontQueue.h's calls.

use nano_core::font_queue::{self, Answer, Ask, Holding, Outcome, Queue, Rules, Want};

crate::ffi! {
    new nano_ffi_font_queue_new(rules: Rules) -> Queue { Queue::new(rules) }
    on nano_ffi_font_queue_ask(queue: Queue; ask: Ask, want: Want, now_ms: i64) -> Answer {
        queue.ask(ask, want, now_ms)
    }
    on nano_ffi_font_queue_take(queue: Queue;) -> Vec<Ask> { queue.take() }
    on nano_ffi_font_queue_done(queue: Queue; ask: Ask, how: Outcome, now_ms: i64) -> () {
        queue.done(ask, how, now_ms)
    }
    on nano_ffi_font_queue_next_try(queue: Queue; now_ms: i64) -> i64 { queue.next_try(now_ms) }
    on nano_ffi_font_queue_refuse_ahead(queue: Queue; refuse: bool) -> () { queue.refuse_ahead(refuse) }
    on nano_ffi_font_queue_waiting(queue: Queue;) -> usize { queue.waiting() }
    drop nano_ffi_font_queue_free(Queue);

    fn nano_ffi_font_to_let_go(held: Vec<Holding>, now_ms: i64, limit: usize, in_use_ms: i64) -> Vec<usize> {
        font_queue::to_let_go(&held, now_ms, limit, in_use_ms)
    }
}
