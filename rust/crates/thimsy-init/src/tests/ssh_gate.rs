// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The addresses and settings that tcpsvd, a peer or Nano's user could bring. linux/tests/test_rcs.py runs the program
//! itself.

use std::os::unix::fs::symlink;
use std::process::Command;

use super::World;
use crate::ssh_gate::{Connection, admits, run};

const PERSIST: &str = "/storage/.config/thimsy/persist.props";
const TRUSTED: &str = "/run/thimsy/props/sys.thimsy.ssh.wifi_trusted_now";
const TRIE: &str = "/proc/net/fib_trie";
const V6: &str = "/proc/net/if_inet6";
const LAN: &str = "192.168.1.20:40000";
const CABLE: &str = "10.73.0.2:51000";

/// A device on 192.168.1.5, with both switches on and its network trusted.
fn device() -> World {
    let world = World::new("gate");
    world.write(
        PERSIST,
        "persist.thimsy.ssh.enabled=1\npersist.thimsy.usb.debug=1\n",
    );
    world.write(TRUSTED, "1");
    let trie = "Main:\n  +-- 0.0.0.0/0 3 0 6\n     |-- 192.168.1.0\n        /24 link UNICAST\n\
                Local:\n     |-- 10.73.0.1\n        /32 host LOCAL\n        |-- 192.168.1.5\n           /32 host LOCAL\n\
                \x20       |-- 192.168.1.255\n           /32 link BROADCAST\n";
    world.write(TRIE, trie);
    world.write(
        V6,
        "00000000000000000000000000000001 01 80 10 80       lo\n\
         fd123456000000000000000000010005 02 40 00 80    wlan0\n",
    );
    world
}

fn asks(world: &World, peer: impl AsRef<[u8]>, here: &str, any_network: bool) -> bool {
    let connection = Connection {
        peer: peer.as_ref().to_vec(),
        here: here.into(),
        any_network,
    };
    admits(&world.root(), &connection)
}

fn from_lan(world: &World) -> bool {
    asks(world, LAN, "192.168.1.5:22", false)
}

#[test]
fn text_that_is_no_address_is_nobody() {
    let world = device();
    assert!(from_lan(&world));
    let long = [&b"192.168.1.20"[..], &[b'0'; 100_000], b":1"].concat();
    let peers: [&[u8]; 42] = [
        b"",
        b":",
        b":22",
        b"[]:22",
        b"[",
        b"[]",
        b"]:22",
        b"[:22",
        b"10.1:22",
        b"10.0.0:22",
        b"10.0.0.0.1:22",
        b"10.0.0.256:22",
        b"10.0.0.1.:22",
        b"10.0.0.x:22",
        b"010.0.0.1:22",
        b"0x0a.0.0.1:22",
        b"10.0.0.1:22:22",
        b" 10.0.0.1:22",
        b"10.0.0.1 :22",
        b"10.0.0.1\n:22",
        b"8.8.8.8\n10.0.0.1:22",
        b"10.0.0.1\n8.8.8.8",
        b"10.0.0.1%8.8.8.8:22",
        b"10.0.0.\xff:22",
        b"10.0.0.1\x00:22",
        b"[10.0.0.1]:22",
        b"[fe80::1]",
        b"fe80::1",
        b"fe80::1:22",
        b"[fe80::1",
        b"[fe80::1]22",
        b"[fe80:::1]:22",
        b"[fe80::1::2]:22",
        b"[fd00:1:2:3:4:5:6:7:8]:22",
        b"[fd00:12345::1]:22",
        b"[fd00:garbage]:22",
        b"[::ffff:c0a8:0114]:22", // 192.168.1.20 as C does not write it
        b"[::ffff:7f00:1]:22",
        b"::ffff:192.168.1.20",
        b"[::ffff:::ffff:10.0.0.1]:22",
        b"[[fd12::1]]:22",
        &long,
    ];
    for peer in peers {
        for any_network in [false, true] {
            let text = String::from_utf8_lossy(&peer[..peer.len().min(60)]);
            assert!(!asks(&world, peer, "", any_network), "{text:?}");
        }
    }
}

