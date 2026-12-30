// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The program: one epoll loop over signals (signalfd), the config store's run directory (inotify), kernel uevents, the
//! input nodes and pidfds, feeding the cores and running what they return. linux/docs/session.md describes the
//! behaviour and the files.
//!
//! Each file in session/ has a subject's part of [`Session`]. A module calls back into the session ([`Services`]) while
//! the session calls it, so every method takes `&self`, and no borrow of a field is held across a call into the
//! modules' host, nor into anything that may come to one.
//!
//! A panic in a module, or in what the session does for it, is logged by the host and the session goes on. Any other
//! ends the program with its message, and init starts it again.

mod children;
mod event_loop;
mod inputs;
mod keys;
mod levels;
mod nano;
mod programs;
mod requests;
mod shutdown;
mod sleep;
mod start;
mod volumes;
mod watches;

use std::cell::{Cell, RefCell};
use std::collections::BTreeMap;
use std::fs::{File, OpenOptions};
use std::io::Write;
use std::os::fd::{OwnedFd, RawFd};
use std::os::unix::fs::OpenOptionsExt;
use std::sync::{Arc, OnceLock};

use thimsy_base::atomic_file::{self, WriteError, WriteOptions};
use thimsy_base::config::ConfigStore;
use thimsy_base::json::Value;
use thimsy_base::poll::Epoll;
use thimsy_base::sys::{code, monotonic_ms, strerror};
use thimsy_base::{path, show};

use self::children::Child;
use self::event_loop::Source;
use self::inputs::Inputs;
use self::keys::Keys;
use self::levels::Levels;
use self::nano::Nano;
use self::requests::Asked;
use self::shutdown::Shutdown;
use self::sleep::Sleep;
use self::start::Facts;
use self::volumes::Volumes;
use self::watches::Watches;
use crate::core::Ms;
use crate::core::host::ModuleHost;
use crate::core::module::{Env, ExitFn, GameInfo, Jail, Request, Services, SpawnSpec};
use crate::core::requests::{done_value, parse_request};
use crate::core::supervisor::Supervisor;
use crate::io::sys;
use crate::io::sysfs::{Sysfs, text};

const RUN_DIR: &str = "/run/thimsy";
const PROPS_DIR: &str = "/run/thimsy/props";
const STATE_DIR: &str = "/run/thimsy/session";
const LOG_DIR: &str = "/run/thimsy/log";
/// What the small tools say
const TOOLS_LOG: &str = "/run/thimsy/log/session-tools.log";

const KEY_POWER_STATE: &str = thimsy_base::padd::POWER_STATE_KEY;

#[derive(Clone, Debug)]
pub struct Options {
    /// Before every path; empty on a device
    pub root: Vec<u8>,
    /// FIFOs for uevents and keys, mount(8) programs, no namespace
    pub fake_hw: bool,
    /// Programs here replace the system's, by their last name
    pub tool_dir: Vec<u8>,
    pub nano: Vec<u8>,
    pub scrape: Vec<u8>,
    pub padd: Vec<u8>,
    /// Also log to stderr
    pub verbose: bool,
}

impl Default for Options {
    fn default() -> Self {
        Self {
            root: Vec::new(),
            fake_hw: false,
            tool_dir: Vec::new(),
            nano: b"/usr/bin/thimsy-nano".into(),
            scrape: b"/usr/bin/thimsy-nano-scrape".into(),
            padd: b"/usr/bin/thimsy-padd".into(),
            verbose: false,
        }
    }
}

impl Options {
    /// A program's path: the tool directory's copy when there is one, else under the root.
    fn tool(&self, name_or_path: &[u8]) -> Vec<u8> {
        if !self.tool_dir.is_empty() {
            let tool = text([&self.tool_dir, b"/", last_name(name_or_path)]);
            if sys::may(&tool, sys::X_OK) {
                return tool;
            }
        }
        if name_or_path.starts_with(b"/") {
            return text([&self.root, name_or_path]);
        }
        name_or_path.to_vec()
    }

    /// What every child gets.
    fn child_env(&self) -> Vec<Vec<u8>> {
        [
            (&b"THIMSY_ROOT="[..], &self.root),
            (b"THIMSY_TOOLDIR=", &self.tool_dir),
        ]
        .into_iter()
        .filter(|(_, value)| !value.is_empty())
        .map(|(name, value)| text([name, value]))
        .collect()
    }
}

