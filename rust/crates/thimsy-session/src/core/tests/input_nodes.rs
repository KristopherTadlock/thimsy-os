// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Who may read and write each evdev node (ROOT-ORDERS-5): hardware, padd's pads, keys and mouse, a port's own device,
//! a headset's buttons, and padd's list (thimsy_base::padd).

use thimsy_base::atomic_file::make_dirs;
use thimsy_base::padd::{DeviceKind, InputDevices, input_devices_text, parse_input_devices};

use crate::core::input_nodes::*;
use crate::core::node_policy::Owner;
use crate::core::{Ms, NEVER};
use crate::io::sysfs::Sysfs;
use crate::testing::{TempDir, text};

const NOW: Ms = 1000;

fn hw(event: &str, input: &str) -> InputNode {
    InputNode {
        event: event.into(),
        input: input.into(),
        is_virtual: false,
    }
}

fn virt(event: &str, input: &str) -> InputNode {
    InputNode {
        is_virtual: true,
        ..hw(event, input)
    }
}

fn devices(list: &[(&str, DeviceKind)]) -> InputDevices {
    list.iter().map(|(n, k)| ((*n).into(), *k)).collect()
}

fn with_port() -> InputNodes {
    let mut n = InputNodes::default();
    n.set_port_runs(true);
    n
}

/// The image's own rule (root:input 0640, input = 104) for a node of this use: its group and mode.
fn acted(node_use: NodeUse, uinput: u32) -> (u32, u32) {
    let rule = Owner {
        uid: 0,
        gid: 104,
        mode: 0o640,
    };
    let owner = node_use.owner(rule, uinput).expect("an owner");
    assert_eq!(owner.uid, 0);
    (owner.gid, owner.mode)
}

#[test]
fn the_list_is_written_and_read_back() {
    let list = devices(&[
        ("input5", DeviceKind::Pad),
        ("input6", DeviceKind::Keys),
        ("input12", DeviceKind::Mouse),
    ]);
    let written = input_devices_text(&list);
    assert_eq!(text(&written), "input12 mouse\ninput5 pad\ninput6 keys\n");
    assert_eq!(parse_input_devices(&written), list);
    assert!(parse_input_devices(b"").is_empty());
    // A device whose name padd could not read is not listed, so it stays closed to games.
    let unnamed = devices(&[("", DeviceKind::Pad)]);
    assert_eq!(input_devices_text(&unnamed), b"");
}

#[test]
fn a_line_of_another_form_is_no_device() {
    for bad in [
        "input5",
        "input5 pad ",
        "input5  pad",
        "input5 Pad",
        "event5 pad",
        "input pad",
        "input5x pad",
        "input5 joystick",
        " input5 pad",
        "input5 pad\r",
    ] {
        let read = parse_input_devices(format!("{bad}\n").as_bytes());
        assert!(read.is_empty(), "{bad}");
    }
    // The last line needs no newline, and a bad line hides none of the others.
    assert_eq!(parse_input_devices(b"junk\ninput5 pad").len(), 1);
}

#[test]
fn hardware_is_read_and_written_by_nobody() {
    let mut n = with_port(); // even then
    n.update(&[hw("event0", "input0")], NOW, false);
    assert_eq!(n.use_of(b"event0"), NodeUse::Read);
    assert_eq!(acted(NodeUse::Read, 106), (104, 0o640));
}

#[test]
fn padds_pad_is_written_by_games_and_its_keys_are_not() {
    let mut n = with_port();
    n.set_listed(devices(&[
        ("input5", DeviceKind::Pad),
        ("input6", DeviceKind::Keys),
        ("input7", DeviceKind::Mouse),
    ]));
    let nodes = [
        virt("event5", "input5"),
        virt("event6", "input6"),
        virt("event7", "input7"),
    ];
    n.update(&nodes, NOW, false);
    assert_eq!(n.use_of(b"event5"), NodeUse::Pad);
    // Thimsy Keys: its Volume and Power are the session's.
    assert_eq!(n.use_of(b"event6"), NodeUse::Read);
    assert_eq!(n.use_of(b"event7"), NodeUse::Read);
    assert_eq!(acted(NodeUse::Pad, 106), (104, 0o660));
}

