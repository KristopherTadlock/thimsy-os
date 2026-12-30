// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The text of an app's SharedPreferences file, read and changed value by value: every other byte stays as it is
//! (sdPrefs... in nano/NanoAppFiles.h, prefs... in nano/NanoBiosUtil.h). Android writes these files, so a value is looked
//! for as Android writes it, without an XML reader.

use crate::bytes::{find, find_from, replace, rfind, trim_end};
use crate::number;

const NEW: &[u8] = b"<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n</map>\n";

fn start_of(kind: &str, name: &[u8]) -> Vec<u8> {
    [b"<", kind.as_bytes(), b" name=\"", name, b"\""].concat()
}

/// The string `name`; empty when it is not set.
pub fn string(prefs: &[u8], name: &[u8]) -> Vec<u8> {
    let Some((start, end)) = string_place(prefs, name) else {
        return Vec::new();
    };
    // &amp; last: what it gives is text.
    [
        ("&lt;", "<"),
        ("&gt;", ">"),
        ("&quot;", "\""),
        ("&apos;", "'"),
        ("&amp;", "&"),
    ]
    .iter()
    .fold(prefs[start..end].to_vec(), |text, (written, meant)| {
        replace(&text, written.as_bytes(), meant.as_bytes())
    })
}

/// Where the text of the string `name` starts and ends.
fn string_place(prefs: &[u8], name: &[u8]) -> Option<(usize, usize)> {
    let key = [start_of("string", name).as_slice(), b">"].concat();
    let start = find(prefs, &key)? + key.len();
    Some((start, find_from(prefs, b"</string>", start)?))
}

/// Room for a value: a file never written, or an empty <map />, becomes one with an empty map.
fn make_room(prefs: &mut Vec<u8>) {
    if find(prefs, b"<map").is_none() {
        *prefs = NEW.to_vec();
    }
    if let Some(empty) = find(prefs, b"<map />") {
        prefs.splice(empty..empty + 7, *b"<map>\n</map>");
    }
}

/// A value's line at the end of the map. False when the map has no end.
fn append(prefs: &mut Vec<u8>, element: &[u8]) -> bool {
    let Some(end) = rfind(prefs, b"</map>") else {
        return false;
    };
    prefs.splice(end..end, [b"    ", element, b"\n"].concat());
    true
}

/// False for a text that is no such file; it can have got its map all the same.
pub fn set_string(prefs: &mut Vec<u8>, name: &[u8], value: &[u8]) -> bool {
    make_room(prefs);
    let mut text = Vec::with_capacity(value.len());
    for c in value {
        match c {
            b'&' => text.extend_from_slice(b"&amp;"),
            b'<' => text.extend_from_slice(b"&lt;"),
            b'>' => text.extend_from_slice(b"&gt;"),
            c => text.push(*c),
        }
    }
    let start = start_of("string", name);
    if let Some((from, to)) = string_place(prefs, name) {
        prefs.splice(from..to, text);
        return true;
    }
    let key = [start.as_slice(), b">"].concat();
    if find(prefs, &key).is_some() {
        return false;
    }
    append(prefs, &[&key, text.as_slice(), b"</string>"].concat())
}

/// Takes an element out, with its line where it has one to itself.
fn remove(prefs: &mut Vec<u8>, start: &[u8], end: &[u8]) {
    let Some(from) = find(prefs, start) else {
        return;
    };
    let Some(to) = find_from(prefs, end, from) else {
        return;
    };
    let mut to = to + end.len();
    let from = trim_end(&prefs[..from], b" \t").len();
    if prefs.get(to) == Some(&b'\n') {
        to += 1;
    }
    prefs.drain(from..to);
}

pub fn remove_string(prefs: &mut Vec<u8>, name: &[u8]) {
    let start = [start_of("string", name).as_slice(), b">"].concat();
    remove(prefs, &start, b"</string>");
}

