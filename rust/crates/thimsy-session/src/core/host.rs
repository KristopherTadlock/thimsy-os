// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The modules' host: it holds the modules (module.rs) and routes the session's events to them.

use std::cell::{Cell, OnceCell, RefCell};
use std::collections::{BTreeMap, BTreeSet, VecDeque};
use std::os::fd::RawFd;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::rc::{Rc, Weak};

use thimsy_base::uevent::Uevent;

use super::module::{
    AddEnvironment, Closing, Context, Declarations, Env, GameInfo, LaunchFd, Module, Services,
    key_pattern_matches,
};
use super::requests::{Request, VerbTable};
use super::sleep_plan::{ModuleStep, SleepPhase};
use super::{Ms, NEVER};
use crate::io::program_mounts::{MountedPrograms, ProgramDevices};

struct Entry {
    name: &'static str,
    /// Borrowed while the module is in a call.
    module: RefCell<Box<dyn Module>>,
    wants: OnceCell<Declarations>,
    running: Cell<bool>,
}

impl Entry {
    fn wants(&self) -> &Declarations {
        self.wants.get_or_init(Declarations::default)
    }

    fn watches(&self, key: &str) -> bool {
        let mut patterns = self.wants().keys.iter();
        patterns.any(|pattern| key_pattern_matches(pattern, key))
    }
}

struct Hook {
    entry: usize,
    phase: SleepPhase,
    rank: i32,
    id: String,
}

type Work = Box<dyn FnOnce()>;

/// What [`Context`] and the session share. No borrow of a field is held across a call into a module or the session.
pub struct HostInner {
    entries: Vec<Entry>,
    services: RefCell<Option<Weak<dyn Services>>>,
    hooks: RefCell<Vec<Hook>>,
    /// Owner: the index in `entries`
    verbs: RefCell<VerbTable>,
    /// (entry, id) to when
    pub(super) timers: RefCell<BTreeMap<(usize, i32), Ms>>,
    /// A watched key's last value
    pub(super) seen: RefCell<BTreeMap<String, Vec<u8>>>,
    /// A watched descriptor's (entry, id)
    pub(super) fds: RefCell<BTreeMap<RawFd, (usize, i32)>>,
    /// The module that holds Nano for a launch
    pub(super) launch_owner: Cell<Option<usize>>,
    pub(super) stopped: Cell<bool>,
    /// What a module that asks for a game's environment adds itself, by its index
    pub(super) own_environment: RefCell<Option<(usize, AddEnvironment)>>,
    /// How many calls into modules are under way, one in another
    depth: Cell<u32>,
    /// What waits for the last of them to end
    waiting: RefCell<VecDeque<Work>>,
}

/// The modules, for the session.
pub struct ModuleHost(Rc<HostInner>);

fn is_prefix(pattern: &str) -> bool {
    pattern.ends_with(['.', '*'])
}

fn list_prefix(pattern: &str) -> &str {
    pattern.strip_suffix('*').unwrap_or(pattern)
}

/// A pattern that can match a persist.* key: those are seen through the persist file, not the run directory.
fn is_persist(pattern: &str) -> bool {
    pattern.starts_with("persist.")
        || is_prefix(pattern) && "persist.".starts_with(list_prefix(pattern))
}

/// What a panic said.
fn said(panic: &(dyn std::any::Any + Send)) -> &str {
    if let Some(text) = panic.downcast_ref::<String>() {
        text
    } else {
        panic.downcast_ref::<&str>().copied().unwrap_or_default()
    }
}

impl Context {
    /// Does something in this module's name: a panic is logged as the module's, and None. What it left half done is the
    /// module's to live with, as after any error.
    pub(super) fn guard<R>(&self, what: &str, f: impl FnOnce() -> R) -> Option<R> {
        catch_unwind(AssertUnwindSafe(f))
            .inspect_err(|panic| {
                let (name, said) = (&self.name, said(&**panic));
                self.services
                    .log(&format!("{name}: {what} panicked: {said}"));
            })
            .ok()
    }
}

impl HostInner {
    fn services(&self) -> Option<Rc<dyn Services>> {
        self.services.borrow().as_ref()?.upgrade()
    }

    fn log(&self, message: &str) {
        if let Some(services) = self.services() {
            services.log(message);
        }
    }

    fn running(&self, index: usize) -> bool {
        self.entries.get(index).is_some_and(|e| e.running.get())
    }

