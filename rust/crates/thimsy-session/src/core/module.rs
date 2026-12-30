// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Session modules: how a feature joins the session without an edit of session.rs (linux/docs/session.md, "Modules";
//! DECISIONS.md CU-REG-SESSION). A module is a file in src/modules with
//!
//! ```text
//! pub fn make() -> Box<dyn Module>
//! ```
//!
//! and its name in the list in modules.rs.
//!
//! It declares what it wants ([`Declarations`]) once, before it starts:
//!   - request verbs, by prefix ("perf:", "launch", "reboot:safe"): requests the built-in verbs refuse go to the module
//!     whose prefix matches (requests.rs, VerbTable);
//!   - uevent subsystems ("drm", "power_supply", "extcon", "udc" ...): the netlink filter lets them through and the
//!     host hands them to the modules that asked;
//!   - store keys to watch: a key, or a prefix ending in '.' or '*'. persist.* keys are seen through an inotify watch
//!     on the persist file's directory, which the session adds only when a module watches one; other keys through the
//!     run directory the session watches anyway. A module hears of a change of the value (not of a write of the same
//!     one, unless a module asked for the next write with [`Context::hear_next_write`]); a removed key reads "";
//!   - sleep steps, before the suspend or after the wake, at a rank (sleep_plan.rs).
//!
//! While it runs it can set timers (deadlines the session's loop waits for: nothing runs per frame, and a module
//! without a timer adds no wake-up), add to Nano's environment and to a game's, hold a doze (a sleep then turns the
//! screen off and waits, as for the scraper: DECISIONS.md W37-screen-3), have the loop watch a descriptor of its own,
//! and, one module at a time, hold Nano for a launch that it starts itself (CU-SESSION-LAUNCH-2).
//!
//! Every call into a module comes on the session's one thread, from its loop, so a module must not block: a step that
//! waits (a sleep step, a tool it runs) keeps it under a second and says so. A module that panics is logged and keeps
//! running; one whose start fails or panics is left out until the session starts again. Modules run in the order of
//! their names, which is also that of what they add to an environment: a later one's value for a name replaces an
//! earlier one's.
//!
//! A module is never called again while it is in a call. What a call of its own would bring back to it (it ends a
//! launch, asks the session for something, wakes the screen) comes right after that call ends: the methods of
//! [`Context`] that work so say it. Questions to every module (is a launch open?) leave the one that asks out.

use std::any::Any;
use std::collections::BTreeMap;
use std::os::fd::RawFd;
use std::rc::Rc;

use thimsy_base::config::ConfigStore;
use thimsy_base::json::Value;
use thimsy_base::kms;
use thimsy_base::process::Status;
use thimsy_base::uevent::Uevent;

use super::Ms;
pub use super::env::Env;
use super::host::HostInner;
pub use super::requests::Request;
pub use super::sleep_plan::{SleepPhase, rank};
pub use crate::io::proc::SpawnSpec;
use crate::io::program_mounts::{MountedPrograms, ProgramDevices};
use crate::io::sysfs::Sysfs;

/// The game that a launch starts, for what modules add to its environment. The Launch module fills it from
/// /run/thimsy/launch.json (overlay.md 4.2).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct GameInfo {
    /// The emulator definition's id (NanoEmuDefs), such as "retroarch"
    pub definition: Vec<u8>,
    /// retroarch, standalone, port or app
    pub kind: Vec<u8>,
    /// The game program's ABI: "aarch64" or "armhf"; empty when it is not known
    pub abi: Vec<u8>,
    /// The definition's hook mode: "on" (also when it names none) or "off"
    pub hook: Vec<u8>,
    /// "kms" or "wayland"
    pub display: Vec<u8>,
    /// launch.json's other text fields, by name
    pub extra: BTreeMap<Vec<u8>, Vec<u8>>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LaunchFdFor {
    Game,
    Overlay,
}