/// What follows a path's last slash.
fn last_name(path: &[u8]) -> &[u8] {
    path.rsplit(|c| *c == b'/').next().unwrap_or_default()
}

fn remove_file(name: &[u8]) {
    let _ = std::fs::remove_file(path(name));
}

/// session.log, and stderr with --verbose. The lines before the log's folder is made reach stderr alone.
#[derive(Clone)]
struct Log {
    file: Arc<OnceLock<File>>,
    verbose: bool,
    /// Before /dev/kmsg
    root: Arc<[u8]>,
}

impl Log {
    fn new(options: &Options) -> Self {
        Self {
            file: Arc::default(),
            verbose: options.verbose,
            root: options.root[..].into(),
        }
    }

    fn open(&self, name: &[u8]) {
        let file = OpenOptions::new()
            .append(true)
            .create(true)
            .mode(0o644)
            .open(path(name));
        if let Ok(file) = file {
            let _ = self.file.set(file);
        }
    }

    fn line(&self, message: &str) {
        let now = monotonic_ms();
        let line = format!("{}.{:03} {message}\n", now / 1000, now % 1000);
        if let Some(mut file) = self.file.get() {
            let _ = file.write(line.as_bytes());
        }
        if self.verbose {
            let _ = std::io::stderr().write(line.as_bytes());
        }
    }

    /// The kernel's log too.
    fn kernel(&self, message: &str) {
        self.line(message);
        let kmsg = OpenOptions::new()
            .append(true)
            .open(path(&text([&self.root, b"/dev/kmsg"])));
        if let Ok(mut kmsg) = kmsg {
            let _ = kmsg.write(format!("thimsy-session: {message}\n").as_bytes());
        }
    }
}

pub struct Session {
    /// First: the modules go before what they use.
    modules: ModuleHost,
    options: Options,
    log: Log,
    sysfs: Sysfs,
    store: ConfigStore,
    facts: Facts,

    poll: Epoll,
    signals: OwnedFd,
    /// What the loop waits for, by descriptor
    sources: RefCell<BTreeMap<RawFd, Source>>,
    watches: Watches,
    children: RefCell<BTreeMap<i32, Child>>,
    quit: Cell<bool>,

    supervisor: RefCell<Supervisor>,
    nano: Nano,
    inputs: Inputs,
    keys: Keys,
    levels: Levels,
    volumes: Volumes,
    asked: Asked,
    sleep: Sleep,
    shutdown: Shutdown,
}

/// Runs until SIGTERM, SIGINT or SIGHUP. The program's exit status.
pub fn run(options: Options) -> i32 {
    // What it uses stays in memory, so a key, a sleep or a full memory never waits for compressed memory or the card
    // (DECISIONS.md CU-MEMORY). Nothing is read in for it. Its children do not inherit it.
    if !options.fake_hw {
        sys::lock_memory_as_used();
    }
    match Session::start(options) {
        Some(session) => session.run(),
        None => 1,
    }
}

impl Session {
    fn log(&self, message: impl AsRef<str>) {
        self.log.line(message.as_ref());
    }

    fn kmsg(&self, message: impl AsRef<str>) {
        self.log.kernel(message.as_ref());
    }

    fn path(&self, absolute: impl AsRef<[u8]>) -> Vec<u8> {
        self.sysfs.path(absolute)
    }

    /// A key's value; empty when it is unset.
    fn get(&self, key: &str) -> Vec<u8> {
        self.store.get(key.as_bytes()).unwrap_or_default()
    }

    fn is(&self, key: &str, value: &str) -> bool {
        self.get(key) == value.as_bytes()
    }

    fn set(&self, key: &str, value: impl AsRef<[u8]>) {
        let _ = self.store.set(key.as_bytes(), value.as_ref());
    }

    /// A file on the run tmpfs, in one step.
    fn write_run_file(&self, name: &str, text: impl AsRef<[u8]>) -> Result<(), WriteError> {
        let options = WriteOptions {
            durable: false,
            ..WriteOptions::default()
        };
        atomic_file::write(&self.path(name), text.as_ref(), &options)
    }
}

