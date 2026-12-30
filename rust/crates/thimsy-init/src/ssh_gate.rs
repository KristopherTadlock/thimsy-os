// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! ssh-gate PROGRAM \[ARG...\]: runs PROGRAM (D50ssh: "dropbear -i") only for a peer on the local network.
//!
//! BusyBox tcpsvd runs this for each connection, with the connection on stdin and stdout and the peer in TCPREMOTEADDR
//! ("a.b.c.d:port", or "\[v6\]:port" with a "%interface" on link-local addresses; a bare a.b.c.d is taken too, in case
//! a BusyBox leaves the port off). Allowed (decision OA-3): 10/8, 172.16/12, 192.168/16, 169.254/16, fc00::/7,
//! fe80::/10, and IPv4 peers written as ::ffff:a.b.c.d. Anything else, or no address at all, closes the connection
//! without a word.
//!
//! Never the device itself (ROOT-ORDERS-7): SSH logs in as root, and a game or an app runs here as a user of its own,
//! so a connection from loopback or from any address this device has is refused, whatever the settings say.
//!
//! Debugging (parity-14): the USB cable's peer is admitted only while persist.thimsy.usb.debug=1. It is the computer at
//! 10.73.0.2 reached on the gadget's own address, 10.73.0.1 (the local side, TCPLOCALADDR as BusyBox tcpsvd sets it, or
//! TCPLOCALIP): a host that took 10.73.0.2 on a Wi-Fi or Ethernet network reaches another local address and gets the
//! Wi-Fi rule. Any other peer is admitted only while Wireless Debugging is on and the session says the joined network
//! is trusted or allowed (sys.thimsy.ssh.wifi_trusted_now=1, the Debug module). On a dev image an unset
//! persist.thimsy.ssh.enabled is D50ssh's default, on, and admits as before parity-14. Fails closed when a key is
//! missing.
//!
//! THIMSY_SSH_REACH=any (D50ssh, persist.thimsy.ssh.any_network=1) drops only the local-network ranges; the debugging
//! rules above still apply, so USB Debugging alone never opens SSH on Wi-Fi.

use std::net::{IpAddr, Ipv4Addr, Ipv6Addr};
use std::os::unix::ffi::OsStrExt;

use thimsy_base::{atomic_file, process, sys};

use crate::Root;
use crate::values::{whole_lines, words};

/// The USB cable's two ends (the session's Usb module gives them).
const CABLE_PEER: Ipv4Addr = Ipv4Addr::new(10, 73, 0, 2);
const CABLE_HERE: Ipv4Addr = Ipv4Addr::new(10, 73, 0, 1);

/// What tcpsvd and D50ssh say of a connection.
#[derive(Clone, Debug, Default)]
pub struct Connection {
    /// TCPREMOTEADDR
    pub peer: Vec<u8>,
    /// TCPLOCALADDR, or TCPLOCALIP with a port
    pub here: Vec<u8>,
    /// THIMSY_SSH_REACH=any
    pub any_network: bool,
}

impl Connection {
    /// From the environment, by `get`. An empty variable is as none.
    pub fn from_variables(get: impl Fn(&str) -> Vec<u8>) -> Self {
        let mut here = get("TCPLOCALADDR");
        if here.is_empty() {
            here = get("TCPLOCALIP"); // an address, without a port or with one
            if here.iter().filter(|c| **c == b':').count() > 1 {
                here = [b"[", &here[..], b"]:0"].concat();
            }
        }
        Self {
            peer: get("TCPREMOTEADDR"),
            here,
            any_network: get("THIMSY_SSH_REACH") == b"any",
        }
    }
}

/// The address in tcpsvd's text, without the port and the interface. An IPv4 address that came in over IPv6
/// (::ffff:a.b.c.d) is the IPv4 one.
fn address(text: &[u8]) -> Option<IpAddr> {
    let text = std::str::from_utf8(text).ok()?;
    let Some(rest) = text.strip_prefix('[') else {
        let host = text.rsplit_once(':').map_or(text, |(host, _port)| host);
        return host.parse().ok().map(IpAddr::V4);
    };
    let (host, _port) = rest.split_once("]:")?;
    let host = host.split('%').next()?;
    let ip: Ipv6Addr = host.parse().ok()?;
    match ip.to_ipv4_mapped() {
        // C writes it with dots. The other way of writing it (::ffff:7f00:1) is nobody's who comes through tcpsvd.
        Some(v4) => host.contains('.').then_some(IpAddr::V4(v4)),
        None => Some(IpAddr::V6(ip)),
    }
}

