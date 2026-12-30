// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! /usr/sbin/thimsy-ssh-passwd: `thimsy_init::ssh_passwd`.

#![forbid(unsafe_code)]

use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;

fn main() -> ExitCode {
    thimsy_base::sys::default_sigpipe();
    let args: Vec<_> = std::env::args_os()
        .skip(1)
        .map(OsStringExt::into_vec)
        .collect();
    thimsy_init::ssh_passwd::run(&thimsy_init::Root::from_env(), &args).into()
}
