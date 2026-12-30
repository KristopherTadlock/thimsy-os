// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-stage: started by thimsy-session for every launch, as nano, in the launch's `stage` cgroup, with the launch
//! channel on fd 3 (docs/linux/overlay.md 4.4). A supervisor in v1: it never opens the card.
//! linux/src/thimsy-stage/README.md has the details; stage.rs the loop, core.rs what is decided.

mod core;
mod io;
mod stage;

use std::ffi::OsString;
use std::io::Write;
use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;

use stage::Options;
use thimsy_base::{number, show};

const USAGE: &str = "\
usage: thimsy-stage --display kms --def ID [--output CONNECTOR] [--rotation DEG]
                    [--channel-fd N] [--cgroup DIR] [--launch FILE] [--overlay CMD|none]
                    [--rescue CMD|none] [--sock PATH] [--sock-fd N] [--overlay-sock PATH]
                    [--overlay-hb PATH] [--lease-fd N] [--sysfs DIR] [--log-dir DIR]
                    [--no-uevents] [--verbose]
  --channel-fd N  the launch channel (default 3)
  --cgroup DIR    the game's cgroup (default: the sibling `game` of /proc/self/cgroup's `stage`)
  --overlay CMD   the overlay's command line (default \"/usr/bin/thimsy-nano --overlay\")
  --rescue CMD    the CPU Quick Menu's command line (default \"/usr/bin/thimsy-rescue\"; only with
                  the overlay)
  --sock-fd N     serve stage.sock on a listening socket the session bound
  --lease-fd N    the second screen's display lease, for the overlay (Dual Screen)
";

enum Args {
    Run(Box<Options>),
    Help,
}

fn parse(args: impl Iterator<Item = OsString>) -> Result<Args, String> {
    let mut o = Options::default();
    let mut args = args.map(OsString::into_vec);
    while let Some(arg) = args.next() {
        let name = show(&arg);
        let mut value = || {
            args.next()
                .ok_or_else(|| format!("thimsy-stage: {name} needs a value\n"))
        };
        let as_number = |text: Vec<u8>| {
            number::long(&text)
                .filter(|n| !text.is_empty() && (-1_000_000..=1_000_000).contains(n))
                .map(|n| n as i32)
                .ok_or_else(|| format!("thimsy-stage: {name} needs a number\n"))
        };
        match &arg[..] {
            b"--display" => o.display = value()?,
            b"--def" => o.definition = value()?,
            b"--output" => o.output = value()?,
            b"--rotation" => o.rotation = as_number(value()?)?,
            b"--channel-fd" => o.channel_fd = as_number(value()?)?,
            b"--cgroup" => o.cgroup = value()?,
            b"--launch" => o.launch_file = value()?,
            b"--overlay" => o.overlay = value()?,
            b"--rescue" => o.rescue = value()?,
            b"--sock" => o.sock = value()?,
            b"--sock-fd" => o.sock_fd = as_number(value()?)?,
            b"--lease-fd" => o.lease_fd = as_number(value()?)?,
            b"--overlay-sock" => o.overlay_sock = value()?,
            b"--overlay-hb" => o.overlay_heartbeat = value()?,
            b"--sysfs" => o.sysfs = value()?,
            b"--log-dir" => o.log_dir = value()?,
            b"--no-uevents" => o.uevents = false,
            b"--verbose" | b"-v" => o.verbose = true,
            b"--help" | b"-h" => return Ok(Args::Help),
            _ => return Err(format!("thimsy-stage: unknown argument {name}\n{USAGE}")),
        }
    }
    Ok(Args::Run(Box::new(o)))
}

fn main() -> ExitCode {
    match parse(std::env::args_os().skip(1)) {
        Ok(Args::Run(options)) => ExitCode::from(stage::run(*options)),
        Ok(Args::Help) => {
            let _ = std::io::stdout().write_all(USAGE.as_bytes());
            ExitCode::SUCCESS
        }
        Err(why) => {
            let _ = std::io::stderr().write_all(why.as_bytes());
            ExitCode::from(2)
        }
    }
}
