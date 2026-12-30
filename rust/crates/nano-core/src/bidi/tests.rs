// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What nano/test/unit/NanoBidi_test.cpp does not ask.

use super::*;

fn shown(text: &str, rtl_language: bool) -> String {
    String::from_utf8(visual(text.as_bytes(), rtl_language)).unwrap()
}

#[test]
fn brackets_in_a_reversed_run_are_mirrored() {
    assert_eq!(shown("אב (גד)", false), "(דג) בא");
    assert_eq!(shown("אב <גד>", false), "<דג> בא");
}

#[test]
fn a_bracket_that_closes_nothing_and_one_never_closed() {
    assert_eq!(shown("א)", true), "(א");
    assert_eq!(shown("(א", true), "א)");
}

#[test]
fn deep_brackets_end_at_the_standards_limit() {
    let deep = |n| format!("{}א{}", "(".repeat(n), ")".repeat(n));
    for n in [62, 63, 64, 500] {
        assert_eq!(shown(&deep(n), true).chars().count(), 2 * n + 1);
    }
}

#[test]
fn a_letter_connects_across_marks_and_not_across_a_non_joiner() {
    // Beh, fatha, beh.
    assert_eq!(
        shown("\u{628}\u{64e}\u{628}", false),
        "\u{fe90}\u{fe91}\u{64e}"
    );
    assert_eq!(shown("\u{628}\u{200c}\u{628}", false), "\u{fe8f}\u{fe8f}");
    assert_eq!(shown("\u{628}\u{200d}", false), "\u{fe91}");
}

#[test]
fn a_mark_alone_and_one_after_lam() {
    assert_eq!(shown("\u{64e}א", false), "א\u{64e}");
    // Lam, fatha, alef: one sign, with the mark behind it.
    assert_eq!(shown("\u{644}\u{64e}\u{627}", false), "\u{fefb}\u{64e}");
    assert_eq!(shown("\u{644}\u{64e}", false), "\u{fedd}\u{64e}");
}

#[test]
fn bytes_that_are_no_text() {
    assert_eq!(visual(b"\xff\xd6", false), b"\xff\xd6");
    assert_eq!(
        visual("א\u{fffd}".as_bytes(), false),
        "\u{fffd}א".as_bytes()
    );
    assert_eq!(visual(b"\xd7\x90\xff\xe2\x80", false).len(), 2 + 3 * 3);
    assert_eq!(visual(b"", true), b"");
}

#[test]
fn the_mark_is_for_the_text_as_c_reads_it() {
    assert_eq!(ltr("a\0א".as_bytes()), "a\0א".as_bytes());
    assert_eq!(ltr("א\0b".as_bytes()), "\u{200e}א\0b".as_bytes());
}
