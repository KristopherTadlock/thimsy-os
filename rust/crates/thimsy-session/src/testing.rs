// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What the tests share: a folder that goes with its test, and the session's side for the modules' tests, faked. That
//! one is over a temporary root (its sysfs, its store, the device.json a test gives), with a clock the test moves and
//! records of what the modules started, asked for and answered. A [`Rig`] runs modules through a real ModuleHost, as
//! the session does.

use std::cell::{Cell, OnceCell, Ref, RefCell};
use std::collections::BTreeSet;
use std::ops::Deref;
use std::os::fd::RawFd;
use std::rc::{Rc, Weak};
use std::time::{Duration, Instant};

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::config::{ConfigStore, Roots};
use thimsy_base::json::{self, Value};
use thimsy_base::process::Status;
use thimsy_base::uevent::Uevent;

use crate::core::bytes::parent;
use crate::core::host::ModuleHost;
use crate::core::module::{
    Context, Env, ExitFn, GameInfo, Module, Request, Services, SleepPhase, SpawnSpec,
};
use crate::core::requests::{Verb, done_value, parse_request};
use crate::core::{Ms, NEVER};
use crate::io::sysfs::Sysfs;

pub mod programs;

/// A folder that is removed when it is dropped.
pub struct TempDir(Vec<u8>);

impl Default for TempDir {
    fn default() -> Self {
        static COUNT: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0);
        let number = COUNT.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        let name = format!("thimsy-session-test-{}-{number}", std::process::id());
        let path = std::env::temp_dir().join(name);
        let _ = std::fs::remove_dir_all(&path);
        std::fs::create_dir_all(&path).expect("a folder for a test");
        Self(path.into_os_string().into_encoded_bytes())
    }
}

impl TempDir {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn path(&self) -> &[u8] {
        &self.0
    }

    /// The folder's path with something after it.
    pub fn at(&self, name: impl AsRef<[u8]>) -> Vec<u8> {
        [&self.0, name.as_ref()].concat()
    }

    /// Writes a file under it, its folders made.
    pub fn write(&self, name: &str, text: impl AsRef<[u8]>) {
        write(&self.at(name), text.as_ref());
    }

    /// A file's bytes; empty when it cannot be read.
    pub fn read(&self, name: &str) -> Vec<u8> {
        atomic_file::read(&self.at(name)).unwrap_or_default()
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(thimsy_base::path(&self.0));
    }
}

/// Whether `closed` comes true within a second. What a test has closed is open a moment longer in a child that another
/// test forks just then, which has a copy of every descriptor until its exec.
pub fn closed_soon(mut closed: impl FnMut() -> bool) -> bool {
    let deadline = Instant::now() + Duration::from_secs(1);
    while !closed() {
        if Instant::now() >= deadline {
            return false;
        }
        std::thread::sleep(Duration::from_millis(2));
    }
    true
}

fn write(path: &[u8], text: &[u8]) {
    atomic_file::make_dirs(parent(path), 0o755).expect("a file's folders");
    let options = WriteOptions {
        durable: false,
        ..WriteOptions::default()
    };
    atomic_file::write(path, text, &options).expect("a file for a test");
}

/// Runs `f` while every file that is about to be written under `folder` is told to `hook` (by its temporary name,
/// before the rename). There is one such hook in a process, so tests with one wait for each other.
pub fn with_write_hook<R>(
    folder: &TempDir,
    hook: impl Fn(&[u8]) + Send + Sync + 'static,
    f: impl FnOnce() -> R,
) -> R {
    static ONE: std::sync::Mutex<()> = std::sync::Mutex::new(());
    let one = ONE.lock().unwrap_or_else(|failed| failed.into_inner());
    let folder = folder.at("/");
    atomic_file::set_test_hook(Some(std::sync::Arc::new(move |temp: &[u8]| {
        if temp.starts_with(&folder) {
            hook(temp);
        }
    })));
    let result = f();
    atomic_file::set_test_hook(None);
    drop(one);
    result
}

/// Bytes as text, for comparisons.
pub fn text(bytes: impl AsRef<[u8]>) -> String {
    String::from_utf8_lossy(bytes.as_ref()).into_owned()
}

/// Text in lowercase hex, as Nano stores a share's password.
pub fn hex(text: &str) -> String {
    text.bytes().map(|c| format!("{c:02x}")).collect()
}

/// A uevent with an action and a subsystem, and more "KEY=VALUE" entries.
pub fn uevent(action: &str, subsystem: &str, more: &[&str]) -> Uevent {
    let mut message =
        format!("{action}@/devices/fake/x\0ACTION={action}\0DEVPATH=/devices/fake/x\0");
    message += &format!("SUBSYSTEM={subsystem}\0");
    for entry in more {
        message += &format!("{entry}\0");
    }
    thimsy_base::uevent::parse(message.as_bytes()).expect("a uevent")
}

