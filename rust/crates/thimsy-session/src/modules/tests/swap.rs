// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Swap: when it runs thimsy-swap and with what, and what it does at a sleep, an eject, a launch and a change of the
//! setting. thimsy-swap itself and its result line: that crate's tests; the marks and times: nano_rules::swap_plan's.

use std::cell::{Cell, RefCell};
use std::ops::Deref;
use std::rc::Rc;

use nano_rules::swap_plan::{GIB as G, MIB as M, SETTING_KEY};
use thimsy_base::process::{SIGTERM, Status};
use thimsy_swap::RESULT;
use thimsy_swap::report::Report;

use crate::core::Ms;
use crate::core::module::{Context, Declarations, Module, Request, SleepPhase, SpawnSpec};
use crate::core::usb_gadget::{VOLUMES_JSON, VOLUMES_SERIAL_KEY};
use crate::io::proc::Waited;
use crate::modules::swap::*;
use crate::modules::update;
use crate::testing::{FakeServices, Rig, text};

const SWAPPINESS: &str = "/proc/sys/vm/swappiness";
const PLACE: &str = "place /storage/games-external";

/// What the module's own system side does and saw
struct FakeSystem {
    total: Cell<i64>,
    free: Cell<i64>,
    signals: RefCell<Vec<i32>>,
    ends_in_time: Cell<bool>,
    /// What was waited for
    ran: RefCell<Vec<String>>,
    release_says: RefCell<String>,
    /// Where the result goes
    services: RefCell<Option<Rc<FakeServices>>>,
}

struct Shared(Rc<FakeSystem>);

impl System for Shared {
    fn signal(&self, _pid: i32, number: i32) {
        self.0.signals.borrow_mut().push(number);
    }

    fn wait(&self, _pid: i32, _time: Ms) -> Waited {
        match self.0.ends_in_time.get() {
            true => Waited::Ended(Status::Exited(0)),
            false => Waited::TimedOut,
        }
    }

    fn run(&self, spec: &SpawnSpec, _time: Ms) -> i32 {
        let last = spec.argv.last().map(text).unwrap_or_default();
        self.0.ran.borrow_mut().push(last);
        let says = self.0.release_says.borrow();
        let services = self.0.services.borrow();
        services.as_ref().expect("services").write(RESULT, &*says);
        i32::from(!says.starts_with("ok"))
    }

    fn space(&self, _path: &[u8]) -> Option<(i64, i64)> {
        Some((self.0.total.get(), self.0.free.get()))
    }
}

/// Launch's stand-in: a launch is open as the test says, and "go" is a game's start.
struct Launch(Rc<Cell<bool>>);

impl Module for Launch {
    fn name(&self) -> &'static str {
        "Launch"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.verb("go");
    }

    fn on_request(&mut self, ctx: &Context, _request: &Request) -> Option<String> {
        ctx.hold_nano_for_launch().expect("Nano is held");
        ctx.launch_screen(b"");
        ctx.cancel_launch();
        Some("ok".into())
    }

    fn launch_open(&mut self, _ctx: &Context) -> bool {
        self.0.get()
    }
}

struct SwapRig {
    rig: Rig,
    system: Rc<FakeSystem>,
    /// A launch is open.
    open: Rc<Cell<bool>>,
}

impl Deref for SwapRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

/// The result line of a run
fn line(file: i64, used: i64, stored: i64, wrote: i64) -> String {
    let report = Report {
        ok: true,
        state: if file > 0 { "card" } else { "memory" }.into(),
        backing: true,
        size: 2 * G,
        file,
        used,
        stored,
        mem: 1,
        wrote,
        why: vec![],
    };
    text(report.line())
}

fn at_rest() -> String {
    line(0, 0, 0, 0)
}

impl SwapRig {
    fn new() -> Self {
        let system = Rc::new(FakeSystem {
            total: Cell::new(200 * G),
            free: Cell::new(100 * G),
            signals: RefCell::default(),
            ends_in_time: Cell::new(true),
            ran: RefCell::default(),
            release_says: RefCell::default(),
            services: RefCell::default(),
        });
        let open: Rc<Cell<bool>> = Rc::default();
        let modules = vec![
            with_system(Box::new(Shared(Rc::clone(&system)))),
            Box::new(Launch(Rc::clone(&open))),
        ];
        let rig = Rig::new(modules, FakeServices::new("{}", ""));
        *system.services.borrow_mut() = Some(Rc::clone(&rig.services));
        let r = Self { rig, system, open };
        r.memory(1500);
        r.clock.set(5000 * 1000); // awake for 5000 s, and 2000 s asleep before
        r.uptime();
        r.volumes("mounted");
        r.write(MARKER, "");
        r
    }

