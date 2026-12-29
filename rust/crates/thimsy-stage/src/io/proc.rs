// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What /proc says of a process and /sys of a screen. The game itself is forked by the session (overlay.md 4.1: only the
//! session can give a port the uinput group), never by the stage.

use std::os::unix::ffi::OsStringExt;

use thimsy_base::{atomic_file, path as as_path, sys};

/// /proc/<pid>/stat's text: utime + stime, in clock ticks. The name in brackets may hold spaces and brackets.
pub fn parse_stat_ticks(text: &[u8]) -> Option<i64> {
    let after = text.iter().rposition(|c| *c == b')')? + 1;
    let mut fields = std::str::from_utf8(&text[after..])
        .ok()?
        .split_ascii_whitespace()
        .skip(11); // state (3) to cmajflt (13)
    let mut time = || {
        fields
            .next()?
            .parse::<i64>()
            .ok()
            .filter(|ticks| *ticks >= 0)
    };
    time()?.checked_add(time()?)
}

/// The processor time a process has used, in microseconds. For a launch with no cgroup (Cgroup::cpu_usec has the whole
/// launch's).
pub fn process_cpu_usec(pid: i32) -> Option<i64> {
    if pid <= 0 {
        return None;
    }
    let text = atomic_file::read(format!("/proc/{pid}/stat").as_bytes()).ok()?;
    parse_stat_ticks(&text)?.checked_mul(1_000_000 / sys::clock_ticks()?)
}

/// "HDMI-A-1" -> the first <sysfs>/class/drm/card<N>-HDMI-A-1/status.
pub fn connector_status_path(sysfs: &[u8], connector: &[u8]) -> Option<Vec<u8>> {
    if connector.is_empty() {
        return None;
    }
    let dir = [sysfs, b"/class/drm"].concat();
    // card<N>-<connector>, nothing else (card0-HDMI-A-1 for HDMI-A-1, not card0-HDMI-A-11).
    let is_it = |name: &Vec<u8>| {
        name.strip_prefix(b"card")
            .and_then(|rest| rest.strip_suffix(connector)?.strip_suffix(b"-"))
            .is_some_and(|number| !number.is_empty() && number.iter().all(u8::is_ascii_digit))
    };
    let first = std::fs::read_dir(as_path(&dir))
        .ok()?
        .flatten()
        .map(|entry| entry.file_name().into_vec())
        .filter(is_it)
        .min()?;
    Some([&dir, &b"/"[..], &first, b"/status"].concat())
}

/// The status file begins with "connected"; false when it does not or cannot be read.
pub fn connector_connected(status: Option<&[u8]>) -> bool {
    status
        .and_then(|file| atomic_file::read(file).ok())
        .is_some_and(|text| text.starts_with(b"connected"))
}

/// Splits a command line on spaces (no quoting: the stage's own --overlay value).
pub fn split_words(line: &[u8]) -> Vec<Vec<u8>> {
    line.split(|c| matches!(c, b' ' | b'\t'))
        .filter(|word| !word.is_empty())
        .map(<[u8]>::to_vec)
        .collect()
}

/// Today's date as YYYY-MM-DD (local time).
pub fn today() -> String {
    let (year, month, day) = sys::today().unwrap_or_default();
    format!("{year:04}-{month:02}-{day:02}")
}
