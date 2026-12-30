// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! When the PortsImage module has PortMaster's image file mounted, made, grown and let go, with a fake system.
//! core/tests/ports_image.rs has the steps, io/tests/ports_image.rs the image itself.

use std::cell::{Cell, RefCell};
use std::rc::Rc;
use std::time::Duration;

use thimsy_base::sys::EBUSY;

use crate::core::module::{Context, GameInfo, Module, SpawnSpec};
use crate::core::ports_image::*;
use crate::core::{Ms, NEVER};
use crate::io::proc::Start;
use crate::modules::battery::PROMPT_DIR;
use crate::modules::ports_image::*;
use crate::testing::{FakeServices, Rig, text};

#[derive(Default)]
struct State {
    /// The image file at /storage/ports
    mounted: Cell<&'static str>,
    /// Drives with an image
    images: RefCell<Vec<&'static str>>,
    grow: Cell<bool>,
    no_folder: Cell<bool>,
    unmount_error: Cell<Option<i32>>,
    fail_start: Cell<bool>,
    /// "browser A", "browser A mounted"
    jobs: RefCell<Vec<String>>,
    cancelled: RefCell<Vec<i32>>,
    waited_for: RefCell<Vec<i32>>,
    detached: Cell<u32>,
    synced: Cell<u32>,
}

struct FakeSystem(Rc<State>);

impl PortsSystem for FakeSystem {
    fn mounted_image(&self) -> Vec<u8> {
        self.0.mounted.get().into()
    }
    fn has_image(&self, drive: &Drive) -> bool {
        let images = self.0.images.borrow();
        images.iter().any(|id| id.as_bytes() == drive.id)
    }
    fn should_grow(&self, _: &Drive) -> bool {
        self.0.grow.get()
    }
    fn folder_serves(&self, _: &Context) -> bool {
        !self.0.no_folder.get()
    }
    fn start_job(&mut self, _: &Context, job: &Job, start: Start) -> Option<i32> {
        let drive = job.drive.as_ref().map(|d| text(&d.id));
        let mut line = format!("{} {}", job.goal.name(), drive.unwrap_or_default());
        for (on, word) in [(job.mounted, " mounted"), (job.parked, " parked")] {
            if on {
                line += word;
            }
        }
        self.0.jobs.borrow_mut().push(line);
        if self.0.fail_start.get() {
            return None;
        }
        start(SpawnSpec::new(["thimsy-ports-image"]))
    }
    fn job_ended(&mut self) {}
    fn waited_for(&mut self, pid: i32) {
        self.0.waited_for.borrow_mut().push(pid);
    }
    fn cancel_job(&mut self, pid: i32) {
        self.0.cancelled.borrow_mut().push(pid);
    }
    fn unmount(&mut self, _: Duration) -> Done {
        match self.0.unmount_error.get() {
            Some(e) => Err(e),
            None => {
                self.0.mounted.set("");
                Ok(())
            }
        }
    }
    fn detach(&mut self) -> Done {
        self.0.detached.set(self.0.detached.get() + 1);
        self.0.mounted.set("");
        Ok(())
    }
    fn sync_soon(&mut self, _: &Context) {
        self.0.synced.set(self.0.synced.get() + 1);
    }
}

#[derive(Default)]
struct LaunchState {
    ctx: RefCell<Option<Context>>,
    /// None yet, or what came
    files: RefCell<Option<Result<(), String>>>,
}

/// The launch's side: holds Nano, asks for the files and notes what comes.
struct FakeLaunch(Rc<LaunchState>);

impl Module for FakeLaunch {
    fn name(&self) -> &'static str {
        "Launch"
    }
    fn start(&mut self, ctx: &Context) -> bool {
        *self.0.ctx.borrow_mut() = Some(ctx.clone());
        true
    }
    /// A context that is kept keeps the services, and so the test's folder.
    fn stop(&mut self, _: &Context) {
        *self.0.ctx.borrow_mut() = None;
    }
    fn on_launch_files(&mut self, _: &Context, result: Result<(), String>) {
        *self.0.files.borrow_mut() = Some(result);
    }
}