/// The session is also what its modules see of it.
impl Services for Session {
    fn store(&self) -> &ConfigStore {
        &self.store
    }

    fn now(&self) -> Ms {
        monotonic_ms()
    }

    fn sysfs(&self) -> &Sysfs {
        &self.sysfs
    }

    fn fake_hw(&self) -> bool {
        self.options.fake_hw
    }

    fn device(&self) -> &Value {
        &self.facts.device
    }

    fn family(&self) -> &str {
        &self.facts.family
    }

    fn tool(&self, name_or_path: &str) -> Vec<u8> {
        self.options.tool(name_or_path.as_bytes())
    }

    fn spawn(&self, mut spec: SpawnSpec, on_exit: Option<ExitFn>) -> Option<i32> {
        if spec.argv.is_empty() {
            self.log("a module asked to start nothing");
            return None;
        }
        if spec.log_file.is_empty() {
            spec.log_file = self.path(TOOLS_LOG);
        }
        self.spawn_child(spec, Child::Module(on_exit))
    }

    fn log(&self, message: &str) {
        self.log.line(message);
    }

    fn kmsg(&self, message: &str) {
        self.log.kernel(message);
    }

    fn request(&self, body: &[u8]) {
        let read = parse_request(body, Some(&self.modules.verbs()));
        match read {
            Ok(request) => self.carry_out(Request {
                unanswered: true,
                ..request
            }),
            Err(why) => self.log(format!(
                "a module's request '{}' refused: {why}",
                show(body)
            )),
        }
    }

    fn answer(&self, request: &Request, result: &str) {
        if !request.unanswered {
            self.set(requests::KEY_DONE, done_value(request, result));
        }
    }

    fn game_pgid(&self) -> i32 {
        self.game_group().unwrap_or(0)
    }

    fn nano_running(&self) -> bool {
        self.supervisor.borrow().nano_running()
    }

    fn doze_reasons_changed(&self) {
        self.look_at_doze_later();
    }

    fn game_environment(&self, game: &GameInfo) -> Env {
        self.environment_of_game(game)
    }

    fn gpu_environment(&self) -> Vec<Vec<u8>> {
        self.facts.gpu_env.clone()
    }

    fn hold_nano_for_launch(&self) -> Result<(), String> {
        self.hold_nano()
    }

    fn cancel_launch(&self) {
        self.supervisor.borrow_mut().cancel_launch();
    }

    fn kill_nano(&self) -> bool {
        self.kill_held_nano()
    }

    fn launch_ended(&self) {
        self.clear_app_state("the launch ended");
        self.supervise(|s| s.launch_ended(monotonic_ms()));
    }

    fn watch_fd(&self, fd: RawFd, priority_only: bool) -> bool {
        if fd < 0 {
            return false;
        }
        match self.wait_for(fd, Source::Module, priority_only) {
            Ok(()) => true,
            Err(e) => {
                let why = strerror(code(&e));
                self.log(format!("cannot watch a module's descriptor {fd}: {why}"));
                false
            }
        }
    }

    fn unwatch_fd(&self, fd: RawFd) {
        self.wait_no_more(fd);
    }

    /// Nano's jail (core/nano_jail.rs): before the session forked them, Nano did, and they inherited its namespace.
    /// Fake hardware applies none, as for Nano.
    fn launch_jail(&self) -> Jail {
        if self.options.fake_hw {
            return Jail::default();
        }
        let mask = self.jail_plan();
        let dirs = self.jail_dirs(&mask);
        (mask, dirs.iter().map(|dir| (*dir).into()).collect())
    }

    fn give_nano_log(&self, name: &str) -> bool {
        nano::give_log(&self.options, &self.log, name);
        true
    }

    fn port_runs(&self, on: bool) {
        self.inputs.nodes.borrow_mut().set_port_runs(on);
        self.update_input_nodes(false);
    }

    fn wake_screen(&self, why: &str) {
        self.wake_from_doze_for(why);
    }

    fn keep_screen_off(&self, why: &str) {
        self.keep_wake_dark(why);
    }

    fn screen_kept_off(&self) -> bool {
        self.sleep.is_dark()
    }

    fn power_pressed(&self) -> bool {
        self.power_pressed_while_dark()
    }
}
