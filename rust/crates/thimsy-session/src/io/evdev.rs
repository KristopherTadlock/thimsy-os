// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The input nodes the session reads (plan 5.3: "volume, power and lid stay separate nodes, read by thimsy-session"):
//! every /dev/input/event* whose capabilities (sysfs, capabilities/key and /sw) include KEY_POWER, a volume key, a key
//! of a button action's or SW_LID, except gamepads (thimsy-padd grabs their sources, and the "Thimsy Gamepad" is
//! padd's).
//!
//! On a device the nodes are read as struct input_event with CLOCK_MONOTONIC stamps. On fake hardware the nodes are
//! FIFOs (named like the real ones, with the same sysfs entries in the test tree) carrying text lines:
//!
//! ```text
//! KEY_POWER 1          <code name or type:code> <value> [<ms>]
//! KEY_POWER 0 3100
//! ```
//!
//! The optional <ms> is the event's time relative to the line that started the sequence: a stamped line whose <ms> is
//! not above the previous one's starts a new sequence and is stamped "now". Without <ms> an event is stamped when it is
//! read.

use std::collections::BTreeMap;
use std::fs::{File, OpenOptions};
use std::io::Read;
use std::os::fd::{AsRawFd, RawFd};
use std::os::unix::fs::OpenOptionsExt;

use thimsy_base::number::Pieces;
use thimsy_base::{show, sys as base};

use super::sys;
use super::sysfs::{Sysfs, text};
use crate::core::Ms;
use crate::core::input_codes::{
    BTN_GAMEPAD, EV_KEY, EV_SW, KEY_BRIGHTNESSDOWN, KEY_BRIGHTNESSUP, KEY_POWER, KEY_SLEEP,
    KEY_VOLUMEDOWN, KEY_VOLUMEUP, SW_LID, bit_set, code_by_name,
};
use crate::core::key_machine::KeyEvent;

const WANTED_KEYS: [i32; 6] = [
    KEY_POWER,
    KEY_VOLUMEUP,
    KEY_VOLUMEDOWN,
    KEY_SLEEP,
    KEY_BRIGHTNESSUP,
    KEY_BRIGHTNESSDOWN,
];

/// struct input_event on 64-bit Linux: seconds and microseconds, the type, the code and the value.
const EVENT_SIZE: usize = 24;

/// A fake node's sequence of stamped lines.
#[derive(Clone, Copy, Debug)]
struct Sequence {
    /// When its first line was read, and that line's <ms>
    began: Ms,
    first: i64,
    last: i64,
}

struct Node {
    file: File,
    /// "event3"
    name: Vec<u8>,
    /// The device's own name
    device: Vec<u8>,
    /// It can send KEY_POWER.
    power: bool,
    /// Fake: a line that is not finished
    pending: Vec<u8>,
    sequence: Option<Sequence>,
}

pub struct Evdev {
    sysfs: Sysfs,
    fake: bool,
    nodes: BTreeMap<RawFd, Node>,
}

/// What a read gave.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct Events {
    pub list: Vec<KeyEvent>,
    /// The node went away.
    pub gone: bool,
}

/// The key and switch events among whole struct input_event's; what follows the last whole one is dropped.
pub fn key_events(bytes: &[u8]) -> impl Iterator<Item = KeyEvent> {
    let events = bytes.as_chunks::<EVENT_SIZE>().0;
    events.iter().filter_map(|event| {
        let long = |at: usize| event[at..].first_chunk().map(|b| i64::from_ne_bytes(*b));
        let half = |at: usize| event[at..].first_chunk().map(|b| u16::from_ne_bytes(*b));
        let kind = half(16)?.into();
        [EV_KEY, EV_SW].contains(&kind).then_some(KeyEvent {
            kind,
            code: half(18)?.into(),
            value: i32::from_ne_bytes(*event.last_chunk()?),
            time: long(0)?.wrapping_mul(1000).wrapping_add(long(8)? / 1000),
        })
    })
}

/// One line of a fake node, without its newline; None for a malformed one.
fn fake_event(line: &[u8], now: Ms, sequence: &mut Option<Sequence>) -> Option<KeyEvent> {
    // A stamp far beyond any test's cannot overflow a time.
    const FAR: i64 = 1 << 52;
    let mut pieces = Pieces(line);
    let code = code_by_name(pieces.word()?);
    let value = pieces.number()?;
    let code = code?;
    let time = match pieces.number().map(|at| at.clamp(-FAR, FAR)) {
        None => now,
        Some(at) => {
            let begin = Sequence {
                began: now,
                first: at,
                last: at,
            };
            let running = sequence.filter(|s| at > s.last).unwrap_or(begin);
            *sequence = Some(Sequence {
                last: at,
                ..running
            });
            running.began + (at - running.first)
        }
    };
    Some(KeyEvent {
        kind: code.kind,
        code: code.code,
        value: value as i32,
        time,
    })
}