/// A descriptor that a module gives a launch's child ([`Module::launch_fds`]; DUAL-1, CU-DUAL): the child inherits it
/// as [`LAUNCH_FD_NUMBER`], and [`LAUNCH_FD_ENV`] says so. The module keeps its own open until
/// [`Module::on_launch_ended`]. The one use is the display leases: the game's, and the overlay's, which thimsy-stage
/// passes on to the overlay it starts.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct LaunchFd {
    pub fd: RawFd,
    pub to: LaunchFdFor,
}

/// The number a child gets it as, and the variable that says so: one per child, a DRM lease, which libthimsy-plane's
/// open() opens in place of /dev/dri/card*.
pub const LAUNCH_FD_NUMBER: i32 = kms::LEASE_FD;
pub const LAUNCH_FD_ENV: &str = kms::LEASE_FD_ENV;

// ---- What a module declares -----------------------------------------------------------------------------------------

#[derive(Debug, Default)]
pub struct Declarations {
    pub(super) verbs: Vec<String>,
    pub(super) subsystems: Vec<String>,
    pub(super) keys: Vec<String>,
    pub(super) sleep_steps: Vec<(SleepPhase, i32, String)>,
}

impl Declarations {
    pub fn verb(&mut self, prefix: &str) -> &mut Self {
        self.verbs.push(prefix.to_owned());
        self
    }

    pub fn uevents(&mut self, subsystem: &str) -> &mut Self {
        self.subsystems.push(subsystem.to_owned());
        self
    }

    /// A key, or a prefix ending in '.' or '*' (the '*' is dropped).
    pub fn watch(&mut self, key_or_prefix: &str) -> &mut Self {
        self.keys.push(key_or_prefix.to_owned());
        self
    }

    /// `id` names the step in the log and in [`Module::on_sleep_step`].
    pub fn sleep_step(&mut self, phase: SleepPhase, rank: i32, id: &str) -> &mut Self {
        self.sleep_steps.push((phase, rank, id.to_owned()));
        self
    }
}

/// Whether a watch pattern (a key, or a prefix ending in '.' or '*') covers a key.
pub fn key_pattern_matches(pattern: &str, key: &str) -> bool {
    if let Some(prefix) = pattern.strip_suffix('*') {
        return key.starts_with(prefix);
    }
    if pattern.ends_with('.') {
        return key.len() > pattern.len() && key.starts_with(pattern);
    }
    !pattern.is_empty() && key == pattern
}

// ---- What the session gives the modules -----------------------------------------------------------------------------

/// Runs on the loop when the session reaps the child: its pid, and how it ended.
pub type ExitFn = Box<dyn FnOnce(i32, Status)>;

/// Adds to a game's environment ([`Context::game_environment`]).
pub type AddEnvironment = Box<dyn Fn(&mut Env)>;

/// The nodes a jail masks and the folders it hides.
pub type Jail = (Vec<Vec<u8>>, Vec<Vec<u8>>);

/// The session's side: session.rs, and a fake in the tests. What has a default here is what a fake need not have.
pub trait Services {
    fn store(&self) -> &ConfigStore;
    /// CLOCK_MONOTONIC in ms; the tests' own clock.
    fn now(&self) -> Ms;
    /// Reads under the session's root (--root with --fake-hw).
    fn sysfs(&self) -> &Sysfs;
    fn fake_hw(&self) -> bool;
    /// /usr/share/thimsy/device.json, read once at the start (null when missing).
    fn device(&self) -> &Value;
    /// The family (/run/thimsy/family, ro.thimsy.family); empty when it is not known.
    fn family(&self) -> &str;
    /// A program's path: --tooldir's copy when there is one, else under the root.
    fn tool(&self, name_or_path: &str) -> Vec<u8>;
    /// Starts a program with THIMSY_ROOT and THIMSY_TOOLDIR added, as for every child. None when it could not start.
    fn spawn(&self, spec: SpawnSpec, on_exit: Option<ExitFn>) -> Option<i32>;
    fn log(&self, message: &str);
    fn kmsg(&self, message: &str);
    /// Runs a request as if Nano had sent it ("sleep", "poweroff", "brightness:40", a module's verb), unanswered. A bad
    /// one is logged.
    fn request(&self, body: &[u8]);
    /// Answers a request that a module took to answer later: "ok" or "error:<why>".
    fn answer(&self, request: &Request, result: &str);
    /// The running game's process group (sys.thimsy.game.pid), 0 for none.
    fn game_pgid(&self) -> i32;
    fn nano_running(&self) -> bool;
    /// A module's doze reason ended (or began): the session ends a doze that no one holds any more, from its loop and
    /// not in this call, so every module hears an event before the device suspends for it.
    fn doze_reasons_changed(&self);
    /// What a game gets from the session: the GPU pack's environment, then what every module adds.
    fn game_environment(&self, game: &GameInfo) -> Env;
    /// The GPU pack's environment alone (core/gpu_env.rs), for a program of Thimsy's own that draws with GL: the stage
    /// passes it on to the overlay's Nano (CU-FIRST-BOOT-3).
    fn gpu_environment(&self) -> Vec<Vec<u8>> {
        Vec::new()
    }