struct PortsRig {
    rig: Rig,
    sys: Rc<State>,
    launch: Rc<LaunchState>,
    serial: Cell<u32>,
}

impl std::ops::Deref for PortsRig {
    type Target = Rig;

    fn deref(&self) -> &Rig {
        &self.rig
    }
}

fn game(kind: &str, definition: &str) -> GameInfo {
    GameInfo {
        kind: kind.into(),
        definition: definition.into(),
        ..GameInfo::default()
    }
}

fn port() -> GameInfo {
    game("port", "portmaster")
}

fn browser() -> GameInfo {
    game("app", "portmaster-gui")
}

const IMAGE_A: &str = "/storage/A/Thimsy/PortMaster.img";
const IMAGE_B: &str = "/storage/B/Thimsy/PortMaster.img";

impl PortsRig {
    /// Not started yet.
    fn new() -> Self {
        let (sys, launch) = (Rc::<State>::default(), Rc::<LaunchState>::default());
        let module = PortsImage::new(Some(Box::new(FakeSystem(Rc::clone(&sys)))));
        let modules: Vec<Box<dyn Module>> =
            vec![Box::new(module), Box::new(FakeLaunch(Rc::clone(&launch)))];
        Self {
            rig: Rig::new(modules, FakeServices::new("{}", "")),
            sys,
            launch,
            serial: Cell::new(0),
        }
    }

    /// With drive A in, after Nano's first frame.
    fn with_drive() -> Self {
        let r = Self::new();
        r.drives(&["A"]);
        r.start_after_frame();
        r
    }

    /// The same, with an image on it: its mount is under way.
    fn attaching() -> Self {
        let r = Self::new();
        r.images(&["A"]);
        r.drives(&["A"]);
        r.start_after_frame();
        r
    }

    fn start_after_frame(&self) {
        self.set(FIRST_FRAME_KEY, "1");
        self.start();
    }

