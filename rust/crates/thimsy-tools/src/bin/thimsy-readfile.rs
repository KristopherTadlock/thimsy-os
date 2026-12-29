// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-readfile: root's scripts read a name that Nano's user may have made or replaced.
//!
//!   thimsy-readfile [--max BYTES] FILE
//!
//! Writes FILE's bytes to standard output and exits 0 when FILE is a regular file under that very name of at most
//! BYTES bytes (default 1 MiB). Exits 1, writing nothing to standard output, when it is missing, a link (not
//! followed), a FIFO, a device or a folder (none is waited on), bigger than BYTES, or cannot be read; the reason goes
//! to standard error, except for a missing file. Exits 64 on a usage error.
//!
//! The shell cannot open a name without following a link or without waiting on a FIFO: "test -f" and then "<" leave
//! a moment in which the name can be changed, and a FIFO put there holds the script until something writes to it
//! (review round 2, what CU-REVIEW-26 and -28 left). This opens as thimsy_base's read_regular does, in one step, and
//! reads the whole file before writing any of it, so a reader never sees part of a file that was refused.

#![forbid(unsafe_code)]

use std::io::Write;
use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;

use thimsy_base::{atomic_file, number, show, sys};

const DEFAULT_MAX: u64 = 1 << 20;

fn usage() -> ExitCode {
    eprintln!("usage: thimsy-readfile [--max BYTES] FILE");
    ExitCode::from(64)
}

fn main() -> ExitCode {
    sys::default_sigpipe();
    let args: Vec<Vec<u8>> = std::env::args_os()
        .skip(1)
        .map(OsStringExt::into_vec)
        .collect();
    let mut rest = &args[..];
    let mut max = DEFAULT_MAX;
    if let [first, after @ ..] = rest
        && first == b"--max"
    {
        let [text, after @ ..] = after else {
            return usage();
        };
        max = match number::unsigned_long(text) {
            Some((n, b"")) if !text.is_empty() && !text.starts_with(b"-") => n,
            _ => return usage(),
        };
        rest = after;
    }
    let [path] = rest else {
        return usage();
    };
    if path.is_empty() {
        return usage();
    }
    match atomic_file::read_regular(path, max) {
        Ok(data) => {
            let mut out = std::io::stdout().lock();
            match out.write_all(&data).and_then(|()| out.flush()) {
                Ok(()) => ExitCode::SUCCESS,
                Err(_) => ExitCode::FAILURE,
            }
        }
        Err(e) => {
            let path = show(path);
            match sys::code(&e) {
                sys::ENOENT => {}
                sys::ELOOP => eprintln!("thimsy-readfile: {path} is a link: not followed"),
                sys::EINVAL => eprintln!("thimsy-readfile: {path} is not a regular file"),
                sys::EFBIG => eprintln!("thimsy-readfile: {path} is over {max} bytes"),
                code => eprintln!("thimsy-readfile: {path}: {}", sys::strerror(code)),
            }
            ExitCode::FAILURE
        }
    }
}
