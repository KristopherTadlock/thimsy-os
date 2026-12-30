// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;

#[test]
fn natural_order_has_no_way_round() {
    // Each is before all that follow.
    let sorted: [&[u8]; 14] = [
        b"",
        b"/",
        b"/a",
        b"0",
        b"01",
        b"1",
        b"1/2",
        b"1a",
        b"02",
        b"10",
        b"99999999999999999999999",
        b"a/b",
        b"A1",
        b"a1b",
    ];
    for (i, a) in sorted.iter().enumerate() {
        for (j, b) in sorted.iter().enumerate() {
            let (x, y) = (a.escape_ascii(), b.escape_ascii());
            assert_eq!(natural_order(a, b), i.cmp(&j), "{x} and {y}");
        }
    }
}

#[test]
fn a_number_that_two_names_begin_alike_is_compared_whole() {
    assert!(natural_order(b"p12", b"p123").is_lt());
    assert!(natural_order(b"p129", b"p1210").is_lt());
    assert!(natural_order(b"p1x", b"p12").is_lt());
}

#[test]
fn pages_are_pictures_that_are_shown() {
    for name in [
        &b"a.jpg"[..],
        b"x/a.WEBP",
        b"__MACOSX.png",
        b"not__MACOSX/a.gif",
    ] {
        assert!(is_page_name(name));
    }
    for name in [
        &b""[..],
        b".jpg",
        b"x/",
        b"x/._a.jpg",
        b"__MACOSX/a.jpg",
        b"x/__MACOSX/y/a.jpg",
        b"a.txt",
    ] {
        assert!(!is_page_name(name));
    }
}

#[test]
fn odd_sizes_give_a_size() {
    assert_eq!(page_size((0, -5), 0, (0, 0)), (1, 1));
    assert_eq!(page_size((i32::MAX, 1), 2, (i32::MAX, i32::MAX)), (4096, 1));
    assert!(!page_decodable(i32::MAX, i32::MAX) && !page_decodable(0, 5));
}
