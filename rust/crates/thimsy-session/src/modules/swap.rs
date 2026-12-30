// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Swap: decides when compressed memory gets help from the games drive (DECISIONS.md CU-MEMORY; linux/docs/session.md
//! "Compressed memory and the swap file"). D15swap starts compressed memory after the menu, on every image and whatever
//! the setting; this module then looks at the free memory now and again (nano_rules::swap_plan has the marks and the
//! times) and runs thimsy-swap for what is to be done, one job at a time. It never opens zram's own files, which can
//! hold a reader for as long as the card takes, and never waits for a job but before a sleep and for an eject.
//!
//! The card is used when all of these hold:
//!   - Toolbox > Virtual Memory is Automatic (persist.gammaos.swap.size_mb, unset included);
//!   - the image says it may: the marker "swap", which shows that setting, or persist.thimsy.swap.card=1 for a test
//!     before the marker ships;
//!   - the boot card's games drive is mounted, exFAT and writable;
//!   - no update is being written there (sys.thimsy.update.state): it needs the room, so a file goes as soon as no game
//!     is open, and none is made or grows.
//!
//! Published: sys.thimsy.swap.state (off, memory, card, error:<why>) and sys.thimsy.swap.size_mb (the file's size now).

use std::fs::File;
use std::io::Write;

use nano_rules::swap_plan::{
    AGES, AgeClock, FOLD_AGAIN_MS, FOLD_HOME_MS, HourBudget, Level, MIB, PAGE, SETTING_KEY,
    SWAPPINESS_CALM, area_bytes, drive_short, fold_wanted, level_of, look_ms, setting_on,
    swappiness_for,
};
use thimsy_base::process::{SIGTERM, Status, send_signal};
use thimsy_base::{atomic_file, json, number, path as as_path, show};
use thimsy_swap::cover::{folder_of, swap_drive_of};
use thimsy_swap::report::{Report, meminfo};
use thimsy_swap::{RESULT, TOOL};

use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module, SleepPhase, SpawnSpec, rank};
use crate::core::usb_gadget::{VOLUMES_JSON, VOLUMES_SERIAL_KEY};
use crate::io::proc::{Waited, exit_code, run_wait, wait_child};
use crate::io::sys;
use crate::modules::update;

pub fn make() -> Box<dyn Module> {
    with_system(Box::new(Real))
}

pub fn with_system(system: Box<dyn System>) -> Box<dyn Module> {
    Box::new(Swap::new(system))
}

/// What the module does outside the session's own services; the tests put theirs here.
pub trait System {
    fn signal(&self, pid: i32, number: i32);
    /// io/proc.rs wait_child
    fn wait(&self, pid: i32, time: Ms) -> Waited;
    /// Starts it and waits; its exit code (io/proc.rs run_wait).
    fn run(&self, spec: &SpawnSpec, time: Ms) -> i32;
    /// The bytes of a drive, and those free; None when it cannot be asked.
    fn space(&self, path: &[u8]) -> Option<(i64, i64)>;
}

struct Real;

impl System for Real {
    fn signal(&self, pid: i32, number: i32) {
        let _ = send_signal(pid, number);
    }

    fn wait(&self, pid: i32, time: Ms) -> Waited {
        wait_child(pid, time)
    }

    fn run(&self, spec: &SpawnSpec, time: Ms) -> i32 {
        run_wait(spec, time).0
    }

    fn space(&self, path: &[u8]) -> Option<(i64, i64)> {
        let (total, free) = sys::space(path).ok()?;
        Some((total.try_into().ok()?, free.try_into().ok()?))
    }
}

/// D15swap: compressed memory is there.
pub const READY_KEY: &str = "sys.thimsy.swap.ready";
pub const STATE_KEY: &str = "sys.thimsy.swap.state";
pub const IN_USE_KEY: &str = "sys.thimsy.swap.size_mb";
pub const TEST_KEY: &str = "persist.thimsy.swap.card";
pub const MARKER: &str = "/usr/share/thimsy/features/swap";
pub const EJECT_REFUSED: &str =
    "The system is using this card for memory. Close your games and try again.";
