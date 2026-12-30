// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Launch module through a real ModuleHost, with a fake clock and a fake cgroup root: the direct path (no stage),
//! the stage path over a real socketpair (hello, spawn with a passed stderr, spawned, exited, the freeze and thaw
//! answers, the 500 ms fallback at the freeze and at the thaw, a hung stage, the eMMC jail asked for each child),
//! refusals, Nano not exiting, leftovers at the start and the session stopping, a switch, the ends that are said, Quick
//! Resume's record. launch_parked.rs has Keep Running, launch_spec.rs the pure parts.
//!
//! The fake spawn starts a real child (its own process group, asleep), so the pids that the module kills are this
//! test's own children.

use std::cell::{Cell, RefCell};
use std::collections::BTreeSet;
use std::ops::Deref;
use std::os::fd::{AsRawFd, OwnedFd, RawFd};
use std::os::unix::process::{CommandExt, ExitStatusExt};
use std::process::Command;
use std::rc::{Rc, Weak};
use std::time::{Duration, Instant};

use thimsy_base::config::ConfigStore;
use thimsy_base::json::Value;
use thimsy_base::process::{SIGKILL, SIGTERM, Status, send_signal};
use thimsy_base::socket::{MAX_PACKET, receive_packet, send_packet};
use thimsy_base::sys::{POLLIN, PollFd, poll_fds};

use crate::core::Ms;
use crate::core::host::ModuleHost;
use crate::core::launch_end::{FAILED_START, GAME_CLOSING_KEY};
use crate::core::module::{
    Closing, Context, Env, ExitFn, GameInfo, Jail, LaunchFd, LaunchFdFor, Module, Request,
    Services, SleepPhase, SpawnSpec,
};
use crate::core::requests::{Verb, parse_request};
use crate::io::cgroup::CgroupTree;
use crate::io::program_mounts::{MountedPrograms, ProgramDevice, ProgramDevices, ProgramTrees};
use crate::io::sysfs::Sysfs;
use crate::modules::battery::{PROMPT_DIR, TOAST_KEY};
use crate::modules::launch::spec::LAUNCH_JSON;
use crate::modules::launch::start::STAGE_LEASE_NUMBER;
use crate::modules::launch::*;
use crate::testing::programs::{FakeProgramSys, Kernel};
use crate::testing::{FakeServices, text};

pub const RETROARCH_LAUNCH: &str = r#"{
  "version": 1,
  "definition": "retroarch",
  "kind": "retroarch",
  "argv": ["/usr/bin/retroarch", "-L", "/usr/lib/libretro/snes9x_libretro.so", "/storage/G/snes/a.sfc"],
  "env": {"LANG": "en_US.UTF-8", "LD_PRELOAD": "/usr/lib/game-own.so"},
  "output": "DSI-1",
  "rotation": 270,
  "rom": "/storage/G/snes/a.sfc"
}"#;
pub const PPSSPP_LAUNCH: &str = r#"{"version": 1, "definition": "ppsspp", "kind": "standalone",
  "argv": ["/usr/bin/ppsspp", "--fullscreen", "/r/a.iso"], "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso"}"#;
pub const PPSSPP_TV: &str = r#"{"version": 1, "definition": "ppsspp", "kind": "standalone",
  "argv": ["/usr/bin/ppsspp", "--fullscreen", "/r/a.iso"], "package": "org.ppsspp.ppsspp", "rom": "/r/a.iso",
  "output": "HDMI-A-1", "rotation": 0, "rotation_mode": "sdl", "sdl_program": "1"}"#;
pub const PORT_LAUNCH: &str = r#"{"definition": "portmaster", "argv": ["/storage/roms/ports/Game.sh"],
  "cwd": "/storage/roms/ports"}"#;
const PPSSPP_NEXT: &str =
    r#"{"definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/PPSSPPSDL", "/r/a.iso"]}"#;
const NO_SUCH: &str = r#"{"definition": "nosuch", "argv": ["/a"]}"#;

const STAGE_MARKER: &str = "/usr/share/thimsy/features/stage";
const GAME_LOG: &str = "/run/thimsy/log/nano/game.log";
const CGROUPS: &str = "/sys/fs/cgroup/thimsy";
/// The default grace's
pub const CLOSE_WAIT: Ms = 7000;

pub fn texts(all: &[Vec<u8>]) -> Vec<String> {
    all.iter().map(text).collect()
}

// ---- The fake session -----------------------------------------------------------------------------------------------

struct Child {
    spec: SpawnSpec,
    process: std::process::Child,
    on_exit: Option<ExitFn>,
}

/// The shared fake, with real children, and with what a launch asks of the session.
pub struct Session {
    fake: FakeServices,
    host: RefCell<Weak<ModuleHost>>,
    children: RefCell<Vec<Child>>,
    pub nano_up: Cell<bool>,
    /// The kernel writes Nano's core.
    writes_core: Cell<bool>,
    /// No memory for a fork
    pub spawn_fails: Cell<bool>,
    watch_fails: Cell<bool>,
    /// How often Nano was to be killed, a launch cancelled, and the jail asked for
    kills: Cell<u32>,
    pub cancels: Cell<u32>,
    jails: Cell<u32>,
    gpu: RefCell<Vec<Vec<u8>>>,
    /// The logs in Nano's folder that were given before a spawn opens them
    given_logs: RefCell<Vec<String>>,
    /// The descriptors watched, and of those the ones for priority events alone
    pub watched: RefCell<BTreeSet<RawFd>>,
    pub priority: RefCell<BTreeSet<RawFd>>,
    last_watched: Cell<RawFd>,
    /// Whether a port's processes may live, as told, each with the number of children started by then
    pub ports: RefCell<Vec<(bool, usize)>>,
    /// What the home that starts next would read (parity-07: the prime is settled before)
    quick_resume_at_end: RefCell<(String, String)>,
}

impl Deref for Session {
    type Target = FakeServices;

    fn deref(&self) -> &FakeServices {
        &self.fake
    }
}

impl Session {
    fn new() -> Self {
        let fake = FakeServices::new("{}", "rk3566");
        fake.clock.set(50_000);
        Self {
            fake,
            host: RefCell::default(),
            children: RefCell::default(),
            nano_up: Cell::new(true),
            writes_core: Cell::new(false),
            spawn_fails: Cell::new(false),
            watch_fails: Cell::new(false),
            kills: Cell::new(0),
            cancels: Cell::new(0),
            jails: Cell::new(0),
            gpu: RefCell::new(vec![
                b"GALLIUM_DRIVER=softpipe".into(),
                b"LIBGL_ALWAYS_SOFTWARE=1".into(),
            ]),
            given_logs: RefCell::default(),
            watched: RefCell::default(),
            priority: RefCell::default(),
            last_watched: Cell::new(-1),
            ports: RefCell::default(),
            quick_resume_at_end: RefCell::default(),
        }
    }

    fn host(&self) -> Option<Rc<ModuleHost>> {
        self.host.borrow().upgrade()
    }

    /// How many programs were started
    pub fn started(&self) -> usize {
        self.children.borrow().len()
    }

    pub fn pid(&self, n: usize) -> i32 {
        self.children.borrow()[n].process.id() as i32
    }

    pub fn spec(&self, n: usize) -> SpawnSpec {
        self.children.borrow()[n].spec.clone()
    }

    pub fn env(&self, n: usize, name: &str) -> Option<String> {
        let prefix = format!("{name}=");
        let entries = texts(&self.spec(n).env);
        let entry = entries.iter().find_map(|e| e.strip_prefix(&prefix));
        entry.map(str::to_owned)
    }

    /// Whether a child still runs
    pub fn runs(&self, n: usize) -> bool {
        let process = &mut self.children.borrow_mut()[n].process;
        process.try_wait().unwrap().is_none()
    }

    /// Waits for a child's end, which someone else has seen to.
    #[track_caller]
    pub fn ended(&self, n: usize) -> Status {
        let process = &mut self.children.borrow_mut()[n].process;
        let start = Instant::now();
        while start.elapsed() < Duration::from_secs(5) {
            if let Some(status) = process.try_wait().unwrap() {
                let signal = status.signal().map(Status::Signaled);
                return signal.unwrap_or(Status::Exited(status.code().unwrap_or(0)));
            }
            std::thread::sleep(Duration::from_millis(2));
        }
        panic!("child {n} still runs after 5 s");
    }

    fn tell_end(&self, n: usize, how: Status) {
        let on_exit = self.children.borrow_mut()[n].on_exit.take();
        if let Some(on_exit) = on_exit {
            on_exit(self.pid(n), how);
        }
    }

    /// Ends a child with a signal, and says so.
    #[track_caller]
    pub fn end(&self, n: usize, signal: i32) {
        let _ = send_signal(self.pid(n), signal);
        self.tell_end(n, self.ended(n));
    }

    /// Says that a child, which the module killed itself, has ended.
    #[track_caller]
    pub fn killed(&self, n: usize) {
        self.tell_end(n, self.ended(n));
    }

    /// Says that a child exited with this code.
    pub fn exits(&self, n: usize, code: i32) {
        let _ = send_signal(self.pid(n), SIGKILL);
        self.ended(n);
        self.tell_end(n, Status::Exited(code));
    }

    pub fn cgroup(&self, rest: &str) -> String {
        format!("{CGROUPS}/{rest}")
    }

    /// Whether launch-<n> has its cgroup
    pub fn there(&self, n: i32) -> bool {
        self.exists(&self.cgroup(&format!("launch-{n}/game")))
    }

    pub fn last_answer(&self) -> String {
        self.answers.borrow().last().cloned().unwrap_or_default()
    }

    /// The notice that the home shows as it starts; empty for none
    pub fn toast(&self) -> String {
        self.read(&format!("{PROMPT_DIR}/toast.json"))
    }

    pub fn has_failed_notice(&self) -> bool {
        self.toast().contains("\"key\":\"launch_failed\"")
    }

    fn removes_toast(&self) {
        self.remove(&format!("{PROMPT_DIR}/toast.json"));
    }

    pub fn home_returns(&self) -> u32 {
        self.launches_ended.get()
    }
}

impl Drop for Session {
    fn drop(&mut self) {
        for child in self.children.get_mut() {
            let _ = child.process.kill();
            let _ = child.process.wait();
        }
    }
}

impl Services for Session {
    fn store(&self) -> &ConfigStore {
        self.fake.store()
    }

    fn now(&self) -> Ms {
        self.fake.now()
    }

    fn sysfs(&self) -> &Sysfs {
        self.fake.sysfs()
    }

    fn fake_hw(&self) -> bool {
        true
    }

    fn device(&self) -> &Value {
        self.fake.device()
    }

    fn family(&self) -> &str {
        self.fake.family()
    }

