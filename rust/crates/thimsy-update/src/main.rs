// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-update: System Update from an update file on storage media (linux/docs/update.md).
//!
//! ```text
//! thimsy-update check FILE     is the file for this unit, and whole? (reads all of it)
//! thimsy-update apply FILE     prepare it on the games drive: the next start installs it
//! thimsy-update commit         on a start on trial that has proved itself: keep the new system
//! thimsy-update settle         at Nano's first frame on any other start: say how an update ended, tidy up
//! thimsy-update programs FILE GROUP   get the programs of a group ("*": all) back from an update file
//! thimsy-update status         the card's halves and the record, as key=value lines
//! thimsy-update blank CARD     put a record that says "no update" twice on a card image (the image build)
//! thimsy-update rebuild FILE OLD OUT   write the system the file gives, over the system in OLD, to OUT
//!                              (linux/tools/release_update.py checks a release's step file with it)
//! ```
//!
//! Options: --without-backup (apply: keep no copy of the old system), --disk PATH (default /dev/<BOOT_DISK> of
//! /run/thimsy/bootdisk), --games DIR (default: where the boot card's games drive is mounted), --root DIR (a prefix for
//! /run, /sys, /proc, /storage, /usr and /dev: the tests; default THIMSY_ROOT, which thimsy-session sets for its children
//! under --root), --device ID, --family NAME and --version V (default ro.thimsy.device.id, ro.thimsy.family and
//! ro.thimsy.version from the config store), --no-store (write no keys).
//!
//! The keys it writes (linux/docs/session.md, "Shared runtime keys"): sys.thimsy.update.state ("checking", "writing",
//! "verifying", "ready", "committing", "failed:<reason>"), sys.thimsy.update.progress (0 to 100, written when the
//! percentage changes) and, after commit or settle, sys.thimsy.update.result ("installed:", "rolled-back:" or
//! "not-installed:<version>"). "programs" writes sys.thimsy.programs.state alone ("copying:<percent>", "done",
//! "failed:<reason>"). The session's Update module starts it (thimsy-session's src/modules/Update.cpp); a person can run it
//! too.
//!
//! Exit status: 0 done (or nothing to do), 1 the step failed (the reason is in the state key and on stderr), 2 a usage
//! error, 3 (commit, settle) done, but the update's files are still on the games drive, which is not mounted yet: settle
//! deletes them once it is.

#![deny(unsafe_code)]

use std::fs::OpenOptions;
use std::io::Write;
use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;

use thimsy_base::config::{ConfigStore, MAX_VALUE_LENGTH, Roots};
use thimsy_base::{path, show, sys};
use thimsy_update::block_map::SystemReader;
use thimsy_update::card::{CHUNK, part};
use thimsy_update::disk::Disk;
use thimsy_update::hash::Sha256;
use thimsy_update::record::Record;
use thimsy_update::update_file::UpdateFile;
use thimsy_update::updater::{self, Options};

const STATE_KEY: &[u8] = b"sys.thimsy.update.state";
const PROGRESS_KEY: &[u8] = b"sys.thimsy.update.progress";
const RESULT_KEY: &[u8] = b"sys.thimsy.update.result";
const PROGRAMS_KEY: &[u8] = b"sys.thimsy.programs.state";
/// An exit status; the session's Update module has it too.
const FILES_LEFT: u8 = 3;

const USAGE: &str = "\
usage: thimsy-update {check FILE | apply FILE | commit | settle | status | blank CARD |
       programs FILE GROUP | rebuild FILE OLD OUT}
       [--without-backup] [--disk PATH] [--games DIR] [--root DIR] [--device ID] [--family NAME]
       [--version V] [--no-store]
";

enum Command {
    Check(Vec<u8>),
    Apply(Vec<u8>),
    Commit,
    Settle,
    Status,
    Blank(Vec<u8>),
    Programs(Vec<u8>, Vec<u8>),
    Rebuild([Vec<u8>; 3]),
}

struct Args {
    command: Command,
    without_backup: bool,
    root: Option<Vec<u8>>,
    disk: Vec<u8>,
    games: Vec<u8>,
    device: Option<Vec<u8>>,
    family: Option<Vec<u8>>,
    version: Option<Vec<u8>>,
    store: bool,
}