/// Before the sleep's sync, so what it wrote is on the card
const SLEEP_RANK: i32 = 460;
const SLEEP_WAIT_MS: Ms = 3000;
const RELEASE_WAIT_MS: Ms = 20_000;

const LOOK: i32 = 1;
const LOG_FILE: &str = "/run/thimsy/log/swap.log";
const SWAPPINESS: &str = "/proc/sys/vm/swappiness";
/// How often a file that is there is asked about at home
const HOME_CHECK_MS: Ms = 60 * 1000;
/// After a run that had nothing to do
const REST_MS: Ms = 60 * 1000;
const AFTER_ERROR_MS: Ms = 5 * 60 * 1000;

/// What thimsy-swap can do (its main.rs)
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Verb {
    Status,
    Start,
    Place,
    Write,
    Trim,
    Fold,
    Release,
}

impl Verb {
    fn name(self) -> &'static str {
        match self {
            Self::Status => "status",
            Self::Start => "start",
            Self::Place => "place",
            Self::Write => "write",
            Self::Trim => "trim",
            Self::Fold => "fold",
            Self::Release => "release",
        }
    }
}

struct Job {
    pid: i32,
    verb: Verb,
    /// It was told to end.
    ended: bool,
    /// The drive that a "place" is for
    drive: Option<Vec<u8>>,
}

/// The free memory and the area, both in bytes, and whether a launch is open
#[derive(Clone, Copy)]
struct Look {
    avail: i64,
    area: i64,
    open: bool,
}

struct Swap {
    system: Box<dyn System>,
    ready: bool,
    asleep: bool,
    backing: bool,
    /// The swap area is not in use, though it was.
    down: bool,
    /// A job ended without a word.
    unsure: bool,
    size: i64,
    file: i64,
    used: i64,
    stored: i64,
    /// The one that may hold the file
    drive: Option<Vec<u8>>,
    /// The one that has the folder
    placed: Option<Vec<u8>>,
    /// Being ejected, until `let_go_until`
    let_go: Option<Vec<u8>>,
    /// Looked at for a left file, with the card not in use
    tidied: Option<Vec<u8>>,
    job: Option<Job>,
    swappiness: Option<i32>,
    low_looks: u32,
    let_go_until: Ms,
    wait_until: Ms,
    trim_after: Ms,
    home_check: Ms,
    fold_after: Ms,
    home_since: Ms,
    last_why: Vec<u8>,
    ages: AgeClock,
    budget: HourBudget,
}

fn read(ctx: &Context, file: &str) -> Option<Vec<u8>> {
    atomic_file::read(&ctx.path(file)).ok()
}

/// The last run's line
fn last_report(ctx: &Context) -> Option<Report> {
    Report::parse(&read(ctx, RESULT)?)
}

/// Where a drive in volumes.json is mounted.
fn path_of(ctx: &Context, id: &[u8]) -> Option<Vec<u8>> {
    let volumes = json::parse(&read(ctx, VOLUMES_JSON)?, Default::default()).ok()?;
    let mut volumes = volumes["volumes"].elements().iter();
    let volume = volumes.find(|v| v["id"].as_bytes().unwrap_or_default() == id)?;
    let path = volume["path"].as_bytes().filter(|path| !path.is_empty());
    path.map(<[u8]>::to_vec)
}

fn card_allowed(ctx: &Context) -> bool {
    setting_on(&ctx.value(SETTING_KEY))
        && (ctx.sysfs().exists(MARKER) || ctx.is_on(TEST_KEY))
}

/// thimsy-update is writing the old and the new system on the same drive.
fn update_runs(ctx: &Context) -> bool {
    let state = ctx.value(update::STATE_KEY);
    matches!(&state[..], b"checking" | b"writing" | b"verifying")
}