#[test]
fn the_local_ranges_end_where_they_should() {
    let world = device();
    for (peer, want) in [
        ("9.255.255.255", false),
        ("10.0.0.0", true),
        ("10.255.255.255", true),
        ("11.0.0.0", false),
        ("172.15.255.255", false),
        ("172.16.0.0", true),
        ("172.31.255.255", true),
        ("172.32.0.0", false),
        ("192.167.255.255", false),
        ("192.168.0.0", true),
        ("192.169.0.0", false),
        ("169.253.255.255", false),
        ("169.254.0.0", true),
        ("169.255.0.0", false),
        ("255.255.255.255", false),
        ("224.0.0.1", false),
        ("fbff:ffff::1", false),
        ("fc00::", true),
        ("fdff:ffff:ffff:ffff:ffff:ffff:ffff:ffff", true),
        ("fe00::1", false),
        ("fe7f:ffff::1", false),
        ("fe80::", true),
        ("febf:ffff::1", true),
        ("fec0::1", false),
        ("ff02::1", false),
        ("::ffff:9.255.255.255", false),
        ("::ffff:10.0.0.0", true),
    ] {
        let text = if peer.contains(':') {
            format!("[{peer}]:22")
        } else {
            format!("{peer}:22")
        };
        assert_eq!(asks(&world, &text, "", false), want, "{peer}");
        assert!(asks(&world, &text, "", true), "{peer}"); // any network drops the ranges
    }
}

#[test]
fn loopback_and_no_address_are_refused_on_any_network() {
    let world = device();
    for peer in [
        "127.0.0.1:1",
        "127.255.255.254:1",
        "0.0.0.0:1",
        "[::]:1",
        "[::1]:1",
        "[0:0:0:0:0:0:0:1]:1",
        "[::1%lo]:1",
        "[::ffff:127.0.0.1]:1",
        "[::ffff:0.0.0.0]:1",
    ] {
        assert!(!asks(&world, peer, "", true), "{peer}");
    }
}

#[test]
fn the_devices_own_addresses_must_be_known() {
    let world = device();
    let v6_peer = "[fd12:3456::1:6]:22";
    assert!(asks(&world, v6_peer, "", false));
    assert!(!asks(&world, "[fd12:3456::1:5]:22", "", false));
    assert!(!asks(&world, "[fd12:3456:0:0:0:0:1:5]:22", "", false));
    assert!(!asks(&world, "192.168.1.5:22", "", false));
    assert!(asks(&world, "192.168.1.255:22", "", false)); // there, but not the device's
    // Lists that say nothing: cut, empty, of another form, or no file at all.
    for text in ["", "Main:\n", "Local:\n  |-- 192.168.1.5\n", "\0\0\0"] {
        world.write(TRIE, text);
        assert!(!from_lan(&world), "{text:?}");
    }
    std::fs::remove_file(world.path(TRIE)).unwrap();
    world.folder(TRIE);
    assert!(!from_lan(&world));
    world.write(V6, "");
    assert!(!asks(&world, v6_peer, "", false));
    std::fs::remove_file(world.path(V6)).unwrap();
    assert!(!asks(&world, v6_peer, "", false));
}

#[test]
fn a_switch_is_on_only_at_exactly_1() {
    let world = device();
    let values = [
        &b""[..],
        b"0",
        b"01",
        b"11",
        b"1 ",
        b" 1",
        b"1\r",
        b"1=",
        b"\x001",
        b"1\x00",
        b"true",
        b"yes",
        b"\xff1",
    ];
    let set = |usb: &[u8], ssh: &[u8]| {
        let usb = [b"persist.thimsy.usb.debug=", usb, b"\n"].concat();
        let ssh = [b"persist.thimsy.ssh.enabled=", ssh, b"\n"].concat();
        world.write(PERSIST, [usb, ssh].concat());
    };
    let cable = || asks(&world, CABLE, "10.73.0.1:22", false);
    for value in values {
        set(value, b"1");
        assert!(!cable(), "{value:?}");
        assert!(from_lan(&world), "{value:?}");
        set(b"1", value);
        assert!(cable(), "{value:?}");
        assert!(!from_lan(&world), "{value:?}");
    }
    set(b"1", b"1");
    for value in values {
        world.write(TRUSTED, value);
        assert!(!from_lan(&world), "{value:?}");
        assert!(cable());
    }
    world.write(TRUSTED, "1\n");
    assert!(from_lan(&world));
    world.write(TRUSTED, [&b"1"[..], &[b'\n'; 20]].concat()); // over what a value may be
    assert!(!from_lan(&world));
}