    /// Holds Nano for a launch (ModuleHost::launch_ready follows, at once when Nano has already gone), or why not (a
    /// launch runs, Nano left a game running, the device is shutting down).
    fn hold_nano_for_launch(&self) -> Result<(), String> {
        Err("launches are not supported here".into())
    }
    /// The held launch will not start after all (before launch_ready).
    fn cancel_launch(&self) {}
    /// The Nano held for a launch does not exit: SIGKILL, and launch_ready follows as after any exit. False while the
    /// kernel writes its core file, which ends by itself: ask again later.
    fn kill_nano(&self) -> bool {
        true
    }
    /// The launch that launch_ready started has ended (its cgroup is empty): Nano is started again.
    fn launch_ended(&self) {}
    /// Adds a descriptor to the session's loop (readable, hang-up, error); ModuleHost::fd_ready follows.
    /// `priority_only`: priority data instead of readable. A PSI trigger's descriptor always polls readable, and only
    /// priority data says that it fired.
    fn watch_fd(&self, _fd: RawFd, _priority_only: bool) -> bool {
        false
    }
    fn unwatch_fd(&self, _fd: RawFd) {}
    /// The eMMC jail (core/nano_jail.rs, decision I40) for a launch's stage and game, as Nano gets it. Both empty for
    /// no jail (fake hardware, or no shared "/" and no eMMC).
    fn launch_jail(&self) -> Jail {
        Jail::default()
    }
    /// A log in Nano's own folder (/run/thimsy/log/nano/<name>) that root opens for a child it starts (the direct
    /// path's game.log): made again as the folder owner's just before the spawn (io/run_paths.rs give_file_in), since
    /// Nano's user may remove any name there. True when the folder is that owner's: the spawn then sets
    /// SpawnSpec::log_must_exist, so root never makes the file itself. False leaves the plain open.
    fn give_nano_log(&self, _name: &str) -> bool {
        false
    }
    /// A port's launch lives, parked ones included, or none does: while one does, a virtual input device that padd did
    /// not make is taken for the port's own (core/input_nodes.rs).
    fn port_runs(&self, _on: bool) {}

    // The screen after a sleep (PlugWake, DECISIONS.md CU-SESSION-POWER-9).

    /// A doze ends with the screen on, as the power key ends it; nothing otherwise.
    fn wake_screen(&self, _why: &str) {}
    /// Called from a post-wake step ranked below WAKE_BACKLIGHT, this wake leaves the backlight off (its level kept for
    /// the next wake), and once the wake's steps are done the device sleeps again: a doze while something holds one,
    /// else a suspend. Nothing at other times.
    fn keep_screen_off(&self, _why: &str) {}
    /// From keep_screen_off until the backlight is lit again.
    fn screen_kept_off(&self) -> bool {
        false
    }
    /// Power was pressed since this sleep turned the screen off, also when nobody has handled the press yet; true as
    /// well when that cannot be told. Such a wake is never kept dark.
    fn power_pressed(&self) -> bool {
        true
    }
}