struct Started {
    spec: SpawnSpec,
    pid: i32,
    on_exit: Option<ExitFn>,
}

/// A look at the session's side by a test.
pub type Look = Box<dyn Fn(&FakeServices)>;

pub struct FakeServices {
    root: TempDir,
    sysfs: Sysfs,
    store: ConfigStore,
    device: Value,
    family: String,
    host: OnceCell<Weak<ModuleHost>>,
    pub clock: Cell<Ms>,
    /// What spawn starts, by pid from `next_pid` on
    started: RefCell<Vec<Started>>,
    pub fail_spawn: Cell<bool>,
    pub next_pid: Cell<i32>,
    /// A module may then open its own kernel sockets.
    pub real_hw: Cell<bool>,
    /// A game's process group while one runs
    pub game_pgid: Cell<i32>,
    /// The descriptors that a module watches
    pub watched: RefCell<BTreeSet<RawFd>>,
    pub logs: RefCell<Vec<String>>,
    pub requests: RefCell<Vec<String>>,
    /// As sys.thimsy.session.done would read
    pub answers: RefCell<Vec<String>>,
    pub doze_changes: Cell<u32>,
    pub wakes: RefCell<Vec<String>>,
    pub kept_off: RefCell<Vec<String>>,
    /// The screen is kept off.
    pub dark: Cell<bool>,
    /// Power was pressed since the sleep began.
    pub pressed: Cell<bool>,
    /// Nano has gone already when a launch wants to hold it.
    pub nano_gone: Cell<bool>,
    /// Why Nano cannot be held for a launch, when it cannot
    pub refuse_hold: Cell<Option<&'static str>>,
    /// How often a launch wanted to hold Nano
    pub holds: Cell<u32>,
    /// Nano is held for a launch.
    pub nano_held: Cell<bool>,
    pub nano_running: Cell<bool>,
    pub launches_ended: Cell<u32>,
    /// Runs as the session starts Nano again at a launch's end
    pub at_launch_end: RefCell<Option<Look>>,
}

impl FakeServices {
    pub fn new(device: &str, family: &str) -> Self {
        let root = TempDir::new();
        let roots = Roots {
            persist_file: root.at("/storage/.config/thimsy/persist.props"),
            run_dir: root.at("/run/thimsy/props"),
        };
        let device = json::parse(device.as_bytes(), Default::default());
        Self {
            sysfs: Sysfs::new(root.path()),
            store: ConfigStore::open(&roots).expect("a store"),
            root,
            device: device.expect("device.json"),
            family: family.to_owned(),
            host: OnceCell::new(),
            clock: Cell::new(10_000),
            started: RefCell::default(),
            fail_spawn: Cell::new(false),
            next_pid: Cell::new(700),
            real_hw: Cell::new(false),
            game_pgid: Cell::new(0),
            watched: RefCell::default(),
            logs: RefCell::default(),
            requests: RefCell::default(),
            answers: RefCell::default(),
            doze_changes: Cell::new(0),
            wakes: RefCell::default(),
            kept_off: RefCell::default(),
            dark: Cell::new(false),
            pressed: Cell::new(false),
            nano_gone: Cell::new(false),
            refuse_hold: Cell::new(None),
            holds: Cell::new(0),
            nano_held: Cell::new(false),
            nano_running: Cell::new(true),
            launches_ended: Cell::new(0),
            at_launch_end: RefCell::default(),
        }
    }

    /// A device's: this computer's own paths, and its kernel. Only for a check in namespaces of its own.
    pub fn of_this_computer() -> Self {
        Self {
            sysfs: Sysfs::default(),
            real_hw: Cell::new(true),
            ..Self::new("{}", "")
        }
    }

    pub fn root(&self) -> &TempDir {
        &self.root
    }

    pub fn write(&self, name: &str, text: impl AsRef<[u8]>) {
        self.root.write(name, text);
    }

    /// A file's text; empty when it cannot be read.
    pub fn read(&self, name: &str) -> String {
        text(self.root.read(name))
    }

    /// Removes a file, or a folder with all that is in it.
    pub fn remove(&self, name: &str) {
        let path = self.root.at(name);
        let path = thimsy_base::path(&path);
        let removed = if path.is_dir() {
            std::fs::remove_dir_all(path)
        } else {
            std::fs::remove_file(path)
        };
        assert!(removed.is_ok(), "{name}");
    }

    pub fn exists(&self, name: &str) -> bool {
        self.sysfs.exists(name)
    }

    /// A store key's value as text; empty when unset.
    pub fn value(&self, key: &str) -> String {
        text(self.store.get(key.as_bytes()).unwrap_or_default())
    }

