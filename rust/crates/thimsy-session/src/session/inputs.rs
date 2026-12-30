// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The device nodes: who may open each (core/node_policy.rs), and of the input ones which the session reads
//! (core/input_nodes.rs) and which the running programs are told of (core/input_repeater.rs).

use std::cell::{Cell, OnceCell, RefCell};
use std::collections::{BTreeMap, BTreeSet};
use std::os::fd::RawFd;

use thimsy_base::sys::monotonic_ms;
use thimsy_base::uevent::Uevent;
use thimsy_base::{padd, show, until_nul};

use super::event_loop::Source;
use super::{Options, Session, last_name};
use crate::core::accounts::NANO;
use crate::core::bytes::contains;
use crate::core::input_nodes::{InputNode, InputNodes, NodeUse};
use crate::core::input_repeater::{DeviceEnv, InputRepeater, is_event_node};
use crate::core::node_policy::{
    Kind, NODE_SUBSYSTEMS, NodeResult, Owner, RealNodeOps, list_dev_nodes, plan_node, set_owner,
};
use crate::io::evdev::Evdev;
use crate::io::netlink::UeventSink;
use crate::io::run_paths::read_regular_in;
use crate::io::sysfs::{Sysfs, text};

/// padd's list of its devices is a line for each (thimsy_base::padd).
const LIST_MAX: usize = 16 * 1024;

pub(super) struct Inputs {
    pub nodes: RefCell<InputNodes>,
    pub evdev: RefCell<Evdev>,
    /// Those the loop waits for
    read: RefCell<BTreeSet<RawFd>>,
    repeater: RefCell<InputRepeater>,
    /// Where the running programs hear of an input device; not set when it could not be opened
    pub programs: OnceCell<UeventSink>,
    /// /run/thimsy/input is root's own, so padd's list in it counts.
    pub list_ours: Cell<bool>,
}

impl Inputs {
    pub fn new(options: &Options, sysfs: &Sysfs) -> Self {
        Self {
            nodes: RefCell::default(),
            evdev: RefCell::new(Evdev::new(sysfs.clone(), options.fake_hw)),
            read: RefCell::default(),
            repeater: RefCell::default(),
            programs: OnceCell::new(),
            list_ours: Cell::new(false),
        }
    }
}

/// An evdev node by its path under /dev: its rule's owner and mode are core/input_nodes.rs's to change.
fn is_of_events(devname: &[u8]) -> bool {
    devname.starts_with(b"input/event")
}

fn devname_of(node: &InputNode) -> Vec<u8> {
    text([b"input/", &node.event])
}

impl Session {
    // ---- Their owners ----

    /// Every node /etc/mdev.d names, and every backlight's brightness (group nano 0664, which Nano's brightness slider
    /// writes once it runs as nano; Nano drives every backlight, NanoBacklight.h, and a two-panel device's Control
    /// Center each by name).
    pub(super) fn apply_node_policy(&self) {
        let mut names = list_dev_nodes(&self.path("/dev"));
        names.retain(|name| !is_of_events(name)); // update_input_nodes' own
        let set = names
            .iter()
            .filter(|name| self.apply_node_policy_to(name, true));
        let set = set.count();
        if set > 0 {
            self.log(format!("node policy: {set} nodes set"));
        }
        if !self.options.root.is_empty() {
            return;
        }
        let Some(gid) = self.facts.accounts.gid(NANO.as_bytes()) else {
            return;
        };
        let want = Owner {
            uid: 0,
            gid,
            mode: 0o664,
        };
        for backlight in self.sysfs.backlights() {
            let file = text([&backlight, b"/brightness"]);
            if let Err(why) = set_owner(&RealNodeOps, &file, Kind::File, want) {
                self.log(why);
            }
        }
    }

    pub(super) fn apply_node_policy_to_new(&self, event: &Uevent) {
        let name = event.get("DEVNAME");
        let subsystem = event.get("SUBSYSTEM");
        let ours = NODE_SUBSYSTEMS.iter().any(|s| s.as_bytes() == subsystem);
        if event.action == b"add" && ours && !is_of_events(name) {
            self.apply_node_policy_to(name, false);
        }
    }

    /// One node (a path under /dev, as a uevent's DEVNAME gives it). True when its owner or mode changed; logged unless
    /// `quiet` (the walk counts them instead).
    fn apply_node_policy_to(&self, devname: &[u8], quiet: bool) -> bool {
        let leaves_dev = devname.starts_with(b"/") || contains(devname, b"..");
        if self.facts.node_rules.is_empty() || devname.is_empty() || leaves_dev {
            return false;
        }
        let accounts = &self.facts.accounts;
        let mut want = match plan_node(&self.facts.node_rules, devname, accounts) {
            Ok(Some(owner)) => owner,
            Ok(None) => return false,
            Err(why) => {
                self.log(format!("node rules: {why}"));
                return false;
            }
        };
        if is_of_events(devname) {
            let uinput = accounts.gid(b"uinput").unwrap_or(0);
            let node = self.inputs.nodes.borrow().use_of(last_name(devname));
            match node.owner(want, uinput) {
                Some(owner) => want = owner,
                None => return false,
            }
        }
        let file = self.path(text([b"/dev/", devname]));
        match set_owner(&RealNodeOps, &file, Kind::CharDevice, want) {
            Ok(NodeResult::Set) => {
                if !quiet {
                    let Owner { uid, gid, mode } = want;
                    self.log(format!("node {}: {uid}:{gid} {mode:04o}", show(devname)));
                }
                true
            }
            Ok(_) => false,
            Err(why) => {
                self.log(format!("node {}: {why}", show(devname)));
                false
            }
        }
    }