/// One module's handle on the session.
#[derive(Clone)]
pub struct Context {
    pub(super) host: Rc<HostInner>,
    pub(super) services: Rc<dyn Services>,
    pub(super) index: usize,
    pub(super) name: Rc<str>,
}

impl Context {
    pub fn module(&self) -> &str {
        &self.name
    }

    pub fn store(&self) -> &ConfigStore {
        self.services.store()
    }

    /// A key's value in the store; empty when it is unset.
    pub fn value(&self, key: &str) -> Vec<u8> {
        self.store().get(key.as_bytes()).unwrap_or_default()
    }

    /// Whether a key is "1".
    pub fn is_on(&self, key: &str) -> bool {
        self.value(key) == b"1"
    }

    /// Sets a key. For one that is told to others and that the module can go on without: a failure is passed over.
    pub fn set(&self, key: &str, value: impl AsRef<[u8]>) {
        let _ = self.store().set(key.as_bytes(), value.as_ref());
    }

    /// The same, unless the key has that value already: a write of the same one still wakes every reader of the run
    /// directory, and a persist.* key's is a durable replacement of the file.
    pub fn publish(&self, key: &str, value: impl AsRef<[u8]>) {
        if self.value(key) != value.as_ref() {
            self.set(key, value);
        }
    }

    pub fn now(&self) -> Ms {
        self.services.now()
    }

    pub fn sysfs(&self) -> &Sysfs {
        self.services.sysfs()
    }

    /// The path under the root, for a file that the module opens itself.
    pub fn path(&self, absolute: impl AsRef<[u8]>) -> Vec<u8> {
        self.sysfs().path(absolute)
    }

    pub fn fake_hw(&self) -> bool {
        self.services.fake_hw()
    }

    pub fn device(&self) -> &Value {
        self.services.device()
    }

    pub fn family(&self) -> &str {
        self.services.family()
    }

    pub fn tool(&self, name_or_path: &str) -> Vec<u8> {
        self.services.tool(name_or_path)
    }

    /// Starts a program whose end this module does not hear of. None when it could not start.
    pub fn spawn(&self, spec: SpawnSpec) -> Option<i32> {
        self.services.spawn(spec, None)
    }

    /// Starts a program; `on_exit` is told of its end, with the module (`M` is the module's own type).
    pub fn spawn_then<M: Module>(
        &self,
        spec: SpawnSpec,
        on_exit: impl FnOnce(&mut M, &Context, i32, Status) + 'static,
    ) -> Option<i32> {
        let host = Rc::downgrade(&self.host);
        let index = self.index;
        let told = move |pid, status| {
            let Some(host) = host.upgrade() else { return };
            host.call(index, "exit callback", |module, ctx| {
                let module: &mut dyn Any = module;
                match module.downcast_mut::<M>() {
                    Some(module) => on_exit(module, ctx, pid, status),
                    None => ctx.log("a child's end is for another module"),
                }
            });
        };
        self.services.spawn(spec, Some(Box::new(told)))
    }

    /// The session's log, as "<Module>: message".
    pub fn log(&self, message: impl AsRef<str>) {
        self.services
            .log(&format!("{}: {}", self.name, message.as_ref()));
    }

    pub fn kmsg(&self, message: impl AsRef<str>) {
        self.services
            .kmsg(&format!("{}: {}", self.name, message.as_ref()));
    }

    /// Services::request, once this module's call has ended.
    pub fn request(&self, body: impl AsRef<[u8]>) {
        let body = body.as_ref().to_vec();
        self.later(move |services| services.request(&body));
    }

    pub fn answer(&self, request: &Request, result: &str) {
        self.services.answer(request, result);
    }

    pub fn game_pgid(&self) -> i32 {
        self.services.game_pgid()
    }

    pub fn nano_running(&self) -> bool {
        self.services.nano_running()
    }