    /// Calls a running module, and logs a panic. None when it does not run, is in a call already, or panicked.
    pub(super) fn call<R>(
        self: &Rc<Self>,
        index: usize,
        what: &str,
        f: impl FnOnce(&mut dyn Module, &Context) -> R,
    ) -> Option<R> {
        if !self.running(index) {
            return None;
        }
        let entry = &self.entries[index];
        let mut module = entry.module.try_borrow_mut().ok()?;
        let ctx = Context {
            host: Rc::clone(self),
            services: self.services()?,
            index,
            name: entry.name.into(),
        };
        self.depth.set(self.depth.get() + 1);
        let result = ctx.guard(what, || f(&mut **module, &ctx));
        drop(module);
        self.depth.set(self.depth.get() - 1);
        self.run_waiting();
        result
    }

    /// Tells a running module something, now, or once it is no longer in a call. False when it panicked over it.
    fn tell(
        self: &Rc<Self>,
        index: usize,
        what: &'static str,
        f: impl FnOnce(&mut dyn Module, &Context) + 'static,
    ) -> bool {
        if !self.running(index) {
            return false;
        }
        if self.entries[index].module.try_borrow_mut().is_ok() {
            return self.call(index, what, f).is_some();
        }
        let host = Rc::clone(self);
        self.later(Box::new(move || {
            host.call(index, what, f);
        }));
        true
    }

    /// Runs something once no module is in a call: at once when none is.
    pub(super) fn later(&self, work: Work) {
        self.waiting.borrow_mut().push_back(work);
        self.run_waiting();
    }

    fn run_waiting(&self) {
        while self.depth.get() == 0 {
            let Some(work) = self.waiting.borrow_mut().pop_front() else {
                return;
            };
            work();
        }
    }

    fn all(&self) -> std::ops::Range<usize> {
        0..self.entries.len()
    }

    // ---- Launches ----

    pub(super) fn launch_open(self: &Rc<Self>) -> bool {
        self.all()
            .any(|i| self.call(i, "open launch", |m, ctx| m.launch_open(ctx)) == Some(true))
    }

    /// Module::on_launch_ended on each running module, then Nano back.
    pub(super) fn end_launch(self: &Rc<Self>) {
        self.give_back_launch();
        if let Some(services) = self.services() {
            services.launch_ended();
        }
    }

    /// The first half alone. Every module, before Nano (or the next launch) starts: one that took the card's master for
    /// the launch (DUAL-1) gives it back first.
    pub(super) fn give_back_launch(self: &Rc<Self>) {
        for i in self.all() {
            self.tell(i, "launch end", |m, ctx| m.on_launch_ended(ctx));
        }
    }

    fn has_launch_files(self: &Rc<Self>, index: usize, game: &GameInfo) -> bool {
        let ready = self.call(index, "launch files", |m, ctx| {
            m.launch_files_ready(ctx, game)
        });
        ready != Some(false)
    }

    pub(super) fn launch_files_ready(self: &Rc<Self>, game: &GameInfo) -> bool {
        self.all().all(|i| self.has_launch_files(i, game))
    }

    pub(super) fn prepare_launch_files(self: &Rc<Self>, game: &GameInfo) {
        for i in self.all() {
            if self.has_launch_files(i, game) {
                continue;
            }
            // One that panicked answers nothing: the launch goes on with the files as they are.
            let asked = self.call(i, "preparing launch files", |m, ctx| {
                m.prepare_launch_files(ctx, game);
            });
            if asked.is_some() {
                return;
            }
        }
        self.launch_files_done(Ok(()));
    }

    pub(super) fn launch_files_done(self: &Rc<Self>, result: Result<(), String>) {
        // Without an owner the launch was called off meanwhile.
        if let Some(owner) = self.launch_owner.get() {
            self.tell(owner, "launch files done", |m, ctx| {
                m.on_launch_files(ctx, result);
            });
        }
    }

    pub(super) fn launch_screen(self: &Rc<Self>, output: &[u8]) {
        for i in self.all() {
            let output = output.to_vec();
            self.tell(i, "launch screen", move |m, ctx| {
                m.on_launch_screen(ctx, &output)
            });
        }
    }

