// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The small files that the scripts read: lines of key=value, and one value in a file.

use std::os::unix::ffi::OsStrExt;
use std::path::Path;

use thimsy_base::atomic_file;
use thimsy_base::config::MAX_PERSIST_FILE_BYTES;

use crate::Root;

/// The lines that have their end. A script's `while read` loop does not see a last line without one: it is a file that
/// was cut, or is still being written.
pub fn whole_lines(text: &[u8]) -> impl Iterator<Item = &[u8]> {
    text.split_inclusive(|c| *c == b'\n')
        .filter_map(|line| line.strip_suffix(b"\n"))
}

/// A line's words, between spaces and tabs.
pub fn words(line: &[u8]) -> impl Iterator<Item = &[u8]> {
    line.split(|c| matches!(c, b' ' | b'\t'))
        .filter(|word| !word.is_empty())
}

/// What a file of one value says: its first line, without the spaces and tabs around it. None when it cannot be read.
pub fn first_line(path: &Path) -> Option<Vec<u8>> {
    let text = std::fs::read(path).ok()?;
    let line = text.split(|c| *c == b'\n').next().unwrap_or_default();
    Some(trim(line).to_vec())
}

/// Without the spaces and tabs around it.
pub fn trim(line: &[u8]) -> &[u8] {
    let blank = |c: &u8| matches!(c, b' ' | b'\t');
    let start = line.iter().position(|c| !blank(c)).unwrap_or(line.len());
    let end = line
        .iter()
        .rposition(|c| !blank(c))
        .map_or(start, |at| at + 1);
    &line[start..end]
}

/// The value of the last line that has this key; a line without '=' is a key without a value.
pub fn value_of<'a>(lines: impl Iterator<Item = &'a [u8]>, key: &str) -> Option<&'a [u8]> {
    lines
        .filter_map(|line| match line.iter().position(|c| *c == b'=') {
            Some(at) => (&line[..at] == key.as_bytes()).then(|| &line[at + 1..]),
            None => (line == key.as_bytes()).then_some(&[][..]),
        })
        .last()
}

impl Root {
    /// `key` in persist.props, as the file has it: the scripts need no value with escapes. None when it is not there.
    ///
    /// The file is nano's, in a folder that nano may write, and root's programs read it while Nano runs: no link is
    /// followed there, no FIFO waited on, and a file larger than the config store reads counts as none (CU-REVIEW-47).
    pub fn persist(&self, key: &str) -> Option<Vec<u8>> {
        let file = self.config("/persist.props");
        let text =
            atomic_file::read_regular(file.as_os_str().as_bytes(), MAX_PERSIST_FILE_BYTES).ok()?;
        value_of(text.split(|c| *c == b'\n'), key).map(<[u8]>::to_vec)
    }

    /// The read-only property `key`, as "thimsy-prop boot" wrote it (device.json's values are ro.thimsy.device.*). None
    /// when it is empty too.
    pub fn read_only(&self, key: &str) -> Option<Vec<u8>> {
        first_line(&self.path("/run/thimsy/props/ro/").join(key)).filter(|value| !value.is_empty())
    }

    /// `key` in the image's own build.props.
    pub fn build_prop(&self, key: &str) -> Option<Vec<u8>> {
        let text = std::fs::read(self.path("/usr/share/thimsy/build.props")).ok()?;
        value_of(whole_lines(&text), key).map(<[u8]>::to_vec)
    }

    /// Whether this is a development image. One without build.props is a release.
    pub fn is_dev(&self) -> bool {
        self.build_prop("ro.thimsy.build.type").as_deref() == Some(b"dev")
    }
}