    /// Services::game_environment. The asking module, which is in a call, is not called for it: `own` adds what it does,
    /// at its place among the others.
    pub fn game_environment(&self, game: &GameInfo, own: AddEnvironment) -> Env {
        *self.host.own_environment.borrow_mut() = Some((self.index, own));
        let env = self.services.game_environment(game);
        self.host.own_environment.take(); // for a session that asked no module
        env
    }

    pub fn gpu_environment(&self) -> Vec<Vec<u8>> {
        self.services.gpu_environment()
    }

    /// Module::on_timer once the clock reaches `at`. Setting a timer again moves it.
    pub fn set_timer(&self, id: i32, at: Ms) {
        if !self.host.stopped.get() {
            self.host.timers.borrow_mut().insert((self.index, id), at);
        }
    }

    pub fn set_timer_in(&self, id: i32, delay: Ms) {
        self.set_timer(id, self.now() + delay);
    }

    pub fn cancel_timer(&self, id: i32) {
        self.host.timers.borrow_mut().remove(&(self.index, id));
    }

    pub fn timer_set(&self, id: i32) -> bool {
        self.host.timers.borrow().contains_key(&(self.index, id))
    }

    /// A watched key's next write is told to its modules even if it writes the value the key has now, once. For a
    /// request that the module could not carry out, which its writer repeats by writing the same value again.
    pub fn hear_next_write(&self, key: &str) {
        self.host.seen.borrow_mut().remove(key);
    }

    /// For when what [`Module::doze_reason`] says changes, so the session can end a doze that nobody holds.
    pub fn doze_reason_changed(&self) {
        self.services.doze_reasons_changed();
    }

    /// A descriptor of the module's, watched by the session's loop: Module::on_fd_ready while it is readable or hung up
    /// (read it, or unwatch it), or with `priority_only` while it has priority data or is hung up (a PSI trigger).
    /// Unwatch it before it is closed.
    pub fn watch_fd(&self, fd: RawFd, id: i32, priority_only: bool) -> bool {
        let known = self.host.fds.borrow().contains_key(&fd);
        if self.host.stopped.get() || fd < 0 || known || !self.services.watch_fd(fd, priority_only)
        {
            return false;
        }
        self.host.fds.borrow_mut().insert(fd, (self.index, id));
        true
    }

    pub fn unwatch_fd(&self, fd: RawFd) {
        let mine =
            matches!(self.host.fds.borrow().get(&fd), Some((index, _)) if *index == self.index);
        if mine {
            self.host.fds.borrow_mut().remove(&fd);
            self.services.unwatch_fd(fd);
        }
    }

    // ---- Launches ----

    /// This module holds Nano; Module::on_launch_ready comes once Nano has gone, and not before this module's call has
    /// ended. Then [`Self::cancel_launch`] (it will not start after all) or, after on_launch_ready,
    /// [`Self::launch_ended`] (Nano comes back). One module holds Nano at a time.
    pub fn hold_nano_for_launch(&self) -> Result<(), String> {
        let owner = &self.host.launch_owner;
        if self.host.stopped.get() {
            return Err("the session is stopping".into());
        }
        if owner.get().is_some_and(|index| index != self.index) {
            return Err("another module holds Nano".into());
        }
        // Owner first: launch_ready can come before this returns (Nano had already gone).
        owner.set(Some(self.index));
        let held = self.services.hold_nano_for_launch();
        if held.is_err() && self.holds_nano() {
            owner.set(None);
        }
        held
    }

    fn holds_nano(&self) -> bool {
        self.host.launch_owner.get() == Some(self.index)
    }

    /// Whether another module has a launch open ([`Module::launch_open`]): running, parked or being cleaned up.
    pub fn launch_open(&self) -> bool {
        self.host.launch_open()
    }

    /// The held launch will not start after all: Nano comes back as after any exit.
    pub fn cancel_launch(&self) {
        if self.holds_nano() {
            self.host.launch_owner.set(None);
            self.services.cancel_launch();
        }
    }