impl Evdev {
    pub fn new(sysfs: Sysfs, fake: bool) -> Self {
        Self {
            sysfs,
            fake,
            nodes: BTreeMap::new(),
        }
    }

    /// Opens the relevant nodes not yet open; closes ones that vanished or may not be read any more. True when the set
    /// of descriptors changed (the loop registers them anew). `readable`: which nodes ("event3") may be read at all. A
    /// port's own devices may not, or its fake power key would be the user's (core/input_nodes.rs).
    pub fn scan(&mut self, readable: impl Fn(&[u8]) -> bool) -> bool {
        let before = self.nodes.len();
        self.nodes.retain(|_, node| {
            let there = self.sysfs.exists(text([b"/dev/input/", &node.name]));
            there && readable(&node.name)
        });
        let mut changed = self.nodes.len() != before;
        for name in self.sysfs.list("/dev/input") {
            let open = self.nodes.values().any(|node| node.name == name);
            if !name.starts_with(b"event") || open || !readable(&name) {
                continue;
            }
            if let Some(node) = self.open(name) {
                self.nodes.insert(node.file.as_raw_fd(), node);
                changed = true;
            }
        }
        changed
    }

    fn open(&self, name: Vec<u8>) -> Option<Node> {
        let about = |file: &str| {
            let path = text([b"/sys/class/input/", &name, b"/device/", file.as_bytes()]);
            self.sysfs.read_line(path).unwrap_or_default()
        };
        let (device, keys) = (about("name"), about("capabilities/key"));
        let wanted = WANTED_KEYS.iter().any(|key| bit_set(&keys, *key))
            || bit_set(&about("capabilities/sw"), SW_LID);
        if !wanted || bit_set(&keys, BTN_GAMEPAD) {
            return None;
        }
        let file = OpenOptions::new()
            .read(true)
            // A FIFO that has a writer never ends.
            .write(self.fake)
            .custom_flags(base::O_NONBLOCK)
            .open(thimsy_base::path(
                &self.sysfs.path(text([b"/dev/input/", &name])),
            ))
            .ok()?;
        if !self.fake {
            sys::stamp_monotonic(file.as_raw_fd());
        }
        Some(Node {
            file,
            power: bit_set(&keys, KEY_POWER),
            name,
            device,
            pending: Vec::new(),
            sequence: None,
        })
    }

    pub fn fds(&self) -> Vec<RawFd> {
        self.nodes.keys().copied().collect()
    }

    /// Reads what is ready; `now` stamps text events.
    pub fn read(&mut self, fd: RawFd, now: Ms) -> Events {
        let mut out = Events::default();
        let Some(node) = self.nodes.get_mut(&fd) else {
            out.gone = true;
            return out;
        };
        let mut buffer = [0; 32 * EVENT_SIZE];
        loop {
            match node.file.read(&mut buffer) {
                Err(e) if base::code(&e) == base::EINTR => {}
                Err(e) if base::code(&e) == base::EAGAIN => break,
                // ENODEV: unplugged
                Ok(0) | Err(_) => {
                    out.gone = !self.fake;
                    break;
                }
                Ok(n) if self.fake => node.pending.extend(&buffer[..n]),
                Ok(n) => out.list.extend(key_events(&buffer[..n])),
            }
        }
        if let Some(end) = node.pending.iter().rposition(|c| *c == b'\n') {
            let lines: Vec<u8> = node.pending.drain(..=end).collect();
            let lines = lines[..end].split(|c| *c == b'\n');
            let sequence = &mut node.sequence;
            out.list
                .extend(lines.filter_map(|line| fake_event(line, now, sequence)));
        }
        out
    }

    pub fn close(&mut self, fd: RawFd) {
        self.nodes.remove(&fd);
    }

    /// Whether the device can send KEY_POWER.
    pub fn has_power(&self, fd: RawFd) -> bool {
        self.nodes.get(&fd).is_some_and(|node| node.power)
    }

    /// "event3 (rk805 pwrkey)", for the log; empty for a descriptor that is none of these.
    pub fn name_of(&self, fd: RawFd) -> String {
        self.nodes.get(&fd).map_or_else(String::new, |node| {
            format!("{} ({})", show(&node.name), show(&node.device))
        })
    }
}
