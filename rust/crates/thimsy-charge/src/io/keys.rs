// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The power key, taken from the session while the charge screen runs (DECISIONS.md CU-CHARGE-SCREEN-3): every input
//! device whose name is device.json's power.key.match.name (or, with no name given, every one that reports KEY_POWER)
//! is opened and grabbed (EVIOCGRAB), so thimsy-session's key handling sees no press (a short press would otherwise put
//! the device to sleep) and its 7 s hold does not run. Closing the descriptors at exit gives the key back; the session
//! ignores the release of a press it did not see (core/key_machine.rs).

use std::fs::OpenOptions;
use std::os::fd::{AsRawFd, RawFd};
use std::os::unix::ffi::OsStringExt;
use std::os::unix::fs::OpenOptionsExt;

use thimsy_base::{path as as_path, show, sys as base};

use super::sys::{EventDevice, InputEvent};

const EV_KEY: u16 = 1;
const KEY_POWER: u16 = 116;

pub struct PowerKeys {
    devices: Vec<EventDevice>,
    down_at_open: bool,
}

/// What one read of a device gave.
pub enum Batch {
    /// KEY_POWER's presses (true) and releases, in their order; autorepeats are dropped. There may be more to read.
    Keys(Vec<bool>),
    /// All is read.
    Dry,
    /// The device failed (such as ENODEV once it went away): drop it.
    Failed,
}

impl PowerKeys {
    /// Opens <root>/dev/input/event*; an error when no device matched.
    pub fn open(root: &[u8], name: &[u8]) -> Result<Self, String> {
        let dir = [root, b"/dev/input/"].concat();
        let mut nodes: Vec<_> = std::fs::read_dir(as_path(&dir))
            .into_iter()
            .flatten()
            .flatten()
            .map(|entry| entry.file_name().into_vec())
            .filter(|node| node.starts_with(b"event"))
            .collect();
        nodes.sort();
        let mut keys = Self {
            devices: vec![],
            down_at_open: false,
        };
        for node in nodes {
            keys.take(&[&dir[..], &node].concat(), name);
        }
        if !keys.devices.is_empty() {
            Ok(keys)
        } else if name.is_empty() {
            Err("no input device reports KEY_POWER".into())
        } else {
            let name = show(name);
            Err(format!("no input device named '{name}' with KEY_POWER"))
        }
    }

    /// Opens and grabs one device, if it is one of the wanted.
    fn take(&mut self, path: &[u8], wanted: &[u8]) {
        let mut options = OpenOptions::new();
        options.read(true).custom_flags(base::O_NONBLOCK);
        let Ok(file) = options.open(as_path(path)) else {
            return;
        };
        let mut device = EventDevice::new(file);
        let name = device.name();
        if !device.has_key(KEY_POWER) || !(wanted.is_empty() || wanted == name) {
            return;
        }
        if let Err(e) = device.grab() {
            // Read it all the same: the screen still works; the session may also see the key.
            crate::say(&format!(
                "{} ({}): EVIOCGRAB failed: {}",
                show(path),
                show(&name),
                crate::why(&e)
            ));
        }
        // Once, after the grab and before the first read: the kernel empties this descriptor's queue of key events
        // here, so the state is the truth and only later events follow.
        self.down_at_open |= device.key_is_down(KEY_POWER);
        self.devices.push(device);
    }

    /// Power was already down at `open`: its press came before this program and is never read as an event. Not a hold
    /// that began before the device went off (the one that shut it down, with a charger in): the RK817's driver reports
    /// the key from its interrupts only, and the kernel clears those from before it started, so such a hold reads as
    /// up. A key whose driver reports its level at the start (gpio-keys) would read as down: a board with one needs a
    /// rule of its own here.
    pub fn down_at_open(&self) -> bool {
        self.down_at_open
    }

    pub fn fds(&self) -> impl Iterator<Item = RawFd> {
        self.devices.iter().map(AsRawFd::as_raw_fd)
    }

    pub fn is_empty(&self) -> bool {
        self.devices.is_empty()
    }

    /// Up to 32 of the events that wait at a device.
    pub fn read(&self, fd: RawFd) -> Batch {
        let Some(device) = self.devices.iter().find(|d| d.as_raw_fd() == fd) else {
            return Batch::Failed;
        };
        let mut events = [InputEvent::default(); 32];
        loop {
            match device.read(&mut events) {
                // evdev never gives end of file: the node is gone
                Ok(None) => return Batch::Failed,
                Ok(Some(count)) => {
                    let presses = events[..count]
                        .iter()
                        .filter(|event| (event.kind, event.code) == (EV_KEY, KEY_POWER))
                        .filter_map(|event| match event.value {
                            1 => Some(true),
                            0 => Some(false),
                            _ => None,
                        });
                    return Batch::Keys(presses.collect());
                }
                Err(e) => match base::code(&e) {
                    base::EINTR => {}
                    base::EAGAIN => return Batch::Dry,
                    _ => return Batch::Failed,
                },
            }
        }
    }

    /// Gives a device back and forgets it, so that the poll does not wake for it again.
    pub fn drop_device(&mut self, fd: RawFd) {
        self.devices.retain(|device| device.as_raw_fd() != fd);
    }
}