    fn tool(&self, name_or_path: &str) -> Vec<u8> {
        self.root().at(name_or_path)
    }

    /// A real child in its own group, asleep: the module's kills reach only it.
    fn spawn(&self, spec: SpawnSpec, on_exit: Option<ExitFn>) -> Option<i32> {
        if self.spawn_fails.get() {
            return None;
        }
        let mut command = Command::new("sleep");
        let process = command.arg("1000").process_group(0).spawn();
        let child = Child {
            spec,
            process: process.expect("a child"),
            on_exit,
        };
        self.children.borrow_mut().push(child);
        Some(self.pid(self.started() - 1))
    }

    fn log(&self, message: &str) {
        self.fake.log(message);
    }

    fn kmsg(&self, message: &str) {
        self.fake.kmsg(message);
    }

    fn request(&self, body: &[u8]) {
        self.fake.request(body);
    }

    fn answer(&self, request: &Request, result: &str) {
        self.fake.answer(request, result);
    }

    fn game_pgid(&self) -> i32 {
        0
    }

    fn nano_running(&self) -> bool {
        self.nano_up.get()
    }

    fn doze_reasons_changed(&self) {}

    fn gpu_environment(&self) -> Vec<Vec<u8>> {
        self.gpu.borrow().clone()
    }

    fn game_environment(&self, game: &GameInfo) -> Env {
        let mut env = Env::default();
        for entry in self.gpu.borrow().iter() {
            env.set_entry(entry);
        }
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
        if let Some(host) = self.host().filter(|_| !self.nano_up.get()) {
            host.launch_ready(); // Nano had already gone
        }
        Ok(())
    }

    fn cancel_launch(&self) {
        self.cancels.set(self.cancels.get() + 1);
    }

    fn kill_nano(&self) -> bool {
        self.kills.set(self.kills.get() + 1);
        !self.writes_core.get()
    }

    fn launch_ended(&self) {
        self.fake.launch_ended();
        *self.quick_resume_at_end.borrow_mut() = (self.value(PRIME_KEY), self.value(SAVED_KEY));
    }

    fn watch_fd(&self, fd: RawFd, priority_only: bool) -> bool {
        if self.watch_fails.get() {
            return false;
        }
        if priority_only {
            self.priority.borrow_mut().insert(fd);
        } else {
            self.last_watched.set(fd);
        }
        self.watched.borrow_mut().insert(fd)
    }

    fn unwatch_fd(&self, fd: RawFd) {
        self.watched.borrow_mut().remove(&fd);
        self.priority.borrow_mut().remove(&fd);
    }

    /// Recorded, never applied: the fake spawn does not run pre_exec.
    fn launch_jail(&self) -> Jail {
        self.jails.set(self.jails.get() + 1);
        let mask = ["/dev/mmcblk0", "/dev/mmcblk0p1"];
        let mask = mask.map(|path| path.as_bytes().to_vec());
        (mask.into(), vec![b"/sys/class/typec".into()])
    }

    /// True, as on a device or in a test root, so the spawn must not make it.
    fn give_nano_log(&self, name: &str) -> bool {
        self.given_logs.borrow_mut().push(name.into());
        true
    }

    fn port_runs(&self, on: bool) {
        self.ports.borrow_mut().push((on, self.started()));
    }
}

/// A launch's stage: its place among the children, its end of the channel, and the session's
pub struct Stage {
    pub n: usize,
    end: Rc<OwnedFd>,
    pub channel: RawFd,
}

impl Stage {
    pub fn say(&self, message: &str) {
        send_packet(self.end.as_raw_fd(), message.as_bytes(), &[]).expect(message);
    }

    fn say_with(&self, message: &str, fd: RawFd) {
        send_packet(self.end.as_raw_fd(), message.as_bytes(), &[fd]).expect(message);
    }

    /// The next message that the session sent it (empty after 1 s), and whether a descriptor came
    pub fn hears_with_fd(&self) -> (String, bool) {
        let mut fds = [PollFd {
            fd: self.end.as_raw_fd(),
            events: POLLIN,
            revents: 0,
        }];
        if poll_fds(&mut fds, 1000).unwrap() == 0 {
            return Default::default();
        }
        let packet = receive_packet(self.end.as_raw_fd());
        let packet = packet.unwrap().expect("a channel that is open");
        (text(&packet.text), !packet.fds.is_empty())
    }

    pub fn hears(&self) -> String {
        self.hears_with_fd().0
    }
}

/// A launch with its game
pub struct Run {
    pub stage: Stage,
    pub game: usize,
}

pub struct Rig {
    pub services: Rc<Session>,
    pub host: Rc<ModuleHost>,
}

impl Deref for Rig {
    type Target = Session;

    fn deref(&self) -> &Session {
        &self.services
    }
}

impl Drop for Rig {
    fn drop(&mut self) {
        self.host.end_test();
    }
}

impl Rig {
    pub fn with(io: LaunchIo, more: Vec<Box<dyn Module>>) -> Self {
        let mut modules = vec![make_with(io)];
        modules.extend(more);
        let host = Rc::new(ModuleHost::new(modules));
        let services = Rc::new(Session::new());
        *services.host.borrow_mut() = Rc::downgrade(&host);
        for (id, json) in [
            ("retroarch", r#"{"id": "retroarch", "kind": "retroarch"}"#),
            (
                "portmaster",
                r#"{"id": "portmaster", "launch": {"linux": [{"kind": "port", "argv": ["{file.path}"]}]}}"#,
            ),
            ("ppsspp", r#"{"id": "ppsspp", "kind": "standalone"}"#),
        ] {
            services.write(&format!("/usr/share/thimsy/emulators/{id}.json"), json);
        }
        services.write("/usr/lib/thimsy/libthimsy-plane.so", "elf");
        services.write(LAUNCH_JSON, RETROARCH_LAUNCH);
        Self { services, host }
    }

    /// Not started
    fn new() -> Self {
        Self::with(LaunchIo::default(), Vec::new())
    }

    pub fn start(&self) {
        let services: Rc<dyn Services> = Rc::clone(&self.services) as _;
        self.host.start(&services);
    }

    /// An image with no stage
    fn direct() -> Self {
        let rig = Self::new();
        rig.start();
        rig
    }

    /// An image with the stage
    fn staged() -> Self {
        Self::staged_with(Vec::new())
    }

    fn staged_with(more: Vec<Box<dyn Module>>) -> Self {
        let rig = Self::with(LaunchIo::default(), more);
        rig.install_stage();
        rig.start();
        rig
    }

    pub fn install_stage(&self) {
        use std::os::unix::fs::PermissionsExt;
        self.write(STAGE_MARKER, "");
        self.write("/usr/bin/thimsy-stage", "#!/bin/sh\n");
        let path = self.root().at("/usr/bin/thimsy-stage");
        let mode = std::fs::Permissions::from_mode(0o755);
        std::fs::set_permissions(thimsy_base::path(&path), mode).unwrap();
    }

    /// Sends a request as Nano does; what it is answered at once, empty when that comes later.
    #[track_caller]
    pub fn ask(&self, body: &str) -> String {
        let request = parse_request(body.as_bytes(), Some(&self.host.verbs())).expect(body);
        assert_eq!(request.verb, Verb::Module, "{body}");
        self.host.request(&request).unwrap_or_default()
    }

    pub fn launch_json(&self, json: &str) {
        self.write(LAUNCH_JSON, json);
    }

    /// Asks for a launch, which waits for Nano's exit, and Nano goes.
    #[track_caller]
    pub fn launch(&self, seq: u32) {
        assert_eq!(self.ask(&format!("{seq}:launch")), "");
        self.host.launch_ready();
    }

    /// The stage started last
    #[track_caller]
    pub fn stage(&self) -> Stage {
        let n = self.started() - 1;
        let files = self.spec(n).files;
        let end = files.iter().find(|(_, number)| *number == 3);
        Stage {
            n,
            end: Rc::clone(&end.expect("a stage").0),
            channel: self.last_watched.get(),
        }
    }

    /// The session reads what a stage said.
    pub fn read_from(&self, stage: &Stage) {
        self.host.fd_ready(stage.channel);
    }

    #[track_caller]
    pub fn says(&self, stage: &Stage, message: &str) {
        stage.say(message);
        self.read_from(stage);
    }

    /// The stage asks for its game and hears of it: the game's place among the children.
    #[track_caller]
    pub fn spawns(&self, stage: &Stage) -> usize {
        let game = self.started();
        let (_read, write) = std::io::pipe().unwrap();
        stage.say_with("spawn stderr", write.as_raw_fd());
        self.read_from(stage);
        assert_eq!(self.started(), game + 1);
        assert_eq!(stage.hears(), format!("spawned {}", self.pid(game)));
        game
    }

    /// A launch through to its running game
    #[track_caller]
    pub fn run(&self, seq: u32) -> Run {
        let before = self.started();
        self.launch(seq);
        assert_eq!(self.started(), before + 1);
        let stage = self.stage();
        stage.say("hello 1");
        let game = self.spawns(&stage);
        Run { stage, game }
    }

    /// Its game has gone, and its stage waits for the next one.
    #[track_caller]
    pub fn between(&self, run: &Run) {
        self.game_ends(run);
        self.says(&run.stage, "between");
    }

    /// Its game ends by SIGTERM, and the stage hears of it.
    #[track_caller]
    pub fn game_ends(&self, run: &Run) {
        self.end(run.game, SIGTERM);
        let exited = format!("exited {} signal 15", self.pid(run.game));
        assert_eq!(run.stage.hears(), exited);
    }

    /// Its game ends, then its stage.
    #[track_caller]
    pub fn both_end(&self, run: &Run) {
        self.end(run.game, SIGTERM);
        self.end(run.stage.n, SIGTERM);
    }

    pub fn sleep_step(&self, phase: SleepPhase) {
        let steps = self.host.sleep_steps();
        let mut steps = steps.iter().filter(|step| step.phase == phase);
        let step = steps.next().expect("a step");
        assert_eq!(step.module, "Launch");
        self.host.run_sleep_step(step.hook);
    }

    pub fn freeze(&self) {
        self.sleep_step(SleepPhase::PreSuspend);
    }

    pub fn thaw(&self) {
        self.sleep_step(SleepPhase::PostWake);
    }

    pub fn advance(&self, by: Ms) {
        self.clock.set(self.clock.get() + by);
        self.host.tick();
    }

    /// closeGame(now)'s wait
    pub fn close(&self, now: bool) -> Ms {
        self.host.close_game(now).wait
    }

    fn frozen(&self, launch: i32) -> String {
        self.read(&self.cgroup(&format!("launch-{launch}/game/cgroup.freeze")))
    }
}

pub fn closing(wait: Ms, running: bool) -> Closing {
    Closing { wait, running }
}

// ---- Other modules --------------------------------------------------------------------------------------------------

/// DUAL-1's DualScreen module, as the Launch module sees it: a descriptor for the game and one for the overlay, asked
/// for once Nano has gone and kept until the launch ends.
#[derive(Default)]
struct Lessor {
    ended: Rc<Cell<u32>>,
    leases: Vec<std::fs::File>,
}

impl Module for Lessor {
    fn name(&self) -> &'static str {
        "Lessor"
    }

    fn launch_fds(&mut self, _ctx: &Context, _game: &GameInfo) -> Vec<LaunchFd> {
        let mut lease = |to| {
            let file = std::fs::File::open("/dev/null").unwrap();
            let fd = file.as_raw_fd();
            self.leases.push(file);
            LaunchFd { fd, to }
        };
        vec![lease(LaunchFdFor::Game), lease(LaunchFdFor::Overlay)]
    }

    fn on_launch_ended(&mut self, _ctx: &Context) {
        self.ended.set(self.ended.get() + 1);
        self.leases.clear();
    }
}

/// The DisplayRoute module, as the Launch module sees it: told each game's screen before the game has a pid (empty for
/// the built-in one).
#[derive(Clone, Default)]
pub struct ScreenWatcher(pub Rc<RefCell<Vec<String>>>);

impl Module for ScreenWatcher {
    fn name(&self) -> &'static str {
        "ScreenWatcher"
    }