    /// Services::kill_nano, for the Nano that this module holds.
    pub fn kill_nano(&self) -> bool {
        !self.holds_nano() || self.services.kill_nano()
    }

    /// What the modules gave the launch goes back ([`Module::on_launch_ended`]) and Nano is started again, once this
    /// module's call has ended.
    pub fn launch_ended(&self) {
        if self.holds_nano() {
            self.host.launch_owner.set(None);
            let host = Rc::clone(&self.host);
            self.later(move |_| host.end_launch());
        }
    }

    /// The launch has ended (or parked) and this module starts another at once: what the modules gave it goes back,
    /// now, but Nano stays held. Then [`Self::launch_fds`] for the next one.
    pub fn launch_follows(&self) {
        if self.holds_nano() {
            self.host.give_back_launch();
        }
    }

    /// Whether every other module has the files a launch needs ready ([`Module::launch_files_ready`]), for the module
    /// that holds Nano. The ones that do not get them ready ([`Self::prepare_launch_files`]), and
    /// Module::on_launch_files comes once that is done.
    pub fn launch_files_ready(&self, game: &GameInfo) -> bool {
        self.host.launch_files_ready(game)
    }

    pub fn prepare_launch_files(&self, game: &GameInfo) {
        if self.holds_nano() {
            self.host.prepare_launch_files(game);
        }
    }

    /// From the module that was asked for them: done, or why the launch cannot start.
    pub fn launch_files_done(&self, result: Result<(), String>) {
        self.host.launch_files_done(result);
    }

    /// For the module that holds Nano: the screen that the game about to start or come back is for, told to every
    /// module ([`Module::on_launch_screen`]) before launch_fds and before the game has a pid.
    pub fn launch_screen(&self, output: &[u8]) {
        if self.holds_nano() {
            self.host.launch_screen(output);
        }
    }

    /// For the module that holds Nano, once on_launch_ready came: what the modules give this launch's children, in
    /// module order.
    pub fn launch_fds(&self, game: &GameInfo) -> Vec<LaunchFd> {
        if self.holds_nano() {
            self.host.launch_fds(game)
        } else {
            Vec::new()
        }
    }

    pub fn launch_jail(&self) -> Jail {
        self.services.launch_jail()
    }

    pub fn give_nano_log(&self, name: &str) -> bool {
        self.services.give_nano_log(name)
    }

    pub fn port_runs(&self, on: bool) {
        self.services.port_runs(on);
    }

    // ---- The programs on the games drive ----

    /// [`Module::program_trouble`] of the other modules, the first that says something.
    pub fn program_trouble(&self, argv: &[Vec<u8>]) -> Option<String> {
        self.host.program_trouble(argv)
    }

    /// [`Module::mount_programs`]
    pub fn mount_programs(&self, argv: &[Vec<u8>]) -> Result<Option<MountedPrograms>, String> {
        self.host.mount_programs(argv)
    }

    /// [`Module::programs_done`]
    pub fn programs_done(&self, programs: &ProgramDevices) -> Option<String> {
        self.host.programs_done(programs)
    }

    /// [`Module::cover_drive`] on every running module; one that is in a call hears of it once that has ended.
    pub fn cover_drive(&self, drive: &[u8], on: bool) {
        self.host.cover_drive(drive, on);
    }

    // ---- The screen after a sleep ----

    /// Services::wake_screen, once this module's call has ended.
    pub fn wake_screen(&self, why: &str) {
        let why = format!("{}: {why}", self.name);
        self.later(move |services| services.wake_screen(&why));
    }

    pub fn keep_screen_off(&self, why: &str) {
        self.services
            .keep_screen_off(&format!("{}: {why}", self.name));
    }

    pub fn screen_kept_off(&self) -> bool {
        self.services.screen_kept_off()
    }

    pub fn power_pressed(&self) -> bool {
        self.services.power_pressed()
    }

