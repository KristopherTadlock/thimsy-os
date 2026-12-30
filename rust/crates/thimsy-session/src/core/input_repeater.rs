// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! News of keyboards, mice and touch screens for the programs that already run (CU-ARCD-PAD-MENUS-4).
//!
//! SDL and RetroArch hear of an input device that joins or leaves from libudev's monitor. The image's libudev is
//! libudev-zero, whose monitor listens to a netlink group (io/netlink.rs, UDEV_GROUP) that the kernel does not send to:
//! a udev daemon would, and the image has none. So a mouse plugged in during a game, or the one thimsy-padd makes for
//! Mouse Mode, would do nothing until the program started again. The session, which reads the kernel's uevents already,
//! repeats those of input event nodes to that group.
//!
//!   when       an "add" only once the node's owner and mode are set (Session::update_input_nodes): the program opens
//!              the node as it hears of it, and RetroArch tries once. A "remove" at once.
//!   what       the kernel's own message with the capabilities of the device above the node (EV, KEY, REL, ABS, PROP).
//!              libudev-zero works out ID_INPUT_MOUSE and the others from them, and looks for them in sysfs otherwise,
//!              where a removed device no longer is.
//!   left out   what libudev-zero calls a joystick. thimsy-padd hides a controller's own node and gives the programs
//!              its players' instead; SDL finds those by itself (CU-SEEDLESS-PIN-5), and RetroArch would count both
//!              (docs/linux/controls.md 4.3).
//!
//! Session sends what this returns.

use std::collections::BTreeMap;

use thimsy_base::uevent::Uevent;

use super::bytes::is_numbered;
use super::input_codes::{BTN_SELECT, BTN_START, BTN_TL, BTN_TOUCH, BTN_TR, EV_ABS, bit_set};

/// A sysfs "uevent" file, as Sysfs::read_uevent gives it.
pub type DeviceEnv = BTreeMap<Vec<u8>, Vec<u8>>;

const CAPABILITIES: [&str; 5] = ["PROP", "EV", "KEY", "REL", "ABS"];

struct Node {
    capabilities: DeviceEnv,
    /// The "add" to send once the node may be opened
    waiting: Option<Vec<u8>>,
}

/// By DEVNAME; joysticks are not in it.
#[derive(Default)]
pub struct InputRepeater(BTreeMap<Vec<u8>, Node>);

/// The capabilities alone; None for a joystick, and for a device without any: it has gone again before its file was
/// read.
fn capabilities_of(device: &DeviceEnv) -> Option<DeviceEnv> {
    if is_joystick(device) || !device.contains_key(&b"EV"[..]) {
        return None;
    }
    let wanted = device
        .iter()
        .filter(|(key, _)| CAPABILITIES.iter().any(|c| c.as_bytes() == **key));
    Some(wanted.map(|(k, v)| (k.clone(), v.clone())).collect())
}

/// The kernel's form: "add@/devices/...", then each KEY=VALUE, every one ended by a NUL.
fn message(event: &Uevent, capabilities: &DeviceEnv) -> Vec<u8> {
    let mut env = event.env.clone();
    // libudev-zero refuses a message without these four.
    env.insert(b"ACTION".into(), event.action.clone());
    env.insert(b"DEVPATH".into(), event.devpath.clone());
    env.insert(b"SUBSYSTEM".into(), event.get("SUBSYSTEM").into());
    env.entry(b"SEQNUM".into()).or_insert_with(|| b"0".into());
    env.extend(capabilities.iter().map(|(k, v)| (k.clone(), v.clone())));
    let mut message = [&event.action, &b"@"[..], &event.devpath, b"\0"].concat();
    for (key, value) in &env {
        message.extend([key, &b"="[..], value, b"\0"].concat());
    }
    message
}

impl InputRepeater {
    /// A node that was there when the session started: its removal is repeated, its arrival is not.
    pub fn present(&mut self, devname: &[u8], device: &DeviceEnv) {
        let capabilities = capabilities_of(device).filter(|_| is_event_node(devname));
        if let Some(capabilities) = capabilities {
            self.0.entry(devname.into()).or_insert(Node {
                capabilities,
                waiting: None,
            });
        }
    }

    /// The kernel's "add" of an event node, with the uevent file of the input device above it.
    pub fn added(&mut self, event: &Uevent, device: &DeviceEnv) {
        let devname = event.get("DEVNAME");
        if event.get("SUBSYSTEM") != b"input" || !is_event_node(devname) {
            return;
        }
        // One that is there already: its removal was lost.
        match capabilities_of(device) {
            None => self.0.remove(devname),
            Some(capabilities) => self.0.insert(
                devname.into(),
                Node {
                    waiting: Some(message(event, &capabilities)),
                    capabilities,
                },
            ),
        };
    }

    /// The node may be opened now: the message to send, when one waits.
    pub fn ready(&mut self, devname: &[u8]) -> Option<Vec<u8>> {
        self.0.get_mut(devname)?.waiting.take()
    }

    /// The kernel's "remove": the message to send; None for a node that is left out.
    pub fn removed(&mut self, event: &Uevent) -> Option<Vec<u8>> {
        if event.get("SUBSYSTEM") != b"input" {
            return None;
        }
        let node = self.0.remove(event.get("DEVNAME"))?;
        Some(message(event, &node.capabilities))
    }
}

/// "input/event7": the only nodes repeated (not input/mouse0 or input/js0).
pub fn is_event_node(devname: &[u8]) -> bool {
    is_numbered(devname, "input/event")
}

/// The rule of libudev-zero 1.0.5's set_properties_from_evdev for ID_INPUT_JOYSTICK.
pub fn is_joystick(device: &DeviceEnv) -> bool {
    let has = |key: &str, bit| {
        let bitmap = device.get(key.as_bytes());
        bitmap.is_some_and(|bitmap| bit_set(bitmap, bit))
    };
    has("EV", EV_ABS)
        && [BTN_SELECT, BTN_START, BTN_TL, BTN_TR]
            .iter()
            .any(|button| has("KEY", *button))
        && !has("KEY", BTN_TOUCH)
}
