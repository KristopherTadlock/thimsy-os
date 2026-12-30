// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Who may do what with an evdev node (ROOT-ORDERS-5).
//!
//! Writing to an event node is the same as pressing its buttons: every reader gets the event as if the device had sent
//! it. A launched program that could write to the power key's node, or to a node Nano reads, could press what only the
//! user may. So a node may be read by group input and written by nobody, but for two kinds of device:
//!
//!   padd's gamepads   a game's force feedback is written to them. No Nano that runs beside a game reads these nodes
//!                     (nano/platform/linux/InputPolicy.h's wantsDevice): it gets the pads from padd's tap.
//!   a port's own      made through /dev/uinput, which only a port has (OA-45): gptokeyb's keyboard, say. The port's
//!                     group reads and writes it; Nano and the session do not read it, so it presses nothing but the
//!                     port's own game.
//!
//! A virtual device is padd's when padd's list says so (thimsy_base::padd). Any other one that appears while a port's
//! launch lives is taken for the port's: nothing tells a headset's remote control buttons, which BlueZ makes the same
//! way, from them, so those wait until the port has ended. A port can hand its open /dev/uinput to a program that runs
//! beside it, so "a port runs" lasts until no launched program is left (Services::port_runs). After that only root can
//! make one, and it is read as any other device.

use std::collections::BTreeMap;

use thimsy_base::padd::{DeviceKind, InputDevices, is_input_name};

use super::bytes::contains;
use super::node_policy::Owner;
use super::{Ms, NEVER};
use crate::io::sysfs::{Sysfs, text};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum NodeUse {
    /// The rule's own: group input reads
    Read,
    /// Group input reads and writes
    Pad,
    /// A port's: group uinput only, and not read by the session
    Foreign,
    /// A virtual device padd may be about to list: left root's own until then
    Later,
    /// The same while a port runs: the port may read it at once, and nobody write it. A program that looks for
    /// keyboards once, as it starts, finds the port's.
    Unsure,
}

impl NodeUse {
    pub fn name(self) -> &'static str {
        match self {
            Self::Read => "read",
            Self::Pad => "pad",
            Self::Foreign => "a port's",
            Self::Later => "later",
            Self::Unsure => "a port's or padd's",
        }
    }

    /// What the rule (core/node_policy.rs) gives a node of this use; None when the node is left alone. `uinput`:
    /// /etc/group's, or 0 when it has none (a port's node is then root's own).
    pub fn owner(self, rule: Owner, uinput: u32) -> Option<Owner> {
        let port = |mode| Owner {
            gid: uinput,
            mode: if uinput == 0 { 0o600 } else { mode },
            ..rule
        };
        match self {
            Self::Read => Some(rule),
            Self::Pad => Some(Owner {
                mode: rule.mode | 0o020,
                ..rule
            }),
            Self::Foreign => Some(port(0o660)),
            // One of padd's reaches the session's keys: read, as those may be.
            Self::Unsure => Some(port(0o640)),
            Self::Later => None,
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct InputNode {
    /// "event7"
    pub event: Vec<u8>,
    /// "input12"; empty when sysfs does not say
    pub input: Vec<u8>,
    /// Made through uinput (or by a driver with no parent device)
    pub is_virtual: bool,
}

impl InputNode {
    /// What sysfs says of an event node.
    pub fn read(sysfs: &Sysfs, event: &[u8]) -> Self {
        // /sys/class/input/event7 leads to /sys/devices/.../input/input12/event7.
        let real = sysfs.real_path(text([b"/sys/class/input/", event]));
        let real = real.unwrap_or_default();
        let parent = real.rsplit(|c| *c == b'/').nth(1).unwrap_or_default();
        Self {
            event: event.into(),
            input: Some(parent)
                .filter(|name| is_input_name(name))
                .unwrap_or_default()
                .into(),
            is_virtual: contains(&real, "/devices/virtual/input/"), // made through /dev/uinput
        }
    }

    /// Every event node sysfs shows, by name.
    pub fn all(sysfs: &Sysfs) -> Vec<Self> {
        let mut names = sysfs.list("/sys/class/input");
        names.retain(|name| name.starts_with(b"event"));
        names.iter().map(|name| Self::read(sysfs, name)).collect()
    }
}

/// How long an unlisted virtual device waits for padd's list.
pub const LIST_WAIT: Ms = 250;

/// What is known of a virtual device that padd did not list.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Unlisted {
    /// For padd's list, since then
    Waiting(Ms),
    /// Not a port's
    Known,
    Foreign,
}

#[derive(Debug, Default)]
pub struct InputNodes {
    listed: InputDevices,
    port_runs: bool,
    /// By event node
    uses: BTreeMap<Vec<u8>, NodeUse>,
    /// By input name
    unlisted: BTreeMap<Vec<u8>, Unlisted>,
}

impl InputNodes {
    pub fn set_listed(&mut self, listed: InputDevices) {
        self.listed = listed;
    }

    /// A port's launch lives, parked ones included.
    pub fn set_port_runs(&mut self, on: bool) {
        self.port_runs = on;
    }

    /// Decides every node; devices that have gone are forgotten. `settle`: nothing waits (the session's start, before
    /// Nano and with no launch).
    pub fn update(&mut self, nodes: &[InputNode], now: Ms, settle: bool) {
        self.unlisted
            .retain(|input, _| nodes.iter().any(|node| node.input == *input));
        self.uses.clear();
        for node in nodes {
            let answer = self.decide(node, now, settle);
            self.uses.insert(node.event.clone(), answer);
        }
    }

    fn decide(&mut self, node: &InputNode, now: Ms, settle: bool) -> NodeUse {
        if !node.is_virtual {
            return NodeUse::Read;
        }
        if let Some(kind) = self.listed.get(&node.input) {
            self.unlisted.remove(&node.input);
            return match kind {
                DeviceKind::Pad => NodeUse::Pad,
                DeviceKind::Keys | DeviceKind::Mouse => NodeUse::Read,
            };
        }
        let state = self
            .unlisted
            .entry(node.input.clone())
            .or_insert(Unlisted::Waiting(now));
        if let Unlisted::Waiting(since) = *state {
            if !settle && now - since < LIST_WAIT {
                return if self.port_runs {
                    NodeUse::Unsure
                } else {
                    NodeUse::Later
                };
            }
            *state = Unlisted::Foreign;
        }
        // Without a port, or once it outlived every launched program, none of them made it.
        if *state == Unlisted::Foreign && self.port_runs {
            return NodeUse::Foreign;
        }
        *state = Unlisted::Known;
        NodeUse::Read
    }

    /// The answer for a node of the last update; Later for one it did not have.
    pub fn use_of(&self, event: &[u8]) -> NodeUse {
        self.uses.get(event).copied().unwrap_or(NodeUse::Later)
    }

    /// When a waiting device is decided without the list.
    pub fn next_deadline(&self) -> Ms {
        let waiting = self.unlisted.values().filter_map(|state| match state {
            Unlisted::Waiting(since) => Some(since + LIST_WAIT),
            Unlisted::Known | Unlisted::Foreign => None,
        });
        waiting.min().unwrap_or(NEVER)
    }
}
