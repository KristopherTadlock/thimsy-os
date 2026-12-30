// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The kernel's and the image's small text files.

use std::fs::File;
use std::io::Read;

use thimsy_base::path;

/// At most 64 KiB; empty when it cannot be read.
pub fn read_small(name: &[u8]) -> Vec<u8> {
    let mut text = vec![];
    if let Ok(file) = File::open(path(name)) {
        let _ = file.take(64 << 10).read_to_end(&mut text);
    }
    text
}

/// Without its line end and the spaces before it.
pub fn first_line(text: &[u8]) -> &[u8] {
    let mut line = text.split(|c| *c == b'\n').next().unwrap_or_default();
    while let [rest @ .., b'\r' | b' '] = line {
        line = rest;
    }
    line
}

/// What follows "KEY=".
fn after<'a>(text: &'a [u8], key: &str) -> Option<&'a [u8]> {
    text.strip_prefix(key.as_bytes())?.strip_prefix(b"=")
}

/// The value of the first line KEY=value; empty when there is none.
pub fn value_of<'a>(text: &'a [u8], key: &str) -> &'a [u8] {
    text.split(|c| *c == b'\n')
        .find_map(|line| after(line, key))
        .map(first_line)
        .unwrap_or_default()
}

/// The words between spaces of any kind.
pub fn words(text: &[u8]) -> impl Iterator<Item = &[u8]> {
    text.split(|c| matches!(c, b' ' | b'\t'..=b'\r'))
        .filter(|word| !word.is_empty())
}

/// The value of the first word KEY=value of a command line; empty when there is none.
pub fn word_of<'a>(command_line: &'a [u8], key: &str) -> &'a [u8] {
    words(command_line)
        .find_map(|word| after(word, key))
        .unwrap_or_default()
}