    pub(super) fn launch_fds(self: &Rc<Self>, game: &GameInfo) -> Vec<LaunchFd> {
        let mut all: Vec<LaunchFd> = Vec::new();
        for i in self.all() {
            let given = self.call(i, "launch descriptors", |m, ctx| m.launch_fds(ctx, game));
            for one in given.unwrap_or_default() {
                if one.fd < 0 {
                    continue;
                }
                if all.iter().any(|other| other.to == one.to) {
                    let name = self.entries[i].name;
                    self.log(&format!(
                        "{name}: a second launch descriptor for one child: not passed on"
                    ));
                    continue;
                }
                all.push(one);
            }
        }
        all
    }

    // ---- The programs on the games drive ----

    pub(super) fn program_trouble(self: &Rc<Self>, argv: &[Vec<u8>]) -> Option<String> {
        self.all().find_map(|i| {
            self.call(i, "programs", |m, ctx| m.program_trouble(ctx, argv))
                .flatten()
        })
    }

    pub(super) fn mount_programs(
        self: &Rc<Self>,
        argv: &[Vec<u8>],
    ) -> Result<Option<MountedPrograms>, String> {
        for i in self.all() {
            let mounted = self.call(i, "mounting programs", |m, ctx| m.mount_programs(ctx, argv));
            if let Some(mounted) = mounted.transpose()?.flatten() {
                return Ok(Some(mounted));
            }
        }
        Ok(None)
    }

    pub(super) fn programs_done(self: &Rc<Self>, programs: &ProgramDevices) -> Option<String> {
        self.all().find_map(|i| {
            self.call(i, "programs done", |m, ctx| m.programs_done(ctx, programs))
                .flatten()
        })
    }

    pub(super) fn cover_drive(self: &Rc<Self>, drive: &[u8], on: bool) {
        for i in self.all() {
            let drive = drive.to_vec();
            self.tell(i, "covers", move |m, ctx| m.cover_drive(ctx, &drive, on));
        }
    }

    // ---- Watched keys ----

    /// Compares a watched key's value with the last one seen, and tells the modules that watch it.
    fn check(self: &Rc<Self>, key: &str, value: &[u8]) {
        {
            let mut seen = self.seen.borrow_mut();
            match seen.get(key) {
                Some(last) if last == value => return,
                // Never seen, and still unset
                None if value.is_empty() => return,
                _ => seen.insert(key.to_owned(), value.to_vec()),
            };
        }
        for i in self.all() {
            if self.entries[i].watches(key) {
                let (key, value) = (key.to_owned(), value.to_vec());
                self.tell(i, "key watch", move |m, ctx| {
                    m.on_key_changed(ctx, &key, &value)
                });
            }
        }
    }
}

/// A store's value; empty when unset.
fn value_of(services: &dyn Services, key: &str) -> Vec<u8> {
    services.store().get(key.as_bytes()).unwrap_or_default()
}

/// The store's keys with a prefix. Every key is plain ASCII (config::is_valid_key).
fn values_of(services: &dyn Services, prefix: &str) -> Vec<(String, Vec<u8>)> {
    let list = services.store().list(prefix.as_bytes());
    let text = |(key, value)| Some((String::from_utf8(key).ok()?, value));
    list.into_iter().filter_map(text).collect()
}

impl ModuleHost {
    /// The modules by name, whatever order they come in.
    pub fn new(mut modules: Vec<Box<dyn Module>>) -> Self {
        modules.sort_by_key(|module| module.name());
        let entry = |module: Box<dyn Module>| Entry {
            name: module.name(),
            module: RefCell::new(module),
            wants: OnceCell::new(),
            running: Cell::new(false),
        };
        Self(Rc::new(HostInner {
            entries: modules.into_iter().map(entry).collect(),
            services: RefCell::new(None),
            hooks: RefCell::default(),
            verbs: RefCell::default(),
            timers: RefCell::default(),
            seen: RefCell::default(),
            fds: RefCell::default(),
            launch_owner: Cell::new(None),
            stopped: Cell::new(false),
            own_environment: RefCell::default(),
            depth: Cell::new(0),
            waiting: RefCell::default(),
        }))
    }

