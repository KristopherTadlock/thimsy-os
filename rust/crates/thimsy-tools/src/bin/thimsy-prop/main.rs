// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-prop: the config store from the shell.
//!
//!   thimsy-prop get KEY [DEFAULT]       print the value (or DEFAULT, or an empty line)
//!   thimsy-prop set KEY VALUE           store a value ("" removes it); exit 1 if refused
//!   thimsy-prop list [PREFIX]           print key=value lines, sorted; secrets print <redacted>
//!   thimsy-prop watch [--once] [--timeout MS] [PATTERN...]
//!                                       print key=value for each change (PATTERN: a key, or a prefix ending in '.'
//!                                       or '*'); --timeout exits 1 if nothing changed in time
//!   thimsy-prop boot [--device FILE] [--install FILE] [--build FILE] [--defaults FILE]
//!                                       write ro.* and seal them, then store the defaults (boot.rs). Exit 0, 2 when
//!                                       sealed with warnings, 1 when it failed or already ran this boot
//!
//! The store's roots come from THIMSY_PERSIST_FILE and THIMSY_RUN_DIR when set. boot reads the unit's serial from
//! THIMSY_SERIAL_DT (default /proc/device-tree/serial-number) and THIMSY_NVMEM_DIR (default /sys/bus/nvmem/devices)
//! when set.

#![forbid(unsafe_code)]

mod boot;
mod device;

use std::io::Write;
use std::os::unix::ffi::OsStringExt;
use std::process::ExitCode;
use std::sync::{Arc, Condvar, Mutex};
use std::time::Duration;

use thimsy_base::config::{ConfigStore, Roots, escape_value, redact_value};
use thimsy_base::{number, show, sys, until_nul};

const USAGE: &str = "usage: thimsy-prop get KEY [DEFAULT]
       thimsy-prop set KEY VALUE
       thimsy-prop list [PREFIX]
       thimsy-prop watch [--once] [--timeout MS] [PATTERN...]
       thimsy-prop boot [--device FILE] [--install FILE] [--build FILE] [--defaults FILE]
";

fn usage() -> u8 {
    eprint!("{USAGE}");
    64
}

/// What a command prints. A reader that went away ends the program by SIGPIPE; a full disk is not looked at.
fn print(bytes: &[u8]) {
    let mut out = std::io::stdout().lock();
    let _ = out.write_all(bytes).and_then(|()| out.flush());
}

fn print_line(key: &[u8], value: &[u8]) {
    print(&[key, b"=", &escape_value(redact_value(key, value)), b"\n"].concat());
}

fn open_store() -> Option<ConfigStore> {
    ConfigStore::open(&Roots::from_env())
        .inspect_err(|why| eprintln!("thimsy-prop: can't open the config store: {}", show(why)))
        .ok()
}

fn get(args: &[Vec<u8>]) -> u8 {
    let (key, default) = match args {
        [key] => (key, &b""[..]),
        [key, default] => (key, &default[..]),
        _ => return usage(),
    };
    let Some(store) = open_store() else { return 1 };
    let value = store.get(key).unwrap_or_else(|| default.to_vec());
    print(&[until_nul(&value), b"\n"].concat());
    0
}

fn set(args: &[Vec<u8>]) -> u8 {
    let [key, value] = args else { return usage() };
    let Some(store) = open_store() else { return 1 };
    match store.set(key, value) {
        Ok(()) => 0,
        Err(why) => {
            eprintln!("thimsy-prop: can't set {}: {why}", show(key));
            1
        }
    }
}

fn list(args: &[Vec<u8>]) -> u8 {
    let prefix = match args {
        [] => &b""[..],
        [prefix] => prefix,
        _ => return usage(),
    };
    let Some(store) = open_store() else { return 1 };
    for (key, value) in store.list(prefix) {
        print_line(&key, &value);
    }
    0
}

fn watch(args: &[Vec<u8>]) -> u8 {
    let mut once = false;
    let mut timeout = None;
    let mut patterns: Vec<&[u8]> = Vec::new();
    let mut args = args.iter();
    while let Some(arg) = args.next() {
        match &arg[..] {
            b"--once" => once = true,
            b"--timeout" if args.len() > 0 => {
                let ms = args.next().and_then(|text| number::long(text));
                match ms.and_then(|ms| u64::try_from(ms).ok()) {
                    Some(ms) => timeout = Some(Duration::from_millis(ms)),
                    None => return usage(),
                }
            }
            [b'-', ..] => return usage(),
            pattern => patterns.push(pattern),
        }
    }
    if patterns.is_empty() {
        patterns.push(b"");
    }
    let Some(store) = open_store() else { return 1 };
    let seen = Arc::new((Mutex::new(0u32), Condvar::new()));
    for pattern in patterns {
        let seen = Arc::clone(&seen);
        store.add_observer(
            pattern,
            Arc::new(move |key, value| {
                let mut count = seen.0.lock().unwrap();
                if once && *count > 0 {
                    return;
                }
                print_line(key, value);
                *count = count.saturating_add(1);
                seen.1.notify_all();
            }),
        );
    }
    if !store.start_watching() {
        eprintln!("thimsy-prop: can't watch the store (inotify)");
        return 1;
    }
    // Ready: a script can start the writer after this line on stderr.
    eprintln!("thimsy-prop: watching");
    let waiting = |count: &mut u32| !(once && *count > 0);
    let count = seen.0.lock().unwrap();
    let count = match timeout {
        Some(t) => seen.1.wait_timeout_while(count, t, waiting).unwrap().0,
        None => seen.1.wait_while(count, waiting).unwrap(),
    };
    let result = u8::from(*count == 0);
    drop(count);
    store.stop_watching();
    result
}

fn main() -> ExitCode {
    sys::default_sigpipe();
    let args: Vec<Vec<u8>> = std::env::args_os()
        .skip(1)
        .map(OsStringExt::into_vec)
        .collect();
    let Some((command, args)) = args.split_first() else {
        return usage().into();
    };
    match &command[..] {
        b"get" => get(args),
        b"set" => set(args),
        b"list" => list(args),
        b"watch" => watch(args),
        b"boot" => boot::run(args),
        b"-h" | b"--help" | b"help" => {
            print(USAGE.as_bytes());
            0
        }
        _ => usage(),
    }
    .into()
}
