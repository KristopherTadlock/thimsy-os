// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! /usr/libexec/thimsy/ssh-gate: `thimsy_init::ssh_gate`.

#![forbid(unsafe_code)]

use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;

use thimsy_init::Root;
use thimsy_init::ssh_gate::{self, Connection};

fn main() -> ExitCode {
    thimsy_base::sys::default_sigpipe();
    let program: Vec<_> = std::env::args_os()
        .skip(1)
        .map(OsStringExt::into_vec)
        .collect();
    let variable = |name: &str| std::env::var_os(name).unwrap_or_default().into_vec();
    let connection = Connection::from_variables(variable);
    ssh_gate::run(&Root::from_env(), &program, &connection).into()
}