    fn memory(&self, avail_mb: i64) {
        let avail = avail_mb * 1024;
        let text =
            format!("MemTotal:        2097152 kB\nMemFree:  1 kB\nMemAvailable:    {avail} kB\n");
        self.write("/proc/meminfo", text);
    }

    fn uptime(&self) {
        let seconds = self.clock.get() / 1000 + 2000;
        self.write("/proc/uptime", format!("{seconds}.25 100.00\n"));
    }

    fn volumes(&self, state: &str) {
        let text = format!(
            r#"{{"volumes":[{{"id":"g1","state":"{state}","boot_disk":true,"read_only":false,"fs":"exfat","#
        );
        let text = text + r#""path":"/storage/games-external"}]}"#;
        self.write(VOLUMES_JSON, text);
    }

    /// The session's start, and compressed memory's
    fn begin(&self) {
        self.start();
        self.set_key(READY_KEY, "1");
    }

    fn after(&self, time: Ms) {
        self.clock.set(self.clock.get() + time);
        self.uptime();
        self.host.tick();
    }

    fn afters(&self, count: usize, time: Ms) {
        for _ in 0..count {
            self.after(time);
        }
    }

    fn jobs(&self) -> usize {
        self.spawned().len()
    }

    fn last(&self) -> String {
        self.spawned_args(1).pop().unwrap_or_default()
    }

    fn ended(&self, said: &str, code: i32) {
        self.write(RESULT, said);
        assert!(self.finish(self.jobs() - 1, code));
    }

    fn done(&self, said: &str) {
        self.ended(said, 0);
    }

    fn state(&self) -> String {
        self.value(STATE_KEY)
    }

    fn release(&self, id: &str) -> Result<(), String> {
        self.host.release_drive(id.as_bytes())
    }

    /// A game starts.
    fn game_starts(&self) {
        assert_eq!(self.ask("go"), "ok");
    }

    /// Compressed memory is on and the drive has its folder; at rest, no file.
    fn placed() -> Self {
        let r = Self::new();
        r.place();
        r
    }

    fn place(&self) {
        self.begin();
        assert_eq!(self.last(), "status");
        self.done(&at_rest());
        self.after(0);
        assert_eq!(self.last(), PLACE);
        self.done(&at_rest());
        self.after(0);
        assert_eq!(self.jobs(), 2);
    }

    /// And a file of 256 MB, 200 MB of it in use.
    fn with_file() -> Self {
        let r = Self::placed();
        r.memory(100);
        r.after(30000);
        assert!(r.last().starts_with("write "), "{}", r.last());
        r.memory(1500);
        r.done(&line(256 * M, 200 * M, 600 * M, 200 * M));
        r.after(1000);
        assert_eq!(r.jobs(), 3);
        r
    }

    /// With a file that is being read back
    fn folding() -> Self {
        let r = Self::with_file();
        r.after(60000);
        assert_eq!(r.last(), "trim");
        r.done(&line(256 * M, 40 * M, 300 * M, 0));
        r.looks_until("fold", 4);
        r
    }

    /// Looks again and again, so many times at most, until this job runs.
    fn looks_until(&self, job: &str, most: usize) {
        for _ in 0..most {
            if self.last() == job {
                break;
            }
            self.after(30000);
        }
        assert_eq!(self.last(), job);
    }
}

/// The setting has one name, in the module and in the plan that Nano's row uses.
#[test]
fn the_setting_is_the_plans_setting() {
    let r = SwapRig::new();
    r.set("persist.gammaos.swap.size_mb", "auto");
    r.start();
    r.set_key("persist.gammaos.swap.size_mb", "0");
    assert!(r.logged("Virtual Memory Off"));
    assert_eq!(SETTING_KEY, "persist.gammaos.swap.size_mb");
}

#[test]
fn nothing_runs_before_compressed_memory_is_there() {
    let r = SwapRig::new();
    r.memory(50);
    r.start();
    r.after(60000);
    assert_eq!(r.jobs(), 0);
}

#[test]
fn a_session_that_follows_another_asks_how_things_stand() {
    let r = SwapRig::new();
    r.set(READY_KEY, "1");
    r.start();
    assert_eq!(r.last(), "status");
}

#[test]
fn with_enough_memory_there_is_a_folder_and_no_file() {
    let r = SwapRig::placed();
    r.afters(20, 30000);
    assert_eq!(r.jobs(), 2);
    assert_eq!(r.state(), "memory");
    assert_eq!(r.value(IN_USE_KEY), "0");
    assert!(!r.exists(SWAPPINESS)); // no such file in this root: not made
}

