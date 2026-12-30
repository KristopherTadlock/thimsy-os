// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What nano/test/unit/NanoJson_test.cpp, which runs on this code through nano/NanoJson.h, does not ask.

use super::*;

fn whole(text: &[u8]) -> Option<Value> {
    parse(text, usize::MAX)
}

#[test]
fn what_no_json_is_gives_nothing() {
    for bad in [
        "",
        "{",
        "[1,]",
        "[1 2]",
        "01",
        "1.",
        "\"\\u12\"",
        "[1] x",
        "\u{feff}",
    ] {
        assert_eq!(whole(bad.as_bytes()), None, "{bad}");
    }
}

/// C++ that does not look at parse()'s answer goes on with what was read before the fault.
#[test]
fn a_cut_document_keeps_the_members_before_the_cut() {
    let (value, whole) = parse_start(br#"{"a":1,"b":[1,2,"c":3}"#, usize::MAX);
    assert!(!whole);
    assert_eq!(serialize(&value, false), br#"{"a":1}"#);
    let (value, whole) = parse_start(b"\"cut", usize::MAX);
    assert_eq!((value, whole), (Value::string("cut"), false));
    let (value, whole) = parse_start(b"{\"a\":1} x", usize::MAX);
    assert_eq!((value.get_i32("a", 0), whole), (1, false));
}

#[test]
fn the_accessors_have_defaults() {
    let value = whole(br#"{"s":"x","n":2.9,"b":true,"z":null,"n":5}"#).unwrap();
    assert_eq!(value.get_str("s", b"d"), b"x");
    assert_eq!(value.get_str("n", b"d"), b"d");
    assert_eq!(value.get_i32("n", 7), 2, "the first of two");
    assert_eq!(value.get_i32("b", 7), 7);
    assert!(value.get_bool("n", false));
    assert!(value.get_bool("z", true));
    assert_eq!(value.find("b").unwrap().as_f64(0.0), 1.0);
    assert_eq!(Value::Number(f64::NAN).as_i32(3), 3);
    assert!(value.elements().is_empty() && Value::array().members().is_empty());
    let mut other = Value::Number(1.0);
    *other.set("a") = Value::string("b");
    assert_eq!(serialize(&other, false), br#"{"a":"b"}"#);
}

#[test]
fn pretty_has_a_line_for_each() {
    let value = whole(br#"{"a":[1,{"b":[]}],"c":{}}"#).unwrap();
    let text = "{\n  \"a\": [\n    1,\n    {\n      \"b\": []\n    }\n  ],\n  \"c\": {}\n}\n";
    assert_eq!(String::from_utf8(serialize(&value, true)).unwrap(), text);
}

#[test]
fn numbers_are_written_as_c_wrote_them() {
    for (number, text) in [
        (-0.0, "0"),
        (999_999_999_999_999.0, "999999999999999"),
        (1e15, "1e+15"),
        (0.1 + 0.2, "0.3"),
        (-1234567.5, "-1.23457e+06"),
        (f64::NAN, "null"),
    ] {
        assert_eq!(serialize(&Value::Number(number), false), text.as_bytes());
    }
}

/// Texts put together from pieces that matter to the reader: none may end the program, and what is read and written is
/// read again as the same.
#[test]
fn random_texts() {
    let pieces: &[&[u8]] = &[
        b"{",
        b"}",
        b"[",
        b"]",
        b",",
        b":",
        b"\"",
        b"\\",
        b"\\u",
        b"d800",
        b"\\udc00",
        b"0",
        b"-",
        b"1.5",
        b"e+",
        b"true",
        b"null",
        b"fals",
        b" ",
        b"\xef\xbb\xbf",
        b"\xe9",
        b"\"a\":",
        b"\"x\"",
        b"[1,",
        b"\0",
    ];
    let mut state = 1u64;
    let mut read = 0;
    for _ in 0..200_000 {
        let mut text = Vec::new();
        for _ in 0..state % 9 + 1 {
            state = state
                .wrapping_mul(6364136223846793005)
                .wrapping_add(1442695040888963407);
            text.extend_from_slice(pieces[(state >> 33) as usize % pieces.len()]);
        }
        state = state
            .wrapping_mul(6364136223846793005)
            .wrapping_add(1442695040888963407)
            >> 1;
        let (value, whole) = parse_start(&text, 50);
        read += u32::from(whole);
        for pretty in [false, true] {
            let again = parse(&serialize(&value, pretty), usize::MAX);
            assert_eq!(again.as_ref(), Some(&value), "{}", text.escape_ascii());
        }
    }
    assert!(read > 1000, "{read}");
}