    fn on_launch_screen(&mut self, ctx: &Context, output: &[u8]) {
        self.0.borrow_mut().push(text(output));
        assert_eq!(ctx.store().get_or("sys.thimsy.game.pid", ""), b"");
    }
}

/// A module that gets a launch's files ready first (the ports' image, modules/ports_image.rs).
#[derive(Clone, Default)]
struct Files(Rc<FilesState>);

#[derive(Default)]
struct FilesState {
    ctx: RefCell<Option<Context>>,
    /// The definitions it prepared
    asked: RefCell<Vec<String>>,
}

impl Files {
    fn done(&self, result: Result<(), &str>) {
        let ctx = self.0.ctx.borrow().clone().expect("started");
        ctx.launch_files_done(result.map_err(str::to_owned));
    }

    fn asked(&self) -> Vec<String> {
        self.0.asked.borrow().clone()
    }
}

impl Module for Files {
    fn name(&self) -> &'static str {
        "Files"
    }

    fn start(&mut self, ctx: &Context) -> bool {
        *self.0.ctx.borrow_mut() = Some(ctx.clone());
        true
    }

    fn launch_files_ready(&mut self, _ctx: &Context, game: &GameInfo) -> bool {
        game.definition != b"ppsspp"
    }

    fn prepare_launch_files(&mut self, _ctx: &Context, game: &GameInfo) {
        self.0.asked.borrow_mut().push(text(&game.definition));
    }
}

fn with_files(stage: bool) -> (Rig, Files) {
    let files = Files::default();
    let rig = Rig::with(LaunchIo::default(), vec![Box::new(files.clone())]);
    if stage {
        rig.install_stage();
    }
    rig.start();
    (rig, files)
}

/// The Programs module, as the Launch module sees it (linux/docs/programs.md 4).
#[derive(Clone, Default)]
pub struct Programs(pub Rc<ProgramsState>);

#[derive(Default)]
pub struct ProgramsState {
    pub kernel: Rc<Kernel>,
    /// What it answers to each question, when that is not that all is well
    trouble: Cell<Option<&'static str>>,
    mount_trouble: Cell<Option<&'static str>>,
    done_trouble: Cell<Option<&'static str>>,
    calls: RefCell<String>,
}

impl ProgramsState {
    fn called(&self, what: &str, program: &[u8]) {
        *self.calls.borrow_mut() += &format!("{what} {};", text(program));
    }

    /// What it was asked since the last look
    pub fn calls(&self) -> String {
        self.calls.take()
    }
}

impl Module for Programs {
    fn name(&self) -> &'static str {
        "Programs"
    }

    fn program_trouble(&mut self, _ctx: &Context, argv: &[Vec<u8>]) -> Option<String> {
        self.0.called("ask", &argv[0]);
        self.0.trouble.get().map(str::to_owned)
    }

    fn mount_programs(
        &mut self,
        _ctx: &Context,
        argv: &[Vec<u8>],
    ) -> Result<Option<MountedPrograms>, String> {
        self.0.called("mount", &argv[0]);
        if let Some(why) = self.0.mount_trouble.get() {
            return Err(why.into());
        }
        let (kernel, id) = (&self.0.kernel, text(&argv[0]));
        let device = ProgramDevice {
            id: id.clone(),
            file: String::new(),
            name: String::new(),
            node: String::new(),
            hold: kernel.give("device"),
        };
        Ok(Some(MountedPrograms {
            trees: ProgramTrees {
                sys: FakeProgramSys::of(kernel),
                all: vec![(id, kernel.give("mount"))],
            },
            devices: Rc::new(ProgramDevices {
                drive: b"/storage/X".to_vec(),
                all: vec![device],
            }),
        }))
    }

    fn programs_done(&mut self, _ctx: &Context, programs: &ProgramDevices) -> Option<String> {
        self.0.called("done", programs.all[0].id.as_bytes());
        self.0.done_trouble.get().map(str::to_owned)
    }
}

fn with_programs(stage: bool) -> (Rig, Rc<ProgramsState>) {
    let programs = Programs::default();
    let state = Rc::clone(&programs.0);
    let rig = Rig::with(LaunchIo::default(), vec![Box::new(programs)]);
    if stage {
        rig.install_stage();
    }
    rig.start();
    (rig, state)
}

// ---- A launch -------------------------------------------------------------------------------------------------------

#[test]
fn with_no_stage_the_session_forks_the_game_itself() {
    let rig = Rig::direct();
    assert_eq!(rig.ask("1:launch"), ""); // answered once the game runs
    assert_eq!(rig.holds.get(), 1);
    assert_eq!(rig.started(), 0); // Nano has not exited yet
    rig.host.launch_ready(); // it has
    assert_eq!(rig.started(), 1);
    let game = rig.spec(0);
    assert_eq!(game.argv[0], b"/usr/bin/retroarch");
    assert!(game.new_session);
    assert!(game.pre_exec.is_some());
    assert_eq!(game.log_file, rig.root().at(GAME_LOG));
    // game.log is in Nano's folder: given again first, then opened without being made, so root never makes it there (PR
    // #98 review).
    assert_eq!(*rig.given_logs.borrow(), ["game.log"]);
    assert!(game.log_must_exist);
    let env = |name: &str| rig.env(0, name).unwrap_or("<unset>".into());
    assert_eq!(env("GALLIUM_DRIVER"), "softpipe");
    assert_eq!(env("LIBGL_ALWAYS_SOFTWARE"), "1");
    assert_eq!(env("SDL_VIDEODRIVER"), "kmsdrm");
    assert_eq!(env("LANG"), "en_US.UTF-8");
    assert_eq!(env("THIMSY_OVERLAY_SOCK"), "<unset>"); // no stage, no overlay
    assert_eq!(env("THIMSY_RESCUE_SOCK"), "<unset>");
    assert_eq!(env("LD_PRELOAD"), "/usr/lib/game-own.so"); // RetroArch links the hook
    assert_eq!(*rig.answers.borrow(), ["1:ok"]);
    assert_eq!(rig.value("sys.thimsy.game.pid"), rig.pid(0).to_string());
    assert_eq!(rig.value("sys.thimsy.game.definition"), "retroarch");
    assert_eq!(rig.value("sys.thimsy.game.kind"), "retroarch");
    assert_eq!(rig.value("sys.thimsy.stage.pid"), "");
    assert!(rig.exists(&rig.cgroup("launch-1/game")));
    assert!(rig.exists(&rig.cgroup("launch-1/stage")));
    assert_eq!(rig.jails.get(), 1); // the game gets Nano's eMMC jail (decision I40)

    // A sleep with no stage: the session freezes the game's cgroup itself, and thaws it.
    rig.freeze();
    assert_eq!(rig.frozen(1), "1");
    rig.thaw();
    assert_eq!(rig.frozen(1), "0");

    // A second launch while this one runs is refused.
    assert_eq!(
        rig.ask("2:launch"),
        "error:a launch is already starting or running"
    );

    rig.end(0, SIGTERM);
    assert!(rig.logged("cgroup.kill on launch-1"));
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.value("sys.thimsy.game.pid"), "");
    assert_eq!(rig.value("sys.thimsy.game.definition"), "");
    assert_eq!(rig.value("sys.thimsy.game.kind"), "");
    assert_eq!(rig.home_returns(), 1); // Nano comes back

    // The next launch is launch-2, and starts at once when Nano had already gone.
    rig.nano_up.set(false);
    assert_eq!(rig.ask("3:launch"), "");
    assert_eq!(rig.last_answer(), "3:ok");
    assert!(rig.there(2));
    rig.end(1, SIGTERM);
    assert_eq!(rig.home_returns(), 2);
}

#[test]
fn a_launch_waits_for_its_files() {
    let (rig, files) = with_files(false);
    rig.launch_json(PPSSPP_NEXT);
    assert_eq!(rig.ask("1:launch"), "");
    assert!(files.asked().is_empty()); // not while Nano still draws
    rig.host.launch_ready();
    assert_eq!(files.asked(), ["ppsspp"]);
    assert_eq!(rig.started(), 0);
    assert!(rig.answers.borrow().is_empty());
    assert_eq!(
        rig.ask("2:launch"),
        "error:a launch is already starting or running"
    );
    files.done(Ok(()));
    assert_eq!(rig.started(), 1);
    assert_eq!(rig.last_answer(), "1:ok");
    files.done(Err("late")); // nobody waits
    assert_eq!(rig.home_returns(), 0);
    rig.end(0, SIGTERM);
    assert_eq!(rig.home_returns(), 1);
    // A launch that needs none starts as ever.
    rig.launch_json(RETROARCH_LAUNCH);
    rig.nano_up.set(false);
    assert_eq!(rig.ask("3:launch"), "");
    assert_eq!(rig.last_answer(), "3:ok");
    assert_eq!(files.asked(), ["ppsspp"]);
    rig.end(1, SIGTERM);
}

#[test]
fn without_its_files_the_home_comes_back() {
    let (rig, files) = with_files(false);
    rig.launch_json(PPSSPP_NEXT);
    rig.launch(1);
    files.done(Err("no room"));
    assert_eq!(rig.started(), 0);
    assert_eq!(rig.answers.borrow().len(), 1);
    assert!(rig.last_answer().contains("1:error:no room"));
    assert_eq!(rig.home_returns(), 1);
    assert_eq!(rig.ask("2:launch"), ""); // and the next one is taken
}