#[test]
fn swappiness_follows_the_memory() {
    let r = SwapRig::new();
    r.write(SWAPPINESS, "60\n");
    r.place();
    assert_eq!(r.read(SWAPPINESS), "10\n");
    r.memory(400);
    r.after(30000);
    assert_eq!(r.read(SWAPPINESS), "100\n");
}

#[test]
fn short_once_is_not_yet_a_reason_short_twice_is() {
    let r = SwapRig::placed();
    r.memory(200); // under 256 MB, not under 128
    r.after(30000);
    assert_eq!(r.jobs(), 2);
    r.after(30000);
    assert_eq!(r.jobs(), 3);
    assert!(r.last().starts_with("write "));
}

#[test]
fn the_order_has_the_hours_budget_and_the_ages() {
    let r = SwapRig::placed();
    r.memory(100);
    r.after(30000);
    // Awake for less than four hours: no page is that old. When the 2000 s asleep were is not known, so they are asked
    // for on top, but not where the looks since then answer it.
    let (usual, urgent) = (2 * G, 4 * G);
    assert_eq!(
        r.last(),
        format!("write {usual} {urgent} 0,5600,3800,2600,2120,10")
    );
    // What was written counts for the next order.
    r.done(&line(256 * M, 200 * M, 600 * M, 200 * M));
    r.after(1000);
    let next = format!("write {} ", usual - 200 * M);
    assert!(r.last().starts_with(&next), "{}", r.last());
    assert_eq!(r.state(), "card");
    assert_eq!(r.value(IN_USE_KEY), "256");
}

#[test]
fn one_job_at_a_time() {
    let r = SwapRig::placed();
    r.memory(20);
    r.after(30000);
    r.afters(10, 1000);
    assert_eq!(r.jobs(), 3);
}

#[test]
fn a_nearly_full_drive_is_not_written_to() {
    let r = SwapRig::placed();
    r.system.free.set(9 * G); // under 5 % of 200
    r.memory(20);
    r.afters(40, 1000);
    assert_eq!(r.jobs(), 2);
}

#[test]
fn when_the_drive_fills_up_the_file_gives_back() {
    let r = SwapRig::with_file();
    r.open.set(true); // also while a game runs
    r.system.free.set(9 * G);
    r.after(30000);
    assert_eq!(r.last(), "trim short");
}

#[test]
fn at_home_the_file_is_read_back_and_goes() {
    let r = SwapRig::with_file();
    r.open.set(true);
    r.afters(30, 30000);
    assert_eq!(r.jobs(), 3, "{}", r.last()); // never with a game open
    r.open.set(false);
    r.looks_until("trim", 3);
    r.done(&line(256 * M, 40 * M, 300 * M, 0)); // most of it was freed with the game
    r.afters(4, 30000);
    assert_eq!(r.last(), "fold");
}

#[test]
fn a_launch_ends_a_read_back() {
    let r = SwapRig::folding();
    r.game_starts();
    assert_eq!(*r.system.signals.borrow(), [SIGTERM]);
}

/// Ended for a launch, it did what it was told: no error is shown, and the game that comes up can have memory freed for
/// it at once.
#[test]
fn a_read_back_a_launch_ended_is_no_failure() {
    let r = SwapRig::folding();
    r.game_starts();
    r.open.set(true);
    let said = "error state=card backing=1 size=2147483648 file=268435456 used=1 stored=1 mem=1 wrote=0 \
                why=swapoff: Interrupted system call\n";
    r.ended(said, 1);
    assert_eq!(r.state(), "card");
    r.memory(100);
    r.after(5000);
    r.after(5000);
    assert!(r.last().starts_with("write "), "{}", r.last());
}

/// swapoff worked and what comes after it did not: without this there would be no swap area until the next start of the
/// device.
#[test]
fn compressed_memory_that_went_is_started_again() {
    let r = SwapRig::with_file();
    r.after(60000);
    let gone = "error state=off backing=0 size=0 file=0 used=0 stored=0 mem=0 wrote=0 why=resetting zram: busy\n";
    r.ended(gone, 1);
    r.after(30000);
    assert_eq!(r.last(), "start");
    r.ended(gone, 1);
    let jobs = r.jobs();
    r.afters(8, 30000);
    assert_eq!(r.jobs(), jobs); // not at every look
    for _ in 0..4 {
        if r.jobs() == jobs {
            r.after(30000);
        }
    }
    assert_eq!(r.jobs(), jobs + 1);
    assert_eq!(r.last(), "start");
    r.done(&at_rest());
    assert_eq!(r.state(), "memory");
}

