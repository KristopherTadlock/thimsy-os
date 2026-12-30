// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use crate::report::{Report, meminfo};

#[test]
fn the_result_line() {
    let line = b"ok state=card backing=1 size=8 file=7 used=6 stored=5 mem=4 wrote=3 why=a b=c d\n";
    let want = Report {
        ok: true,
        state: "card".into(),
        backing: true,
        size: 8,
        file: 7,
        used: 6,
        stored: 5,
        mem: 4,
        wrote: 3,
        why: "a b=c d".into(),
    };
    assert_eq!(Report::parse(line), Some(want.clone()));
    assert_eq!(want.line(), line);
    assert_eq!(Report::parse(b""), None);
    assert_eq!(Report::parse(b"usage: thimsy-swap"), None);
}

#[test]
fn lines_that_are_cut_short_or_no_lines() {
    let state = |line: &str| Report::parse(line.as_bytes()).map(|r| (r.ok, r.state, r.why));
    let known = |ok, state: &str, why: &str| Some((ok, state.into(), why.into()));
    assert_eq!(
        state("error state=off why=the key: x"),
        known(false, "off", "the key: x")
    );
    assert_eq!(state("ok state=memory"), known(true, "memory", ""));
    assert_eq!(
        state("ok state=memory why= two\nmore"),
        known(true, "memory", " two")
    );
    assert_eq!(state("ok state=memory new=1"), known(true, "memory", "")); // a word it does not know
    for bad in [
        "ok",
        "ok ",
        "ok state=",
        "okay state=off",
        "ok state=off half",
        "error why=state=off",
    ] {
        assert_eq!(state(bad), None, "{bad:?}");
    }
}

#[test]
fn the_free_memory() {
    let text = b"MemTotal: 2097152 kB\nMemFree: 1 kB\nMemAvailable:    100 kB\n";
    assert_eq!(meminfo(text, "MemTotal"), Some(2 << 30));
    assert_eq!(meminfo(text, "MemAvailable"), Some(100 * 1024));
    assert_eq!(meminfo(text, "Mem"), None);
    assert_eq!(
        meminfo(b"MemTotal: 99999999999999999999 kB", "MemTotal"),
        Some(i64::MAX)
    );
}