/// /proc/uptime counts the time asleep, Context::now does not.
fn boot_seconds(ctx: &Context, awake: i64) -> i64 {
    let uptime = read(ctx, "/proc/uptime");
    uptime.map_or(awake, |text| number::leading_long(&text).max(awake))
}

fn spec_for(ctx: &Context, verb: Verb, args: Vec<Vec<u8>>) -> SpawnSpec {
    let argv = [ctx.tool(TOOL), verb.name().into()].into_iter().chain(args);
    SpawnSpec {
        log_file: ctx.path(LOG_FILE),
        ..SpawnSpec::new(argv)
    }
}

impl Swap {
    fn new(system: Box<dyn System>) -> Self {
        Self {
            system,
            ready: false,
            asleep: false,
            backing: false,
            down: false,
            unsure: false,
            size: 0,
            file: 0,
            used: 0,
            stored: 0,
            drive: None,
            placed: None,
            let_go: None,
            tidied: None,
            job: None,
            swappiness: None,
            low_looks: 0,
            let_go_until: 0,
            wait_until: 0,
            trim_after: 0,
            home_check: 0,
            fold_after: 0,
            home_since: 0,
            last_why: Vec::new(),
            ages: AgeClock::default(),
            budget: HourBudget::default(),
        }
    }

    fn begin(&mut self, ctx: &Context) {
        self.ready = true;
        self.home_since = ctx.now();
        self.read_drive(ctx);
        self.run(ctx, Verb::Status, vec![]);
        ctx.set_timer_in(LOOK, 1000); // also when that says nothing
    }

    fn read_drive(&mut self, ctx: &Context) {
        self.drive = read(ctx, VOLUMES_JSON).and_then(|text| swap_drive_of(&text));
        if self.drive != self.placed && self.file <= 0 {
            self.placed = None; // it has gone, or another is there now
        }
        if self.drive != self.tidied {
            self.tidied = None;
        }
    }

    // ---- The looks ----

    fn look(&mut self, ctx: &Context) {
        if !self.ready || self.asleep {
            return;
        }
        let text = read(ctx, "/proc/meminfo").unwrap_or_default();
        let bytes = |name| meminfo(&text, name).unwrap_or(-1);
        let (avail, area) = (bytes("MemAvailable"), area_bytes(bytes("MemTotal")));
        if avail < 0 || area <= 0 {
            return;
        }
        let awake = ctx.now() / 1000;
        self.ages.look(awake, boot_seconds(ctx, awake));
        let swappiness = self.swappiness.unwrap_or(SWAPPINESS_CALM);
        self.set_swappiness(ctx, swappiness_for(avail, area, swappiness));
        let open = ctx.launch_open();
        if open {
            self.home_since = ctx.now();
        }
        self.low_looks = match level_of(avail, area) {
            Level::Fine => 0,
            _ => self.low_looks.saturating_add(1),
        };
        if self.job.is_none() {
            self.decide(ctx, Look { avail, area, open });
        }
        ctx.set_timer_in(LOOK, look_ms(open, avail, area));
    }

    fn decide(&mut self, ctx: &Context, look: Look) {
        let now = ctx.now();
        let rested = now >= self.wait_until;
        if self.unsure || self.down {
            // A job ended half way: how do things stand, and compressed memory comes back if it went.
            if rested {
                let verb = if self.unsure {
                    Verb::Status
                } else {
                    Verb::Start
                };
                self.run(ctx, verb, vec![]);
            }
            return;
        }
        if update_runs(ctx) {
            // It needs the room, and the restart after it ends the file anyway. What a game has there stays.
            if self.file > 0 && !look.open && rested {
                self.run(ctx, Verb::Release, vec![]);
            }
            return;
        }
        let let_go = self.drive == self.let_go && now < self.let_go_until;
        if !self.backing || self.size <= 0 || !card_allowed(ctx) {
            // Off: the file goes as soon as what is in it fits, which is when no game needs the memory.
            if rested && (self.file <= 0 || !look.open) {
                self.tidy(ctx, let_go);
            }
            return;
        }
        let Some(drive) = self.drive.clone().filter(|_| !let_go) else {
            return;
        };
        match &self.placed {
            None => {
                if rested {
                    self.run(ctx, Verb::Place, vec![drive]);
                }
            }
            Some(placed) if *placed == drive => self.use_card(ctx, look, &drive),
            Some(_) => {}
        }
    }

