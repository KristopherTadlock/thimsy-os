// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! wired-action: a wired network adapter's link and address (CU-FIRST-BOOT-9).
//!
//! thimsy-session's Wired module runs it as root, one at a time:
//!
//! ```text
//! wired-action IFACE link   a new adapter: set up, so that the kernel sees its cable
//! wired-action IFACE up     the cable is in (or was changed, or the device woke): udhcpc started anew with
//!                           udhcpc.script, trying until a server answers
//! wired-action IFACE down   the cable or the adapter is out: udhcpc ended, the address, its routes and its name
//!                           servers gone, and Wi-Fi's back in use
//! ```
//!
//! There is nothing to set, as in Android's Nano: a wired network is automatic.

use std::fs::OpenOptions;
use std::io::Write;

use thimsy_base::show;
use thimsy_init::Root;

use crate::Outcome;
use crate::net::{self, Net, RUN, is_wired};

const USAGE: &str = "ethN link|up|down";

pub fn run(root: Root, [interface, what]: [&[u8]; 2]) -> Outcome {
    if !is_wired(interface) {
        return Err(USAGE);
    }
    let name = show(interface);
    let net = Net {
        root,
        tag: "wired-action",
    };
    if !net.has_run_folder() {
        net.warn(&format!("{RUN} is not root's own folder: {name} not used"));
        return Ok(1);
    }
    let pidfile = net.root.path(&format!("/run/udhcpc.{name}.pid"));
    match what {
        b"link" => {
            // Wi-Fi keeps its address while it is out of range (wpa-action); without this its dead route to the same
            // home network would come before the cable's.
            for version in ["ipv4", "ipv6"] {
                set_kernel(
                    &net,
                    &format!("{version}/conf/all/ignore_routes_with_linkdown"),
                    "1",
                );
            }
            let metric = net::metric(interface);
            set_kernel(&net, &format!("ipv6/conf/{name}/ra_defrtr_metric"), &metric);
            if !net.set_link(interface, "up") {
                net.warn(&format!("{name} could not be set up"));
                return Ok(1);
            }
        }
        b"up" => {
            net.stop_dhcp(&pidfile);
            // 10 s: a cable to a computer that shares nothing may stay in for days.
            net.start_dhcp(interface, &pidfile, "10");
            net.log(&format!("{name}: cable in"));
        }
        b"down" => {
            net.stop_dhcp(&pidfile);
            let _ = std::fs::remove_file(net.servers_file(interface));
            if net.root.path(&format!("/sys/class/net/{name}")).exists() {
                net.flush_addresses(interface);
                // Down and up again: the IPv6 addresses and routes go with it.
                net.set_link(interface, "down");
                net.set_link(interface, "up");
            }
            net.publish();
            net.log(&format!("{name}: cable out"));
        }
        _ => return Err(USAGE),
    }
    Ok(0)
}

/// A setting under /proc/sys/net, where the kernel has it.
fn set_kernel(net: &Net, name: &str, value: &str) {
    let file = net.root.path(&format!("/proc/sys/net/{name}"));
    if let Ok(mut file) = OpenOptions::new().write(true).truncate(true).open(file) {
        let _ = file.write_all(format!("{value}\n").as_bytes());
    }
}
