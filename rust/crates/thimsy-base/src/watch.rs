// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A small directory watcher: inotify, and a fake with the same interface for tests. Events name a directory
//! added with add_dir and an entry in it.

use std::collections::BTreeMap;
use std::fs::File;
use std::io::{Read, Write};
use std::os::fd::{AsRawFd, OwnedFd};
use std::sync::{Condvar, Mutex};
use std::time::Duration;

use crate::sys;

/// An entry was created, closed after writing, or renamed into the dir.
pub const WRITTEN: u32 = 1 << 0;
/// An entry was deleted or renamed out of the dir.
pub const REMOVED: u32 = 1 << 1;
/// Events were lost: rescan everything (dir and name are empty).
pub const OVERFLOW: u32 = 1 << 2;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Event {
    /// As passed to add_dir
    pub dir: Vec<u8>,
    /// The entry's name, without the directory
    pub name: Vec<u8>,
    /// The bits above
    pub what: u32,
}

pub trait Watcher: Send + Sync {
    /// Starts watching a directory (not recursive). False if it can't.
    fn add_dir(&self, dir: &[u8]) -> bool;
    /// Waits up to `timeout_ms` (negative: forever) for events or [`Watcher::wake`], and appends the events to
    /// `out`. False only on an unrecoverable error.
    fn wait(&self, out: &mut Vec<Event>, timeout_ms: i32) -> bool;
    /// Makes a blocked wait return at once; from any thread.
    fn wake(&self);
}

// linux/inotify.h
const IN_CLOSE_WRITE: u32 = 0x8;
const IN_MOVED_FROM: u32 = 0x40;
const IN_MOVED_TO: u32 = 0x80;
const IN_CREATE: u32 = 0x100;
const IN_DELETE: u32 = 0x200;
const IN_Q_OVERFLOW: u32 = 0x4000;
const IN_ONLYDIR: u32 = 0x0100_0000;
/// struct inotify_event: wd, mask, cookie, len, then len bytes of name
const HEADER: usize = 16;

pub struct Inotify {
    events: File,
    woken: File,
    dirs: Mutex<BTreeMap<i32, Vec<u8>>>,
}

impl Inotify {
    pub fn new() -> std::io::Result<Self> {
        let events: OwnedFd = sys::inotify()?;
        let woken: OwnedFd = sys::event_fd()?;
        Ok(Self {
            events: events.into(),
            woken: woken.into(),
            dirs: Mutex::default(),
        })
    }

    /// The events in what one read gave.
    fn read_events(&self, mut bytes: &[u8], out: &mut Vec<Event>) {
        let dirs = self.dirs.lock().unwrap();
        while let Some((header, rest)) = bytes.split_at_checked(HEADER) {
            let field = |i: usize| {
                let mut word = [0; 4];
                word.copy_from_slice(&header[i * 4..i * 4 + 4]);
                u32::from_ne_bytes(word)
            };
            let (wd, mask, length) = (field(0) as i32, field(1), field(3) as usize);
            let Some((name, next)) = rest.split_at_checked(length) else {
                return;
            };
            bytes = next;
            if mask & IN_Q_OVERFLOW != 0 {
                out.push(Event {
                    what: OVERFLOW,
                    ..Event::default()
                });
                continue;
            }
            let Some(dir) = dirs.get(&wd) else { continue };
            if name.is_empty() {
                continue;
            }
            let mut what = 0;
            if mask & (IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE) != 0 {
                what |= WRITTEN;
            }
            if mask & (IN_DELETE | IN_MOVED_FROM) != 0 {
                what |= REMOVED;
            }
            if what != 0 {
                // The kernel fills the name up with NULs.
                let name = name.split(|&c| c == 0).next().unwrap_or_default();
                out.push(Event {
                    dir: dir.clone(),
                    name: name.to_vec(),
                    what,
                });
            }
        }
    }
}

impl Watcher for Inotify {
    fn add_dir(&self, dir: &[u8]) -> bool {
        let mask =
            IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_ONLYDIR;
        // The lock first: an event for the new number must find its folder.
        let mut dirs = self.dirs.lock().unwrap();
        match sys::inotify_add(self.events.as_raw_fd(), dir, mask) {
            Ok(wd) => {
                dirs.insert(wd, dir.to_vec());
                true
            }
            Err(_) => false,
        }
    }

    fn wait(&self, out: &mut Vec<Event>, timeout_ms: i32) -> bool {
        let entry = |file: &File| sys::PollFd {
            fd: file.as_raw_fd(),
            events: sys::POLLIN,
            revents: 0,
        };
        let mut fds = [entry(&self.events), entry(&self.woken)];
        if sys::poll_fds(&mut fds, timeout_ms).is_err() {
            return false;
        }
        if fds[1].revents & sys::POLLIN != 0 {
            let _ = (&self.woken).read(&mut [0; 8]);
        }
        if fds[0].revents & sys::POLLIN == 0 {
            return true;
        }
        let mut buffer = [0; 16384];
        match (&self.events).read(&mut buffer) {
            Ok(n) => {
                self.read_events(&buffer[..n], out);
                true
            }
            Err(e) => matches!(sys::code(&e), sys::EAGAIN | sys::EINTR),
        }
    }

    fn wake(&self) {
        let _ = (&self.woken).write(&1u64.to_ne_bytes());
    }
}

/// What a test pushes is what [`Watcher::wait`] gives.
#[derive(Default)]
pub struct FakeWatcher {
    state: Mutex<FakeState>,
    changed: Condvar,
}

#[derive(Default)]
struct FakeState {
    queue: Vec<Event>,
    dirs: Vec<Vec<u8>>,
    woken: bool,
}

impl FakeWatcher {
    pub fn push(&self, event: Event) {
        self.state.lock().unwrap().queue.push(event);
        self.changed.notify_all();
    }

    pub fn dirs(&self) -> Vec<Vec<u8>> {
        self.state.lock().unwrap().dirs.clone()
    }
}

impl Watcher for FakeWatcher {
    fn add_dir(&self, dir: &[u8]) -> bool {
        self.state.lock().unwrap().dirs.push(dir.to_vec());
        true
    }

    fn wait(&self, out: &mut Vec<Event>, timeout_ms: i32) -> bool {
        let waiting = |s: &mut FakeState| s.queue.is_empty() && !s.woken;
        let state = self.state.lock().unwrap();
        let mut state = match u64::try_from(timeout_ms) {
            Err(_) => self.changed.wait_while(state, waiting).unwrap(),
            Ok(ms) => {
                self.changed
                    .wait_timeout_while(state, Duration::from_millis(ms), waiting)
                    .unwrap()
                    .0
            }
        };
        state.woken = false;
        out.append(&mut state.queue);
        true
    }

    fn wake(&self) {
        self.state.lock().unwrap().woken = true;
        self.changed.notify_all();
    }
}
