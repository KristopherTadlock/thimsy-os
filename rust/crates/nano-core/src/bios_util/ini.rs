// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! One key of an ini file, read and set. Every other byte is kept.

use crate::app_files::settings::{section, trim_dir};
use crate::bytes::{end_line, lines, split_once, trim};

const MAIN: &[u8] = b"scummvm";

/// `key` in [scummvm] of a scummvm.ini; empty when it is not set.
pub fn main_get(ini: &[u8], key: &[u8]) -> Vec<u8> {
    let mut in_main = false;
    for line in lines(ini) {
        let line = line.strip_suffix(b"\n").unwrap_or(line);
        let line = line.strip_suffix(b"\r").unwrap_or(line);
        if let Some(name) = section(line) {
            in_main = name.eq_ignore_ascii_case(MAIN);
        } else if let Some((name, value)) = split_once(line, b'=')
            && in_main
            && trim_dir(name).to_ascii_lowercase() == key
        {
            return trim_dir(value);
        }
    }
    Vec::new()
}

/// The text with `key` added at the end of [scummvm]. A line that sets it already stays.
pub fn main_set(ini: &[u8], key: &[u8], value: &[u8]) -> Vec<u8> {
    let new = [key, b"=", value, b"\n"].concat();
    let mut out = Vec::with_capacity(ini.len() + new.len());
    let (mut in_main, mut done) = (false, false);
    for line in lines(ini) {
        if let Some(name) = section(line) {
            if in_main && !done {
                out.extend_from_slice(&new);
                done = true;
            }
            in_main = name.eq_ignore_ascii_case(MAIN);
        }
        out.extend_from_slice(line);
    }
    if done {
        return out;
    }
    if in_main {
        end_line(&mut out);
        out.extend_from_slice(&new);
        return out;
    }
    [b"[scummvm]\n", new.as_slice(), &out].concat()
}

/// The last line of a file without sections that sets `key`: where it starts and ends (its line's end not with it), and
/// the value.
fn plain_line<'a>(ini: &'a [u8], key: &[u8]) -> Option<(usize, usize, &'a [u8])> {
    let plain = |text: &'a [u8]| trim(text, b" \t\r\n");
    let mut found = None;
    let mut from = 0;
    for line in lines(ini) {
        let text = line.strip_suffix(b"\n").unwrap_or(line);
        if let Some((name, value)) = split_once(plain(text), b'=')
            && !matches!(name.first(), Some(b'#' | b'['))
            && plain(name) == key
        {
            found = Some((from, from + text.len(), plain(value)));
        }
        from += line.len();
    }
    found
}

/// Empty when `key` is not set.
pub fn plain_get(ini: &[u8], key: &[u8]) -> Vec<u8> {
    plain_line(ini, key).map_or_else(Vec::new, |(_, _, value)| value.to_vec())
}

pub fn plain_set(ini: &[u8], key: &[u8], value: &[u8]) -> Vec<u8> {
    let new = [key, b"=", value].concat();
    let mut out = ini.to_vec();
    if let Some((from, mut to, _)) = plain_line(ini, key) {
        if ini[from..to].ends_with(b"\r") {
            to -= 1;
        }
        out.splice(from..to, new);
        return out;
    }
    end_line(&mut out);
    out.extend_from_slice(&new);
    out.push(b'\n');
    out
}
