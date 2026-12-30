// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The names inside an archive.

/// What an entry's name is worth.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Name {
    /// "a/b": relative, no empty part, no "." and no "..".
    Path(Vec<u8>),
    /// It names the archive's own top, or nothing.
    Nothing,
    Unsafe,
}

/// Backslashes are taken as separators (old Windows zippers); empty and "." parts go. A name that is absolute or has a
/// ".." is refused outright and not repaired: one made to get out of the destination says what the archive is.
pub fn clean(raw: &[u8]) -> Name {
    let is_slash = |c: &u8| matches!(c, b'/' | b'\\');
    if raw.contains(&0) || raw.first().is_some_and(is_slash) {
        return Name::Unsafe;
    }
    let mut path = Vec::with_capacity(raw.len());
    for part in raw.split(is_slash) {
        match part {
            b".." => return Name::Unsafe,
            b"" | b"." => {}
            part => {
                if !path.is_empty() {
                    path.push(b'/');
                }
                path.extend_from_slice(part);
            }
        }
    }
    if path.is_empty() {
        return Name::Nothing;
    }
    Name::Path(path)
}

/// Whether a zip takes the name as UTF-8: its bytes are led and followed as they should be. Less than Rust asks of a str
/// (it does not look at which character they give), and a NUL is refused.
pub fn is_utf8(name: &[u8]) -> bool {
    let mut rest = name;
    while let Some((&first, after)) = rest.split_first() {
        let more = match first {
            0 => return false,
            1..0x80 => 0,
            0xC0..0xE0 => 1,
            0xE0..0xF0 => 2,
            0xF0..0xF8 => 3,
            _ => return false,
        };
        let Some((following, after)) = after.split_at_checked(more) else {
            return false;
        };
        if following.iter().any(|c| c & 0xC0 != 0x80) {
            return false;
        }
        rest = after;
    }
    true
}

/// "Name", then "Name (2)" and so on, for a new thing beside others.
pub fn numbered(base: &[u8], ending: &str, number: u32) -> Vec<u8> {
    let number = match number {
        1 => String::new(),
        n => format!(" ({n})"),
    };
    [base, number.as_bytes(), ending.as_bytes()].concat()
}
/// How many of these are tried.
pub const MOST_NUMBERED: u32 = 999;
