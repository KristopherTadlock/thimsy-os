// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-charge: the charge screen of a device that a charger switched on (linux/src/thimsy-charge/README.md;
//! docs/linux/DECISIONS.md CU-CHARGE-SCREEN). thimsy-session's Charge module starts it instead of Nano and reads its
//! exit code (core/args.rs): 0 when Power was held (the normal boot goes on), 3 when the charger stayed out (power
//! off), 1 when it could not show the screen (the session boots on). screen.rs has the loop, core.rs what is decided.

#![deny(unsafe_code)]

mod core;
mod io;
mod screen;

use std::io::Write;
use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;

use thimsy_base::process::{self, SIGINT, SIGPIPE, SIGTERM, SignalSet};
use thimsy_base::sys;

use crate::core::args::{self, Args, EXIT_ERROR, EXIT_USAGE};

/// One line in the log the session gives it (/run/thimsy/log/charge.log).
fn say(line: &str) {
    let _ = std::io::stderr().write_all(format!("thimsy-charge: {line}\n").as_bytes());
}

fn why(error: &std::io::Error) -> String {
    sys::strerror(sys::code(error))
}

fn run() -> u8 {
    let given = std::env::args_os().skip(1).map(OsStringExt::into_vec);
    let args: Args = match args::parse(given) {
        Ok(args) => args,
        Err(wrong) => {
            say(&wrong);
            return EXIT_USAGE;
        }
    };
    // Through a descriptor, so that a signal that comes just before the wait ends it too.
    let signals = SignalSet::new(&[SIGTERM, SIGINT]);
    signals.block();
    process::ignore(SIGPIPE);
    let signals = match signals.descriptor() {
        Ok(signals) => signals,
        Err(e) => {
            say(&format!("no signals: {}", why(&e)));
            return EXIT_ERROR;
        }
    };
    let root = std::env::var_os("THIMSY_ROOT").map_or(vec![], OsStringExt::into_vec);
    screen::run(args, root, signals)
}

fn main() -> ExitCode {
    sys::default_sigpipe();
    ExitCode::from(run())
}
