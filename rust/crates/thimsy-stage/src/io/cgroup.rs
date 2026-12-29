// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The game's cgroup v2 directory, which the session made and delegated to nano (docs/linux/overlay.md 4.4:
//! /sys/fs/cgroup/thimsy/launch-<n>/game, its cgroup.procs, cgroup.kill, cgroup.freeze and cgroup.events chowned to nano).
//! The stage runs in the sibling `stage` directory, so it finds the game's from /proc/self/cgroup.
//!
//! cgroup.events changes are watched with inotify (the kernel sends a modify event on a value change,
//! Documentation/admin-guide/cgroup-v2.rst), so nothing polls. The same code runs on a fake tree of plain files in tests: a
//! test writes "populated 0" itself when it has killed its fake game.

use std::fs::OpenOptions;
use std::io::Write;
use std::os::fd::{AsRawFd, OwnedFd};

use thimsy_base::{atomic_file, path as as_path, show, sys};

const MOUNT: &[u8] = b"/sys/fs/cgroup";
const IN_MODIFY: u32 = 0x2;
const IN_CLOSE_WRITE: u32 = 0x8;

/// The game's cgroup directory from /proc/self/cgroup's text ("0::/thimsy/launch-3/stage" ->
/// "<mount>/thimsy/launch-3/game"); None when the stage is not in a `stage` cgroup of v2.
pub fn game_cgroup_from_self(proc_self_cgroup: &[u8]) -> Option<Vec<u8>> {
    // cgroup v2's line is "0::<path>"; v1 hierarchies have a non-zero id and a controller list.
    let path = proc_self_cgroup
        .split(|c| *c == b'\n')
        .find_map(|line| line.strip_prefix(b"0::"))?;
    let launch = path.strip_suffix(b"/stage").filter(|at| !at.is_empty())?;
    Some([MOUNT, launch, b"/game"].concat())
}

/// The "key value" pairs of a cgroup file, up to one whose value is no number.
fn values<T: std::str::FromStr>(text: &[u8]) -> impl Iterator<Item = (&str, T)> {
    let text = std::str::from_utf8(text).unwrap_or_default();
    let mut words = text.split_ascii_whitespace();
    std::iter::from_fn(move || Some((words.next()?, words.next()?.parse().ok()?)))
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Events {
    pub populated: bool,
    pub frozen: bool,
}

/// cgroup.events' text: "populated 0|1" and "frozen 0|1" lines. None when one is missing.
pub fn parse_events(text: &[u8]) -> Option<Events> {
    let last = |name| {
        values::<i32>(text)
            .filter(|(key, _)| *key == name)
            .last()
            .map(|(_, value)| value != 0)
    };
    Some(Events {
        populated: last("populated")?,
        frozen: last("frozen")?,
    })
}

/// cpu.stat's text: the processor time used, in microseconds (its usage_usec line, which every cgroup v2 directory but the
/// root has with or without the cpu controller).
pub fn parse_cpu_stat(text: &[u8]) -> Option<i64> {
    values::<i64>(text)
        .find(|(key, _)| *key == "usage_usec")
        .map(|(_, value)| value)
        .filter(|used| *used >= 0)
}

pub struct Cgroup {
    dir: Option<Vec<u8>>,
    changes: Option<OwnedFd>,
}

impl Cgroup {
    /// None: the launch has no cgroup.
    pub fn new(dir: Option<Vec<u8>>) -> Self {
        Self { dir, changes: None }
    }

    fn file(&self, name: &str) -> Option<Vec<u8>> {
        Some([self.dir.as_ref()?, &b"/"[..], name.as_bytes()].concat())
    }

    /// cgroup.events exists.
    pub fn present(&self) -> bool {
        self.file("cgroup.events")
            .is_some_and(|file| as_path(&file).exists())
    }

    pub fn events(&self) -> Option<Events> {
        parse_events(&atomic_file::read(&self.file("cgroup.events")?).ok()?)
    }

    /// The processor time every process of it, ended ones too, has used (cpu.stat).
    pub fn cpu_usec(&self) -> Option<i64> {
        parse_cpu_stat(&atomic_file::read(&self.file("cpu.stat")?).ok()?)
    }

    fn write(&self, name: &str, value: &str) -> Result<(), String> {
        // Without a cgroup the name alone, as before: nothing is there to write.
        let file = self.file(name).unwrap_or_else(|| format!("/{name}").into());
        // cgroupfs files take one write; no temp file (truncating is harmless on a plain test file and ignored by cgroupfs).
        let written = OpenOptions::new()
            .write(true)
            .truncate(true)
            .open(as_path(&file))
            .and_then(|mut out| out.write(value.as_bytes()));
        match written {
            Ok(n) if n == value.len() => Ok(()),
            Ok(_) => Err(format!("{}: short write", show(&file))),
            Err(e) => Err(format!("{}: {}", show(&file), sys::strerror(sys::code(&e)))),
        }
    }

    pub fn freeze(&self, on: bool) -> Result<(), String> {
        self.write("cgroup.freeze", if on { "1" } else { "0" })
    }

    /// SIGKILL to every process in it and below (Linux 5.14).
    pub fn kill(&self) -> Result<(), String> {
        self.write("cgroup.kill", "1")
    }

    /// Watches cgroup.events; the descriptor to wait on.
    pub fn watch(&mut self) -> Result<i32, String> {
        let why = |what: &[u8], e: std::io::Error| {
            format!("{}: {}", show(what), sys::strerror(sys::code(&e)))
        };
        let changes = sys::inotify().map_err(|e| why(b"inotify", e))?;
        let file = self.file("cgroup.events").unwrap_or_default();
        sys::inotify_add(changes.as_raw_fd(), &file, IN_MODIFY | IN_CLOSE_WRITE)
            .map_err(|e| why(&file, e))?;
        Ok(self.changes.insert(changes).as_raw_fd())
    }

    /// Reads and drops what the watch has.
    pub fn drain_watch(&self) {
        let Some(changes) = &self.changes else {
            return;
        };
        let mut events = [0; 4096];
        while sys::read_some(changes.as_raw_fd(), &mut events).is_ok_and(|n| n > 0) {}
    }
}
