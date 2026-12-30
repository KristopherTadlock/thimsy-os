// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What the modules that change text do with bytes, where the standard library has it for UTF-8 text alone.

/// Where `part` first is in `text`.
pub fn find(text: &[u8], part: &[u8]) -> Option<usize> {
    let first = *part.first()?;
    let mut from = 0;
    loop {
        from += text.get(from..)?.iter().position(|c| *c == first)?;
        if text[from..].starts_with(part) {
            return Some(from);
        }
        from += 1;
    }
}

/// Where `part` first is in `text` from the place `from` on.
pub fn find_from(text: &[u8], part: &[u8], from: usize) -> Option<usize> {
    find(text.get(from..)?, part).map(|at| from + at)
}

/// Where `part` last is in `text`.
pub fn rfind(text: &[u8], part: &[u8]) -> Option<usize> {
    if part.is_empty() {
        return None;
    }
    text.windows(part.len()).rposition(|w| w == part)
}

/// Every `from` in `text` as `to`; what that makes is not looked at again.
pub fn replace(text: &[u8], from: &[u8], to: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    let mut rest = text;
    while let Some(at) = find(rest, from) {
        out.extend_from_slice(&rest[..at]);
        out.extend_from_slice(to);
        rest = &rest[at + from.len()..];
    }
    out.extend_from_slice(rest);
    out
}

/// `text` without the bytes of `set` at its start and its end.
pub fn trim<'a>(text: &'a [u8], set: &[u8]) -> &'a [u8] {
    let start = text.iter().position(|c| !set.contains(c));
    trim_end(&text[start.unwrap_or(text.len())..], set)
}

pub fn trim_end<'a>(text: &'a [u8], set: &[u8]) -> &'a [u8] {
    let end = text.iter().rposition(|c| !set.contains(c));
    &text[..end.map_or(0, |i| i + 1)]
}

/// A path without the slashes at its end; "/" stays.
pub fn trim_slashes(path: &[u8]) -> &[u8] {
    match trim_end(path, b"/") {
        b"" => &path[..path.len().min(1)],
        path => path,
    }
}

/// What is before the first `c` and what is after it.
pub fn split_once(text: &[u8], c: u8) -> Option<(&[u8], &[u8])> {
    let at = text.iter().position(|b| *b == c)?;
    Some((&text[..at], &text[at + 1..]))
}

/// The lines of `text`, each with its line's end where it has one.
pub fn lines(text: &[u8]) -> impl Iterator<Item = &[u8]> {
    text.split_inclusive(|c| *c == b'\n')
}

/// Ends the last line, for another one after it.
pub fn end_line(text: &mut Vec<u8>) {
    if !text.is_empty() && !text.ends_with(b"\n") {
        text.push(b'\n');
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_part_is_found() {
        assert_eq!(find(b"aabaab", b"ab"), Some(1));
        assert_eq!(find_from(b"aabaab", b"ab", 2), Some(4));
        assert_eq!(find_from(b"ab", b"ab", 9), None);
        assert_eq!(rfind(b"aabaab", b"aa"), Some(3));
        assert_eq!(find(b"aa", b"aaa"), None);
        assert_eq!(rfind(b"a", b"aa"), None);
        assert_eq!(find(b"", b"a"), None);
    }

    #[test]
    fn parts_are_replaced_once() {
        assert_eq!(replace(b"&amp;amp;&amp;", b"&amp;", b"&"), b"&amp;&");
        assert_eq!(replace(b"aaa", b"aa", b"a"), b"aa");
        assert_eq!(replace(b"", b"a", b"b"), b"");
    }

    #[test]
    fn ends_are_trimmed() {
        assert_eq!(trim(b" \ta b\t", b" \t"), b"a b");
        assert_eq!(trim(b"  ", b" "), b"");
        for (path, trimmed) in [
            ("/a//", "/a"),
            ("//", "/"),
            ("/", "/"),
            ("", ""),
            ("a", "a"),
        ] {
            assert_eq!(trim_slashes(path.as_bytes()), trimmed.as_bytes(), "{path}");
        }
    }
}