    /// Reads the modules' declarations (a second module of one name is left out), claims their verbs (a refused one is
    /// logged; the module still runs), notes the current value of every watched key, then starts each.
    pub fn start(&self, services: &Rc<dyn Services>) {
        let host = &self.0;
        *host.services.borrow_mut() = Some(Rc::downgrade(services));
        host.stopped.set(false);
        let mut names = BTreeSet::new();
        for (i, entry) in host.entries.iter().enumerate() {
            if entry.name.is_empty() || !names.insert(entry.name) {
                let why = if entry.name.is_empty() {
                    "it has no name"
                } else {
                    "a second module has that name"
                };
                services.log(&format!("module '{}' left out: {why}", entry.name));
                continue;
            }
            entry.running.set(true);
            let mut wants = Declarations::default();
            let declared = host.call(i, "declare", |module, _| module.declare(&mut wants));
            if declared.is_none() {
                entry.running.set(false);
                services.log(&format!(
                    "{}: left out (its declarations failed)",
                    entry.name
                ));
                continue;
            }
            self.note(&**services, i, &wants);
            let _ = entry.wants.set(wants);
        }
        for (i, entry) in host.entries.iter().enumerate() {
            if !entry.running.get() {
                continue;
            }
            if host.call(i, "start", |module, ctx| module.start(ctx)) == Some(true) {
                services.log(&format!("{}: started", entry.name));
                continue;
            }
            entry.running.set(false);
            services.log(&format!("{}: not started", entry.name));
            host.timers.borrow_mut().retain(|(of, _), _| *of != i);
        }
    }

    fn note(&self, services: &dyn Services, index: usize, wants: &Declarations) {
        let host = &self.0;
        for prefix in &wants.verbs {
            if let Err(why) = host.verbs.borrow_mut().add(prefix, index) {
                let name = host.entries[index].name;
                services.log(&format!("{name}: verb refused: {why}"));
            }
        }
        for (phase, rank, id) in &wants.sleep_steps {
            host.hooks.borrow_mut().push(Hook {
                entry: index,
                phase: *phase,
                rank: *rank,
                id: id.clone(),
            });
        }
        // The values the module starts from: its first on_key_changed is a real change.
        for pattern in wants.keys.iter().filter(|p| !p.is_empty()) {
            let mut seen = host.seen.borrow_mut();
            if is_prefix(pattern) {
                seen.extend(values_of(services, list_prefix(pattern)));
            } else {
                seen.insert(pattern.clone(), value_of(services, pattern));
            }
        }
    }

    /// Stops the running modules, in reverse order. Their timers go.
    pub fn stop(&self) {
        let host = &self.0;
        if host.stopped.replace(true) {
            return;
        }
        host.timers.borrow_mut().clear();
        for i in host.all().rev() {
            host.call(i, "stop", |module, ctx| module.stop(ctx));
            host.entries[i].running.set(false);
        }
        host.timers.borrow_mut().clear();
        // Descriptors a module left watched: out of the loop (the module owns and closes them).
        let fds = std::mem::take(&mut *host.fds.borrow_mut());
        if let Some(services) = host.services() {
            for fd in fds.keys() {
                services.unwatch_fd(*fd);
            }
        }
        host.launch_owner.set(None);
    }

    fn running(&self) -> impl Iterator<Item = &Entry> {
        self.0.entries.iter().filter(|e| e.running.get())
    }

    /// A look into the running module of type `M`, for its tests.
    #[cfg(test)]
    pub fn look<M: Module, R>(&self, see: impl Fn(&M) -> R) -> R {
        let look = |entry: &Entry| {
            let module = entry.module.borrow();
            (&**module as &dyn std::any::Any)
                .downcast_ref::<M>()
                .map(&see)
        };
        self.running().find_map(look).expect("a module that runs")
    }