    /// Runs `what` once no module is in a call: at once when none is. It is still this module's doing: a panic in it ends
    /// neither the session nor what else waits.
    fn later(&self, what: impl FnOnce(&dyn Services) + 'static) {
        let ctx = self.clone();
        self.host.later(Box::new(move || {
            ctx.guard("a call of the session", || what(&*ctx.services));
        }));
    }
}

// ---- A module -------------------------------------------------------------------------------------------------------

/// What a module says to a request: "ok", "error:<why>", or None to answer it later with [`Context::answer`].
pub type Answer = Option<String>;

pub fn ok() -> Answer {
    Some("ok".into())
}

pub fn refuse(why: impl std::fmt::Display) -> Answer {
    Some(format!("error:{why}"))
}

/// What [`Module::close_game`] did about the game in front.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Closing {
    /// How long the session should wait for the game to end; 0 when the module did not take the close over.
    pub wait: Ms,
    /// The game in front is closed this way. Without it the session signals its group itself (Supervisor::quit_game),
    /// also beside a wait returned for launches parked behind the home.
    pub running: bool,
}

pub trait Module: Any {
    /// Its name, and no other's.
    fn name(&self) -> &'static str;

    /// What it wants. Called once, before start.
    fn declare(&self, _wants: &mut Declarations) {}
    /// Reads its state, starts what it runs. False: the module is left out (logged). The host then takes back its
    /// timers and nothing else, so it fails before it watches a descriptor or holds Nano.
    fn start(&mut self, _ctx: &Context) -> bool {
        true
    }
    /// The session is stopping (SIGTERM): stop what it started. Called in reverse name order.
    fn stop(&mut self, _ctx: &Context) {}

    /// A request for one of its verbs (Request::name, Request::arg).
    fn on_request(&mut self, _ctx: &Context, _request: &Request) -> Answer {
        refuse("not handled")
    }
    /// A uevent of a subsystem it declared.
    fn on_uevent(&mut self, _ctx: &Context, _event: &Uevent) {}
    /// A watched key's value changed (empty when removed).
    fn on_key_changed(&mut self, _ctx: &Context, _key: &str, _value: &[u8]) {}
    /// A timer it set came due.
    fn on_timer(&mut self, _ctx: &Context, _id: i32) {}
    /// A descriptor it watches is readable or hung up.
    fn on_fd_ready(&mut self, _ctx: &Context, _fd: RawFd, _id: i32) {}

    /// Nano, which it held for a launch, has gone: the card is free.
    fn on_launch_ready(&mut self, _ctx: &Context) {}
    /// Whether the files this launch needs are there (the ports' image is mounted). False: the launch waits, Nano's
    /// "Starting..." picture stays, and prepare_launch_files follows, which ends with Context::launch_files_done.
    /// Quick, and changes nothing: it is asked for a launch that may not come. One module at a time is asked to
    /// prepare.
    fn launch_files_ready(&mut self, _ctx: &Context, _game: &GameInfo) -> bool {
        true
    }
    fn prepare_launch_files(&mut self, ctx: &Context, _game: &GameInfo) {
        ctx.launch_files_done(Ok(()));
    }
    /// For the module that holds Nano: the files are ready, or why they cannot be (the module that says so has told the
    /// user already).
    fn on_launch_files(&mut self, _ctx: &Context, _result: Result<(), String>) {}
    /// A game is about to start, or a kept one to come back, on this screen: launch.json's "output", a connector's
    /// name, or empty for the built-in one. Nano wrote it before it exited, so the screens may have changed since. The
    /// game's pid follows, or on_launch_ended when it does not start.
    fn on_launch_screen(&mut self, _ctx: &Context, _output: &[u8]) {}
    /// Descriptors for the launch's children, asked for by the module that holds Nano once the card is free and before
    /// it starts any child. The module keeps them open until on_launch_ended. At most one per child kind across the
    /// modules: a second is not passed on.
    fn launch_fds(&mut self, _ctx: &Context, _game: &GameInfo) -> Vec<LaunchFd> {
        Vec::new()
    }
    /// The launch that held Nano has ended (Context::launch_ended, Context::launch_follows), on every running module,
    /// before Nano or the next launch starts: what a module took for the launch goes back (DUAL-1: the leases are
    /// revoked and the card's master dropped). Not when the session stops during a launch: a module gives it back in
    /// its stop then.
    fn on_launch_ended(&mut self, _ctx: &Context) {}
    /// The session closes the running game before a power-off or reboot (OA-17). The Launch module takes the close
    /// over: it sends it to the launch's thimsy-stage, whose close ladder lets the game save (QUIT or SIGTERM, then
    /// SIGTERM, then cgroup.kill; STAGE-2, W40-D1). `now`: Close Game's cgroup.kill at once, with no save.
    fn close_game(&mut self, _ctx: &Context, _now: bool) -> Closing {
        Closing::default()
    }
    /// A launch of this module's is still open: running, parked, or not yet cleaned up after; for PortsImage, a job on
    /// the ports' image. A power-off or reboot closes it (close_game) and goes on once none is, or the wait is over.
    fn launch_open(&mut self, _ctx: &Context) -> bool {
        false
    }