#[test]
fn a_job_that_was_killed_is_asked_about() {
    let r = SwapRig::with_file();
    r.after(60000);
    assert_eq!(r.last(), "trim");
    r.ended("", 1);
    r.after(30000);
    assert_eq!(r.last(), "status");
    r.done("ok state=off backing=0 size=0 file=0 used=0 stored=0 mem=0 wrote=0\n");
    r.after(0);
    assert_eq!(r.last(), "start");
}

#[test]
fn a_first_question_without_an_answer_is_asked_again() {
    let r = SwapRig::new();
    r.begin();
    assert_eq!(r.last(), "status");
    r.ended("", 1);
    for _ in 0..12 {
        if r.jobs() == 1 {
            r.after(30000);
        }
    }
    assert_eq!(r.jobs(), 2);
    assert_eq!(r.last(), "status");
}

/// The file of a power cut goes also when the card is not used any more, and is looked for once.
#[test]
fn a_file_a_power_cut_left_goes_also_with_the_setting_off() {
    let r = SwapRig::new();
    r.set(SETTING_KEY, "0");
    r.write("/storage/games-external/.thimsy-swap/pages", "x");
    r.begin();
    r.done(&at_rest());
    r.after(0);
    assert_eq!(r.last(), PLACE);
    r.done(&at_rest());
    r.after(0);
    assert_eq!(r.last(), "release");
    r.done(&at_rest());
    r.afters(20, 30000);
    assert_eq!(r.jobs(), 3);
}

/// A session that comes back finds a file that is in use and takes it over.
#[test]
fn a_session_that_comes_back_takes_the_file_over() {
    let r = SwapRig::new();
    r.set(READY_KEY, "1");
    r.start();
    r.done(&line(256 * M, 200 * M, 600 * M, 0));
    r.after(0);
    assert_eq!(r.last(), PLACE);
}