    /// The card is not used: nothing of the swap file stays there.
    fn tidy(&mut self, ctx: &Context, let_go: bool) {
        if self.placed.is_some() || self.file > 0 {
            self.run(ctx, Verb::Release, vec![]);
        } else if let Some(drive) = self.drive.clone()
            && !let_go
            && self.tidied != self.drive
        {
            // A power cut may have left a file from when the card was used: "place" deletes it.
            self.tidied = Some(drive.clone());
            if ctx.sysfs().exists(folder_of(&drive)) {
                self.run(ctx, Verb::Place, vec![drive]);
            }
        }
    }

    fn use_card(&mut self, ctx: &Context, look: Look, drive: &[u8]) {
        let now = ctx.now();
        let space = self.system.space(&ctx.path(drive));
        let short = space.is_some_and(|(total, free)| drive_short(free, total));
        if short && self.file > 0 && now >= self.trim_after {
            self.trim_after = now + HOME_CHECK_MS;
            self.run(ctx, Verb::Trim, vec!["short".into()]);
            return;
        }
        let low = match level_of(look.avail, look.area) {
            Level::Fine => false,
            Level::Low => self.low_looks >= 2 && now >= self.wait_until,
            Level::VeryLow => now >= self.wait_until,
            Level::Pressing => true,
        };
        if low && space.is_some() && !short {
            self.write(ctx, look.area);
            return;
        }
        if look.open
            || self.file <= 0
            || now - self.home_since < FOLD_HOME_MS
            || now < self.home_check
        {
            return;
        }
        self.home_check = now + HOME_CHECK_MS;
        let used = self.used / PAGE;
        let fold = fold_wanted(self.stored, look.avail, used, self.file, look.area, short);
        if fold && now >= self.fold_after {
            self.fold_after = now + FOLD_AGAIN_MS;
            self.run(ctx, Verb::Fold, vec![]);
        } else {
            // Told how much is in use; an empty file goes with it.
            self.run(ctx, Verb::Trim, vec![]);
        }
    }

    fn write(&mut self, ctx: &Context, area: i64) {
        let awake = ctx.now() / 1000;
        let boot = boot_seconds(ctx, awake);
        let budget = |urgent| self.budget.left(awake, area, urgent);
        let (usual, urgent) = (budget(false), budget(true));
        if urgent <= 0 {
            return;
        }
        let ages = AGES.map(|age| {
            let age = self.ages.kernel_age(age, awake, boot);
            age.unwrap_or(0).to_string()
        });
        let args = [usual.to_string(), urgent.to_string(), ages.join(",")];
        self.run(ctx, Verb::Write, args.map(String::into_bytes).to_vec());
    }

    fn set_swappiness(&mut self, ctx: &Context, value: i32) {
        if self.swappiness == Some(value) {
            return;
        }
        let file = File::create(as_path(&ctx.path(SWAPPINESS)));
        let text = format!("{value}\n");
        if file
            .and_then(|mut file| file.write_all(text.as_bytes()))
            .is_ok()
        {
            self.swappiness = Some(value);
        }
    }

    // ---- The jobs ----

