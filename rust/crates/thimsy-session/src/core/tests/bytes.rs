// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use crate::core::bytes::*;

#[test]
fn text_is_trimmed_at_both_ends_alone() {
    for (text, want) in [
        ("", ""),
        (" \r\n\t", ""),
        ("a", "a"),
        ("\t a b\r\n", "a b"),
        ("\x0ba\x0c", "\x0ba\x0c"),
    ] {
        assert_eq!(trimmed(text.as_bytes()), want.as_bytes(), "{text:?}");
    }
}

#[test]
fn a_part_is_found_wherever_it_is() {
    for (text, part, want) in [
        ("abc", "abc", true),
        ("abc", "c", true),
        ("abc", "ac", false),
        ("a", "ab", false),
        ("", "a", false),
    ] {
        assert_eq!(contains(text.as_bytes(), part), want, "{text:?} {part:?}");
    }
}

#[test]
fn a_whole_number_is_digits_alone_and_not_too_many() {
    for (text, most, want) in [
        ("0", 1, Some(0)),
        ("007", 3, Some(7)),
        ("999999999999999999", 18, Some(999_999_999_999_999_999)),
        ("1000", 3, None),
        ("", 3, None),
        ("-1", 3, None),
        ("+1", 3, None),
        (" 1", 3, None),
        ("1x", 3, None),
    ] {
        assert_eq!(whole_number(text.as_bytes(), most), want, "{text:?}");
    }
}

#[test]
fn a_numbered_name_has_a_number_and_no_more() {
    for (name, want) in [
        ("event0", true),
        ("event123456789012345678901234567890", true),
        ("event", false),
        ("event1x", false),
        ("mouse1", false),
        ("", false),
    ] {
        assert_eq!(is_numbered(name.as_bytes(), "event"), want, "{name:?}");
    }
}

#[test]
fn the_folder_of_a_path() {
    for (path, want) in [
        ("/a/b/c", "/a/b"),
        ("/a/", "/a"),
        ("/a", ""),
        ("a", ""),
        ("", ""),
    ] {
        assert_eq!(parent(path.as_bytes()), want.as_bytes(), "{path:?}");
    }
}
