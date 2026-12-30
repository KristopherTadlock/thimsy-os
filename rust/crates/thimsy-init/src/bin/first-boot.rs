// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! /usr/libexec/thimsy/first-boot, which D60firstboot runs: `thimsy_init::first_boot`.

#![forbid(unsafe_code)]

use std::process::ExitCode;

use thimsy_base::process::{SIGHUP, SIGINT, SIGPIPE, SIGTERM, ignore};
use thimsy_init::Root;
use thimsy_init::first_boot::{Settings, Tools, run};

fn main() -> ExitCode {
    // rcK's TERM to everyone must not cut an sfdisk write in two: a torn primary GPT leaves only the backup
    // (device-safety-1). sfdisk and mkfs inherit the ignored signals; rcK waits for the lock (10 s at most). A tool
    // that ends before it has read its input fails, and does not end this program.
    for signal in [SIGTERM, SIGHUP, SIGINT, SIGPIPE] {
        ignore(signal);
    }
    let root = Root::from_env();
    let settings = match Settings::from_variables(|name| std::env::var(name).ok()) {
        Ok(settings) => settings,
        Err(variable) => {
            let message = format!("{variable} is missing or no value for it: nothing done");
            root.warn("D60firstboot", &message);
            eprintln!("first-boot: {message} (D60firstboot runs this program)");
            return ExitCode::FAILURE;
        }
    };
    let mut tools = Tools::new(&root);
    if run(&root, &settings, &mut tools) {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}