    fn run(&mut self, ctx: &Context, verb: Verb, args: Vec<Vec<u8>>) {
        let drive = args.first().filter(|_| verb == Verb::Place).cloned();
        let spec = spec_for(ctx, verb, args);
        let started = ctx.spawn_then::<Self>(spec, |me, ctx, _, status| me.job_ended(ctx, status));
        self.job = started.map(|pid| Job {
            pid,
            verb,
            ended: false,
            drive,
        });
        if self.job.is_none() {
            self.wait_until = ctx.now() + AFTER_ERROR_MS;
            ctx.log("thimsy-swap could not be started");
        }
    }

    fn end_job(&mut self) {
        if let Some(job) = &mut self.job {
            job.ended = true;
            self.system.signal(job.pid, SIGTERM);
        }
    }

    /// Ends the running job and waits for it a little. False when it goes on.
    fn end_job_now(&mut self, ctx: &Context) -> bool {
        self.end_job();
        let Some(job) = &self.job else {
            return true;
        };
        match self.system.wait(job.pid, SLEEP_WAIT_MS) {
            Waited::TimedOut => return false,
            // Collected here, so not by the session.
            Waited::Ended(status) => self.job_ended(ctx, status),
            Waited::NoChild => {}
        }
        true
    }

    fn job_ended(&mut self, ctx: &Context, status: Status) {
        let Some(job) = self.job.take() else { return };
        let (now, verb, code) = (ctx.now(), job.verb, exit_code(status));
        let after_error = now + AFTER_ERROR_MS;
        let name = verb.name();
        let Some(report) = last_report(ctx).filter(|_| code >= 0) else {
            ctx.log(format!(
                "thimsy-swap {name} ended without a result ({code})"
            ));
            self.unsure = true;
            self.wait_until = if verb == Verb::Status { after_error } else { 0 };
            return;
        };
        self.unsure = false;
        self.budget.add(now / 1000, report.wrote);
        let why = &report.why;
        if !report.ok && job.ended {
            // As it was told to; no failure, and the next job need not wait.
            self.wait_until = 0;
            self.take(ctx, &report);
            return;
        }
        if !report.ok {
            // Said once for each reason: compressed memory goes on, and it is tried again later.
            if *why != self.last_why {
                ctx.log(format!("thimsy-swap {name}: {}", show(why)));
            }
            self.last_why = why.clone();
            self.take(ctx, &report);
            let gone = self.down && verb != Verb::Start;
            self.wait_until = if gone { 0 } else { after_error };
            ctx.publish(STATE_KEY, [b"error:", &why[..]].concat());
            return;
        }
        self.last_why.clear();
        match verb {
            Verb::Place => self.placed = job.drive.filter(|drive| Some(drive) == self.drive.as_ref()),
            Verb::Release => self.placed = None,
            Verb::Status if report.state != b"off" && !report.backing => {
                let colon = if why.is_empty() { "" } else { ": " };
                let why = show(why);
                ctx.log(format!("compressed memory without a card{colon}{why}"));
            }
            _ => {}
        }
        // Nothing was old enough, the hour's writing is done, or the drive is full: not at every look.
        let rests = verb == Verb::Write && !why.is_empty();
        self.wait_until = if rests { now + REST_MS } else { 0 };
        self.take(ctx, &report);
        if !self.asleep {
            ctx.set_timer_in(LOOK, if verb == Verb::Write { 1000 } else { 0 });
        }
    }

    fn take(&mut self, ctx: &Context, report: &Report) {
        self.down = report.state == b"off";
        self.backing = report.backing;
        self.size = report.size;
        let (file, used) = (report.file / MIB, report.used / MIB);
        if report.file != self.file {
            ctx.log(format!(
                "the swap file has {file} MB, {used} MB of them in use"
            ));
        }
        self.file = report.file;
        self.used = report.used;
        self.stored = report.stored;
        ctx.publish(STATE_KEY, &report.state);
        ctx.publish(IN_USE_KEY, file.to_string().as_bytes());
    }
}