/// An error of the file system makes the drive read-only while the file is in use.
#[test]
fn a_drive_that_went_read_only_with_the_file_is_not_let_go_unasked() {
    let r = SwapRig::with_file();
    let volumes = r.read(VOLUMES_JSON);
    let read_only = volumes.replace(r#""read_only":false"#, r#""read_only":true"#);
    assert_ne!(read_only, volumes);
    r.write(VOLUMES_JSON, read_only);
    r.set_key(VOLUMES_SERIAL_KEY, "2");
    r.memory(20);
    r.afters(40, 1000);
    assert_eq!(r.jobs(), 3); // nothing more is written
    r.open.set(true);
    assert_eq!(r.release("g1"), Err(EJECT_REFUSED.into()));
}

#[test]
fn off_leaves_compressed_memory_and_no_file() {
    let r = SwapRig::with_file();
    r.open.set(true);
    r.set_key(SETTING_KEY, "0");
    assert_eq!(r.jobs(), 3); // the game may need all there is
    r.open.set(false);
    r.after(30000);
    assert_eq!(r.last(), "release");
    r.done(&line(0, 0, 600 * M, 0));
    assert_eq!(r.state(), "memory");
    r.memory(20);
    r.afters(40, 1000);
    assert_eq!(r.jobs(), 4);
    r.set_key(SETTING_KEY, "auto");
    assert_eq!(r.last(), PLACE);
}

/// An update writes the old and the new system on the same drive.
#[test]
fn an_update_gets_the_files_room() {
    let r = SwapRig::with_file();
    r.set_key(update::STATE_KEY, "checking");
    assert_eq!(r.last(), "release");
    r.done(&line(0, 0, 600 * M, 0));
    r.set_key(update::STATE_KEY, "writing");
    r.memory(20); // compressed memory alone meanwhile
    r.afters(40, 1000);
    assert_eq!(r.jobs(), 4);
    r.set_key(update::STATE_KEY, "failed:io");
    assert_eq!(r.last(), PLACE);
}

#[test]
fn an_update_under_a_game_keeps_the_file_as_it_is() {
    let r = SwapRig::with_file();
    r.open.set(true);
    r.set_key(update::STATE_KEY, "writing");
    r.memory(20);
    r.afters(40, 1000);
    assert_eq!(r.jobs(), 3);
    r.open.set(false);
    r.after(30000);
    assert_eq!(r.last(), "release");
}

#[test]
fn an_old_size_means_automatic() {
    let r = SwapRig::new();
    r.set(SETTING_KEY, "2048");
    r.place();
}

#[test]
fn an_image_without_the_marker_uses_no_card() {
    let r = SwapRig::new();
    r.remove(MARKER);
    r.begin();
    r.done(&at_rest());
    r.memory(20);
    r.afters(40, 1000);
    assert_eq!(r.jobs(), 1);
    r.set_key(TEST_KEY, "1"); // for a test on a device
    assert_eq!(r.last(), PLACE);
}

#[test]
fn a_kernel_without_a_card_path_stays_with_memory() {
    let r = SwapRig::new();
    r.begin();
    r.done("ok state=memory backing=0 size=1 file=0 used=0 stored=0 mem=0 wrote=0 why=this kernel cannot\n");
    r.memory(20);
    r.afters(40, 1000);
    assert_eq!(r.jobs(), 1);
    assert!(r.logged("this kernel cannot"));
}

#[test]
fn a_failure_is_said_once_and_tried_again_later() {
    let r = SwapRig::new();
    r.begin();
    r.done(&at_rest());
    r.after(0);
    let bad = "error state=memory backing=1 size=2147483648 file=0 used=0 stored=0 mem=0 wrote=0 \
               why=the folder can be reached: /x\n";
    r.ended(bad, 1);
    assert_eq!(r.state(), "error:the folder can be reached: /x");
    r.afters(8, 30000);
    assert_eq!(r.jobs(), 2);
    r.afters(4, 30000);
    assert_eq!(r.jobs(), 3);
    r.ended(bad, 1);
    let logs = r.logs.borrow().clone();
    let said = logs.iter().filter(|l| l.contains("can be reached"));
    assert_eq!(said.count(), 1);
}

#[test]
fn a_sleep_ends_the_job_and_no_look_comes_before_the_wake() {
    let r = SwapRig::placed();
    r.memory(20);
    r.after(30000);
    assert_eq!(r.jobs(), 3);
    r.write(RESULT, line(256 * M, 100 * M, 600 * M, 100 * M));
    r.sleep_steps(SleepPhase::PreSuspend);
    assert_eq!(*r.system.signals.borrow(), [SIGTERM]);
    r.afters(10, 1000);
    assert_eq!(r.jobs(), 3);
    r.sleep_steps(SleepPhase::PostWake);
    r.after(1000);
    assert_eq!(r.jobs(), 4);
}

#[test]
fn a_job_that_does_not_end_does_not_hold_the_sleep() {
    let r = SwapRig::placed();
    r.memory(20);
    r.after(30000);
    r.system.ends_in_time.set(false);
    r.sleep_steps(SleepPhase::PreSuspend);
    assert!(r.logged("has not ended before the sleep"));
    r.sleep_steps(SleepPhase::PostWake);
    r.after(1000);
    assert_eq!(r.jobs(), 3); // still that one
    r.done(&line(256 * M, 100 * M, 600 * M, 100 * M));
    r.after(1000);
    assert_eq!(r.jobs(), 4);
}

#[test]
fn an_eject_lets_the_drive_go() {
    let r = SwapRig::with_file();
    assert_eq!(r.release("another"), Ok(()));
    assert!(r.system.ran.borrow().is_empty());
    *r.system.release_says.borrow_mut() = line(0, 0, 600 * M, 0);
    assert_eq!(r.release("g1"), Ok(()));
    assert_eq!(*r.system.ran.borrow(), ["release"]);
    // Not taken again under the eject's hands.
    r.after(1000);
    assert_eq!(r.jobs(), 3);
    r.volumes("ejected");
    r.set_key(VOLUMES_SERIAL_KEY, "2");
    r.volumes("mounted");
    r.after(60000);
    r.set_key(VOLUMES_SERIAL_KEY, "3");
    assert_eq!(r.last(), PLACE);
}

#[test]
fn an_eject_is_refused_while_a_game_uses_the_file() {
    let r = SwapRig::with_file();
    r.open.set(true);
    assert_eq!(r.release("g1"), Err(EJECT_REFUSED.into()));
    assert!(r.system.ran.borrow().is_empty());
}

#[test]
fn an_eject_is_refused_when_it_does_not_fit_back() {
    let r = SwapRig::with_file();
    *r.system.release_says.borrow_mut() =
        "error state=card backing=1 size=1 file=1 used=1 stored=1 mem=1 wrote=0 why=swapoff: no memory\n"
            .into();
    assert_eq!(r.release("g1"), Err(EJECT_REFUSED.into()));
    assert!(r.logged("swapoff: no memory"));
}

#[test]
fn the_end_of_the_session_stops_the_job() {
    let r = SwapRig::placed();
    r.memory(20);
    r.after(30000);
    r.host.stop();
    assert_eq!(*r.system.signals.borrow(), [SIGTERM]);
}
