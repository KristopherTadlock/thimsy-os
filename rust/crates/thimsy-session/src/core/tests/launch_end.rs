// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use thimsy_base::process::Status;

use crate::core::launch_end::*;
use crate::testing::text;

fn lines(output: &str, most: usize) -> Vec<String> {
    let lines = last_lines(output.as_bytes(), most);
    lines.iter().map(text).collect()
}

#[test]
fn last_lines_of_an_output() {
    let last = |output: &str| lines(output, END_LOG_LINES);
    assert!(last("").is_empty());
    assert!(last("\n \n\t\n").is_empty());
    assert_eq!(last("one"), ["one"]);
    assert_eq!(lines("one\n\ntwo\r\nthree\n", 2), ["two", "three"]);
    assert_eq!(last(&("x".repeat(500) + "\n"))[0].len(), 300);
    let many: String = (0..100).map(|i| format!("{i}\n")).collect();
    assert_eq!(last(&many).len(), 20);
    assert_eq!(last(&many)[0], "80");
}

/// Which ends go to the log, and which the home tells of.
#[test]
fn what_an_end_says() {
    let end = |status, ran, asked, never_drew| {
        let end = ProgramEnd {
            status,
            ran,
            asked,
            never_drew,
        };
        (end.logs_reason(), end.did_not_start())
    };
    let (well, failed) = (Some(Status::Exited(0)), Some(Status::Exited(1)));
    let killed = Some(Status::Signaled(9));
    assert_eq!(end(well, 5000, false, false), (true, false)); // a quick quit in its own menu
    assert_eq!(end(well, 600_000, false, false), (false, false));
    assert_eq!(end(well, 600_000, false, true), (true, true)); // without a frame
    assert_eq!(end(failed, FAILED_START - 1, false, false), (true, true));
    assert_eq!(end(killed, FAILED_START, false, false), (true, false)); // a crash later on
    assert_eq!(end(failed, 1000, true, true), (false, false)); // it was closed
    assert_eq!(end(None, 0, false, true), (false, false));
}
