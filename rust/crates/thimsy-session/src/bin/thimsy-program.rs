// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! /usr/libexec/thimsy/program run <id> -- COMMAND...
//!
//! Runs a command of the system's own with a program from the games drive in place (linux/docs/programs.md 4.4): the
//! mounts of a launch, in a mount namespace of its own, then the command, whose exit status is this one's. Root only.
//! 125: the program is not there or could not be mounted. On a system without the list its programs are in it, and the
//! command runs as it is.

#![forbid(unsafe_code)]

use std::ffi::OsString;
use std::io::Write;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::process::CommandExt;
use std::process::{Command, ExitCode};
use std::rc::Rc;

use thimsy_base::sys::{ENOENT, code, default_sigpipe, effective_ids, strerror};
use thimsy_base::{atomic_file, show};
use thimsy_session::core::programs::{
    FileState, GamesDrive, LIST_FILE, by_id, parse_list, with_its_own,
};
use thimsy_session::io::launch_views::{RealViewSys, ViewSys};
use thimsy_session::io::proc::{SpawnSpec, run_wait};
use thimsy_session::io::program_files::{Marks, look_at};
use thimsy_session::io::program_mounts::{
    DEVICE_PREFIX, DeviceNames, MountedPrograms, ProgramSys, RealProgramSys, mount_programs,
};
use thimsy_session::modules::ports_image::VOLUMES_FILE;

const USAGE: u8 = 2;
const NOT_THERE: u8 = 125;
const MODPROBE_WAIT_MS: i64 = 5000;

fn say(what: &str) {
    let _ = std::io::stderr().write_all(format!("program: {what}\n").as_bytes());
}

fn load_module(module: &str) -> bool {
    run_wait(&SpawnSpec::new(["modprobe", module]), MODPROBE_WAIT_MS).0 == 0
}

/// The program's mounts, in a mount namespace of this process's own. They are there for as long as the result is, or
/// the command that is started in its place.
fn mount(id: &str) -> Result<MountedPrograms, String> {
    if effective_ids().0 != 0 {
        return Err("only root can mount a program".into());
    }
    let list = atomic_file::read(LIST_FILE.as_bytes()).map_err(|_| "not readable".to_owned());
    let list = list.and_then(|text| parse_list(&text));
    let list = list.map_err(|why| format!("{LIST_FILE}: {why}"))?;
    let program = by_id(&list, id).ok_or_else(|| format!("no program {id}"))?;
    let volumes = atomic_file::read(VOLUMES_FILE.as_bytes()).unwrap_or_default();
    let GamesDrive::Mounted { path: drive, .. } = GamesDrive::in_volumes(&volumes) else {
        return Err("the games drive is not there".into());
    };
    let files = look_at(&drive, &list, &mut Marks::new());
    let there = |id: &str| files.get(id) == Some(&FileState::Ok);
    let needs = with_its_own(&list, program, there);

    let sys: Rc<dyn ProgramSys> = Rc::new(RealProgramSys::new(load_module));
    // Names of its own: the session may be mounting for a launch at this moment.
    let mut names = DeviceNames::new(format!("{DEVICE_PREFIX}t{}-", std::process::id()));
    let mounted = mount_programs(&sys, &drive, &needs, &mut names, say)
        .map_err(|f| format!("{}: {}: {}", f.id, f.why.name(), f.detail))?;
    RealViewSys
        .new_namespace()
        .map_err(|e| format!("a mount namespace: {}", strerror(code(&e))))?;
    mounted.trees.apply()?;
    Ok(mounted)
}

fn main() -> ExitCode {
    default_sigpipe();
    let args: Vec<OsString> = std::env::args_os().skip(1).collect();
    let [verb, id, dashes, command, arguments @ ..] = &args[..] else {
        say("usage: program run <id> -- COMMAND...");
        return USAGE.into();
    };
    if verb != "run" || dashes != "--" {
        say("usage: program run <id> -- COMMAND...");
        return USAGE.into();
    }
    // Every descriptor of the mounts is close-on-exec: the namespace holds them, and ends with the command.
    let _mounted = match std::fs::metadata(LIST_FILE) {
        Err(_) => None,
        Ok(_) => match mount(&show(id.as_bytes())) {
            Ok(mounted) => Some(mounted),
            Err(why) => {
                say(&why);
                return NOT_THERE.into();
            }
        },
    };
    let error = Command::new(command).args(arguments).exec();
    let why = strerror(code(&error));
    say(&format!("{}: {why}", show(command.as_bytes())));
    if code(&error) == ENOENT { 127 } else { 126 }.into()
}
