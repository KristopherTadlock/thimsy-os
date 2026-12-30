// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! thimsy-sharefs: one WebDAV or FTP share as a FUSE file system (linux/src/thimsy-sharefs/README.md). thimsy-session's
//! Shares module starts it as nano for a switched-on slot, with the opened /dev/fuse, the password, a status pipe and a
//! "go" pipe (rust/crates/thimsy-session/src/io/share.rs):
//!   1. read the password to its end;
//!   2. reach the share's folder and sign in; on failure exit 20 + the error (core/types.rs);
//!   3. write "probed" on the status pipe and wait for "go" (the session mounts in between);
//!   4. serve the mount until it is taken down or a signal ends it; exit 0.
//!
//! Its log lines go to stderr, which the session appends to /run/thimsy/log/shares.log. Never the password: it is only
//! in memory (core/secret.rs) and in libcurl's handle.

mod core;
mod fuse;
mod net;

use std::ffi::OsStr;
use std::fs::{self, File};
use std::io::{Read, Write, stderr, stdout};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::process::ExitCode;
use std::rc::Rc;

use thimsy_base::process::{self, SIGPIPE};
use thimsy_base::sys;

use crate::core::backend::Unreached;
use crate::core::fs_core::{FsCore, FsOptions, System};
use crate::core::options::{self, Options};
use crate::core::secret::Secret;
use crate::core::types::Error;
use crate::core::url::Endpoint;

/// The longest log line, without its start.
const LONGEST_LINE: usize = 1023;

fn say(slot: i32, message: &[u8]) {
    let message = &message[..message.len().min(LONGEST_LINE)];
    let line = bytes!(format!("thimsy-sharefs[{slot}]: "), message, "\n");
    let _ = stderr().write_all(&line);
}

/// For whoever probes by hand.
fn tell(line: &str) {
    let _ = writeln!(stdout(), "{line}");
}

/// The session's line once it has mounted: "go". Anything else (its end of the pipe closed) means it did not mount.
fn read_line(mut from: File) -> Vec<u8> {
    let mut line = vec![];
    let mut c = [0];
    while line.len() <= 64 && from.read_exact(&mut c).is_ok() && c[0] != b'\n' {
        line.extend(c);
    }
    line
}

/// What a client before this one left in the spool folder (its files are unlinked as soon as they are made, so only a
/// crash between the two leaves one).
fn clear_spool(dir: &[u8]) {
    if dir.is_empty() {
        return;
    }
    let Ok(files) = fs::read_dir(OsStr::from_bytes(dir)) else {
        return;
    };
    for file in files.flatten() {
        if file.file_name().as_bytes().starts_with(b"write-") {
            let _ = fs::remove_file(file.path());
        }
    }
}

/// The descriptor the session left open under this number.
fn inherited(fd: Option<i32>) -> Option<File> {
    Some(File::from(sys::inherited(fd?).ok()?))
}

fn main() -> ExitCode {
    sys::default_sigpipe();
    let args = std::env::args_os().skip(1).map(OsStringExt::into_vec);
    match options::parse(args) {
        Ok(o) => ExitCode::from(run(o).err().map_or(0, Error::exit_code)),
        Err(e) => {
            let _ = stderr().write_all(&bytes!("thimsy-sharefs: ", e, "\n", options::USAGE));
            ExitCode::from(Error::Failed.exit_code())
        }
    }
}

fn run(mut o: Options) -> Result<(), Error> {
    let slot = o.slot;
    // The password is in memory from here on.
    sys::keep_memory_private();
    process::ignore(SIGPIPE);
    let password = inherited(o.password_fd);
    let status = inherited(o.status_fd);
    let go = inherited(o.go_fd);
    if o.password_fd.is_some() {
        let read = password.and_then(|mut from| Secret::read(&mut from).ok());
        let Some(secret) = read else {
            say(slot, b"cannot read the password");
            return Err(Error::Failed);
        };
        o.password = secret;
    }
    if sys::effective_ids().0 == 0 && !o.probe_only {
        // It parses what a server sends: never as root (CU-WEBDAV-2). A person at a root shell may still probe.
        say(
            slot,
            b"refusing to run as root: thimsy-session starts it as nano",
        );
        return Err(Error::Failed);
    }

    let o = Rc::new(o);
    let share = bytes!(format!("share {slot} ("), o.name, "): ");
    let url = Endpoint::new(&o).url(b"/", true);
    let mut backend = net::backend(Rc::clone(&o));
    if let Err(Unreached { error, detail }) = backend.probe() {
        let why = format!(": {} (", error.key());
        say(slot, &bytes!(share, "cannot reach ", url, why, detail, ")"));
        if o.probe_only {
            tell(error.key());
        }
        return Err(error);
    }
    say(slot, &bytes!(share, url, " answered"));
    if o.probe_only {
        tell("ok");
        return Ok(());
    }

    clear_spool(&o.spool_dir);
    let told = status.is_some_and(|mut pipe| pipe.write_all(b"probed\n").is_ok());
    if !told || go.map(read_line).as_deref() != Some(b"go") {
        // The session did not mount (it failed, or it is stopping): nothing to serve.
        say(slot, format!("share {slot}: no mount to serve").as_bytes());
        return Ok(());
    }

    let fs_options = FsOptions {
        read_only: o.read_only,
        spool_dir: o.spool_dir.clone(),
        uid: sys::real_user(),
        gid: o.gid.unwrap_or_else(sys::real_group),
    };
    let mut fs = FsCore::new(backend, fs_options, Box::new(System));
    // The descriptor is libfuse's from here on (its session closes it).
    let served = fuse::serve(&mut fs, o.fuse_fd.unwrap_or(-1));
    let open = fs.open_handles();
    if open > 0 {
        let line = format!("share {slot}: {open} files were still open");
        say(slot, line.as_bytes());
    }
    let how = served.map_or_else(sys::strerror, |()| "the mount was taken down".to_owned());
    say(slot, format!("share {slot}: {how}").as_bytes());
    served.map_err(|_| Error::Failed)
}