    /// Sets a key and tells nobody.
    pub fn set(&self, key: &str, value: &str) {
        let set = self.store.set(key.as_bytes(), value.as_bytes());
        assert!(set.is_ok(), "{key}={value}");
    }

    /// A power_supply entry: its type and its attributes.
    pub fn supply(&self, name: &str, kind: &str, attributes: &[(&str, &str)]) {
        for (attribute, value) in [("type", kind)].iter().chain(attributes) {
            let path = format!("/sys/class/power_supply/{name}/{attribute}");
            self.write(&path, format!("{value}\n"));
        }
    }

    pub fn logged(&self, part: &str) -> bool {
        self.logs.borrow().iter().any(|line| line.contains(part))
    }

    /// The programs started so far.
    pub fn spawned(&self) -> Vec<SpawnSpec> {
        self.started
            .borrow()
            .iter()
            .map(|s| s.spec.clone())
            .collect()
    }

    pub fn pids(&self) -> Vec<i32> {
        self.started.borrow().iter().map(|s| s.pid).collect()
    }

    /// `argv[from..]` of every spawn, joined by spaces, for short comparisons ("<hook> perf-max" with 1: "perf-max").
    pub fn spawned_args(&self, from: usize) -> Vec<String> {
        let args = |s: &Started| {
            let argv = s.spec.argv.iter().skip(from);
            argv.map(text).collect::<Vec<_>>().join(" ")
        };
        self.started.borrow().iter().map(args).collect()
    }

    /// Forgets what was started so far (whose ends are told to no one).
    pub fn forget_spawned(&self) {
        self.started.borrow_mut().clear();
    }

    /// The child started n-th (0 first) ends; false when there is none, or its end was told already or is wanted by no
    /// one.
    pub fn end(&self, n: usize, how: Status) -> bool {
        let mut started = self.started.borrow_mut();
        let Some((pid, on_exit)) = started
            .get_mut(n)
            .and_then(|s| Some((s.pid, s.on_exit.take()?)))
        else {
            return false;
        };
        drop(started);
        on_exit(pid, how);
        true
    }

    /// The end of the child started n-th is told as another process's.
    pub fn end_as(&self, n: usize, pid: i32, how: Status) -> bool {
        self.started.borrow_mut()[n].pid = pid;
        self.end(n, how)
    }

    /// It exits with a code.
    pub fn finish(&self, n: usize, code: i32) -> bool {
        self.end(n, Status::Exited(code))
    }

    fn host(&self) -> Option<Rc<ModuleHost>> {
        self.host.get()?.upgrade()
    }
}

impl Services for FakeServices {
    fn store(&self) -> &ConfigStore {
        &self.store
    }

    fn now(&self) -> Ms {
        self.clock.get()
    }

    fn sysfs(&self) -> &Sysfs {
        &self.sysfs
    }

    fn fake_hw(&self) -> bool {
        !self.real_hw.get()
    }

    fn device(&self) -> &Value {
        &self.device
    }

    fn family(&self) -> &str {
        &self.family
    }

    fn tool(&self, name_or_path: &str) -> Vec<u8> {
        format!("/tools/{name_or_path}").into_bytes()
    }

    fn spawn(&self, spec: SpawnSpec, on_exit: Option<ExitFn>) -> Option<i32> {
        if self.fail_spawn.get() {
            return None;
        }
        let pid = self.next_pid.get();
        self.next_pid.set(pid + 1);
        self.started
            .borrow_mut()
            .push(Started { spec, pid, on_exit });
        Some(pid)
    }

    fn log(&self, message: &str) {
        self.logs.borrow_mut().push(message.to_owned());
    }

    fn kmsg(&self, message: &str) {
        self.logs.borrow_mut().push(format!("kmsg {message}"));
    }

    fn request(&self, body: &[u8]) {
        self.requests.borrow_mut().push(text(body));
    }

    fn answer(&self, request: &Request, result: &str) {
        self.answers
            .borrow_mut()
            .push(text(done_value(request, result)));
    }

    fn game_pgid(&self) -> i32 {
        self.game_pgid.get()
    }

    fn nano_running(&self) -> bool {
        self.nano_running.get()
    }

    fn doze_reasons_changed(&self) {
        self.doze_changes.set(self.doze_changes.get() + 1);
    }

    fn game_environment(&self, game: &GameInfo) -> Env {
        let mut env = Env::default();
        if let Some(host) = self.host() {
            host.game_environment(game, &mut env);
        }
        env
    }

    fn hold_nano_for_launch(&self) -> Result<(), String> {
        self.holds.set(self.holds.get() + 1);
        if let Some(why) = self.refuse_hold.get() {
            return Err(why.into());
        }
        self.nano_held.set(true);
        if let Some(host) = self.host().filter(|_| self.nano_gone.get()) {
            host.launch_ready();
        }
        Ok(())
    }