/// The int `name`; `default` when it is not set, or no int.
pub fn int(prefs: &[u8], name: &[u8], default: i32) -> i32 {
    let key = [start_of("int", name).as_slice(), b" value=\""].concat();
    let read = || {
        let text = &prefs[find(prefs, &key)? + key.len()..];
        let (value, end) = number::long(text)?;
        (text.get(end) == Some(&b'"'))
            .then_some(value)?
            .try_into()
            .ok()
    };
    read().unwrap_or(default)
}

/// An element whose value is an attribute.
fn set_value(prefs: &mut Vec<u8>, kind: &str, name: &[u8], value: &str) -> bool {
    make_room(prefs);
    let start = start_of(kind, name);
    let element = [&start, &b" value=\""[..], value.as_bytes(), b"\" />"].concat();
    let Some(from) = find(prefs, &start) else {
        return append(prefs, &element);
    };
    let Some(to) = find_from(prefs, b"/>", from) else {
        return false;
    };
    prefs.splice(from..to + 2, element);
    true
}

pub fn set_int(prefs: &mut Vec<u8>, name: &[u8], value: i32) -> bool {
    set_value(prefs, "int", name, &value.to_string())
}

pub fn set_bool(prefs: &mut Vec<u8>, name: &[u8], value: bool) -> bool {
    set_value(prefs, "boolean", name, if value { "true" } else { "false" })
}

/// The boolean `name`; None when it is not set.
pub fn bool(prefs: &[u8], name: &[u8]) -> Option<bool> {
    let from = find(prefs, &start_of("boolean", name))?;
    let to = find_from(prefs, b"/>", from).unwrap_or(prefs.len());
    Some(find(&prefs[from..to], b"value=\"true\"").is_some())
}

pub fn remove_bool(prefs: &mut Vec<u8>, name: &[u8]) {
    remove(prefs, &start_of("boolean", name), b"/>");
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_file_never_written_gets_a_map() {
        for before in [&b""[..], b"<map />", b"junk"] {
            let mut prefs = before.to_vec();
            assert!(set_string(&mut prefs, b"dir", b"/a & <b>"));
            assert!(set_int(&mut prefs, b"n", -3));
            assert!(set_bool(&mut prefs, b"b", true));
            assert_eq!(string(&prefs, b"dir"), b"/a & <b>");
            assert_eq!(int(&prefs, b"n", 7), -3);
            assert_eq!(bool(&prefs, b"b"), Some(true));
            remove_string(&mut prefs, b"dir");
            remove_bool(&mut prefs, b"b");
            assert_eq!(string(&prefs, b"dir"), b"");
            assert_eq!(bool(&prefs, b"b"), None);
            let left = b"<map>\n    <int name=\"n\" value=\"-3\" />\n</map>";
            assert!(trim_end(&prefs, b"\n").ends_with(left));
        }
    }

    #[test]
    fn a_cut_file_is_not_changed_but_for_its_map() {
        let mut prefs = b"<map /><string name=\"a\">x".to_vec();
        assert!(!set_string(&mut prefs, b"a", b"y"));
        assert_eq!(prefs, b"<map>\n</map><string name=\"a\">x");
        assert_eq!(string(&prefs, b"a"), b"");
        remove_string(&mut prefs, b"a");
        assert!(prefs.ends_with(b"x"));
        assert!(!set_int(&mut b"<map><int name=\"i\" ".to_vec(), b"i", 1));
        assert!(!set_int(&mut b"<map>".to_vec(), b"i", 1));
    }

    #[test]
    fn only_a_whole_int_counts() {
        let int = |value: &str| {
            let prefs = format!("<int name=\"i\" value=\"{value}");
            super::int(prefs.as_bytes(), b"i", 9)
        };
        assert_eq!(int("2147483647\""), i32::MAX);
        for bad in ["2147483648\"", "1", "1x\"", "\"", ""] {
            assert_eq!(int(bad), 9, "{bad}");
        }
    }
}