    /// A power-off or reboot begins, before the game is closed: how long at most the shutdown may wait for something
    /// that this module has to finish first, 0 for nothing. It goes on as soon as holds_shutdown is false for every
    /// module. Not asked by the 12 s hold's forced power-off.
    fn before_shutdown(&mut self, _ctx: &Context) -> Ms {
        0
    }
    fn holds_shutdown(&mut self, _ctx: &Context) -> bool {
        false
    }

    /// The session is about to eject a mounted drive (`eject:<id>`, its id in volumes.json): a module that holds a
    /// mount of it lets go first, so the eject leaves nothing of the drive mounted. An error is why the eject cannot go
    /// on: it answers error:<that> with the drive left as it was. The Usb module detaches the drive's MTP slot here
    /// (W40-D8d).
    fn release_drive(&mut self, _ctx: &Context, _id: &[u8]) -> Result<(), String> {
        Ok(())
    }

    // ---- Programs that are files on the games drive (linux/docs/programs.md; the Programs module) ----

    /// Why this command's programs cannot run, as core/programs.rs's trouble writes it; None when they can, and for a
    /// command that is in the system. Quick: it goes by the last look at the drive.
    fn program_trouble(&mut self, _ctx: &Context, _argv: &[Vec<u8>]) -> Option<String> {
        None
    }
    /// Mounts them for a child that is about to start: None when there is nothing to mount, an error as above.
    fn mount_programs(
        &mut self,
        _ctx: &Context,
        _argv: &[Vec<u8>],
    ) -> Result<Option<MountedPrograms>, String> {
        Ok(None)
    }
    /// No process has them any more: one that proved damaged while it ran, as above.
    fn programs_done(&mut self, _ctx: &Context, _programs: &ProgramDevices) -> Option<String> {
        None
    }
    /// The covers over what of the system's is on the drive at this path (io/drive_covers.rs), in the mount namespaces
    /// of the module's own children: on once the drive is mounted, off before the session unmounts it, on again when it
    /// stays.
    fn cover_drive(&mut self, _ctx: &Context, _drive: &[u8], _on: bool) {}

    /// Adds to the environment of each Nano the session starts (after the GPU pack's; the session's ALSA_CARD is set
    /// after the modules, unless one set it).
    fn nano_environment(&mut self, _ctx: &Context, _env: &mut Env) {}
    /// Adds to the environment of a game.
    fn game_environment(&mut self, _ctx: &Context, _game: &GameInfo, _env: &mut Env) {}

    /// One of its declared sleep steps runs. Keep it short: the device waits.
    fn on_sleep_step(&mut self, _ctx: &Context, _phase: SleepPhase, _id: &str) {}
    /// Why a sleep should be a doze instead for now (the screen off, the device up), such as "an MTP copy runs". Read
    /// when a sleep is asked for and while dozing (after Context::doze_reason_changed).
    fn doze_reason(&mut self, _ctx: &Context) -> Option<String> {
        None
    }
}