/// Every player has a device of their own (SLOTS-1): a game reads each, and plays force feedback on it, also beside a
/// port's keyboard and while a launch that is kept waits behind another.
#[test]
fn every_players_device_is_a_games_to_write() {
    let mut list = devices(&[
        ("input40", DeviceKind::Keys),
        ("input41", DeviceKind::Mouse),
    ]);
    let mut nodes = vec![virt("event40", "input40"), virt("event41", "input41")];
    for p in 1..=16 {
        list.insert(format!("input{p}").into(), DeviceKind::Pad);
        nodes.push(virt(&format!("event{p}"), &format!("input{p}")));
    }
    // As padd writes it and the session reads it.
    let mut read = parse_input_devices(&input_devices_text(&list));
    assert_eq!(read.len(), 18);
    let mut n = InputNodes::default();
    n.set_listed(read.clone());
    n.update(&nodes, NOW, false);
    n.set_port_runs(true);
    nodes.push(virt("event50", "input50")); // a port's own, whatever it calls itself
    n.update(&nodes, NOW + 1, true);
    for p in 1..=16 {
        assert_eq!(n.use_of(format!("event{p}").as_bytes()), NodeUse::Pad);
    }
    assert_eq!(n.use_of(b"event40"), NodeUse::Read);
    assert_eq!(n.use_of(b"event41"), NodeUse::Read);
    assert_eq!(n.use_of(b"event50"), NodeUse::Foreign);
    // A player whose device went and one who joined during the launch.
    read.remove(&b"input16"[..]);
    read.insert(b"input60".into(), DeviceKind::Pad);
    nodes.push(virt("event60", "input60"));
    n.update(&nodes, NOW + 2, false);
    // To read at once, to write once padd names it.
    assert_eq!(n.use_of(b"event60"), NodeUse::Unsure);
    n.set_listed(read);
    n.update(&nodes, NOW + 3, false);
    assert_eq!(n.use_of(b"event60"), NodeUse::Pad);
    assert_eq!(n.use_of(b"event2"), NodeUse::Pad);
}

#[test]
fn a_ports_device_is_the_ports_alone() {
    let mut n = with_port();
    let node = [virt("event8", "input8")];
    n.update(&node, NOW, false);
    // While padd's list may still name it: the port reads it at once (a game that looks for keyboards once, as it
    // starts, must find gptokeyb's), and nobody writes it.
    assert_eq!(n.use_of(b"event8"), NodeUse::Unsure);
    assert_eq!(acted(NodeUse::Unsure, 106), (106, 0o640));
    assert_eq!(acted(NodeUse::Unsure, 0), (0, 0o600));
    assert_eq!(n.next_deadline(), NOW + LIST_WAIT);
    n.update(&node, NOW + LIST_WAIT, false);
    assert_eq!(n.use_of(b"event8"), NodeUse::Foreign);
    assert_eq!(n.next_deadline(), NEVER);
    // Group uinput, which Nano is not in.
    assert_eq!(acted(NodeUse::Foreign, 106), (106, 0o660));
    // An image with no such group: root's own.
    assert_eq!(acted(NodeUse::Foreign, 0), (0, 0o600));
}

#[test]
fn a_pad_connected_during_a_port_is_padds_once_listed() {
    let node = [virt("event8", "input8")];
    let list = || devices(&[("input8", DeviceKind::Pad)]);
    let mut n = with_port();
    n.update(&node, NOW, false);
    assert_eq!(n.use_of(b"event8"), NodeUse::Unsure);
    n.set_listed(list());
    n.update(&node, NOW + 3, false);
    assert_eq!(n.use_of(b"event8"), NodeUse::Pad);
    assert_eq!(n.next_deadline(), NEVER);
    // Even when the list came after the wait.
    let mut late = with_port();
    late.update(&node, NOW, true);
    assert_eq!(late.use_of(b"event8"), NodeUse::Foreign);
    late.set_listed(list());
    late.update(&node, NOW + 1000, false);
    assert_eq!(late.use_of(b"event8"), NodeUse::Pad);
}