impl Module for Swap {
    fn name(&self) -> &'static str {
        "Swap"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .watch(SETTING_KEY)
            .watch(TEST_KEY)
            .watch(READY_KEY)
            .watch(update::STATE_KEY)
            .watch(VOLUMES_SERIAL_KEY)
            .sleep_step(SleepPhase::PreSuspend, SLEEP_RANK, "swap-rest")
            .sleep_step(SleepPhase::PostWake, rank::WAKE_POWER_STATE - 1, "swap-on");
    }

    fn start(&mut self, ctx: &Context) -> bool {
        if ctx.is_on(READY_KEY) {
            self.begin(ctx); // this session follows another
        }
        true
    }

    /// rcK takes everything away.
    fn stop(&mut self, _ctx: &Context) {
        self.end_job();
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        if key == READY_KEY {
            if value == b"1" && !self.ready {
                self.begin(ctx);
            }
            return;
        }
        if key == SETTING_KEY {
            let to = match setting_on(value) {
                true => "Automatic",
                false => "Off",
            };
            ctx.log(format!("Virtual Memory {to}"));
        }
        self.wait_until = 0;
        if key == VOLUMES_SERIAL_KEY {
            self.read_drive(ctx);
        }
        self.look(ctx);
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        self.look(ctx);
    }

    /// A game starts or comes back: reading everything back can wait.
    fn on_launch_screen(&mut self, ctx: &Context, _output: &[u8]) {
        if matches!(&self.job, Some(job) if matches!(job.verb, Verb::Fold | Verb::Release)) {
            self.end_job();
        }
        if self.ready && !self.asleep {
            ctx.set_timer_in(LOOK, 0);
        }
    }

    fn on_launch_ended(&mut self, ctx: &Context) {
        self.home_since = ctx.now();
    }

    fn on_sleep_step(&mut self, ctx: &Context, phase: SleepPhase, _id: &str) {
        if phase == SleepPhase::PostWake {
            self.asleep = false;
            if self.ready {
                ctx.set_timer_in(LOOK, 1000);
            }
            return;
        }
        // Never a swapoff here: a sleep takes what is in use along.
        self.asleep = true;
        ctx.cancel_timer(LOOK);
        if !self.end_job_now(ctx)
            && let Some(job) = &self.job
        {
            let name = job.verb.name();
            ctx.log(format!(
                "thimsy-swap {name} has not ended before the sleep"
            ));
        }
    }

    fn release_drive(&mut self, ctx: &Context, id: &[u8]) -> Result<(), String> {
        let path = path_of(ctx, id);
        // Also the drive that has the file and can no longer take one (it went read-only).
        let concerned = path == self.drive || (self.file > 0 && path == self.placed);
        if !self.ready || path.is_none() || !concerned {
            return Ok(());
        }
        // Also without a file: a cover that stays would keep the USB slot, and so the drive, in use. What a game has
        // there cannot be read back in a hurry, and it may need all the memory there is.
        if (self.file > 0 && ctx.launch_open()) || !self.end_job_now(ctx) {
            return Err(EJECT_REFUSED.into());
        }
        let release = spec_for(ctx, Verb::Release, vec![]);
        let code = self.system.run(&release, RELEASE_WAIT_MS);
        let report = last_report(ctx);
        self.unsure = report.is_none();
        match report {
            Some(report) if report.ok && code == 0 => {
                self.placed = None;
                self.let_go = path; // not taken again while the eject is under way
                self.let_go_until = ctx.now() + REST_MS;
                self.take(ctx, &report);
                Ok(())
            }
            report => {
                let why = match &report {
                    Some(report) => show(&report.why).into_owned(),
                    None => format!("exit {code}"),
                };
                ctx.log(format!("the drive cannot be let go: {why}"));
                if let Some(report) = report {
                    self.take(ctx, &report);
                }
                Err(EJECT_REFUSED.into())
            }
        }
    }
}
