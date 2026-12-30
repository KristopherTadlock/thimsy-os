// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A respawned session's watch for an earlier session's rcD (session.rs, sys.thimsy.boot.deferred_done;
//! linux/docs/session.md "Boot", DECISIONS.md CU-SESSION-ROWS-1): when it stops waiting for rcD's deferred-done
//! breadcrumb.
//!
//! The rule, which Nano waits by too (boot_marks::DEFERRED_GIVE_UP_SEC, one number for both): 300 s after
//! deferred-start, whose text is the seconds since boot that init/lib.sh's thimsy_mark wrote (the first field of
//! /proc/uptime, CLOCK_BOOTTIME). So the session's key never holds Nano's ROM seeding past the point where Nano itself
//! stops waiting.
//!   - The time left is the stamp + 300 s - now, clamped to [0, 300 s]: a stamp in the past gives up at once, one in
//!     the future (a wrong value, or a clock read before the stamp was written) waits no longer than a stamp written
//!     now would, and a huge or infinite one cannot overflow.
//!   - A stamp that does not parse (empty, as thimsy_mark's non-atomic write leaves a torn file, or garbage), is
//!     negative or not a number, or a "now" that is not a finite number, gives no clock to count from: the full 300 s
//!     from the respawn, so the watch still ends.

use thimsy_base::boot_marks::DEFERRED_GIVE_UP_SEC;
use thimsy_base::number::leading_double;

use super::Ms;

pub const DEFERRED_GIVE_UP: Ms = (DEFERRED_GIVE_UP_SEC * 1000.0) as Ms;

/// The time from now (`boot_now`, CLOCK_BOOTTIME in seconds) until the watch gives up, from deferred-start's text.
/// Always in 0..=[`DEFERRED_GIVE_UP`].
pub fn deferred_give_up_in(stamp: &[u8], boot_now: f64) -> Ms {
    match leading_double(stamp) {
        Some(started) if started >= 0.0 && boot_now.is_finite() => {
            let left = started + DEFERRED_GIVE_UP_SEC - boot_now;
            (left.clamp(0.0, DEFERRED_GIVE_UP_SEC) * 1000.0) as Ms
        }
        _ => DEFERRED_GIVE_UP,
    }
}