fn is_local_network(peer: IpAddr) -> bool {
    match peer {
        IpAddr::V4(ip) => ip.is_private() || ip.is_link_local(),
        IpAddr::V6(ip) => ip.is_unique_local() || ip.is_unicast_link_local(),
    }
}

/// The device's own addresses in /proc/net/fib_trie, which names one ("|-- 192.168.1.5") and then says what it is
/// ("/32 host LOCAL").
fn own_v4(trie: &[u8]) -> Vec<&[u8]> {
    let mut own = Vec::new();
    let mut named = None;
    for line in whole_lines(trie) {
        let mut words = words(line);
        match (words.next(), words.next(), words.next()) {
            (Some(b"|--"), name, _) => named = name,
            (Some(b"+--"), ..) => named = None,
            (Some(b"/32"), Some(b"host"), Some(b"LOCAL")) => own.extend(named),
            _ => {}
        }
    }
    own
}

/// The same in /proc/net/if_inet6, each as 32 hex digits at the start of a line.
fn own_v6(list: &[u8]) -> Vec<&[u8]> {
    whole_lines(list)
        .filter_map(|line| words(line).next())
        .collect()
}

/// Whether this device has the address on any interface, or that cannot be told: a list that cannot be read, or without
/// any address, as no device has that is being talked to.
fn is_own(root: &Root, peer: IpAddr) -> bool {
    let has = |own: Vec<&[u8]>, name: String| own.is_empty() || own.contains(&name.as_bytes());
    match peer {
        IpAddr::V4(ip) => std::fs::read(root.path("/proc/net/fib_trie"))
            .map_or(true, |trie| has(own_v4(&trie), ip.to_string())),
        IpAddr::V6(ip) => std::fs::read(root.path("/proc/net/if_inet6")).map_or(true, |list| {
            has(own_v6(&list), format!("{:032x}", ip.to_bits()))
        }),
    }
}

/// Whether the session trusts the joined network now. The run folder is nano's group's too: read without following a
/// link or waiting on a FIFO (CU-REVIEW-47).
fn is_trusted_network(root: &Root) -> bool {
    let file = root.path("/run/thimsy/props/sys.thimsy.ssh.wifi_trusted_now");
    atomic_file::read_regular(file.as_os_str().as_bytes(), 16)
        .is_ok_and(|text| matches!(&text[..], b"1" | b"1\n"))
}

pub fn admits(root: &Root, connection: &Connection) -> bool {
    let Some(peer) = address(&connection.peer) else {
        return false;
    };
    if peer.is_unspecified() || peer.is_loopback() {
        return false;
    }
    if !(connection.any_network || is_local_network(peer)) || is_own(root, peer) {
        return false;
    }
    if peer == CABLE_PEER && address(&connection.here) == Some(CABLE_HERE.into()) {
        return root.persist("persist.thimsy.usb.debug").as_deref() == Some(b"1");
    }
    // Wi-Fi and every other network: Wireless Debugging.
    match root.persist("persist.thimsy.ssh.enabled").as_deref() {
        Some(b"1") => is_trusted_network(root),
        Some(_) => false,
        // D50ssh's default: on in dev images (OA-3), off in release images.
        None => root.is_dev(),
    }
}

/// Becomes `program` for a connection that is admitted; else, the exit status. Nothing is said to the peer.
pub fn run(root: &Root, program: &[Vec<u8>], connection: &Connection) -> u8 {
    if program.is_empty() {
        return 2;
    }
    if !admits(root, connection) {
        return 1;
    }
    let error = match process::Program::new(program, &[]) {
        Some(program) => program.exec(),
        None => sys::EINVAL,
    };
    let name = thimsy_base::show(&program[0]);
    eprintln!("ssh-gate: {name}: {}", sys::strerror(error));
    if error == sys::ENOENT { 127 } else { 126 }
}
