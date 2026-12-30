// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! wpa-action: a Wi-Fi network's own settings, at each connection (NET-WIFI).
//!
//! "wpa_cli -a" (D30net) runs it as "wpa-action IFACE CONNECTED|DISCONNECTED" with the network's id_str in WPA_ID_STR;
//! thimsy-session runs "wpa-action IFACE APPLY ID" after Nano's Internet Connection wizard saved a network's settings.
//! ID, the id_str, is the SSID in hex, and the settings are /storage/.config/thimsy/net/ID.conf
//! (docs/linux/DECISIONS.md CU-NET-WIFI-2):
//!
//! ```text
//! ip=dhcp|static  address=A.B.C.D  prefix=N  gateway=A.B.C.D
//! dns1=A.B.C.D  dns2=A.B.C.D  proxy=HOST[:PORT]  mtu=N
//! ```
//!
//! A network without them (no id_str, no file) is automatic. At CONNECTED:
//!   - the MTU: the network's, else the interface's own (D30net kept it);
//!   - static: udhcpc stopped (and waited for until it has ended), the address set (flush, then add), the default route
//!     through the gateway (one outside the network's subnet too, net.rs), the name servers from dns1 and dns2;
//!   - automatic: udhcpc started again on the interface with udhcpc.script, which keeps dns1 and dns2 instead of the
//!     lease's when they are given;
//!   - persist.thimsy.net.proxy set to the network's proxy ("" for none), only when it differs (Nano's Http seam reads
//!     it at each fetch).
//!
//! While a wired network is in use its name servers and no proxy stand, and this network's are kept for when the cable
//! goes (net.rs). The settings applied are kept in /run/thimsy/net/active, with a last line pending=1 until the
//! address, the route, the name servers and the proxy are set: a run that failed or was cut off does not count as
//! applied. APPLY does the same unless they are already what is applied. DISCONNECTED keeps the address until the next
//! connection. One run at a time (a lock). Nothing here runs unless a connection or the wizard asks.
//!
//! This runs as root, and Nano's user may write /run/thimsy (OA-27): the lock and the settings applied are written only
//! while /run/thimsy/net is a folder that root owns and no link (S00base makes it before Nano runs; D30net's header). A
//! network's settings file is nano's: each value is checked, and what is no regular file is not read.

use std::os::unix::ffi::{OsStrExt, OsStringExt};

use thimsy_base::{atomic_file, show};
use thimsy_init::Root;
use thimsy_init::values::whole_lines;

use crate::Outcome;
use crate::net::{Address, Net, RUN, is_plain_name};

const USAGE: &str = "IFACE CONNECTED|DISCONNECTED|APPLY [ID]";
const PIDFILE: &str = "/run/udhcpc.pid";
/// A settings file has ten short lines.
const MOST_SETTINGS: u64 = 1 << 20;

pub fn run(root: Root, [interface, event, id]: [&[u8]; 3]) -> Outcome {
    if interface.is_empty() || interface.starts_with(b".") || !is_plain_name(interface) {
        return Err(USAGE);
    }
    let net = Net {
        root,
        tag: "wpa-action",
    };
    let name = show(interface);
    let again = match event {
        b"CONNECTED" => false,
        b"APPLY" => true,
        b"DISCONNECTED" => {
            net.log(&format!("{name} disconnected"));
            return Ok(0);
        }
        _ => return Ok(0),
    };
    let what = format!("{} {name}", show(event));
    if !net.has_run_folder() {
        net.warn(&format!(
            "{RUN} is not root's own folder: {what} not applied"
        ));
        return Ok(1);
    }
    let Some(_lock) = net.lock("lock") else {
        return Ok(1);
    };
    let mut id = id.to_vec();
    if id.is_empty() {
        id = std::env::var_os("WPA_ID_STR")
            .unwrap_or_default()
            .into_vec();
    }
    let settings = Settings::load(&net, &id);
    let active = settings.lines(interface, &id);
    let file = net.run_file("active");
    if again && std::fs::read(&file).is_ok_and(|applied| applied == active) {
        net.log(&format!("{what}: already applied"));
        return Ok(0);
    }
    // Under its name in one step: the lease script reads it without the lock.
    let keep = |text: &[u8]| {
        let new = net.run_file("active.new");
        let _ = std::fs::write(&new, text).and_then(|()| std::fs::rename(&new, &file));
    };
    // Before udhcpc starts: its script reads dns1, dns2 and mtu here.
    keep(&[&active[..], b"pending=1\n"].concat());
    apply_mtu(&net, interface, &settings);
    let pidfile = net.root.path(PIDFILE);
    net.stop_dhcp(&pidfile);
    let applied = if settings.fixed {
        apply_static(&net, interface, &settings)
    } else {
        net.start_dhcp(interface, &pidfile, "2");
        true
    };
    if !(net.publish() & applied) {
        net.log(&format!("{what}: not all applied"));
        return Ok(1);
    }
    keep(&active);
    let mut said = format!("{what}: {}", settings.kind());
    if let Some(mtu) = settings.mtu {
        said += &format!(", MTU {mtu}");
    }
    if !settings.proxy.is_empty() {
        said += ", a proxy";
    }
    net.log(&said);
    Ok(0)
}

/// A network's settings. What it does not have is empty.
#[derive(Debug, PartialEq, Eq)]
pub struct Settings {
    /// A static address, not DHCP
    pub fixed: bool,
    pub address: Vec<u8>,
    pub prefix: u32,
    pub gateway: Vec<u8>,
    pub dns: [Vec<u8>; 2],
    pub proxy: Vec<u8>,
    pub mtu: Option<u32>,
}

