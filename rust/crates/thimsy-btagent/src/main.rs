// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! thimsy-btagent: the Bluetooth pairing agent (linux/src/thimsy-btagent/README.md; linux/docs/bluetooth.md), and the
//! media player that takes a headphone's or car's buttons to Nano (core/media.rs). D35bluetooth starts it after bluetoothd
//! and stops it first; it runs as root, on the system bus.
//!
//!   thimsy-btagent [--foreground]
//!
//! One thread runs the loop: poll on the bus connection, on a descriptor for SIGTERM, SIGINT and SIGHUP, and on one that
//! the store's watcher thread writes to when one of the agent's keys changes. Nothing is polled on a timer: poll waits for
//! the answers BlueZ owes and the agent's deadlines only. Exit status: 0 on a signal, 1 when the bus or the store can't be
//! opened or the bus goes away.
//!
//! daemon.rs is the agent on the bus, bluez.rs what it asks of BlueZ, dbus.rs libdbus; core.rs decides, without any of them.

#![deny(unsafe_code)]

mod bluez;
mod core;
mod daemon;
#[allow(unsafe_code)]
mod dbus;
mod introspection;
#[cfg(test)]
mod tests;

use std::fs::File;
use std::io::{Read, Write};
use std::os::fd::{AsRawFd, OwnedFd};
use std::os::unix::ffi::OsStrExt;
use std::process::ExitCode;
use std::rc::Rc;
use std::sync::Arc;

use thimsy_base::config::{ConfigStore, Observer, Roots};
use thimsy_base::process::{self, SIGHUP, SIGINT, SIGPIPE, SIGTERM, SignalSet};
use thimsy_base::show;
use thimsy_base::sys::{self, POLLIN, PollFd};

use crate::core::media::{self, read_meta_file};
use crate::core::{Ms, World, agent};
use crate::daemon::Daemon;
use crate::dbus::Connection;

fn say(line: &str) {
    let _ = std::io::stderr().write_all(format!("thimsy-btagent: {line}\n").as_bytes());
}

struct Store(ConfigStore);

impl World for Store {
    fn get(&self, key: &str) -> Vec<u8> {
        self.0.get(key.as_bytes()).unwrap_or_default()
    }

    fn set(&self, key: &str, value: &[u8]) {
        if let Err(why) = self.0.set(key.as_bytes(), value) {
            say(&format!("could not set {key}: {why}"));
        }
    }

    fn now(&self) -> Ms {
        sys::monotonic_ms()
    }

    fn log(&self, line: &str) {
        say(line);
    }
}

/// The error is why the program can not start.
fn run() -> Result<ExitCode, String> {
    process::ignore(SIGPIPE);
    let signals = SignalSet::new(&[SIGTERM, SIGINT, SIGHUP]);
    // Blocked before the store's watcher thread starts, so only the descriptor sees them.
    signals.block();
    let no_fd = |e| {
        format!(
            "signalfd or eventfd failed: {}",
            sys::strerror(sys::code(&e))
        )
    };
    let signals = signals.descriptor().map_err(no_fd)?;
    let changed = Arc::new(File::from(sys::event_fd().map_err(no_fd)?));

    let store = ConfigStore::open(&Roots::from_env())
        .map_err(|why| format!("cannot open the store: {}", show(&why)))?;
    // The watcher thread only wakes the loop; the loop reads the keys.
    let waker = changed.clone();
    let wake: Observer = Arc::new(move |_, _| {
        let _ = (&*waker).write_all(&1u64.to_ne_bytes());
    });
    for key in agent::WATCHED.iter().chain(&media::WATCHED) {
        store.add_observer(key.as_bytes(), wake.clone());
    }
    if !store.start_watching() {
        return Err("cannot watch the store".into());
    }

    let connection =
        Connection::open().map_err(|why| format!("cannot connect to the system bus: {why}"))?;
    let store = Rc::new(Store(store));
    // Root reads a name in user nano's folder: read_meta_file never waits on it, reads only a regular file and follows no
    // link nano can have made on the way.
    let read = |path: &str| read_meta_file(path.as_bytes()).ok();
    let mut daemon = Daemon::new(connection, store.clone(), Box::new(read));
    daemon.start()?;
    let ended = turns(&mut daemon, &signals, &changed);
    daemon.stop();
    store.0.stop_watching();
    Ok(ended)
}

/// The main loop, until a signal ends it or the bus is gone.
fn turns(daemon: &mut Daemon, signals: &OwnedFd, changed: &File) -> ExitCode {
    let wait_for = |fd| PollFd {
        fd,
        events: POLLIN,
        revents: 0,
    };
    loop {
        let mut fds = [
            wait_for(signals.as_raw_fd()),
            wait_for(changed.as_raw_fd()),
            daemon.poll_fd(),
        ];
        if let Err(e) = sys::poll_fds(&mut fds, daemon.wait()) {
            say(&format!("poll failed: {}", sys::strerror(sys::code(&e))));
            return ExitCode::FAILURE;
        }
        let [signal, key, bus] = fds;
        if signal.revents & POLLIN != 0
            && let Some(number) = process::read_signal(signals)
        {
            say(&format!("stopping (signal {number})"));
            return ExitCode::SUCCESS;
        }
        if key.revents & POLLIN != 0 {
            let _ = (&*changed).read(&mut [0; 8]);
            daemon.keys_changed();
        }
        daemon.turn(&bus);
        if !daemon.is_connected() {
            say("lost the system bus");
            return ExitCode::FAILURE;
        }
    }
}

fn main() -> ExitCode {
    sys::default_sigpipe();
    let mut args = std::env::args_os();
    let name = args.next().unwrap_or_default();
    // It never forks; --foreground is accepted for scripts.
    if args.any(|arg| arg != "--foreground") {
        let usage = [b"usage: ", name.as_bytes(), b" [--foreground]\n"].concat();
        let _ = std::io::stderr().write_all(&usage);
        return ExitCode::from(2);
    }
    run().unwrap_or_else(|why| {
        say(&why);
        ExitCode::FAILURE
    })
}