    fn cancel_launch(&self) {
        self.nano_held.set(false);
    }

    fn launch_ended(&self) {
        self.nano_held.set(false);
        self.launches_ended.set(self.launches_ended.get() + 1);
        if let Some(seen) = &*self.at_launch_end.borrow() {
            seen(self);
        }
    }

    fn watch_fd(&self, fd: RawFd, _priority_only: bool) -> bool {
        self.watched.borrow_mut().insert(fd)
    }

    fn unwatch_fd(&self, fd: RawFd) {
        self.watched.borrow_mut().remove(&fd);
    }

    fn wake_screen(&self, why: &str) {
        self.wakes.borrow_mut().push(why.to_owned());
    }

    fn keep_screen_off(&self, why: &str) {
        self.kept_off.borrow_mut().push(why.to_owned());
        self.dark.set(true);
    }

    fn screen_kept_off(&self) -> bool {
        self.dark.get()
    }

    fn power_pressed(&self) -> bool {
        self.pressed.get()
    }
}

/// Modules in a host, on the fake.
pub struct Rig {
    pub services: Rc<FakeServices>,
    pub host: Rc<ModuleHost>,
}

/// So `rig.logged(..)` and the like read as they should.
impl Deref for Rig {
    type Target = FakeServices;

    fn deref(&self) -> &FakeServices {
        &self.services
    }
}

impl Rig {
    pub fn new(modules: Vec<Box<dyn Module>>, services: FakeServices) -> Self {
        let host = Rc::new(ModuleHost::new(modules));
        let _ = services.host.set(Rc::downgrade(&host));
        Self {
            services: Rc::new(services),
            host,
        }
    }

    /// One module, not started, on a device with this device.json.
    pub fn of(module: Box<dyn Module>, device: &str) -> Self {
        Self::new(vec![module], FakeServices::new(device, ""))
    }

    pub fn start(&self) {
        let services: Rc<dyn Services> = Rc::clone(&self.services) as _;
        self.host.start(&services);
    }

    pub fn running(&self, name: &str) -> bool {
        self.host.names().contains(&name)
    }

    /// Reads a request body as Nano would send it ("7:perf:max").
    pub fn parse(&self, body: &str) -> Result<Request, String> {
        let verbs: Ref<_> = self.host.verbs();
        parse_request(body.as_bytes(), Some(&verbs))
    }

    /// The module's answer to it: empty when it answers later, "parse:<error>" when no verb takes it.
    pub fn ask(&self, body: &str) -> String {
        match self.parse(body) {
            Err(why) => format!("parse:{why}"),
            Ok(request) if request.verb != Verb::Module => {
                format!("builtin:{}", request.verb.name())
            }
            Ok(request) => self.host.request(&request).unwrap_or_default(),
        }
    }

    /// Sets a key and tells the host, as the session's watches would.
    pub fn set_key(&self, key: &str, value: &str) {
        self.set(key, value);
        if key.starts_with("persist.") {
            self.host.persist_changed();
        } else {
            self.host.key_changed(key);
        }
    }

    /// Moves the clock at once and runs the timers that came due.
    pub fn advance(&self, by: Ms) {
        self.clock.set(self.clock.get() + by);
        self.host.tick();
    }

    /// Moves the clock from one deadline to the next, each timer run at its own time.
    pub fn pass(&self, time: Ms) {
        let until = self.clock.get() + time;
        loop {
            let next = self.host.next_deadline();
            if next == NEVER || next > until {
                break;
            }
            self.clock.set(next);
            self.host.tick();
        }
        self.clock.set(until);
    }

    /// Runs the modules' steps of one phase, in the order they were declared in.
    pub fn sleep_steps(&self, phase: SleepPhase) {
        for step in self.host.sleep_steps() {
            if step.phase == phase {
                self.host.run_sleep_step(step.hook);
            }
        }
    }
}

/// A module that only gives its handle on the session away.
struct Probe(Rc<RefCell<Option<Context>>>);

impl Module for Probe {
    fn name(&self) -> &'static str {
        "Probe"
    }

    fn start(&mut self, ctx: &Context) -> bool {
        *self.0.borrow_mut() = Some(ctx.clone());
        true
    }
}

/// The handle that a module gets, for what a module's system side does with it.
pub fn context(services: FakeServices) -> (Rig, Context) {
    let given = Rc::<RefCell<Option<Context>>>::default();
    let rig = Rig::new(vec![Box::new(Probe(Rc::clone(&given)))], services);
    rig.start();
    let context = given.take().expect("a module that started");
    (rig, context)
}

impl Drop for Rig {
    fn drop(&mut self) {
        self.host.end_test();
    }
}
