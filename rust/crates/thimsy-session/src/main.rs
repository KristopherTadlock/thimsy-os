// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-session: started by BusyBox init (inittab "::respawn:/usr/libexec/thimsy/session"). It starts and supervises
//! Nano, owns drives and volumes, the power, volume and lid keys, sleep, the quit hotkey, the deferred services and
//! Nano's requests. linux/docs/session.md has the details; session.rs the loop.

// A module's panic must not end the session (core/host.rs). Checks of the code alone build it with the dev profile.
#[cfg(all(panic = "abort", not(debug_assertions)))]
compile_error!("build thimsy-session with --profile session, whose panics unwind");

use std::ffi::OsString;
use std::io::Write;
use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;

use thimsy_base::show;
use thimsy_session::session::{self, Options};

const USAGE: &str = "\
usage: thimsy-session [--root DIR] [--fake-hw] [--tooldir DIR] [--nano PATH]
                      [--scrape PATH] [--padd PATH] [--verbose]
  --root DIR     read and write every path under DIR (tests)
  --fake-hw      uevents and keys from FIFOs under DIR, mount(8) programs, no namespace
  --tooldir DIR  programs in DIR replace the system's, by base name
";

enum Args {
    Run(Options),
    Help,
}

fn parse(args: impl Iterator<Item = OsString>) -> Result<Args, String> {
    let mut options = Options::default();
    let mut args = args.map(OsString::into_vec);
    while let Some(arg) = args.next() {
        let name = show(&arg);
        let mut value = || {
            let missing = || format!("thimsy-session: {name} needs a value\n");
            args.next().ok_or_else(missing)
        };
        match &arg[..] {
            b"--root" => {
                options.root = value()?;
                while options.root.len() > 1 && options.root.ends_with(b"/") {
                    options.root.pop();
                }
            }
            b"--fake-hw" => options.fake_hw = true,
            b"--tooldir" => options.tool_dir = value()?,
            b"--nano" => options.nano = value()?,
            b"--scrape" => options.scrape = value()?,
            b"--padd" => options.padd = value()?,
            b"--verbose" | b"-v" => options.verbose = true,
            b"--help" | b"-h" => return Ok(Args::Help),
            _ => {
                return Err(format!("thimsy-session: unknown argument {name}\n{USAGE}"));
            }
        }
    }
    if options.fake_hw && options.root.is_empty() {
        return Err("thimsy-session: --fake-hw needs --root\n".into());
    }
    Ok(Args::Run(options))
}

fn main() -> ExitCode {
    thimsy_base::sys::default_sigpipe();
    match parse(std::env::args_os().skip(1)) {
        Ok(Args::Run(options)) => ExitCode::from(session::run(options) as u8),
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
