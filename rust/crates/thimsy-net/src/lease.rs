// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! udhcpc.script: BusyBox udhcpc's script, Wi-Fi's (NET-WIFI) and the wired network's (CU-FIRST-BOOT-9).
//!
//! wpa-action, D30net and wired-action start "udhcpc -s" with it. udhcpc gives the event as the argument and the lease
//! in the environment (interface, ip, mask, router, dns, domain, mtu). As Buildroot's default.script: deconfig flushes
//! the interface's IPv4 addresses; bound and renew set the address, the default route through the first router and the
//! name servers (net.rs publishes those of the network in use; a wired one is in use only once it has that route).
//! Unlike it, a Wi-Fi network's manual DNS servers (dns1, dns2 in wpa-action's /run/thimsy/net/active) are written
//! instead of the lease's, and the lease's MTU is set when the network names none, as Android takes it
//! (docs/linux/DECISIONS.md CU-NET-WIFI-3): only 1280 to 1500. Some routers offer 576, which makes every transfer slow.

use std::fs::File;
use std::os::unix::ffi::OsStringExt;

use thimsy_base::show;
use thimsy_init::Root;
use thimsy_init::values::{value_of, whole_lines};

use crate::Outcome;
use crate::net::{Address, Net, RUN, is_plain_name, is_wired, plain};

/// What udhcpc says of the lease.
struct Lease {
    interface: Vec<u8>,
    ip: Vec<u8>,
    mask: Vec<u8>,
    router: Vec<u8>,
    dns: Vec<u8>,
    domain: Vec<u8>,
    mtu: Option<u32>,
}

impl Lease {
    fn from_env() -> Self {
        let value = |name| std::env::var_os(name).unwrap_or_default().into_vec();
        Self {
            interface: value("interface"),
            ip: value("ip"),
            mask: value("mask"),
            router: value("router"),
            dns: value("dns"),
            domain: value("domain"),
            mtu: mtu(&value("mtu")),
        }
    }
}

/// The MTU that Android would take.
pub fn mtu(text: &[u8]) -> Option<u32> {
    let digits = !text.is_empty() && text.iter().all(u8::is_ascii_digit);
    let mtu = digits.then(|| show(text).parse().ok())??;
    (1280..=1500).contains(&mtu).then_some(mtu)
}

/// What the network's settings, as wpa-action applied them, have in place of the lease's.
#[derive(Default)]
struct Manual {
    dns: Vec<u8>,
    mtu: bool,
}

impl Manual {
    fn load(net: &Net) -> Self {
        let text = std::fs::read(net.run_file("active")).unwrap_or_default();
        let value = |key| value_of(whole_lines(&text), key).unwrap_or_default();
        Self {
            dns: [value("dns1"), b" ", value("dns2")].concat(),
            mtu: !value("mtu").is_empty(),
        }
    }
}

pub fn run(root: Root, event: &[u8]) -> Outcome {
    let net = Net {
        root,
        tag: "udhcpc",
    };
    let lease = Lease::from_env();
    let interface = &lease.interface;
    if !is_plain_name(interface) {
        return Ok(1);
    }
    let name = if interface.is_empty() {
        "?".into()
    } else {
        show(interface)
    };
    match event {
        b"deconfig" => deconfig(&net, interface),
        b"bound" | b"renew" => {
            if event == b"bound" {
                net.flush_addresses(interface);
            }
            configure(&net, &lease);
            let (event, ip) = (show(event), plain(&lease.ip));
            net.log(&format!("{event} {ip} on {}", show(interface)));
        }
        b"leasefail" => {
            // Said once: with no DHCP server on the network it comes every few seconds.
            let said = net.interface_file("nolease", interface);
            if net.has_run_folder() && File::create_new(said).is_err() {
                return Ok(0);
            }
            net.log(&format!("no DHCP server answers on {name}; trying on"));
        }
        b"nak" => net.log(&format!("nak on {name}")),
        _ => {}
    }
    Ok(0)
}

fn deconfig(net: &Net, interface: &[u8]) {
    net.flush_addresses(interface);
    net.set_link(interface, "up");
    if !net.has_run_folder() {
        return;
    }
    let _ = std::fs::remove_file(net.interface_file("nolease", interface));
    // A wired lease that ended: Wi-Fi is the network in use again.
    if is_wired(interface) && std::fs::remove_file(net.servers_file(interface)).is_ok() {
        net.publish();
    }
}

fn configure(net: &Net, lease: &Lease) {
    let interface = &lease.interface;
    let name = show(interface);
    let wired = is_wired(interface);
    let manual = if wired {
        Manual::default()
    } else {
        Manual::load(net)
    };
    // An earlier network's MTU does not stay on a wired adapter. Set only here, with the final value: an adapter that
    // resets its link for a new MTU is asked for once, and not again by the start that its reset gives
    // (thimsy-session's Wired).
    let mtu = lease.mtu.filter(|_| !manual.mtu);
    if let Some(mtu) = mtu.or(wired.then_some(1500)) {
        net.set_mtu(interface, mtu);
    }
    let address = Address {
        ip: &lease.ip,
        prefix: if lease.mask.is_empty() {
            b"24"
        } else {
            &lease.mask
        },
        router: lease
            .router
            .split(|c| *c == b' ')
            .next()
            .unwrap_or_default(),
    };
    let set = net.set_address(interface, &address);
    if !set.address {
        net.log(&format!("address {} not set on {name}", plain(&lease.ip)));
    }
    if !net.has_run_folder() {
        net.warn(&format!(
            "{RUN} is not root's own folder: no name servers for {name}"
        ));
        return;
    }
    let file = net.servers_file(interface);
    if wired && !set.default_route {
        let _ = std::fs::remove_file(file);
    } else {
        let dns = if manual.dns.trim_ascii().is_empty() {
            &lease.dns
        } else {
            &manual.dns
        };
        let _ = std::fs::write(file, name_servers(interface, &lease.domain, dns));
    }
    net.publish();
    let _ = std::fs::remove_file(net.interface_file("nolease", interface));
}

/// The lease's part of resolv.conf. Each server is one word, and a domain that would not stay on its line is left out.
pub fn name_servers(interface: &[u8], domain: &[u8], dns: &[u8]) -> Vec<u8> {
    let mut text = [b"# udhcpc on ", interface, b"\n"].concat();
    if !domain.is_empty() && !domain.iter().any(u8::is_ascii_control) {
        text.extend([b"search ", domain, b"\n"].concat());
    }
    for server in dns.split(|c| matches!(c, b' ' | b'\t' | b'\n')) {
        if !server.is_empty() {
            text.extend([b"nameserver ", server, b"\n"].concat());
        }
    }
    text
}