    // ---- The input nodes ----

    /// Run for each input uevent, when padd's list changes, when a port starts or has ended, and when a device has
    /// waited long enough for the list. The nodes come first: nobody but root can open a new one until its owner and
    /// mode are set here, so none is ever open to a launch before it is decided.
    pub(super) fn update_input_nodes(&self, settle: bool) {
        // None: not written yet, padd has made nothing.
        let list = self.inputs.list_ours.get().then(|| {
            let dir = self.path(padd::INPUT_DIR);
            read_regular_in(&dir, padd::INPUT_DEVICES_FILE.as_bytes(), LIST_MAX).ok()
        });
        let listed = padd::parse_input_devices(&list.flatten().unwrap_or_default());
        let nodes = InputNode::all(&self.sysfs);
        let uses = || -> BTreeMap<_, _> {
            let known = self.inputs.nodes.borrow();
            let one = |node: &InputNode| (node.event.clone(), known.use_of(&node.event));
            nodes.iter().map(one).collect()
        };
        let before = uses();
        {
            let mut known = self.inputs.nodes.borrow_mut();
            known.set_listed(listed);
            known.update(&nodes, monotonic_ms(), settle);
        }
        let now = uses();
        for node in &nodes {
            let answer = now[&node.event];
            if answer == NodeUse::Foreign && before[&node.event] != answer {
                self.log(format!(
                    "input {} ({}) is the port's own: Nano and the session do not read it",
                    show(&node.event),
                    show(&node.input)
                ));
            }
            let devname = devname_of(node);
            self.apply_node_policy_to(&devname, settle);
            if answer != NodeUse::Later {
                let told = self.inputs.repeater.borrow_mut().ready(&devname);
                self.tell_programs(told);
            }
        }
        self.read_event_nodes();
    }

    /// Opens the nodes that the session reads and no longer waits for those that have gone.
    fn read_event_nodes(&self) {
        let now: BTreeSet<RawFd> = {
            let nodes = self.inputs.nodes.borrow();
            let mut evdev = self.inputs.evdev.borrow_mut();
            evdev.scan(|node| matches!(nodes.use_of(node), NodeUse::Read | NodeUse::Pad));
            evdev.fds().into_iter().collect()
        };
        let before = self.inputs.read.replace(now.clone());
        for gone in before.difference(&now) {
            self.wait_no_more(*gone);
        }
        for fd in now {
            // Every one is offered: the scan closes a node that has gone and may open a new one under the same number,
            // which epoll does not have yet. The ones it has are refused (EEXIST).
            if self.wait_for(fd, Source::Input, false).is_ok() {
                let name = self.inputs.evdev.borrow().name_of(fd);
                self.log(format!("reading input {name}"));
            }
        }
    }

    /// An event node that the loop waits for is ready.
    pub(super) fn input_ready(&self, fd: RawFd) {
        let read = self.inputs.evdev.borrow_mut().read(fd, monotonic_ms());
        if read.gone {
            let name = self.inputs.evdev.borrow().name_of(fd);
            self.log(format!("input {name} went away"));
            self.wait_no_more(fd);
            self.inputs.read.borrow_mut().remove(&fd);
            self.inputs.evdev.borrow_mut().close(fd);
            // A device back under the same node name was passed over while the old one was still open here.
            self.read_event_nodes();
        }
        self.on_key_events(read.list);
    }

    // ---- The programs that run ----

    /// The nodes that are there at the start: the removal of each is told later, its arrival is not.
    pub(super) fn know_present_inputs(&self) {
        for node in InputNode::all(&self.sysfs) {
            let file = text([b"/sys/class/input/", &node.event, b"/device/uevent"]);
            let device = self.sysfs.read_uevent(file);
            let mut repeater = self.inputs.repeater.borrow_mut();
            repeater.present(&devname_of(&node), &device);
        }
    }

    pub(super) fn on_input_uevent(&self, event: &Uevent) {
        match &event.action[..] {
            b"add" if is_event_node(event.get("DEVNAME")) => {
                let device = self.input_device_of(&event.devpath);
                self.inputs.repeater.borrow_mut().added(event, &device);
            }
            b"remove" => {
                let told = self.inputs.repeater.borrow_mut().removed(event);
                self.tell_programs(told);
            }
            _ => {}
        }
        self.update_input_nodes(false);
    }

    /// The uevent file of the input device above an event node ("/devices/.../input12/event7").
    fn input_device_of(&self, event_devpath: &[u8]) -> DeviceEnv {
        let slash = event_devpath.iter().rposition(|c| *c == b'/');
        match slash {
            Some(slash) if !contains(event_devpath, b"..") => {
                let device = &event_devpath[..slash];
                self.sysfs.read_uevent(text([b"/sys", device, b"/uevent"]))
            }
            _ => DeviceEnv::new(),
        }
    }

    fn tell_programs(&self, message: Option<Vec<u8>>) {
        let (Some(message), Some(programs)) = (message, self.inputs.programs.get()) else {
            return;
        };
        if let Err(why) = programs.send(&message) {
            let what = show(until_nul(&message));
            self.log(format!("telling the programs of {what}: {why}"));
        }
    }
}