#[test]
fn a_planted_file_opens_nothing() {
    let world = device();
    world.write("/elsewhere", "1");
    world.write("/elsewhere.props", "persist.thimsy.ssh.enabled=1\n");
    let as_file = std::fs::read(world.path(PERSIST)).unwrap();
    for (name, target) in [(TRUSTED, "/elsewhere"), (PERSIST, "/elsewhere.props")] {
        let path = world.path(name);
        let whole = std::fs::read(&path).unwrap();
        std::fs::remove_file(&path).unwrap();
        assert!(!from_lan(&world), "{name}: none");
        symlink(world.path(target), &path).unwrap();
        assert!(!from_lan(&world), "{name}: a link");
        std::fs::remove_file(&path).unwrap();
        // It must not wait there either: a peer could hold tcpsvd's ten places so.
        assert!(
            Command::new("mkfifo")
                .arg(&path)
                .status()
                .unwrap()
                .success()
        );
        assert!(!from_lan(&world), "{name}: a FIFO");
        std::fs::remove_file(&path).unwrap();
        std::fs::create_dir(&path).unwrap();
        assert!(!from_lan(&world), "{name}: a folder");
        std::fs::remove_dir(&path).unwrap();
        std::fs::write(&path, whole).unwrap();
        assert!(from_lan(&world));
    }
    let mut large = as_file;
    large.resize((1 << 20) + 1, b'#');
    world.write(PERSIST, large);
    assert!(!from_lan(&world));
}

#[test]
fn the_cable_is_its_two_addresses() {
    let world = device();
    world.write(
        PERSIST,
        "persist.thimsy.usb.debug=1\npersist.thimsy.ssh.enabled=0\n",
    );
    for (here, want) in [
        ("10.73.0.1:22", true),
        ("[::ffff:10.73.0.1]:22", true),
        ("10.73.0.1", true),
        ("192.168.1.5:22", false),
        ("10.73.0.10:22", false),
        ("10.73.0.1:22:22", false),
        ("[10.73.0.1]:22", false),
        ("", false),
        ("10.73.0.1\n", false),
    ] {
        assert_eq!(asks(&world, CABLE, here, false), want, "{here:?}");
    }
    assert!(!asks(&world, "10.73.0.3:51000", "10.73.0.1:22", false));
}

#[test]
fn the_environment_names_the_two_sides() {
    let read = |pairs: &[(&str, &str)]| {
        Connection::from_variables(|name| {
            let found = pairs.iter().find(|(key, _)| *key == name);
            found.map_or(Vec::new(), |(_, value)| value.as_bytes().to_vec())
        })
    };
    let here = |pairs: &[(&str, &str)]| String::from_utf8(read(pairs).here).unwrap();
    assert_eq!(here(&[("TCPLOCALADDR", "a:1"), ("TCPLOCALIP", "b")]), "a:1");
    assert_eq!(here(&[("TCPLOCALADDR", ""), ("TCPLOCALIP", "b")]), "b");
    assert_eq!(here(&[("TCPLOCALIP", "10.73.0.1:22")]), "10.73.0.1:22");
    assert_eq!(
        here(&[("TCPLOCALIP", "::ffff:10.73.0.1")]),
        "[::ffff:10.73.0.1]:0"
    );
    assert_eq!(here(&[]), "");
    for (value, want) in [("any", true), ("ANY", false), ("any ", false), ("", false)] {
        assert_eq!(read(&[("THIMSY_SSH_REACH", value)]).any_network, want);
    }
}

#[test]
fn a_program_that_cannot_run_is_a_shells_error() {
    let world = device();
    let connection = Connection {
        peer: LAN.into(),
        ..Connection::default()
    };
    let file = world.path(PERSIST).into_os_string().into_encoded_bytes();
    let root = world.root();
    assert_eq!(run(&root, &[], &connection), 2);
    assert_eq!(run(&root, &[b"/no/program".to_vec()], &connection), 127);
    assert_eq!(run(&root, &[file], &connection), 126);
    assert_eq!(
        run(&root, &[b"/no/program".to_vec()], &Connection::default()),
        1
    );
}