impl Settings {
    fn load(net: &Net, id: &[u8]) -> Self {
        if !is_id(id) {
            return Self::parse(b"");
        }
        let id = show(id);
        let file = net.root.config(&format!("/net/{id}.conf"));
        let text = atomic_file::read_regular(file.as_os_str().as_bytes(), MOST_SETTINGS);
        let mut settings = Self::parse(&text.unwrap_or_default());
        if settings.fixed && settings.address.is_empty() {
            net.log(&format!(
                "network {id}: static without an address; automatic"
            ));
            settings.fixed = false;
        }
        settings
    }

    /// A value that is not of its kind (a hand edit) is left out.
    pub fn parse(text: &[u8]) -> Self {
        let mut settings = Self {
            fixed: false,
            address: Vec::new(),
            prefix: 24,
            gateway: Vec::new(),
            dns: [Vec::new(), Vec::new()],
            proxy: Vec::new(),
            mtu: None,
        };
        for line in whole_lines(text) {
            let at = line.iter().position(|c| *c == b'=').unwrap_or(line.len());
            let (key, value) = (&line[..at], line.get(at + 1..).unwrap_or_default());
            let address = is_ipv4(value).then(|| value.to_vec());
            match key {
                b"ip" => settings.fixed |= value == b"static",
                b"address" => settings.address = address.unwrap_or(settings.address),
                b"prefix" => {
                    settings.prefix = number(value, 1, 32).unwrap_or(settings.prefix);
                }
                b"gateway" => settings.gateway = address.unwrap_or(settings.gateway),
                b"dns1" | b"dns2" => {
                    if let Some(address) = address {
                        settings.dns[usize::from(key == b"dns2")] = address;
                    }
                }
                b"proxy" if is_proxy(value) => settings.proxy = value.to_vec(),
                b"mtu" => settings.mtu = number(value, 576, 9000).or(settings.mtu),
                _ => {}
            }
        }
        settings
    }

    fn kind(&self) -> &'static str {
        if self.fixed { "static" } else { "dhcp" }
    }

    /// As they are applied, one key=value line each (the lease script reads dns1, dns2 and mtu, and `Net::publish` the
    /// proxy). An id that would not stay on its line is left out: it is of no network that has settings.
    pub fn lines(&self, interface: &[u8], id: &[u8]) -> Vec<u8> {
        let id = if id.iter().any(u8::is_ascii_control) {
            b""
        } else {
            id
        };
        let mtu = self.mtu.map(|mtu| mtu.to_string()).unwrap_or_default();
        let [dns1, dns2] = &self.dns;
        [
            ("iface", interface),
            ("id", id),
            ("ip", self.kind().as_bytes()),
            ("address", &self.address),
            ("prefix", self.prefix.to_string().as_bytes()),
            ("gateway", &self.gateway),
            ("dns1", dns1),
            ("dns2", dns2),
            ("proxy", &self.proxy),
            ("mtu", mtu.as_bytes()),
        ]
        .map(|(key, value)| [key.as_bytes(), b"=", value, b"\n"].concat())
        .concat()
    }
}

/// An SSID in lower-case hex, which names its settings file.
fn is_id(text: &[u8]) -> bool {
    (1..=64).contains(&text.len()) && text.iter().all(|c| matches!(c, b'0'..=b'9' | b'a'..=b'f'))
}

/// A plain number of up to five digits, within its limits.
fn number(text: &[u8], least: u32, most: u32) -> Option<u32> {
    if text.len() > 5 || !text.iter().all(u8::is_ascii_digit) {
        return None;
    }
    let number = std::str::from_utf8(text).ok()?.parse().ok()?;
    (least..=most).contains(&number).then_some(number)
}

/// A.B.C.D, each of up to three digits and 255 at most.
fn is_ipv4(text: &[u8]) -> bool {
    let mut parts = text.split(|c| *c == b'.');
    let four = parts
        .by_ref()
        .take(4)
        .filter(|part| part.len() <= 3 && number(part, 0, 255).is_some());
    four.count() == 4 && parts.next().is_none()
}

/// HOST or HOST:PORT, an IPv6 address in brackets too.
fn is_proxy(text: &[u8]) -> bool {
    let fits = |c: &u8| c.is_ascii_alphanumeric() || b"][._:-".contains(c);
    !text.is_empty() && text.iter().all(fits)
}

/// The network's MTU, else the interface's own.
fn apply_mtu(net: &Net, interface: &[u8], settings: &Settings) {
    let own = || {
        let text = std::fs::read(net.interface_file("mtu", interface)).ok()?;
        number(whole_lines(&text).next()?.trim_ascii(), 0, 99999)
    };
    if let Some(mtu) = settings.mtu.or_else(own)
        && !net.set_mtu(interface, mtu)
    {
        net.log(&format!("MTU {mtu} not set on {}", show(interface)));
    }
}

/// False when not all of it could be set.
fn apply_static(net: &Net, interface: &[u8], settings: &Settings) -> bool {
    let prefix = settings.prefix.to_string();
    let address = Address {
        ip: &settings.address,
        prefix: prefix.as_bytes(),
        router: &settings.gateway,
    };
    net.flush_addresses(interface);
    let set = net.set_address(interface, &address);
    if !set.address {
        let (ip, name) = (show(address.ip), show(interface));
        net.warn(&format!("address {ip}/{prefix} not set on {name}"));
    }
    // net.rs has said so, except for what is no router at all.
    let routed = set.default_route || settings.gateway.is_empty();
    let mut servers = [b"# wpa-action: static on ", interface, b"\n"].concat();
    for server in settings.dns.iter().filter(|server| !server.is_empty()) {
        servers.extend([b"nameserver ", &server[..], b"\n"].concat());
    }
    let kept = std::fs::write(net.run_file("resolv.wifi"), servers).is_ok();
    if !kept {
        net.log("name servers not kept");
    }
    set.address && routed && kept
}