    fn images(&self, ids: &[&'static str]) {
        *self.sys.images.borrow_mut() = ids.to_vec();
    }

    fn drives(&self, ids: &[&str]) {
        let drive = |id: &&str| {
            format!(
                r#"{{"id":"{id}","state":"mounted","path":"/storage/{id}","fs":"exfat","boot_disk":{},"read_only":false}}"#,
                *id == "A"
            )
        };
        let list: Vec<_> = ids.iter().map(drive).collect();
        let volumes = format!(r#"{{"version":1,"volumes":[{}]}}"#, list.join(","));
        self.write(VOLUMES_FILE, volumes);
        self.serial.set(self.serial.get() + 1);
        self.set_key(VOLUMES_KEY, &self.serial.get().to_string());
    }

    fn ctx(&self) -> Context {
        self.launch.ctx.borrow().clone().expect("a started launch")
    }

    /// A launch as the Launch module starts it. True when it did not have to wait.
    fn launch(&self, game: &GameInfo) -> bool {
        *self.launch.files.borrow_mut() = None;
        let ctx = self.ctx();
        assert_eq!(ctx.hold_nano_for_launch(), Ok(()));
        let ready = ctx.launch_files_ready(game);
        if !ready {
            ctx.prepare_launch_files(game);
        }
        ready
    }

    /// The launch that waited goes on.
    fn files_came(&self) -> bool {
        *self.launch.files.borrow() == Some(Ok(()))
    }

    fn files_refused(&self) -> String {
        match &*self.launch.files.borrow() {
            Some(Err(why)) => why.clone(),
            other => panic!("{other:?}"),
        }
    }

    /// The last job's child ends, with this image mounted.
    fn end(&self, outcome: Outcome, now_mounted: &'static str) {
        self.sys.mounted.set(now_mounted);
        assert!(self.finish(self.pids().len() - 1, outcome as i32));
    }

    fn jobs(&self) -> Vec<String> {
        self.sys.jobs.borrow().clone()
    }

    fn mounted(&self) -> String {
        self.value(IMAGE_KEY)
    }

    fn notice(&self) -> String {
        self.read(&format!("{PROMPT_DIR}/toast.json"))
    }

    fn release(&self, id: &str) -> Result<(), String> {
        self.host.release_drive(id.as_bytes())
    }
}

#[test]
fn mounted_after_the_first_frame_not_before() {
    let r = PortsRig::new();
    r.images(&["A"]);
    r.drives(&["A"]);
    r.start();
    assert!(r.jobs().is_empty());
    r.set_key(FIRST_FRAME_KEY, "1");
    assert_eq!(r.jobs(), ["attach A"]);
    r.end(Outcome::Mounted, IMAGE_A);
    assert_eq!(r.mounted(), "A");
    assert!(r.launch(&port())); // nothing to wait for
    assert!(r.launch(&browser()));
}

#[test]
fn no_image_no_job_at_boot() {
    let r = PortsRig::with_drive();
    assert!(r.jobs().is_empty());
    assert!(r.launch(&game("retroarch", "retroarch")));
    assert!(r.launch(&game("app", "cog")));
}

#[test]
fn port_masters_first_start_waits_for_the_image() {
    let r = PortsRig::with_drive();
    assert!(!r.launch(&browser()));
    assert_eq!(r.jobs(), ["browser A"]);
    assert_eq!(*r.launch.files.borrow(), None);
    r.end(Outcome::Mounted, IMAGE_A);
    assert!(r.files_came());
    assert_eq!(r.mounted(), "A");
    // The plain folder serves as well.
    let folder = PortsRig::with_drive();
    assert!(!folder.launch(&browser()));
    folder.end(Outcome::Folder, "");
    assert!(folder.files_came());
    assert_eq!(folder.mounted(), "");
}

#[test]
fn a_ports_first_start_makes_the_image() {
    let r = PortsRig::with_drive();
    assert!(!r.launch(&port()));
    assert_eq!(r.jobs(), ["port A"]);
    r.end(Outcome::Mounted, IMAGE_A);
    assert!(r.files_came());
    assert_eq!(r.mounted(), "A");
    assert!(r.launch(&port()));
    // No drive: no job.
    let none = PortsRig::new();
    none.sys.no_folder.set(true);
    none.start_after_frame();
    assert!(none.launch(&port()));
    assert!(none.jobs().is_empty());
}

#[test]
fn a_port_with_no_image_does_not_try_again_while_the_card_stays() {
    let r = PortsRig::with_drive();
    assert!(!r.launch(&port()));
    r.end(Outcome::Folder, "");
    assert!(r.files_came()); // it starts, and nothing is said
    assert_eq!(r.notice(), "");
    assert!(r.launch(&port()));
    assert_eq!(r.jobs().len(), 1);
    r.drives(&[]);
    r.drives(&["A"]);
    assert!(!r.launch(&port()));
    r.end(Outcome::Folder, "");
    // A port parked in the plain folder was in the way: tried again at the next start.
    let parked = PortsRig::with_drive();
    parked.write(PARKED_FILE, r#"[{"n":2,"definition":"portmaster"}]"#);
    assert!(!parked.launch(&port()));
    parked.end(Outcome::Folder, "");
    parked.write(PARKED_FILE, "[]");
    assert!(!parked.launch(&port()));
    assert_eq!(parked.jobs(), ["port A parked", "port A"]);
}

#[test]
fn a_parked_port_is_told() {
    assert!(!ports_parked(b""));
    assert!(!ports_parked(b"[]\n"));
    assert!(!ports_parked(br#"[{"n":1,"definition":"cog"}]"#));
    assert!(ports_parked(
        br#"[{"n":1,"definition":"cog"},{"n":2,"definition":"portmaster","closing":true}]"#
    ));
    assert!(ports_parked(br#"[{"n":3,"definition":"portmaster-gui"}]"#));
    let r = PortsRig::with_drive();
    r.write(PARKED_FILE, r#"[{"n":2,"definition":"portmaster"}]"#);
    assert!(!r.launch(&browser()));
    assert_eq!(r.jobs(), ["browser A parked"]);
}

#[test]
fn a_port_started_while_the_image_is_mounted_waits_for_that() {
    let r = PortsRig::attaching();
    assert!(r.sys.waited_for.borrow().is_empty());
    assert!(!r.launch(&port()));
    assert_eq!(r.jobs(), ["attach A"]); // one job
    assert_eq!(*r.sys.waited_for.borrow(), r.pids()); // which no longer gives way
    r.end(Outcome::Mounted, IMAGE_A);
    assert!(r.files_came());
    // The quick check was not enough: the launch has it repaired.
    let dirty = PortsRig::attaching();
    assert!(!dirty.launch(&port()));
    dirty.end(Outcome::NeedsRepair, "");
    assert_eq!(dirty.jobs(), ["attach A", "port A"]);
    assert_eq!(*dirty.launch.files.borrow(), None);
    dirty.end(Outcome::Mounted, IMAGE_A);
    assert!(dirty.files_came());
}

/// A mount that has only just started lowers itself after the first time it is raised.
#[test]
fn the_mount_a_launch_waits_for_is_raised_until_it_ends() {
    let r = PortsRig::attaching();
    let pass = |time: Ms| {
        r.advance(time);
        r.sys.waited_for.borrow().len()
    };
    assert_eq!(pass(WAITED_AGAIN_MS), 0); // nothing waits for it
    assert!(!r.launch(&port()));
    assert_eq!(r.sys.waited_for.borrow().len(), 1);
    assert_eq!(pass(WAITED_AGAIN_MS - 1), 1);
    assert_eq!(pass(1), 2);
    assert_eq!(pass(WAITED_AGAIN_MS), 3);
    assert_eq!(r.sys.waited_for.borrow()[2], r.pids()[0]);
    // The launch's own job after it is not lowered, so nothing raises it.
    r.end(Outcome::NeedsRepair, "");
    assert_eq!(r.jobs(), ["attach A", "port A"]);
    assert_eq!(pass(WAITED_AGAIN_MS), 3);
    r.end(Outcome::Mounted, IMAGE_A);
    // A launch that was called off waits for nothing.
    let off = PortsRig::attaching();
    assert!(!off.launch(&port()));
    off.ctx().launch_ended();
    off.advance(WAITED_AGAIN_MS);
    assert_eq!(off.sys.waited_for.borrow().len(), 1);
}

#[test]
fn grows_before_port_master() {
    let r = PortsRig::new();
    r.images(&["A"]);
    r.sys.mounted.set(IMAGE_A);
    r.sys.grow.set(true);
    r.drives(&["A"]);
    r.start_after_frame();
    assert_eq!(r.mounted(), "A"); // a session started again: it is mounted already
    assert!(r.jobs().is_empty());
    assert!(r.launch(&port()));
    assert!(!r.launch(&browser()));
    assert_eq!(r.jobs(), ["browser A mounted"]);
    // Grown or not, it starts, and is not asked a second time.
    r.end(Outcome::Mounted, IMAGE_A);
    assert!(r.files_came());
    assert_eq!(r.jobs().len(), 1);
}

#[test]
fn the_home_says_why_it_did_not_start() {
    let r = PortsRig::with_drive();
    assert!(!r.launch(&browser()));
    r.end(Outcome::NoRoom, "");
    assert!(r.files_refused().contains("no room"));
    assert!(r.notice().contains("launch_failed"), "{}", r.notice());
    assert!(r.notice().contains("ports_room"), "{}", r.notice());
    assert!(!r.launch(&browser()));
    r.end(Outcome::Damaged, "");
    assert!(r.notice().contains("ports_damaged"), "{}", r.notice());
    // No drive, and no room in the plain folder: said without a job.
    let none = PortsRig::new();
    none.sys.no_folder.set(true);
    none.start_after_frame();
    assert!(!none.launch(&browser()));
    assert!(none.jobs().is_empty());
    assert!(none.notice().contains("ports_room"));
    // A child that could not be forked.
    let fork = PortsRig::with_drive();
    fork.sys.fail_start.set(true);
    assert!(!fork.launch(&browser()));
    assert!(fork.files_refused().contains("failed"));
}

#[test]
fn safely_remove() {
    let r = PortsRig::new();
    r.images(&["A"]);
    r.sys.mounted.set(IMAGE_A);
    r.drives(&["A", "B"]);
    r.start_after_frame();
    assert_eq!(r.release("B"), Ok(()));
    assert_eq!(r.mounted(), "A");
    r.sys.unmount_error.set(Some(EBUSY)); // a port runs
    assert!(r.release("A").is_err());
    assert_eq!(r.mounted(), "A");
    r.sys.unmount_error.set(None);
    assert_eq!(r.release("A"), Ok(()));
    assert_eq!(r.mounted(), "");
    // The eject failed after all: the drive is still there, and so is the image, a little later.
    r.advance(ATTACH_AGAIN_MS);
    assert_eq!(r.jobs(), ["attach A"]);
    assert!(r.release("A").is_err()); // while a job has it
}

#[test]
fn a_card_pulled_out() {
    let r = PortsRig::new();
    r.images(&["B"]);
    r.sys.mounted.set(IMAGE_B);
    r.drives(&["A", "B"]);
    r.start_after_frame();
    r.drives(&["A"]);
    assert_eq!(r.sys.detached.get(), 1);
    assert_eq!(r.mounted(), "");
    assert!(r.jobs().is_empty());
    r.drives(&["A", "B"]); // and put in again
    assert_eq!(r.jobs(), ["attach B"]);
    r.drives(&["A"]); // pulled while its job runs
    assert_eq!(r.sys.cancelled.borrow().len(), 1);
    r.end(Outcome::Failed, "");
    assert_eq!(r.jobs().len(), 1);
    r.drives(&["A", "B"]);
    assert_eq!(r.jobs().len(), 2);
}

#[test]
fn an_image_that_does_not_mount_is_not_tried_again_and_again() {
    let r = PortsRig::attaching();
    r.end(Outcome::NeedsRepair, "");
    r.drives(&["A"]);
    r.drives(&["A"]);
    assert_eq!(r.jobs().len(), 1);
    assert!(!r.launch(&port())); // but by the user's own start
    assert_eq!(r.jobs(), ["attach A", "port A"]);
}

#[test]
fn power_off() {
    let r = PortsRig::attaching();
    // The job's end is waited for.
    assert_eq!(r.host.close_game(false).wait, CLOSE_WAIT_MS);
    assert!(r.host.launch_open());
    r.set(SHUTDOWN_KEY, "1");
    r.end(Outcome::Failed, "");
    assert!(!r.host.launch_open());
    assert_eq!(r.host.close_game(false).wait, 0);
    r.drives(&["A", "B"]);
    r.images(&["B"]);
    r.drives(&["A", "B"]);
    assert_eq!(r.jobs().len(), 1); // nothing is started during a power-off
}

#[test]
fn a_launch_called_off_and_a_job_that_hangs() {
    let r = PortsRig::with_drive();
    assert!(!r.launch(&browser()));
    r.ctx().launch_ended();
    r.advance(JOB_LIMIT_MS);
    assert_eq!(r.sys.cancelled.borrow().len(), 1);
    r.end(Outcome::Failed, "");
    assert_eq!(*r.launch.files.borrow(), None); // nobody waits any more
    assert_eq!(r.notice(), "");
}

#[test]
fn after_a_launch_the_image_is_written_out() {
    let r = PortsRig::new();
    r.start_after_frame();
    assert!(r.launch(&port()));
    r.ctx().launch_ended();
    assert_eq!(r.sys.synced.get(), 0);
    let with = PortsRig::new();
    with.images(&["A"]);
    with.sys.mounted.set(IMAGE_A);
    with.drives(&["A"]);
    with.start_after_frame();
    assert!(with.launch(&port()));
    with.ctx().launch_ended();
    assert_eq!(with.sys.synced.get(), 1);
}

#[test]
fn fake_hardware_has_none() {
    let launch = Rc::<LaunchState>::default();
    let modules: Vec<Box<dyn Module>> = vec![make(), Box::new(FakeLaunch(Rc::clone(&launch)))];
    let rig = Rig::new(modules, FakeServices::new("{}", ""));
    rig.start();
    assert!(rig.running("PortsImage"));
    let ctx = launch.ctx.borrow().clone().expect("a started launch");
    assert!(ctx.launch_files_ready(&browser()));
    assert_eq!(rig.host.release_drive(b"A"), Ok(()));
    assert!(rig.spawned().is_empty());
    assert_eq!(rig.host.next_deadline(), NEVER);
}
