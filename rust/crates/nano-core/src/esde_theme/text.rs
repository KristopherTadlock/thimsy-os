// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A theme's texts and paths.

use std::collections::HashSet;

use crate::xml::is_space;

pub fn trim(text: &[u8]) -> &[u8] {
    let Some(start) = text.iter().position(|&c| !is_space(c)) else {
        return b"";
    };
    let end = text.iter().rposition(|&c| !is_space(c)).unwrap_or(start);
    &text[start..=end]
}

/// The names of a list, which commas and white space part, each once: a block is read again for every name that matches
/// it.
pub fn names(list: &[u8]) -> Vec<&[u8]> {
    let mut seen = HashSet::new();
    list.split(|c| b", \t\r\n".contains(c))
        .filter(|name| !name.is_empty() && seen.insert(*name))
        .collect()
}

/// The folder a file is in.
pub fn folder_of(path: &[u8]) -> &[u8] {
    match path.iter().rposition(|&c| c == b'/') {
        Some(slash) => &path[..slash],
        None => b".",
    }
}

/// A path without its "." and ".." parts. A `${...}` in it has no slash, so it stays as it is.
pub fn normalized(path: &[u8]) -> Vec<u8> {
    let absolute = path.first() == Some(&b'/');
    let mut parts: Vec<&[u8]> = Vec::new();
    for part in path.split(|&c| c == b'/') {
        match part {
            b"" | b"." => {}
            b".." => match parts.last() {
                Some(&last) if last != b".." => {
                    parts.pop();
                }
                _ if absolute => {}
                _ => parts.push(b".."),
            },
            part => parts.push(part),
        }
    }
    let mut out = if absolute { b"/".to_vec() } else { Vec::new() };
    out.extend(parts.join(&b'/'));
    out
}

/// A path that a file in the folder `base` names.
pub fn resolved(path: &[u8], base: &[u8]) -> Vec<u8> {
    if matches!(path.first(), None | Some(b'/')) {
        return normalized(path);
    }
    normalized(&[base, b"/", path].concat())
}

/// Whether a variable's value names a file beside the one that it is in.
pub fn is_relative(value: &[u8]) -> bool {
    value.starts_with(b"./") || value.starts_with(b"../")
}

/// Whether `path` is in `folder`, and not the folder itself.
pub fn is_in(path: &[u8], folder: &[u8]) -> bool {
    match folder {
        b"" => false,
        b"/" => path.len() > 1 && path[0] == b'/',
        _ => path
            .strip_prefix(folder)
            .is_some_and(|rest| rest.first() == Some(&b'/')),
    }
}