/// BlueZ makes the remote-control device through uinput as well.
#[test]
fn a_headsets_buttons_are_read_unless_a_port_runs() {
    let mut n = InputNodes::default();
    let mut nodes = vec![virt("event9", "input9")];
    n.update(&nodes, NOW, false);
    // No port: nobody's while padd may list it.
    assert_eq!(n.use_of(b"event9"), NodeUse::Later);
    let rule = Owner {
        uid: 0,
        gid: 104,
        mode: 0o640,
    };
    assert!(NodeUse::Later.owner(rule, 106).is_none());
    n.update(&nodes, NOW + LIST_WAIT, false);
    assert_eq!(n.use_of(b"event9"), NodeUse::Read);
    // A port that starts later does not take it.
    n.set_port_runs(true);
    n.update(&nodes, NOW + 5000, false);
    assert_eq!(n.use_of(b"event9"), NodeUse::Read);
    // Connected while a port runs: nobody's until the port has ended, then read.
    nodes.push(virt("event10", "input10"));
    n.update(&nodes, NOW + 6000, true);
    assert_eq!(n.use_of(b"event10"), NodeUse::Foreign);
    n.set_port_runs(false);
    n.update(&nodes, NOW + 7000, false);
    assert_eq!(n.use_of(b"event10"), NodeUse::Read);
}

#[test]
fn a_reused_event_number_is_another_device() {
    let mut n = InputNodes::default();
    n.set_listed(devices(&[("input5", DeviceKind::Pad)]));
    n.update(&[virt("event5", "input5")], NOW, false);
    assert_eq!(n.use_of(b"event5"), NodeUse::Pad);
    // padd ended; a port's device got its node number. The old list does not make it a pad.
    n.set_port_runs(true);
    n.update(&[virt("event5", "input40")], NOW + 10, true);
    assert_eq!(n.use_of(b"event5"), NodeUse::Foreign);
    // A known device that went does not speak for the next one in its place either.
    let mut k = InputNodes::default();
    k.update(&[virt("event3", "input3")], NOW, true);
    assert_eq!(k.use_of(b"event3"), NodeUse::Read);
    k.set_port_runs(true);
    k.update(&[], NOW + 1, false);
    k.update(&[virt("event3", "input41")], NOW + 2, true);
    assert_eq!(k.use_of(b"event3"), NodeUse::Foreign);
}

/// padd wrote none (its folder could not be trusted): the pads still play, without rumble.
#[test]
fn with_no_list_a_pad_is_read_only() {
    let mut n = InputNodes::default();
    n.update(&[virt("event5", "input5")], NOW, true);
    assert_eq!(n.use_of(b"event5"), NodeUse::Read);
    // A node nobody has looked at yet is not read.
    assert_eq!(n.use_of(b"event77"), NodeUse::Later);
}

#[test]
fn sysfs_tells_a_virtual_device_from_a_real_one() {
    let root = TempDir::new();
    let sys = root.at("/sys");
    let at = |name: &str| [&sys, name.as_bytes()].concat();
    let node = |event: &str, dir: &str| {
        make_dirs(&at(dir), 0o755).expect(dir);
        let link = at(&format!("/class/input/{event}"));
        std::os::unix::fs::symlink(thimsy_base::path(&at(dir)), thimsy_base::path(&link))
            .expect(event);
    };
    make_dirs(&at("/class/input/mouse0"), 0o755).expect("a folder");
    node("event0", "/devices/platform/gpio-keys/input/input0/event0");
    node("event5", "/devices/virtual/input/input5/event5");
    // A Bluetooth pad
    let uhid = "/devices/virtual/misc/uhid/0005:045E:0B13.0001/input/input20/event11";
    node("event11", uhid);
    let sysfs = Sysfs::new(root.path());
    for node in [
        virt("event5", "input5"),
        hw("event0", "input0"),
        hw("event11", "input20"),
        hw("event99", ""),
    ] {
        assert_eq!(InputNode::read(&sysfs, &node.event), node);
    }
    assert_eq!(InputNode::all(&sysfs).len(), 3);
}