#[test]
fn a_power_off_drops_a_launch_that_waits_for_its_files() {
    let (rig, files) = with_files(false);
    rig.launch_json(PPSSPP_NEXT);
    rig.launch(1);
    assert_eq!(rig.close(false), 0);
    assert_eq!(rig.last_answer(), "1:error:the session closes everything");
    files.done(Ok(()));
    assert_eq!(rig.started(), 0);
}

// ---- Programs from the games drive ----

#[test]
fn a_program_that_is_not_there_is_said_while_nano_is_up() {
    let (rig, p) = with_programs(false);
    p.trouble.set(Some("program:missing:ppsspp"));
    rig.launch_json(PPSSPP_NEXT);
    rig.set("sys.thimsy.launch.next_kind", "app"); // the program's trouble says more
    assert_eq!(rig.ask("1:launch"), "error:program:missing:ppsspp");
    assert_eq!(rig.holds.get(), 0);
    assert_eq!(rig.started(), 0);
    assert!(
        rig.toast().contains(r#""arg":"program:missing:ppsspp""#),
        "{}",
        rig.toast()
    );
    assert_eq!(p.calls(), "ask /usr/bin/PPSSPPSDL;");
    p.trouble.set(None); // got back: it starts
    rig.launch(2);
    assert_eq!(rig.last_answer(), "2:ok");
    rig.end(0, SIGTERM);
}

#[test]
fn a_programs_mounts_last_as_long_as_its_launch() {
    let (rig, p) = with_programs(false);
    assert_eq!(rig.ask("1:launch"), "");
    assert!(p.kernel.open().is_empty()); // Nano still draws
    rig.host.launch_ready();
    // The child has its mounts; the session keeps the device, by which it asks for damage at the end.
    assert_eq!(p.kernel.open(), ["device"]);
    assert_eq!(
        p.calls(),
        "ask /usr/bin/retroarch;mount /usr/bin/retroarch;"
    );
    rig.end(0, SIGTERM);
    assert!(p.kernel.nothing_left());
    assert_eq!(p.calls(), "done /usr/bin/retroarch;");
    assert!(!rig.toast().contains("program:"), "{}", rig.toast());
}

#[test]
fn a_program_that_does_not_mount_brings_nano_back_with_its_name() {
    let (rig, p) = with_programs(false);
    p.mount_trouble.set(Some("program:damaged:retroarch"));
    rig.launch(1);
    assert_eq!(rig.started(), 0);
    assert_eq!(rig.last_answer(), "1:error:program:damaged:retroarch");
    assert_eq!(rig.home_returns(), 1);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert!(
        rig.toast().contains(r#""arg":"program:damaged:retroarch""#),
        "{}",
        rig.toast()
    );
}

#[test]
fn under_a_stage_a_program_that_does_not_mount_is_named_too() {
    let (rig, p) = with_programs(true);
    p.mount_trouble.set(Some("program:failed:retroarch"));
    rig.launch(1);
    let stage = rig.stage();
    rig.says(&stage, "spawn");
    assert_eq!(stage.hears(), "spawn-failed program:failed:retroarch");
    rig.exits(stage.n, 1);
    assert_eq!(rig.home_returns(), 1);
    assert!(
        rig.toast().contains(r#""arg":"program:failed:retroarch""#),
        "{}",
        rig.toast()
    );
}

#[test]
fn a_program_that_proved_damaged_as_it_ran() {
    let (rig, p) = with_programs(false);
    p.done_trouble.set(Some("program:damaged:retroarch"));
    rig.launch(1);
    rig.end(0, SIGTERM);
    assert!(
        rig.toast().contains(r#""arg":"program:damaged:retroarch""#),
        "{}",
        rig.toast()
    );
    // At a power-off nobody is there to read it.
    rig.removes_toast();
    rig.nano_up.set(false);
    assert_eq!(rig.ask("2:launch"), "");
    rig.set("sys.thimsy.shutdown_started", "1");
    rig.end(rig.started() - 1, SIGTERM);
    assert!(!rig.toast().contains("program:"), "{}", rig.toast());
}

#[test]
fn the_next_games_programs_take_the_place_of_the_lasts() {
    let (rig, p) = with_programs(true);
    let run = rig.run(1);
    assert_eq!(rig.started(), 2);
    rig.between(&run);
    rig.launch_json(PPSSPP_NEXT);
    p.calls();
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(run.stage.hears(), "next");
    let game = rig.spawns(&run.stage);
    assert_eq!(game, 2);
    assert_eq!(
        p.calls(),
        "ask /usr/bin/PPSSPPSDL;done /usr/bin/retroarch;mount /usr/bin/PPSSPPSDL;"
    );
    assert_eq!(p.kernel.open().len(), 1);
    rig.end(game, SIGTERM);
    run.stage.hears();
    rig.end(run.stage.n, SIGTERM);
    assert!(p.kernel.nothing_left());
}

#[test]
fn a_next_game_whose_program_is_not_there_ends_the_launch() {
    let (rig, p) = with_programs(true);
    let run = rig.run(1);
    rig.between(&run);
    rig.launch_json(PPSSPP_NEXT);
    p.trouble.set(Some("program:other:ppsspp"));
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(rig.last_answer(), "2:error:program:other:ppsspp");
    assert_eq!(run.stage.hears(), "close");
    rig.exits(run.stage.n, 4);
    assert!(
        rig.toast().contains(r#""arg":"program:other:ppsspp""#),
        "{}",
        rig.toast()
    );
}

/// The covers of the launches (io/drive_covers.rs); fake hardware says what it would cover. The Programs module asks
/// for them from within a launch's own call, when its look has made the folders on a drive: they come once that is over.
#[test]
fn the_covers_asked_for_within_a_launchs_own_call_come_after_it() {
    struct Covers;
    impl Module for Covers {
        fn name(&self) -> &'static str {
            "Programs"
        }
        fn program_trouble(&mut self, ctx: &Context, _argv: &[Vec<u8>]) -> Option<String> {
            ctx.cover_drive(b"/storage/X", true);
            ctx.log("asked");
            None
        }
    }
    let covers = "Launch: covers on /storage/X";
    let rig = Rig::with(LaunchIo::default(), vec![Box::new(Covers)]);
    rig.start();
    rig.host.cover_drive(b"/storage/X", true);
    assert!(!rig.logged(covers)); // a system without the list
    rig.write("/usr/share/thimsy/programs.json", "{}");
    assert_eq!(rig.ask("1:launch"), "");
    let logs = rig.logs.borrow();
    let at = |line: &str| logs.iter().position(|l| l.contains(line)).expect(line);
    assert!(at("Programs: asked") < at("waiting for Nano to exit"));
    assert!(at("waiting for Nano to exit") < at(covers));
}

/// The stage waits a short time for its next game; one whose files take long gets a launch of its own.
#[test]
fn a_next_game_that_needs_its_files_starts_in_a_launch_of_its_own() {
    let (rig, files) = with_files(true);
    let run = rig.run(1);
    rig.between(&run);
    rig.launch_json(PPSSPP_NEXT);
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(rig.last_answer(), "2:ok");
    rig.end(run.stage.n, SIGTERM);
    assert_eq!(files.asked(), ["ppsspp"]);
    let started = rig.started();
    files.done(Ok(()));
    assert_eq!(rig.started(), started + 1);
    assert_eq!(rig.home_returns(), 0); // no home between the two
    assert!(rig.there(2));
}

#[test]
fn the_stage_asks_for_the_game_over_the_launch_channel() {
    let rig = Rig::staged();
    rig.launch(1);
    assert_eq!(rig.started(), 1);
    let spec = rig.spec(0);
    let root = text(rig.root().path());
    let want = format!(
        "{root}/usr/bin/thimsy-stage --display kms --def retroarch --output DSI-1 --rotation 270 --cgroup \
         {root}{CGROUPS}/launch-1/game --launch {root}/run/thimsy/launch.json --sysfs {root}/sys"
    );
    assert_eq!(texts(&spec.argv), want.split(' ').collect::<Vec<_>>());
    let env = |name: &str| rig.env(0, name).unwrap_or("<unset>".into());
    assert_eq!(env("THIMSY_LAUNCH_ID"), "1");
    // The GPU pack's, for the overlay the stage starts; nothing else of a game's environment.
    assert_eq!(env("GALLIUM_DRIVER"), "softpipe");
    assert_eq!(env("LIBGL_ALWAYS_SOFTWARE"), "1");
    assert_eq!(env("LD_PRELOAD"), "<unset>");
    assert_eq!(env("SDL_VIDEODRIVER"), "<unset>");
    assert_eq!(env("HOME"), format!("{root}/storage")); // the overlay is Nano too
    let cache = format!("{root}/storage/.cache/thimsy");
    assert_eq!(env("XDG_CACHE_HOME"), cache);
    assert_eq!(env("THIMSY_LAUNCH_KIND"), "retroarch");
    let cgroup = format!("{CGROUPS}/launch-1");
    assert_eq!(env("THIMSY_LAUNCH_CGROUP"), cgroup);
    let log = rig.root().at("/run/thimsy/log/stage.log");
    assert_eq!(spec.log_file, log);
    assert!(!spec.log_must_exist); // root's own log folder: made as usual
    assert!(rig.given_logs.borrow().is_empty());
    assert_eq!(rig.value("sys.thimsy.stage.pid"), rig.pid(0).to_string());
    assert_eq!(rig.last_answer(), "1:ok");
    let stage = rig.stage();
    assert!(rig.watched.borrow().contains(&stage.channel));

    // hello, then spawn with the write end of a log pipe.
    let (_read, write) = std::io::pipe().unwrap();
    stage.say("hello 1");
    stage.say_with("spawn stderr", write.as_raw_fd());
    rig.read_from(&stage);
    assert_eq!(rig.started(), 2);
    assert!(rig.spec(1).log_must_exist);
    assert_eq!(*rig.given_logs.borrow(), ["game.log"]);
    let env = |name: &str| rig.env(1, name).unwrap_or_default();
    assert_eq!(env("THIMSY_OVERLAY_SOCK"), "/run/thimsy/overlay.sock");
    assert_eq!(env("THIMSY_RESCUE_SOCK"), "/run/thimsy/rescue.sock");
    let game = rig.pid(1).to_string();
    // The pidfd comes with it (Linux 5.3+).
    assert_eq!(stage.hears_with_fd(), (format!("spawned {game}"), true));
    // The game is in its cgroup by then, put there by the session (this child never joins by itself): the stage takes
    // an empty one for a game that has ended.
    let procs = rig.read(&rig.cgroup("launch-1/game/cgroup.procs"));
    assert_eq!(procs, game);
    assert_eq!(rig.value("sys.thimsy.game.pid"), game);
    assert_eq!(rig.jails.get(), 2); // the stage and the game each get Nano's eMMC jail
    // One game per launch.
    rig.says(&stage, "spawn");
    assert_eq!(stage.hears(), "spawn-failed one game per launch");

    // A sleep the stage answers: the session freezes nothing itself.
    stage.say("frozen sleep"); // answered ahead, read by the step's wait
    rig.freeze();
    assert_eq!(stage.hears(), "freeze sleep");
    assert_eq!(rig.frozen(1), "0\n");
    stage.say("thawed sleep");
    rig.thaw();
    assert_eq!(stage.hears(), "thaw sleep");

    // A sleep the stage does not answer in 500 ms: the session freezes the cgroup itself; the stage answers the thaw,
    // so it is slow, not hung.
    rig.freeze();
    assert_eq!(stage.hears(), "freeze sleep");
    assert_eq!(rig.frozen(1), "1");
    assert!(rig.logged("did not answer freeze sleep"));
    stage.say("thawed sleep");
    rig.thaw();
    assert_eq!(rig.frozen(1), "0");
    assert_eq!(stage.hears(), "thaw sleep");

    // The game ends: the stage is told; the stage exits; the launch is cleaned up.
    rig.end(1, SIGTERM);
    assert_eq!(stage.hears(), format!("exited {game} signal 15"));
    assert_eq!(rig.value("sys.thimsy.game.pid"), "");
    assert_eq!(rig.home_returns(), 0); // the stage still runs
    rig.end(0, SIGTERM);
    assert_eq!(rig.home_returns(), 1);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.value("sys.thimsy.stage.pid"), "");
    assert_eq!(rig.value("sys.thimsy.game.definition"), "");
    assert!(rig.watched.borrow().is_empty());
}

/// DUAL-1: a module's launch descriptors reach the stage (--lease-fd, for the overlay) and the game
/// (THIMSY_DRM_LEASE_FD), and the module hears the launch's end before the session restarts Nano.
#[test]
fn a_launchs_display_leases_reach_the_stage_and_the_game() {
    let lessor = Lessor::default();
    let ended = Rc::clone(&lessor.ended);
    let rig = Rig::staged_with(vec![Box::new(lessor)]);
    let run = rig.run(1);
    let argv = texts(&rig.spec(0).argv);
    let number = STAGE_LEASE_NUMBER.to_string();
    assert_eq!(argv[argv.len() - 2..], ["--lease-fd", &number]);
    assert_eq!(rig.env(0, "THIMSY_DRM_LEASE_FD"), None);
    assert_eq!(rig.env(1, "THIMSY_DRM_LEASE_FD").as_deref(), Some("9"));
    let numbers = |n| {
        let files = rig.spec(n).files;
        files.iter().map(|(_, number)| *number).collect::<Vec<_>>()
    };
    assert_eq!(numbers(0), [3, STAGE_LEASE_NUMBER]);
    assert_eq!(numbers(1), [9]);
    rig.end(run.game, SIGTERM);
    assert_eq!(ended.get(), 0);
    rig.end(run.stage.n, SIGTERM);
    assert_eq!(ended.get(), 1);
    assert_eq!(rig.home_returns(), 1);
}

// ---- Power-offs and sleeps ------------------------------------------------------------------------------------------

/// STAGE-2 (W40-D1): a power-off or reboot closes the game through the stage's ladder, on the launch channel, and waits
/// as long as the ladder runs; with no stage the module leaves it to the session.
#[test]
fn a_power_off_closes_the_game_through_the_stages_ladder() {
    let rig = Rig::direct();
    assert_eq!(rig.close(false), 0); // no launch
    rig.install_stage();
    let run = rig.run(1);

    assert_eq!(rig.close(false), CLOSE_WAIT); // the stage's 3 s + 3 s ladder and a second
    assert_eq!(run.stage.hears(), "close");
    assert!(rig.logged("asked the stage to close launch 1"));
    assert_eq!(rig.close(true), STAGE_KILL_MS);
    assert_eq!(run.stage.hears(), "close now");
    rig.set(AUTOSAVE_KEY, "1");
    assert_eq!(rig.close(true), STAGE_KILL_MS);
    assert_eq!(run.stage.hears(), "close now"); // a kill writes nothing, whatever the launch has

    // The stage gone: nothing to ask, the session closes the game itself.
    rig.game_ends(&run);
    rig.end(run.stage.n, SIGTERM);
    assert_eq!(rig.close(false), 0);
}

/// A program that saves for longer (Joey64: up to 12 s, its definition asks 15 s) is waited for.
#[test]
fn a_power_off_waits_the_launchs_own_grace() {
    let rig = Rig::staged();
    rig.launch_json(
        r#"{"version": 1, "definition": "ppsspp", "kind": "standalone", "argv": ["/usr/bin/ppsspp", "/r/a.iso"],
            "close": "sigterm", "close_grace_ms": 15000}"#,
    );
    let run = rig.run(1);
    assert_eq!(rig.close(false), 19000);
    assert_eq!(run.stage.hears(), "close");
    assert_eq!(rig.close(true), STAGE_KILL_MS);
    assert_eq!(run.stage.hears(), "close now");
    rig.both_end(&run);
}

#[test]
fn with_no_stage_a_power_off_is_the_sessions_own_close() {
    let rig = Rig::direct();
    rig.launch(1);
    assert_eq!(rig.started(), 1);
    assert_eq!(rig.close(false), 0);
    rig.end(0, SIGTERM);
}

#[test]
fn a_stage_that_answers_neither_freeze_nor_thaw_is_hung() {
    let rig = Rig::staged();
    let run = rig.run(1);
    rig.freeze();
    rig.thaw();
    assert!(rig.logged("answered neither freeze nor thaw"));
    assert!(rig.logged("cgroup.kill on launch-1"));
    // The kill reached both groups (the fake tree kills nothing itself).
    rig.killed(run.game);
    assert_eq!(rig.home_returns(), 0);
    rig.killed(run.stage.n);
    assert_eq!(rig.home_returns(), 1);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
}

#[test]
fn a_thaw_the_stage_does_not_answer_is_done_by_the_session() {
    let rig = Rig::staged();
    let run = rig.run(1);
    // The stage answers the freeze and freezes the cgroup itself (written here, as the stage would).
    run.stage.say("frozen sleep");
    rig.freeze();
    assert_eq!(run.stage.hears(), "freeze sleep");
    rig.write(&rig.cgroup("launch-1/game/cgroup.freeze"), "1");
    // It does not answer the thaw within 500 ms: the session thaws the cgroup; the launch goes on.
    rig.thaw();
    assert_eq!(run.stage.hears(), "thaw sleep");
    assert_eq!(rig.frozen(1), "0");
    assert!(!rig.logged("answered neither freeze nor thaw"));
    let game = rig.pid(run.game).to_string();
    assert_eq!(rig.value("sys.thimsy.game.pid"), game);
    rig.game_ends(&run);
    rig.end(run.stage.n, SIGTERM);
    assert_eq!(rig.home_returns(), 1);
}

#[test]
fn a_stage_that_starts_no_game_is_ended() {
    let rig = Rig::staged();
    rig.gpu.borrow_mut().clear();
    rig.launch(1);
    rig.advance(15000);
    assert!(rig.logged("asked for no game in time"));
    rig.killed(0);
    assert_eq!(rig.home_returns(), 1);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
}

/// With the software GPU driver the stage may hold the game back for 20 s (its card_free).
#[test]
fn a_stage_that_holds_the_game_for_the_software_driver_is_not_ended() {
    let rig = Rig::staged();
    rig.launch(1);
    rig.advance(30000);
    assert!(!rig.logged("asked for no game in time"));
    rig.advance(5000);
    assert!(rig.logged("asked for no game in time"));
    rig.killed(0);
    assert_eq!(rig.home_returns(), 1);
}

// ---- Refusals -------------------------------------------------------------------------------------------------------

#[test]
fn refusals() {
    let rig = Rig::direct();
    // A launch.json that calls itself a port, for a definition that is not one (OA-45).
    rig.launch_json(r#"{"definition": "ppsspp", "kind": "port", "argv": ["/usr/bin/PPSSPPSDL"]}"#);
    assert_eq!(
        rig.ask("1:launch"),
        "error:launch.json says kind port, the definition says standalone"
    );
    rig.launch_json(NO_SUCH);
    assert_eq!(rig.ask("2:launch"), "error:no definition nosuch");
    // A user definition is read first, but not in safe mode; safe mode starts no port.
    let mine = "/storage/.config/thimsy/emulators/mine.json";
    rig.write(mine, r#"{"kind": "standalone"}"#);
    rig.launch_json(r#"{"definition": "mine", "argv": ["/a"]}"#);
    rig.set("sys.thimsy.safe_mode", "1");
    assert_eq!(
        rig.ask("3:launch"),
        "error:no definition mine (safe mode: shipped ones only)"
    );
    rig.launch_json(r#"{"definition": "portmaster", "argv": ["/p.sh"]}"#);
    assert_eq!(rig.ask("4:launch"), "error:safe mode starts no ports");
    rig.set("sys.thimsy.safe_mode", "");
    assert_eq!(rig.ask("5:launch:x"), "error:launch takes no argument");
    // The session refuses to hold Nano (a game Nano started runs).
    let why = "a game Nano started is still running";
    rig.refuse_hold.set(Some(why));
    assert_eq!(rig.ask("6:launch"), format!("error:{why}"));
    assert_eq!(rig.holds.get(), 1);
    assert_eq!(rig.started(), 0);
    rig.remove(LAUNCH_JSON);
    assert_eq!(rig.ask("7:launch"), "error:no /run/thimsy/launch.json");
}

/// PR 160: a file of the user's that Nano refused (cut short, or RetroArch's id) stays in the user's folder. The launch
/// that Nano built from the shipped definition starts all the same.
#[test]
fn a_shipped_launch_ignores_the_users_file() {
    let rig = Rig::direct();
    let users = "/storage/.config/thimsy/emulators";
    rig.write(&format!("{users}/ppsspp.json"), r#"{"id": "ppsspp", "#);
    rig.launch_json(
        r#"{"definition": "ppsspp", "definition_from": "user", "argv": ["/usr/bin/ppsspp"]}"#,
    );
    let bad = format!("error:{users}/ppsspp.json is not");
    assert!(rig.ask("1:launch").starts_with(&bad));
    assert_eq!(rig.holds.get(), 0);
    let standalone = r#"{"id": "retroarch", "kind": "standalone"}"#;
    rig.write(&format!("{users}/retroarch.json"), standalone);
    rig.launch_json(
        r#"{"definition": "retroarch", "definition_from": "elsewhere", "argv": ["/a"]}"#,
    );
    assert_eq!(
        rig.ask("2:launch"),
        "error:launch.json: \"definition_from\" must be user or image"
    );
    rig.launch_json(
        r#"{"definition": "retroarch", "definition_from": "image", "kind": "retroarch", "argv": ["/a"]}"#,
    );
    assert_eq!(rig.ask("3:launch"), ""); // answered when the game runs
    assert_eq!(rig.holds.get(), 1);
}

/// PR 160: Nano has gone by the time a launch from the home is refused, and nobody reads the answer: the home that
/// starts next says it, for a refusal of the session's and for one of Nano's own (launch:failed).
#[test]
fn a_refused_launch_leaves_the_notice() {
    let rig = Rig::direct();
    rig.launch_json(NO_SUCH);
    assert_eq!(rig.ask("1:launch"), "error:no definition nosuch");
    assert!(rig.has_failed_notice());

    rig.removes_toast();
    rig.set("sys.thimsy.launch.next_kind", "app");
    assert_eq!(rig.ask("2:launch:failed"), "ok");
    assert!(rig.toast().contains("\"arg\":\"app\""));
    assert_eq!(rig.value("sys.thimsy.launch.next_kind"), ""); // the next failure is not named after this one
    assert_eq!(rig.holds.get(), 0); // nothing starts, Nano is not held

    // While a launch starts there is no home to say it at.
    rig.removes_toast();
    rig.launch_json(RETROARCH_LAUNCH);
    assert_eq!(rig.ask("3:launch"), "");
    assert_eq!(
        rig.ask("4:launch:failed"),
        "error:a launch is already starting or running"
    );
    assert_eq!(rig.toast(), "");
}

#[test]
fn a_port_definition_launches_a_port() {
    let rig = Rig::direct();
    rig.launch_json(PORT_LAUNCH);
    rig.launch(1);
    assert_eq!(rig.started(), 1);
    // hook defaults to preload for a port: the hook library is there, so it is preloaded.
    let hook = "/usr/lib/thimsy/libthimsy-plane.so";
    assert_eq!(rig.env(0, "LD_PRELOAD").as_deref(), Some(hook));
    assert_eq!(rig.last_answer(), "1:ok");
}

#[test]
fn the_session_knows_while_a_port_may_run() {
    let rig = Rig::direct();
    assert_eq!(rig.ports.take(), [(false, 0)]); // at the start, always: nothing is left
    rig.launch(1); // RetroArch: a device made through uinput is not its
    assert_eq!(rig.started(), 1);
    rig.end(0, SIGTERM);
    assert!(rig.ports.borrow().is_empty());

    rig.launch_json(PORT_LAUNCH);
    rig.launch(2);
    assert_eq!(rig.started(), 2);
    assert_eq!(*rig.ports.borrow(), [(true, 1)]); // before its first process
    rig.end(1, SIGTERM);
    assert_eq!(*rig.ports.borrow(), [(true, 1), (false, 2)]);
}

#[test]
fn nano_that_does_not_exit_is_killed_and_the_launch_starts() {
    let rig = Rig::direct();
    assert_eq!(rig.ask("1:launch"), "");
    rig.advance(NANO_EXIT_WAIT_MS - 1); // its menu goes after the request (CU-NANO-HEAP-2)
    assert_eq!(rig.kills.get(), 0);
    rig.advance(1);
    assert_eq!(rig.kills.get(), 1);
    assert_eq!(rig.cancels.get(), 0);
    assert_eq!(rig.started(), 0); // not before it has gone
    rig.advance(60000);
    assert_eq!(rig.kills.get(), 1);
    rig.host.launch_ready();
    assert_eq!(rig.started(), 1);
    assert_eq!(rig.last_answer(), "1:ok");
    assert_eq!(rig.toast(), "");
}

#[test]
fn a_nano_whose_core_is_written_is_waited_for() {
    let rig = Rig::direct();
    assert_eq!(rig.ask("1:launch"), "");
    rig.writes_core.set(true);
    rig.advance(NANO_EXIT_WAIT_MS);
    for _ in 0..80 {
        rig.advance(NANO_CORE_LOOK_MS);
    }
    assert_eq!(rig.kills.get(), 81);
    assert!(!rig.logged("it is killed"));
    rig.host.launch_ready(); // written: it has gone
    assert_eq!(rig.started(), 1);
    rig.advance(NANO_CORE_LOOK_MS);
    assert_eq!(rig.kills.get(), 81);
}

#[test]
fn a_power_off_while_nano_goes_drops_the_launch() {
    let rig = Rig::direct();
    assert_eq!(rig.ask("1:launch"), "");
    rig.close(false);
    assert_eq!(rig.cancels.get(), 1);
    assert_eq!(rig.last_answer(), "1:error:the session closes everything");
    // A late BeginLaunch finds nothing to start and lets Nano go.
    rig.host.launch_ready();
    assert_eq!(rig.started(), 0);
    assert_eq!(rig.home_returns(), 1);
}

#[test]
fn leftovers_at_the_start_and_the_session_stopping() {
    let rig = Rig::new();
    // An earlier session's launch-7, and its keys.
    let tree = CgroupTree::new(rig.root().at("/sys/fs/cgroup"), true);
    assert_eq!(tree.ensure_mounted(b""), Ok(())); // the fake tree's folder, as the session makes it
    assert_eq!(tree.make_launch(7, None), Ok(()));
    rig.set("sys.thimsy.stage.pid", "999999");
    rig.set("sys.thimsy.game.definition", "old");
    rig.set("sys.thimsy.game.kind", "standalone");
    rig.start();
    assert!(!rig.exists(&rig.cgroup("launch-7")));
    assert!(rig.logged("launch-7 left by an earlier session: killed and removed"));
    assert_eq!(rig.value("sys.thimsy.stage.pid"), "");
    assert_eq!(rig.value("sys.thimsy.game.definition"), "");
    assert_eq!(rig.value("sys.thimsy.game.kind"), "");

    rig.launch(1);
    assert_eq!(rig.started(), 1);
    rig.host.stop();
    assert!(rig.logged("the session stops: ending launch 1"));
    assert_eq!(rig.home_returns(), 0); // the session is stopping: Nano is not started again
    assert_eq!(rig.value("sys.thimsy.game.definition"), "");
    rig.killed(0);
}

// ---- Parity item 4: next in the same launch -------------------------------------------------------------------------

#[test]
fn next_starts_the_new_game_in_the_same_launch() {
    let screens = ScreenWatcher::default();
    let rig = Rig::staged_with(vec![Box::new(screens.clone())]);
    let run = rig.run(1);
    // Old game gone, stage between.
    rig.between(&run);
    assert_eq!(rig.value("sys.thimsy.game.pid"), "");
    // New launch.json: ppsspp standalone.
    rig.launch_json(PPSSPP_NEXT);
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(run.stage.hears(), "next");
    assert_eq!(rig.value("sys.thimsy.game.kind"), "standalone"); // before the game is there to read the pad
    let game = rig.spawns(&run.stage);
    assert_eq!(*screens.0.borrow(), ["DSI-1", ""]); // each launch.json's own
    assert_eq!(rig.spec(game).argv[0], b"/usr/bin/PPSSPPSDL");
    assert_eq!(rig.last_answer(), "2:ok");
    assert_eq!(rig.value("sys.thimsy.game.pid"), rig.pid(game).to_string());
    assert_eq!(rig.value("sys.thimsy.game.definition"), "ppsspp");
    assert!(rig.there(1)); // same launch
    assert_eq!(rig.home_returns(), 0);
    rig.end(game, SIGTERM);
    rig.end(run.stage.n, SIGTERM);
    assert_eq!(rig.home_returns(), 1);
}

#[test]
fn next_before_between_is_refused() {
    let rig = Rig::staged();
    let run = rig.run(1);
    assert_eq!(rig.ask("2:next"), "error:not between games");
    // The running game is not closed by a stray next.
    rig.game_ends(&run);
    rig.end(run.stage.n, SIGTERM);
}

#[test]
fn next_with_a_refused_definition_ends_the_launch() {
    let rig = Rig::staged();
    let run = rig.run(1);
    rig.between(&run);
    rig.launch_json(NO_SUCH);
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(rig.last_answer(), "2:error:no definition nosuch");
    assert_eq!(run.stage.hears(), "close"); // in Between, the launch ends
    rig.exits(run.stage.n, 4);
    assert_eq!(rig.home_returns(), 1);
}

#[test]
fn status_4_starts_the_home_with_the_launch_failed_notice() {
    let rig = Rig::staged();
    let run = rig.run(1);
    rig.game_ends(&run);
    rig.exits(run.stage.n, 4);
    assert_eq!(rig.home_returns(), 1);
    assert!(rig.has_failed_notice());
    assert!(rig.toast().contains("\"arg\":\"\"")); // nothing named: a game
    assert_ne!(rig.value(TOAST_KEY), "");
}

/// The notice's argument is what Nano's switch said it was starting (sys.thimsy.launch.next_kind), and the key does not
/// outlive the launch: the next failure is not named after this one.
#[test]
fn the_launch_failed_notice_names_an_app() {
    let rig = Rig::staged();
    for (seq, kind, arg) in [(1, "app", "app"), (2, "game", ""), (3, "", "")] {
        let run = rig.run(seq);
        rig.game_ends(&run);
        if !kind.is_empty() {
            rig.set("sys.thimsy.launch.next_kind", kind);
        }
        rig.exits(run.stage.n, 4);
        assert_eq!(rig.home_returns(), seq);
        assert_eq!(rig.value("sys.thimsy.launch.next_kind"), "");
        let named = format!("\"arg\":\"{arg}\"");
        assert!(rig.toast().contains(&named), "{kind}: {}", rig.toast());
    }
}

// ---- CU-ARCD-APPS-PM-2: PortMaster's browser ended two seconds after its start and only the menu came back ----------

fn end_rig() -> Rig {
    let rig = Rig::staged();
    let gui = r#"{"id": "portmaster-gui", "kind": "app"}"#;
    rig.write("/usr/share/thimsy/emulators/portmaster-gui.json", gui);
    rig.write(GAME_LOG, "an earlier game's line\n");
    rig
}

impl Rig {
    #[track_caller]
    fn run_of(&self, seq: u32, definition: &str) -> Run {
        self.launch_json(&format!(
            "{{\"definition\": \"{definition}\", \"argv\": [\"/a\"]}}"
        ));
        self.run(seq)
    }

    /// Its game exits with a code after so long, then its stage with one.
    #[track_caller]
    fn both_exit(&self, run: &Run, ran: Ms, code: i32, stage_code: i32) {
        let ended = self.home_returns();
        self.clock.set(self.clock.get() + ran);
        self.exits(run.game, code);
        self.exits(run.stage.n, stage_code);
        assert_eq!(self.home_returns(), ended + 1);
    }
}

#[test]
fn a_program_that_never_drew_is_named_and_its_last_lines_are_logged() {
    let rig = end_rig();
    let run = rig.run_of(1, "portmaster-gui");
    rig.write(
        GAME_LOG,
        "an earlier game's line\nportmaster: copying\n\x1b[31mTraceback\x1b[0m\n\n\
         FileNotFoundError: [Errno 2] No such file or directory: 'pgrep'\n",
    );
    rig.both_exit(&run, 2000, 0, 5); // exit code 0: it caught its own error
    assert!(rig.logged("portmaster-gui ended by itself after 2000 ms (exit 0), without a frame"));
    assert!(rig.logged("  | FileNotFoundError: [Errno 2] No such file or directory: 'pgrep'"));
    assert!(rig.logged("  | portmaster: copying"));
    assert!(!rig.logged("an earlier game's line"));
    assert!(rig.has_failed_notice());
    assert!(rig.toast().contains("\"arg\":\"app\""));
}

#[test]
fn an_error_at_once_is_a_failed_start_even_after_a_frame() {
    assert_eq!(FAILED_START, nano_rules::launch_guard::START_WATCH_MS);
    let rig = end_rig();
    let run = rig.run_of(1, "ppsspp");
    rig.both_exit(&run, FAILED_START - 1, 1, 0);
    assert!(rig.logged("ppsspp ended by itself after 29999 ms (exit 1), its last lines:"));
    assert!(rig.toast().contains("\"arg\":\"\"")); // a game
}

#[test]
fn an_error_later_is_only_logged() {
    let rig = end_rig();
    let run = rig.run_of(1, "ppsspp");
    rig.both_exit(&run, FAILED_START, 1, 0);
    assert!(rig.logged("ppsspp ended by itself after 30000 ms (exit 1)"));
    assert_eq!(rig.toast(), "");
}

#[test]
fn a_quick_quit_in_the_programs_own_menu_is_only_logged() {
    let rig = end_rig();
    let run = rig.run_of(1, "ppsspp");
    rig.both_exit(&run, 5000, 0, 0);
    assert!(rig.logged("ppsspp ended by itself after 5000 ms (exit 0)"));
    assert_eq!(rig.toast(), "");
}

#[test]
fn an_ordinary_end_says_nothing() {
    let rig = end_rig();
    let run = rig.run_of(1, "ppsspp");
    rig.both_exit(&run, 600_000, 0, 0);
    assert!(!rig.logged("ended by itself"));
    assert_eq!(rig.toast(), "");
}

#[test]
fn a_program_that_was_closed_did_not_fail() {
    let rig = end_rig();
    let run = rig.run_of(1, "ppsspp");
    rig.says(&run.stage, "signal term"); // Close Game: the stage asks the session
    rig.both_exit(&run, 1000, 1, 0);
    // RetroArch is asked on its own socket.
    let run = rig.run_of(2, "retroarch");
    rig.set(GAME_CLOSING_KEY, "1");
    rig.both_exit(&run, 1000, 1, 0);
    assert_eq!(rig.value(GAME_CLOSING_KEY), ""); // also when its stage did not clear it
    let run = rig.run_of(3, "ppsspp"); // a power-off
    rig.close(false);
    rig.both_exit(&run, 1000, 1, 0);
    assert!(!rig.logged("ended by itself"));
    assert_eq!(rig.toast(), "");
}

// ---- A sleep during a switch ----------------------------------------------------------------------------------------

#[test]
fn sleep_waits_for_the_spawn_in_between() {
    let rig = Rig::staged();
    let run = rig.run(1);
    rig.between(&run);
    rig.launch_json(PPSSPP_NEXT);
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(run.stage.hears(), "next");
    // The spawn and the freeze answer are queued; the sleep step waits for the spawn first.
    run.stage.say("spawn");
    run.stage.say("frozen sleep");
    rig.freeze();
    assert_eq!(rig.started(), 3);
    assert_eq!(rig.last_answer(), "2:ok");
    // spawned + freeze sleep were sent (order: spawned, then freeze).
    assert_eq!(run.stage.hears(), format!("spawned {}", rig.pid(2)));
    assert_eq!(run.stage.hears(), "freeze sleep");
    rig.end(2, SIGTERM);
    rig.end(run.stage.n, SIGTERM);
}

/// CU-GROUP-PARITY-A-1: before Nano asked for the next game nothing is on its way, so the console sleeps at once
/// (Nano's `next` is served by this same loop: waiting for it here ran into the stage's 20 s timer and lost the
/// switch). The switch goes on after the wake.
#[test]
fn sleep_between_games_before_next_does_not_wait() {
    let rig = Rig::staged();
    let run = rig.run(1);
    rig.between(&run);
    let start = Instant::now();
    rig.freeze();
    assert!(start.elapsed() < Duration::from_secs(1));
    // The first thing the stage hears is the wake's thaw: no freeze was sent.
    run.stage.say("thawed sleep");
    rig.thaw();
    assert_eq!(run.stage.hears(), "thaw sleep");
    // And the switch goes on.
    rig.launch_json(PPSSPP_NEXT);
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(run.stage.hears(), "next");
    let game = rig.spawns(&run.stage);
    assert_eq!(rig.last_answer(), "2:ok");
    assert_eq!(rig.home_returns(), 0);
    rig.end(game, SIGTERM);
    rig.end(run.stage.n, SIGTERM);
}

/// The old game goes while its freeze is being answered: the stage holds the sleep for whatever runs next, so the wake
/// thaws although no game runs, or the next game would start frozen.
#[test]
fn a_game_that_ends_during_its_freeze_is_thawed_between_games() {
    let rig = Rig::staged();
    let run = rig.run(1);
    run.stage.say("between");
    run.stage.say("frozen sleep");
    rig.freeze();
    assert_eq!(run.stage.hears(), "freeze sleep");
    assert_eq!(rig.value("sys.thimsy.game.pid"), ""); // between games now
    run.stage.say("thawed sleep");
    let start = Instant::now();
    rig.thaw();
    assert!(start.elapsed() < Duration::from_secs(1));
    assert_eq!(run.stage.hears(), "thaw sleep");
    rig.end(run.game, SIGTERM); // the stage said so already: nothing is sent
    rig.launch_json(PPSSPP_NEXT);
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(run.stage.hears(), "next");
    let game = rig.spawns(&run.stage);
    assert_eq!(rig.last_answer(), "2:ok");
    rig.end(game, SIGTERM);
    rig.end(run.stage.n, SIGTERM);
}

/// A stage that refuses `next` ends the sleep's wait at once, and the launch is closed.
#[test]
fn a_refused_next_ends_the_sleeps_wait() {
    let rig = Rig::staged();
    let run = rig.run(1);
    rig.between(&run);
    rig.launch_json(PPSSPP_NEXT);
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(run.stage.hears(), "next");
    run.stage.say("next-failed no launch.json");
    let start = Instant::now();
    rig.freeze();
    assert!(start.elapsed() < Duration::from_secs(2));
    assert_eq!(rig.last_answer(), "2:error:no launch.json");
    assert_eq!(run.stage.hears(), "close");
    rig.exits(run.stage.n, 4);
    assert_eq!(rig.home_returns(), 1);
}

// ---- Starts that fail, and a stage that hangs -----------------------------------------------------------------------

/// Nano has gone before anything starts, so it reads no answer: the home that starts again says it.
#[test]
fn a_stage_that_cannot_start_brings_nano_back_with_a_notice() {
    let rig = Rig::staged();
    rig.spawn_fails.set(true);
    rig.launch(1);
    assert_eq!(rig.last_answer(), "1:error:cannot start thimsy-stage");
    assert_eq!(rig.home_returns(), 1);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.value("sys.thimsy.game.definition"), "");
    assert!(rig.watched.borrow().is_empty());
    assert!(rig.has_failed_notice());
    assert!(!rig.host.launch_open());
    rig.spawn_fails.set(false); // and the next launch starts
    rig.launch(2);
    assert_eq!(rig.last_answer(), "2:ok");
}

#[test]
fn with_no_stage_a_game_that_cannot_start_brings_nano_back() {
    let rig = Rig::direct();
    rig.spawn_fails.set(true);
    rig.launch(1);
    assert_eq!(rig.last_answer(), "1:error:cannot start /usr/bin/retroarch");
    assert_eq!(rig.home_returns(), 1);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
}

#[test]
fn a_game_that_cannot_start_ends_with_its_stage_and_a_notice() {
    let rig = Rig::staged();
    rig.launch(1);
    let stage = rig.stage();
    rig.spawn_fails.set(true);
    rig.says(&stage, "spawn");
    assert_eq!(
        stage.hears(),
        "spawn-failed cannot start /usr/bin/retroarch"
    );
    assert_eq!(rig.value("sys.thimsy.game.pid"), "");
    assert_eq!(rig.home_returns(), 0);
    rig.exits(0, 1);
    assert_eq!(rig.home_returns(), 1);
    assert!(rig.has_failed_notice());
}

/// A power-off while the stage starts is no failed launch.
#[test]
fn a_power_off_during_the_start_leaves_no_notice() {
    let rig = Rig::staged();
    rig.launch(1);
    let stage = rig.stage();
    rig.set("sys.thimsy.shutdown_started", "1");
    assert_eq!(rig.close(false), CLOSE_WAIT);
    assert_eq!(stage.hears(), "close");
    rig.end(0, SIGTERM);
    assert_eq!(rig.home_returns(), 1);
    assert_eq!(rig.toast(), "");
}

#[test]
fn a_channel_that_cannot_be_watched_ends_at_the_spawn_wait() {
    let rig = Rig::staged();
    rig.gpu.borrow_mut().clear(); // a hardware driver: the short wait
    rig.watch_fails.set(true);
    rig.launch(1);
    assert!(rig.logged("the launch channel is not watched"));
    rig.advance(SPAWN_WAIT_MS);
    rig.killed(0);
    assert_eq!(rig.home_returns(), 1);
}

/// The game ended, but its stage never does: the session ends the launch, so Nano comes back.
#[test]
fn a_stage_that_hangs_after_its_game_is_ended() {
    let rig = Rig::staged();
    let run = rig.run(1);
    rig.advance(600_000); // a long game: no deadline while it runs
    assert!(!rig.logged("the stage hangs"));
    rig.end(run.game, SIGTERM);
    rig.advance(STAGE_END_MS - 1);
    assert!(!rig.logged("the stage hangs"));
    rig.advance(1);
    assert!(rig.logged("the stage hangs"));
    rig.killed(run.stage.n);
    assert_eq!(rig.home_returns(), 1);
    assert!(!rig.exists(&rig.cgroup("launch-1")));
    assert_eq!(rig.toast(), ""); // the game had run
}

/// The stage's own 20 s between two games come first; then the session's.
#[test]
fn a_stage_that_hangs_between_games_is_ended() {
    let rig = Rig::staged();
    let run = rig.run(1);
    rig.between(&run);
    rig.advance(STAGE_BETWEEN_MS - 1);
    assert!(!rig.logged("the stage hangs"));
    rig.advance(1);
    rig.killed(run.stage.n);
    assert_eq!(rig.home_returns(), 1);
    assert!(rig.has_failed_notice());
}

/// A `next` the stage takes but never answers, and a refused one whose close it does not obey.
#[test]
fn a_stage_that_hangs_at_the_next_game_is_ended() {
    let rig = Rig::staged();
    let run = rig.run(1);
    rig.between(&run);
    assert_eq!(rig.ask("8:next"), "");
    assert_eq!(run.stage.hears(), "next");
    rig.advance(SPAWN_WAIT_MS);
    assert_eq!(rig.last_answer(), "8:error:the stage hangs");
    rig.killed(run.stage.n);
    assert_eq!(rig.home_returns(), 1);

    let run = rig.run(2);
    rig.between(&run);
    rig.launch_json(NO_SUCH);
    assert_eq!(rig.ask("9:next"), "");
    assert_eq!(run.stage.hears(), "close");
    rig.advance(close_limit(spec::STAGE_GRACE_MS));
    rig.killed(run.stage.n);
    assert_eq!(rig.home_returns(), 2);
}

/// A launch cgroup that has gone counts as empty: Nano does not wait for it for ever.
#[test]
fn a_cgroup_that_has_gone_does_not_hold_nano_back() {
    let rig = Rig::direct();
    rig.launch(1);
    assert_eq!(rig.started(), 1);
    rig.remove(&rig.cgroup("launch-1"));
    rig.end(0, SIGTERM);
    assert_eq!(rig.home_returns(), 1);
}

/// A power-off before Nano has gone: the launch it asked for never starts.
#[test]
fn a_power_off_drops_the_launch_that_waits_for_nano() {
    let rig = Rig::staged();
    assert!(!rig.host.launch_open());
    assert_eq!(rig.ask("1:launch"), "");
    assert!(rig.host.launch_open());
    assert_eq!(rig.host.close_game(false), closing(0, false));
    assert!(!rig.host.launch_open());
    assert_eq!(rig.cancels.get(), 1);
    assert_eq!(rig.last_answer(), "1:error:the session closes everything");
    rig.host.launch_ready();
    assert_eq!(rig.started(), 0);
}

/// The shutdown waits for the launch's end, not the game's: the stage reports the close after it.
#[test]
fn a_launch_is_open_until_its_stage_has_gone() {
    let rig = Rig::staged();
    let run = rig.run(1);
    assert_eq!(rig.host.close_game(false), closing(CLOSE_WAIT, true));
    rig.end(run.game, SIGTERM);
    assert!(rig.host.launch_open());
    rig.end(run.stage.n, SIGTERM);
    assert!(!rig.host.launch_open());
}

// ---- Quick Resume's disarm and record (parity-07) -------------------------------------------------------------------

/// How a launch that Nano armed ends
#[derive(Clone, Copy)]
struct Ending {
    /// sys.thimsy.shutdown_started=1 before the launch ends
    shutdown: bool,
    /// sys.thimsy.launch.autosave, as Nano's Launcher wrote it
    autosave: &'static str,
    /// persist.gammaos.nano.quick_resume at the end (empty: on)
    quick_resume: &'static str,
    /// The stage's `closed <how>[ saved]` (empty for none)
    closed: &'static str,
    /// The session reads it before the stage's exit is handled.
    read_before_exit: bool,
}

const NORMAL: Ending = Ending {
    shutdown: false,
    autosave: "1",
    quick_resume: "",
    closed: "",
    read_before_exit: true,
};
const SHUTDOWN: Ending = Ending {
    shutdown: true,
    ..NORMAL
};

/// The prime and the record after a launch that ended so, and what the home that starts next reads of them
#[track_caller]
fn quick_resume(c: Ending) -> (Rig, [String; 2]) {
    let rig = Rig::staged();
    rig.set(PRIME_KEY, "1");
    rig.set(SAVED_KEY, "");
    rig.set(AUTOSAVE_KEY, c.autosave);
    let run = rig.run(1);
    if c.shutdown {
        rig.set("sys.thimsy.shutdown_started", "1");
        if !c.quick_resume.is_empty() {
            rig.set("persist.gammaos.nano.quick_resume", c.quick_resume);
        }
        assert_eq!(rig.close(false), CLOSE_WAIT);
        let saves = c.autosave == "1" && c.quick_resume != "0";
        let verb = if saves { "close save" } else { "close" };
        assert_eq!(run.stage.hears(), verb);
    }
    rig.game_ends(&run);
    if !c.closed.is_empty() {
        run.stage.say(&format!("closed {}", c.closed));
        if c.read_before_exit {
            rig.read_from(&run.stage);
        }
    }
    rig.end(run.stage.n, SIGTERM); // the stage exits; the launch ends
    assert_eq!(rig.home_returns(), 1);
    let after = [rig.value(PRIME_KEY), rig.value(SAVED_KEY)];
    let (prime, saved) = rig.quick_resume_at_end.borrow().clone();
    assert_eq!([prime, saved], after); // before the home starts again
    (rig, after)
}

const DISARMED: [&str; 2] = ["0", ""];
const KEPT: [&str; 2] = ["1", "saved"];

#[test]
fn a_normal_end_disarms() {
    let (rig, after) = quick_resume(NORMAL);
    assert_eq!(after, DISARMED);
    assert_eq!(rig.value(AUTOSAVE_KEY), "");
}

#[test]
fn a_saved_shutdown_close_keeps_the_prime_and_records_it() {
    let (rig, after) = quick_resume(Ending {
        closed: "graceful saved",
        ..SHUTDOWN
    });
    assert_eq!(after, KEPT);
    assert!(rig.logged("the stage closed the game: graceful, its state saved"));
}

/// The state was written, and RetroArch then took too long to end: it is there all the same.
#[test]
fn a_state_saved_before_the_sigterm_or_the_kill_is_kept() {
    let (_, after) = quick_resume(Ending {
        closed: "killed saved",
        ..SHUTDOWN
    });
    assert_eq!(after, KEPT);
}

/// RetroArch quit cleanly and wrote no state: a core without states, a full card, no game loaded.
#[test]
fn a_graceful_close_with_no_state_disarms() {
    let (_, after) = quick_resume(Ending {
        closed: "graceful",
        ..SHUTDOWN
    });
    assert_eq!(after, DISARMED);
}

#[test]
fn a_shutdown_close_ended_by_sigterm_disarms() {
    let (_, after) = quick_resume(Ending {
        closed: "term",
        ..SHUTDOWN
    });
    assert_eq!(after, DISARMED);
}

#[test]
fn a_shutdown_close_ended_by_the_kill_disarms() {
    let (_, after) = quick_resume(Ending {
        closed: "killed",
        ..SHUTDOWN
    });
    assert_eq!(after, DISARMED);
}

#[test]
fn a_shutdown_with_no_report_disarms() {
    let (_, after) = quick_resume(SHUTDOWN);
    assert_eq!(after, DISARMED);
}

/// Quick Resume off when the game started, or not RetroArch: no state is asked for, and one the user's own Auto Save
/// State wrote is no resume. A prime re-armed later (prepareShutdown) is disarmed.
#[test]
fn a_launch_without_quick_resume_is_asked_for_no_state_and_disarms() {
    let (_, after) = quick_resume(Ending {
        closed: "graceful saved",
        autosave: "0",
        ..SHUTDOWN
    });
    assert_eq!(after, DISARMED);
}

/// Turned off in the Quick Menu while the game ran.
#[test]
fn quick_resume_turned_off_in_the_game_asks_for_no_state() {
    let (_, after) = quick_resume(Ending {
        closed: "graceful saved",
        quick_resume: "0",
        ..SHUTDOWN
    });
    assert_eq!(after, DISARMED);
}

/// With the user's own Auto Save State on, a normal end writes a state too: that is the user's, no resume.
#[test]
fn a_saved_state_without_a_power_off_disarms() {
    let (_, after) = quick_resume(Ending {
        closed: "graceful saved",
        ..NORMAL
    });
    assert_eq!(after, DISARMED);
}

/// The stage's last packet and its exit come from one epoll_wait in no set order: the packet still queued when the exit
/// is handled is read first.
#[test]
fn the_report_is_read_when_the_stages_exit_is_handled_first() {
    let (_, after) = quick_resume(Ending {
        closed: "graceful saved",
        read_before_exit: false,
        ..SHUTDOWN
    });
    assert_eq!(after, KEPT);
}

/// Close Game saves too, but it is a normal end: nothing is resumed at the next boot.
#[test]
fn a_graceful_close_without_a_shutdown_disarms() {
    let (_, after) = quick_resume(Ending {
        closed: "graceful",
        ..NORMAL
    });
    assert_eq!(after, DISARMED);
}

/// The state the game before a switch wrote says nothing of the one that runs at the power-off.
#[test]
fn the_close_of_the_game_before_a_switch_does_not_count() {
    let rig = Rig::staged();
    rig.set(PRIME_KEY, "1");
    rig.set(AUTOSAVE_KEY, "1");
    let run = rig.run(1);
    rig.game_ends(&run);
    run.stage.say("closed graceful saved");
    rig.says(&run.stage, "between");
    assert_eq!(rig.ask("2:next"), "");
    assert_eq!(run.stage.hears(), "next");
    let game = rig.spawns(&run.stage);
    rig.set("sys.thimsy.shutdown_started", "1");
    rig.close(false);
    rig.end(game, SIGTERM);
    rig.end(run.stage.n, SIGTERM); // no report: it was killed
    assert_eq!(rig.home_returns(), 1);
    assert_eq!([rig.value(PRIME_KEY), rig.value(SAVED_KEY)], DISARMED);
}

/// Nothing of a message that did not fit is taken for the whole of one.
#[test]
fn a_message_that_is_too_long_is_no_message() {
    let rig = Rig::staged();
    rig.launch(1);
    let stage = rig.stage();
    rig.says(&stage, &format!("spawn{}", " ".repeat(MAX_PACKET)));
    assert!(rig.logged("(truncated)"));
    assert_eq!(rig.started(), 1);
}