/// None is a usage error.
fn parse(mut args: impl Iterator<Item = Vec<u8>>) -> Option<Args> {
    let command = args.next()?;
    let mut file = || args.next().filter(|file| !file.starts_with(b"-"));
    let command = match &command[..] {
        b"check" => Command::Check(file()?),
        b"apply" => Command::Apply(file()?),
        b"blank" => Command::Blank(file()?),
        b"programs" => Command::Programs(file()?, args.next()?),
        b"commit" => Command::Commit,
        b"settle" => Command::Settle,
        b"status" => Command::Status,
        // No option goes with it, and a name may begin with "-".
        b"rebuild" => Command::Rebuild(args.by_ref().collect::<Vec<_>>().try_into().ok()?),
        _ => return None,
    };
    let mut out = Args {
        command,
        without_backup: false,
        root: None,
        disk: vec![],
        games: vec![],
        device: None,
        family: None,
        version: None,
        store: true,
    };
    while let Some(arg) = args.next() {
        match &arg[..] {
            b"--without-backup" => out.without_backup = true,
            b"--disk" => out.disk = args.next()?,
            b"--games" => out.games = args.next()?,
            b"--root" => out.root = Some(args.next()?),
            b"--device" => out.device = Some(args.next()?),
            b"--family" => out.family = Some(args.next()?),
            b"--version" => out.version = Some(args.next()?),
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

fn rebuild([file, old_name, out_name]: &[Vec<u8>; 3]) -> Result<(), String> {
    let out_shown = show(out_name).into_owned();
    let out = OpenOptions::new()
        .read(true)
        .write(true)
        .create(true)
        .truncate(true)
        .open(path(out_name))
        .map_err(|e| format!("cannot open {out_shown}: {}", sys::strerror(sys::code(&e))));
    let update = UpdateFile::open(file).map_err(|failed| failed.detail)?;
    let old = Disk::open(old_name, false)?;
    let out = Disk::adopt(out?, out_shown, true)?;
    let m = &update.manifest;
    if m.from
        .as_ref()
        .is_some_and(|from| old.size() < from.root.size)
    {
        let old = show(old_name);
        return Err(format!("{old} is not the system the file starts from"));
    }
    let map = update.map.clone();
    let from = SystemReader::new(map, Some(&old), &update.file, update.blocks_at, m.root.size);
    let mut buffer = vec![0; CHUNK];
    let mut sha = Sha256::new();
    let mut at = 0;
    while at < from.size() {
        let part = part(&mut buffer, from.size() - at);
        from.read(at, part)?;
        out.write(at, part)?;
        sha.update(part);
        at += part.len() as u64;
    }
    if sha.hex() != m.root.sha {
        let (file, old) = (show(file), show(old_name));
        return Err(format!(
            "the system made from {file} and {old} is not the manifest's"
        ));
    }
    Ok(())
}

fn blank(card: &[u8]) -> Result<(), String> {
    Record::default().write(&Disk::open(card, true)?)
}

fn done_or_said(done: Result<(), String>) -> ExitCode {
    match done {
        Ok(()) => ExitCode::SUCCESS,
        Err(why) => {
            say(&why);
            ExitCode::FAILURE
        }
    }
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
    match &args.command {
        Command::Rebuild(names) => return done_or_said(rebuild(names)),
        Command::Blank(card) => return done_or_said(blank(card)),
        _ => {}
    }
    let store = args.store.then(open_store).flatten();
    let set = |key: &[u8], value: &[u8]| {
        if let Some(store) = &store {
            let _ = store.set(key, &value[..value.len().min(MAX_VALUE_LENGTH)]);
        }
    };
    let stored = |key: &str| store.as_ref().and_then(|s| s.get(key.as_bytes()));
    let or_stored =
        |given: Option<Vec<u8>>, key: &str| given.or_else(|| stored(key)).unwrap_or_default();
    let root = || std::env::var_os("THIMSY_ROOT").map(OsStringExt::into_vec);
    let is_programs = matches!(args.command, Command::Programs(..));
    let options = Options {
        root: args.root.or_else(root).unwrap_or_default(),
        disk: args.disk,
        games: args.games,
        device: or_stored(args.device, "ro.thimsy.device.id"),
        family: or_stored(args.family, "ro.thimsy.family"),
        version: or_stored(args.version, "ro.thimsy.version"),
        language: stored("persist.sys.locale").unwrap_or_default(),
        without_backup: args.without_backup,
        progress: Box::new(|state, percent| {
            if is_programs {
                set(PROGRAMS_KEY, format!("{state}:{percent}").as_bytes());
                return;
            }
            set(STATE_KEY, state.as_bytes());
            set(PROGRESS_KEY, percent.to_string().as_bytes());
        }),
        log: Box::new(say),
    };
    let (step, outcome) = match &args.command {
        Command::Status => {
            print(&[&updater::status(&options)]);
            return ExitCode::SUCCESS;
        }
        Command::Check(file) => ("check", updater::check(&options, file)),
        Command::Apply(file) => ("apply", updater::apply(&options, file)),
        Command::Commit => ("commit", updater::commit(&options)),
        Command::Settle => ("settle", updater::settle(&options)),
        Command::Programs(file, group) => {
            ("programs", updater::get_programs(&options, file, group))
        }
        Command::Blank(_) | Command::Rebuild(_) => unreachable!("done above"),
    };
    let state_key = match args.command {
        Command::Programs(..) => Some(PROGRAMS_KEY),
        Command::Apply(_) | Command::Commit => Some(STATE_KEY),
        _ => None,
    };
    let done = match outcome {
        Ok(done) => done,
        Err(failed) => {
            let reason = show(&failed.reason);
            say(&format!("{step} failed ({reason}): {}", failed.detail));
            if let Some(key) = state_key {
                set(key, &[b"failed:", &failed.reason[..]].concat());
            }
            return ExitCode::FAILURE;
        }
    };
    if is_programs {
        set(PROGRAMS_KEY, b"done");
    }
    if let "installed" | "rolled-back" | "not-installed" = done.what {
        set(
            RESULT_KEY,
            &[done.what.as_bytes(), b":", &done.version].concat(),
        );
        set(STATE_KEY, b"");
        set(PROGRESS_KEY, b"");
    }
    let space: &[u8] = if done.version.is_empty() { b"" } else { b" " };
    print(&[done.what.as_bytes(), space, &done.version, b"\n"]);
    if done.files_left {
        return ExitCode::from(FILES_LEFT);
    }
    ExitCode::SUCCESS
}
