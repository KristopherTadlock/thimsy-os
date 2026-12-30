// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-net: what gives a network its address, routes, name servers and proxy (NET-WIFI, CU-FIRST-BOOT-9). One
//! program that acts by the name it is started under, a link to it in /usr/share/thimsy/net:
//!
//! ```text
//! wpa-action IFACE CONNECTED|DISCONNECTED|APPLY [ID]    a Wi-Fi network's own settings (wpa_action.rs)
//! wired-action ethN link|up|down                        a wired adapter's link and address (wired_action.rs)
//! udhcpc.script EVENT                                   a DHCP lease of either (lease.rs)
//! ```
//!
//! It runs as root, and much of what it handles is a stranger's: the lease is whatever a DHCP server in reach sent,
//! the network's id came with the network, its settings are Nano's file. So a value is an argument of its own to `ip`
//! and never part of a command line; a name of a file is made only of what was checked; and what goes into resolv.conf
//! cannot bring a line of its own.
//!
//! Exit status: 0 done, 1 not all of it could be done (the reason is in boot.log), 2 a usage error.

#![forbid(unsafe_code)]

mod lease;
mod net;
#[cfg(test)]
mod tests;
mod wired_action;
mod wpa_action;

use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;

use thimsy_base::{show, sys};
use thimsy_init::Root;

fn main() -> ExitCode {
    sys::default_sigpipe();
    let args: Vec<_> = std::env::args_os().map(OsStringExt::into_vec).collect();
    let program = args.first().map_or(&[][..], |program| program);
    let arg = |n: usize| args.get(n).map_or(&[][..], |arg| arg);
    let root = Root::from_env();
    let code = match program.rsplit(|c| *c == b'/').next() {
        Some(b"wpa-action") => wpa_action::run(root, [arg(1), arg(2), arg(3)]),
        Some(b"wired-action") => wired_action::run(root, [arg(1), arg(2)]),
        Some(b"udhcpc.script") => lease::run(root, arg(1)),
        _ => Err("(only by its links in /usr/share/thimsy/net)"),
    };
    ExitCode::from(code.unwrap_or_else(|usage| {
        eprintln!("usage: {} {usage}", show(program));
        2
    }))
}

/// A run's exit status, or how the program is used.
type Outcome = Result<u8, &'static str>;