    /// The end of a test: stops every module and lets it go. One that kept its [`Context`] would hold the host, and with
    /// it the test's folder, for good.
    #[cfg(test)]
    pub fn end_test(&self) {
        struct Gone;
        impl Module for Gone {
            fn name(&self) -> &'static str {
                ""
            }
        }
        self.stop();
        // A test that failed within a call into a module still has it borrowed.
        if std::thread::panicking() {
            return;
        }
        for entry in &self.0.entries {
            entry.running.set(false);
            drop(entry.module.replace(Box::new(Gone)));
        }
        self.0.waiting.take();
    }

    /// The modules that run, by name.
    pub fn names(&self) -> Vec<&'static str> {
        self.running().map(|e| e.name).collect()
    }

    /// The verbs the modules took, to read a request with.
    pub fn verbs(&self) -> std::cell::Ref<'_, VerbTable> {
        self.0.verbs.borrow()
    }

    /// Every subsystem that a running module declared.
    pub fn subsystems(&self) -> BTreeSet<String> {
        let all = self.running().flat_map(|e| &e.wants().subsystems);
        all.filter(|s| !s.is_empty()).cloned().collect()
    }

    /// Whether a running module watches a persist.* key or prefix.
    pub fn watches_persist_keys(&self) -> bool {
        self.running()
            .flat_map(|e| &e.wants().keys)
            .any(|p| is_persist(p))
    }

    /// A Verb::Module request: the owner's answer, None when it answers later.
    pub fn request(&self, request: &Request) -> Option<String> {
        let Some((i, entry)) = request
            .module
            .and_then(|i| Some((i, self.0.entries.get(i)?)))
        else {
            return Some(format!("error:no module for {}", request.name));
        };
        if !entry.running.get() {
            return Some(format!("error:{} is not running", entry.name));
        }
        let answer = self
            .0
            .call(i, "request", |module, ctx| module.on_request(ctx, request));
        answer.unwrap_or_else(|| Some(format!("error:{} failed", entry.name)))
    }

    pub fn uevent(&self, event: &Uevent) {
        let subsystem = event.get("SUBSYSTEM");
        for (i, entry) in self.0.entries.iter().enumerate() {
            let mut wanted = entry.wants().subsystems.iter();
            if wanted.any(|s| s.as_bytes() == subsystem) {
                self.0
                    .call(i, "uevent", |module, ctx| module.on_uevent(ctx, event));
            }
        }
    }

    /// A key's file in the run directory changed (any key; an unwatched one costs a lookup).
    pub fn key_changed(&self, key: &str) {
        let host = &self.0;
        if host.stopped.get() || !self.running().any(|e| e.watches(key)) {
            return;
        }
        if let Some(services) = host.services() {
            host.check(key, &value_of(&*services, key));
        }
    }

    /// The persist file changed: every watched persist.* key is compared with its last value.
    pub fn persist_changed(&self) {
        let host = &self.0;
        let Some(services) = host.services().filter(|_| !host.stopped.get()) else {
            return;
        };
        let mut now = BTreeMap::new();
        for pattern in self.running().flat_map(|e| &e.wants().keys) {
            if !is_persist(pattern) {
                continue;
            }
            if !is_prefix(pattern) {
                now.insert(pattern.clone(), value_of(&*services, pattern));
                continue;
            }
            let there = values_of(&*services, list_prefix(pattern));
            now.extend(
                there
                    .into_iter()
                    .filter(|(key, _)| key_pattern_matches(pattern, key)),
            );
            // A key removed since it was seen reads "".
            for key in host.seen.borrow().keys() {
                if key_pattern_matches(pattern, key) && !now.contains_key(key) {
                    now.insert(key.clone(), Vec::new());
                }
            }
        }
        for (key, value) in &now {
            host.check(key, value);
        }
    }

    /// Runs the timers that are due, by their time.
    pub fn tick(&self) {
        let host = &self.0;
        let Some(now) = host.services().map(|s| s.now()) else {
            return;
        };
        let timers = host.timers.borrow();
        let mut due: Vec<_> = timers.iter().map(|(of, at)| (*at, *of)).collect();
        drop(timers);
        due.retain(|(at, _)| *at <= now);
        due.sort_unstable();
        for (at, of) in due {
            // Moved or cancelled meanwhile?
            if host.timers.borrow().get(&of) == Some(&at) {
                host.timers.borrow_mut().remove(&of);
                host.call(of.0, "timer", |module, ctx| module.on_timer(ctx, of.1));
            }
        }
    }

    /// The earliest timer, or [`NEVER`].
    pub fn next_deadline(&self) -> Ms {
        self.0
            .timers
            .borrow()
            .values()
            .copied()
            .min()
            .unwrap_or(NEVER)
    }

    pub fn nano_environment(&self, env: &mut Env) {
        for i in self.0.all() {
            self.0.call(i, "Nano's environment", |module, ctx| {
                module.nano_environment(ctx, env);
            });
        }
    }

    pub fn game_environment(&self, game: &GameInfo, env: &mut Env) {
        let own = self.0.own_environment.take();
        for i in self.0.all() {
            match &own {
                Some((index, add)) if *index == i => add(env),
                _ => {
                    self.0.call(i, "game environment", |module, ctx| {
                        module.game_environment(ctx, game, env);
                    });
                }
            }
        }
    }

    /// A watched descriptor is ready. One that nobody watches is ignored: it was unwatched, and maybe closed, earlier
    /// in the same batch.
    pub fn fd_ready(&self, fd: RawFd) {
        let of = self.0.fds.borrow().get(&fd).copied();
        if let Some((i, id)) = of {
            self.0.call(i, "descriptor", |module, ctx| {
                module.on_fd_ready(ctx, fd, id)
            });
        }
    }

    /// Nano has gone for a launch: Module::on_launch_ready of the module that holds it.
    pub fn launch_ready(&self) {
        let host = &self.0;
        let Some(owner) = host.launch_owner.get() else {
            // Nobody holds Nano any more: let it come back.
            host.end_launch();
            return;
        };
        if !host.tell(owner, "launch", |module, ctx| module.on_launch_ready(ctx))
            && host.launch_owner.get() == Some(owner)
        {
            // The module is gone, or panicked before it took the launch over: Nano must not stay held.
            host.launch_owner.set(None);
            host.end_launch();
        }
    }

    /// Module::close_game on each running module in turn, until one takes it.
    pub fn close_game(&self, now: bool) -> Closing {
        let mut closing = Closing::default();
        for i in self.0.all() {
            let one = self
                .0
                .call(i, "close game", |module, ctx| module.close_game(ctx, now));
            let one = one.unwrap_or_default();
            closing.running |= one.running;
            if one.wait > 0 {
                closing.wait = one.wait;
                break;
            }
        }
        closing
    }

    pub fn launch_open(&self) -> bool {
        self.0.launch_open()
    }

    /// The longest wait that a running module asks for.
    pub fn before_shutdown(&self) -> Ms {
        let ask = |i| {
            self.0.call(i, "before a shutdown", |module, ctx| {
                module.before_shutdown(ctx)
            })
        };
        self.0.all().filter_map(ask).fold(0, Ms::max)
    }

    pub fn holds_shutdown(&self) -> bool {
        self.0.all().any(|i| {
            self.0.call(i, "holds a shutdown", |module, ctx| {
                module.holds_shutdown(ctx)
            }) == Some(true)
        })
    }

    /// The first refusal, if any.
    pub fn release_drive(&self, id: &[u8]) -> Result<(), String> {
        for i in self.0.all() {
            let released = self.0.call(i, "release drive", |module, ctx| {
                module.release_drive(ctx, id)
            });
            released.unwrap_or(Ok(()))?;
        }
        Ok(())
    }

    /// Module::program_trouble on each running module: the first that says something.
    pub fn program_trouble(&self, argv: &[Vec<u8>]) -> Option<String> {
        self.0.program_trouble(argv)
    }

    /// Module::mount_programs on each running module, until one has something mounted or says why not.
    pub fn mount_programs(&self, argv: &[Vec<u8>]) -> Result<Option<MountedPrograms>, String> {
        self.0.mount_programs(argv)
    }

    /// Module::programs_done on each running module: the first that says something.
    pub fn programs_done(&self, programs: &ProgramDevices) -> Option<String> {
        self.0.programs_done(programs)
    }

    /// Module::cover_drive on every running module.
    pub fn cover_drive(&self, drive: &[u8], on: bool) {
        self.0.cover_drive(drive, on);
    }

    /// The running modules' sleep steps.
    pub fn sleep_steps(&self) -> Vec<ModuleStep> {
        let hooks = self.0.hooks.borrow();
        let running = hooks.iter().enumerate();
        let running = running.filter(|(_, hook)| self.0.running(hook.entry));
        let step = |(hook, h): (usize, &Hook)| ModuleStep {
            phase: h.phase,
            rank: h.rank,
            hook,
            module: self.0.entries[h.entry].name.to_owned(),
            id: h.id.clone(),
        };
        running.map(step).collect()
    }

    /// Runs one of them, by its ModuleStep::hook.
    pub fn run_sleep_step(&self, hook: usize) {
        let hooks = self.0.hooks.borrow();
        let Some((entry, phase, id)) = hooks.get(hook).map(|h| (h.entry, h.phase, h.id.clone()))
        else {
            return;
        };
        drop(hooks);
        self.0.call(entry, "sleep step", |module, ctx| {
            module.on_sleep_step(ctx, phase, &id);
        });
    }

    /// "<Module>: <reason>" of the first module that holds a doze.
    pub fn doze_reason(&self) -> Option<String> {
        self.0.all().find_map(|i| {
            let why = self
                .0
                .call(i, "doze reason", |module, ctx| module.doze_reason(ctx))??;
            Some(format!("{}: {why}", self.0.entries[i].name))
        })
    }
}
