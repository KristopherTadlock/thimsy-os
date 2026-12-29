// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-update: System Update from an update file on storage media (linux/docs/update.md).
//!
//! ```text
//! thimsy-update check FILE     is the file for this unit, and whole? (reads every image)
//! thimsy-update apply FILE     write it into the spare halves and start a trial boot
//! thimsy-update commit         on a trial boot that has proved itself: make it the card's system
//! thimsy-update settle         at Nano's first frame on any other boot: clear a failed trial
//! thimsy-update status         the card's halves and the record, as key=value lines
//! ```
//!
//! Options: --disk PATH (default /dev/<BOOT_DISK> of /run/thimsy/bootdisk), --root DIR (a prefix for /run, /sys, /proc
//! and /dev: the tests; default THIMSY_ROOT, which thimsy-session sets for its children under --root), --device ID and
//! --family NAME (default ro.thimsy.device.id and ro.thimsy.family from the config store), --no-store (write no keys).
//!
//! The keys it writes (linux/docs/session.md, "Shared runtime keys"): sys.thimsy.update.state ("checking", "writing",
//! "verifying", "ready", "committing", "failed:<reason>"), sys.thimsy.update.progress (0 to 100, written when the
//! percentage changes) and, after commit or settle, sys.thimsy.update.result ("installed:<version>" or
//! "rolled-back:<version>"). The session's Update module starts it (thimsy-session's src/modules/Update.cpp); a person
//! can run it too.
//!
//! Exit status: 0 done (or nothing to do), 1 the step failed (the reason is in the state key and on stderr), 2 a usage
//! error.

#![deny(unsafe_code)]

#[allow(unsafe_code)]
mod block;
mod bytes;
mod disk;
mod gpt;
mod hash;
mod record;
#[cfg(test)]
mod tests;
mod update_file;
mod updater;

use std::io::Write;
use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;

use thimsy_base::config::{ConfigStore, MAX_VALUE_LENGTH, Roots};
use thimsy_base::{show, sys};

use crate::updater::{Done, Options};

const STATE_KEY: &[u8] = b"sys.thimsy.update.state";
const PROGRESS_KEY: &[u8] = b"sys.thimsy.update.progress";
const RESULT_KEY: &[u8] = b"sys.thimsy.update.result";

const USAGE: &str = "\
usage: thimsy-update {check FILE | apply FILE | commit | settle | status}
       [--disk PATH] [--root DIR] [--device ID] [--family NAME] [--no-store]
";

enum Command {
    Check(Vec<u8>),
    Apply(Vec<u8>),
    Commit,
    Settle,
    Status,
}

struct Args {
    command: Command,
    root: Option<Vec<u8>>,
    disk: Vec<u8>,
    device: Option<Vec<u8>>,
    family: Option<Vec<u8>>,
    store: bool,
}

/// None is a usage error.
fn parse(mut args: impl Iterator<Item = Vec<u8>>) -> Option<Args> {
    let command = args.next()?;
    let command = match &command[..] {
        b"check" | b"apply" => {
            let file = args.next().filter(|f| !f.starts_with(b"-"))?;
            if command == b"check" {
                Command::Check(file)
            } else {
                Command::Apply(file)
            }
        }
        b"commit" => Command::Commit,
        b"settle" => Command::Settle,
        b"status" => Command::Status,
        _ => return None,
    };
    let mut out = Args {
        command,
        root: None,
        disk: vec![],
        device: None,
        family: None,
        store: true,
    };
    while let Some(arg) = args.next() {
        match &arg[..] {
            b"--disk" => out.disk = args.next()?,
            b"--root" => out.root = Some(args.next()?),
            b"--device" => out.device = Some(args.next()?),
            b"--family" => out.family = Some(args.next()?),
            b"--no-store" => out.store = false,
            _ => return None,
        }
    }
    Some(out)
}

fn say(line: &str) {
    let _ = std::io::stderr().write_all(format!("thimsy-update: {line}\n").as_bytes());
}

fn print(parts: &[&[u8]]) {
    let _ = std::io::stdout().write_all(&parts.concat());
}

fn open_store() -> Option<ConfigStore> {
    ConfigStore::open(&Roots::from_env())
        .inspect_err(|why| {
            say(&format!(
                "no config store ({}); no progress keys",
                show(why)
            ))
        })
        .ok()
}

fn main() -> ExitCode {
    sys::default_sigpipe();
    let Some(args) = parse(std::env::args_os().skip(1).map(OsStringExt::into_vec)) else {
        let _ = std::io::stderr().write_all(USAGE.as_bytes());
        return ExitCode::from(2);
    };
    let store = args.store.then(open_store).flatten();
    let set = |key: &[u8], value: &[u8]| {
        if let Some(store) = &store {
            let _ = store.set(key, &value[..value.len().min(MAX_VALUE_LENGTH)]);
        }
    };
    let or_stored = |given: Option<Vec<u8>>, key: &str| {
        let stored = || store.as_ref().and_then(|s| s.get(key.as_bytes()));
        given.or_else(stored).unwrap_or_default()
    };
    let root = || std::env::var_os("THIMSY_ROOT").map(OsStringExt::into_vec);
    let options = Options {
        root: args.root.or_else(root).unwrap_or_default(),
        disk: args.disk,
        device: or_stored(args.device, "ro.thimsy.device.id"),
        family: or_stored(args.family, "ro.thimsy.family"),
        progress: Box::new(|state, percent| {
            set(STATE_KEY, state.as_bytes());
            set(PROGRESS_KEY, percent.to_string().as_bytes());
        }),
        log: Box::new(say),
        ..Default::default()
    };
    let checked = |m: update_file::Manifest| Done {
        what: "ok",
        version: m.version,
    };
    let (step, outcome) = match &args.command {
        Command::Status => {
            print(&[&updater::status(&options)]);
            return ExitCode::SUCCESS;
        }
        Command::Check(file) => ("check", updater::check(&options, file).map(checked)),
        Command::Apply(file) => ("apply", updater::apply(&options, file)),
        Command::Commit => ("commit", updater::commit(&options)),
        Command::Settle => ("settle", updater::settle(&options)),
    };
    let done = match outcome {
        Ok(done) => done,
        Err(failed) => {
            say(&format!(
                "{step} failed ({}): {}",
                failed.reason, failed.detail
            ));
            if let Command::Apply(_) | Command::Commit = args.command {
                set(STATE_KEY, format!("failed:{}", failed.reason).as_bytes());
            }
            return ExitCode::FAILURE;
        }
    };
    if let "installed" | "rolled-back" = done.what {
        set(
            RESULT_KEY,
            &[done.what.as_bytes(), b":", &done.version].concat(),
        );
        set(STATE_KEY, b"");
        set(PROGRESS_KEY, b"");
    }
    let space: &[u8] = if done.version.is_empty() { b"" } else { b" " };
    print(&[done.what.as_bytes(), space, &done.version, b"\n"]);
    ExitCode::SUCCESS
}
