// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

//! nano/NanoWriteBufferCap.h: the kernel write buffer's size, as both builds set it (nano-144 wbuf-1 to wbuf-6;
//! docs/linux/DECISIONS.md CU-W40-D8-6).
//!
//! Nano decides the size (vm.dirty_bytes, with half of it as vm.dirty_background_bytes) while storage is written. On
//! Linux it runs as user nano (OA-27), which cannot write /proc/sys, so it asks the session, which runs as root,
//! through [`CAP_REQUEST_KEY`]; the session's WriteBuffer module applies these rules and answers in
//! [`CAP_APPLIED_KEY`].

pub const MIB: i64 = 1024 * 1024;
/// Nothing being written (gammaos-nano.rc and S00base set it at boot).
pub const IDLE_CAP: i64 = 32 * MIB;
pub const MIN_CAP: i64 = 4 * MIB;
pub const MAX_CAP: i64 = 64 * MIB;

/// The sysctls. Writing a *_bytes one sets its *_ratio to 0.
pub const DIRTY_BYTES: &str = "/proc/sys/vm/dirty_bytes";
pub const DIRTY_BACKGROUND_BYTES: &str = "/proc/sys/vm/dirty_background_bytes";

/// Nano's request: the cap in bytes, a whole number.
pub const CAP_REQUEST_KEY: &str = "sys.thimsy.wbuf.cap";
/// The session's answer: the cap it last wrote to both files, or [`CAP_ERROR`] and the cap when a write failed.
pub const CAP_APPLIED_KEY: &str = "sys.thimsy.wbuf.applied";
pub const CAP_ERROR: &str = "error:";

/// A cap either side may set (the controller clamps to it; the idle size is inside).
pub fn cap_ok(cap: i64) -> bool {
    (MIN_CAP..=MAX_CAP).contains(&cap)
}

/// The background part: half the cap, before the kernel starts writing back.
pub fn background_for(cap: i64) -> i64 {
    cap / 2
}

/// Which file goes first: the one that must stay the smaller, so the background part is never over the limit between
/// the two writes. Going down from `was` (None: unknown): the background part first.
pub fn background_first(cap: i64, was: Option<i64>) -> bool {
    was.is_some_and(|was| cap < was)
}

/// A whole number of bytes, as the keys and the files hold it, with a /proc file's newline or without.
pub fn parse_cap(text: &[u8]) -> Option<i64> {
    let digits = text.strip_suffix(b"\n").unwrap_or(text);
    if text.is_empty() {
        return None;
    }
    digits.iter().try_fold(0i64, |n, c| {
        let digit = c.is_ascii_digit().then(|| i64::from(c - b'0'))?;
        n.checked_mul(10)?.checked_add(digit)
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nano144s_sizes() {
        assert_eq!(IDLE_CAP, 33_554_432);
        assert_eq!(background_for(IDLE_CAP), 16_777_216); // gammaos-nano.rc's and S00base's boot values
        assert_eq!(MIN_CAP, 4 * MIB);
        assert_eq!(MAX_CAP, 64 * MIB);
        assert!(cap_ok(IDLE_CAP) && cap_ok(MIN_CAP) && cap_ok(MAX_CAP));
        assert!(!cap_ok(MIN_CAP - 1));
        assert!(!cap_ok(MAX_CAP + 1));
    }

    #[test]
    fn the_background_part_is_never_over_the_limit_between_the_writes() {
        // Down: the background part first. Up, the same, or unknown: the limit first.
        assert!(background_first(8 * MIB, Some(IDLE_CAP)));
        assert!(!background_first(48 * MIB, Some(IDLE_CAP)));
        assert!(!background_first(IDLE_CAP, Some(IDLE_CAP)));
        assert!(!background_first(8 * MIB, None));
    }

    #[test]
    fn the_number_is_a_whole_number() {
        assert_eq!(parse_cap(b"33554432"), Some(33_554_432));
        assert_eq!(parse_cap(b"16777216\n"), Some(16_777_216)); // as /proc gives it
        for bad in [
            "",
            "-1",
            "12 MB",
            "0x100",
            "1e6",
            "12\n3",
            " 12",
            "99999999999999999999",
        ] {
            assert_eq!(parse_cap(bad.as_bytes()), None, "{bad:?}");
        }
    }
}
