// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What several parts ask of a text or a path in bytes.

/// Without the spaces, tabs and line ends around it.
pub fn trimmed(text: &[u8]) -> &[u8] {
    let ink = |c: &u8| !matches!(c, b' ' | b'\t' | b'\r' | b'\n');
    match (text.iter().position(ink), text.iter().rposition(ink)) {
        (Some(first), Some(last)) => &text[first..=last],
        _ => b"",
    }
}

/// Whether `part`, which is not empty, is somewhere in the text.
pub fn contains(text: &[u8], part: impl AsRef<[u8]>) -> bool {
    let part = part.as_ref();
    text.windows(part.len()).any(|piece| piece == part)
}

/// A text of decimal digits alone, one at least and at most `most` of them (18 or fewer, which always fit).
pub fn whole_number(text: &[u8], most: usize) -> Option<i64> {
    let digits = (1..=most).contains(&text.len()) && text.iter().all(u8::is_ascii_digit);
    digits.then(|| text.iter().fold(0, |n, c| n * 10 + i64::from(c - b'0')))
}

/// Whether a name is the prefix and then decimal digits alone, one at least ("event7").
pub fn is_numbered(name: &[u8], prefix: &str) -> bool {
    let number = name.strip_prefix(prefix.as_bytes()).unwrap_or_default();
    !number.is_empty() && number.iter().all(u8::is_ascii_digit)
}

/// The folder a path is in; empty for a name without one, and for what is in "/".
pub fn parent(path: &[u8]) -> &[u8] {
    &path[..path.iter().rposition(|c| *c == b'/').unwrap_or(0)]
}
