// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! PortsImage: when the ports' image file is mounted, made, grown and let go (OA-55 Q22; core/ports_image.rs has the
//! image and the steps, linux/docs/session.md the whole).
//!
//!   - After Nano's first frame, and when a drive comes: the image a drive has is mounted at /storage/ports, so Nano's
//!     home lists the ports. Nothing is made then, and nothing that takes long is repaired.
//!   - Before PortMaster or a port starts: the image is made, if no drive has one (what the plain folder has moves in),
//!     and mounted, if it is not yet; for PortMaster it also grows. Where it cannot be made, a port starts in the plain
//!     folder, and the next port does not try again. The launch waits, with Nano's "Starting..." picture on the screen
//!     (Module::launch_files_ready). A launch that cannot start says why on Nano's home.
//!   - Before a drive is ejected: it is unmounted, or the eject is refused while something uses it. A drive that is
//!     pulled out takes it away at once.
//!   - Power off: init's rcK unmounts everything under /storage in reverse order, the image before its drive; the
//!     session waits for a job that still runs. A sleep needs nothing: the session's sync covers every file system, and
//!     the drives stay mounted.
//!   - Publishes sys.thimsy.ports.image: the id of the drive whose image is mounted, "" for the plain folder.
//!
//! The jobs run in one child at a time (they may take minutes); a lock file keeps a session that was started again from
//! running a second one beside it.

use std::collections::BTreeSet;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::os::unix::fs::OpenOptionsExt;
use std::time::Duration;

use thimsy_base::process::{SIGKILL, send_signal};
use thimsy_base::sys::{EBUSY, O_NOFOLLOW, strerror};
use thimsy_base::{json, path, show};

use crate::core::Ms;
use crate::core::module::{Closing, Context, Declarations, GameInfo, Module};
use crate::core::ports_image::*;
use crate::io::ports_image::{
    RealPortsIo, detach_image, free_bytes, mounted_image, sync_at, unmount_image,
};
use crate::io::proc::{SpawnSpec, Start, exit_code, set_session_nice};
use crate::modules::battery::{NOTICE_MS, write_notice};

pub const IMAGE_KEY: &str = "sys.thimsy.ports.image";
pub const VOLUMES_KEY: &str = "sys.thimsy.volumes.serial";
pub const FIRST_FRAME_KEY: &str = "sys.thimsy.nano.first_frame";
/// Nano's: the emulators' files' card
const EMULATORS_CARD_KEY: &str = "persist.gammaos.nano.emu_sd_card";
pub const SHUTDOWN_KEY: &str = "sys.thimsy.shutdown_started";
pub const VOLUMES_FILE: &str = "/run/thimsy/volumes.json";
/// The Launch module's list of the games behind the home
pub const PARKED_FILE: &str = "/run/thimsy/parked.json";
const LOG_FILE: &str = "/run/thimsy/log/ports.log";
const LOCK_FILE: &str = "/run/thimsy-ports.lock";
/// PortMaster's own definition (mods/emulators/portmaster-gui.json)
const BROWSER_DEFINITION: &[u8] = b"portmaster-gui";
/// The ports' (mods/emulators/portmaster.json)
const PORT_DEFINITION: &[u8] = b"portmaster";
// The launch_failed notice's arguments, which Nano turns into its text (nano/NanoMenuPrompt.cpp).
const NOTICE_ROOM: &str = "ports_room";
const NOTICE_DAMAGED: &str = "ports_damaged";

/// A card that hangs
pub const JOB_LIMIT_MS: Ms = 15 * 60 * 1000;
/// A power-off waits so long for a job.
pub const CLOSE_WAIT_MS: Ms = 15000;
/// After an eject that did not happen
pub const ATTACH_AGAIN_MS: Ms = 3000;
/// [`PortsSystem::waited_for`], while a launch waits
pub const WAITED_AGAIN_MS: Ms = 200;
/// The session's thread waits: under a second.
const EJECT_WAIT: Duration = Duration::from_millis(800);

const JOB_TIMER: i32 = 1;
const ATTACH_TIMER: i32 = 2;
const WAITED_TIMER: i32 = 3;

/// What the module does to the system; the tests have their own.
pub trait PortsSystem {
    /// The image file mounted at /storage/ports, empty for none.
    fn mounted_image(&self) -> Vec<u8>;
    fn has_image(&self, drive: &Drive) -> bool;
    /// The mounted image is nearly full and its drive has room.
    fn should_grow(&self, drive: &Drive) -> bool;
    fn folder_serves(&self, ctx: &Context) -> bool;
    /// Starts a job in a child, whose exit status is its Outcome. None when it could not start.
    fn start_job(&mut self, ctx: &Context, job: &Job, start: Start) -> Option<i32>;
    /// The job's child has ended.
    fn job_ended(&mut self);
    /// A launch waits for a job that was started to give way: it gets the usual share of the processor. Asked again
    /// until the job ends: one that has just started lowers itself after the first time.
    fn waited_for(&mut self, pid: i32);
    fn cancel_job(&mut self, pid: i32);
    fn unmount(&mut self, wait: Duration) -> Done;
    fn detach(&mut self) -> Done;
    /// What the image still has in memory goes to the card, in a child.
    fn sync_soon(&mut self, ctx: &Context);
}

/// What a launch needs, for a port and for PortMaster.
pub fn needs_ports(game: &GameInfo) -> Option<Goal> {
    match (&game.kind[..], &game.definition[..]) {
        (b"port", _) => Some(Goal::Port),
        (_, BROWSER_DEFINITION) => Some(Goal::Browser),
        _ => None,
    }
}

/// Whether a port or PortMaster is in parked.json, one that still closes included.
pub fn ports_parked(parked_json: &[u8]) -> bool {
    let list = json::parse(parked_json, Default::default()).unwrap_or_default();
    let ports = |game: &json::Value| {
        let definition = game["definition"].as_bytes();
        definition.is_some_and(|d| d == PORT_DEFINITION || d == BROWSER_DEFINITION)
    };
    list.elements().iter().any(ports)
}

fn drive_by_id<'a>(drives: &'a [Drive], id: &[u8]) -> Option<&'a Drive> {
    drives.iter().find(|drive| drive.id == id)
}

// ---- The device's ---------------------------------------------------------------------------------------------------

struct DeviceSystem;

fn ports_io(ctx: &Context) -> RealPortsIo {
    let ctx = ctx.clone();
    let say = |line: &str| {
        let line = format!("ports-image: {line}\n");
        let _ = std::io::stderr().write_all(line.as_bytes());
    };
    RealPortsIo::new(move |name| ctx.tool(name), say, LOG_FILE)
}

/// Where a job fills a new image
fn work_place() -> Vec<u8> {
    format!("{WORK_DIR}/image").into_bytes()
}

/// The job, in its child.
fn in_child(io: &mut dyn PortsIo, job: &Job) -> Outcome {
    // A session before this one may have left a job behind that still runs. Its end is waited for.
    let lock = OpenOptions::new()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(O_NOFOLLOW)
        .open(LOCK_FILE);
    if !lock.as_ref().is_ok_and(|lock| lock.lock().is_ok()) {
        return Outcome::Failed;
    }
    let _ = detach_image(&work_place()); // left by a job that was ended
    if !job.mounted && !mounted_image().is_empty() {
        return Outcome::Mounted;
    }
    let drive = job.drive.as_ref();
    let on = drive.map_or(String::new(), |d| format!(" on {}", show(&d.id)));
    io.log(&format!("job: {}{on}", job.goal.name()));
    let outcome = run_job(io, job);
    io.log(&format!("result: {}", outcome.name()));
    outcome
}

impl PortsSystem for DeviceSystem {
    fn mounted_image(&self) -> Vec<u8> {
        mounted_image()
    }

    fn has_image(&self, drive: &Drive) -> bool {
        // Whatever it is: a job says what is wrong with it.
        fs::symlink_metadata(path(&drive.image())).is_ok()
    }

    fn should_grow(&self, drive: &Drive) -> bool {
        let size = fs::metadata(path(&drive.image())).map(|about| about.len());
        let free = (free_bytes(PORTS_DIR.as_bytes()), free_bytes(&drive.path));
        match (size, free) {
            (Ok(size), (Some(image), Some(card))) => {
                grown_image_size(&drive.fs, size, image, card).is_some()
            }
            _ => false,
        }
    }

    fn folder_serves(&self, ctx: &Context) -> bool {
        folder_serves(&mut ports_io(ctx))
    }

    fn start_job(&mut self, ctx: &Context, job: &Job, start: Start) -> Option<i32> {
        // Nobody waits for it, until waited_for.
        let gives_way = job.goal == Goal::Attach;
        let (ctx, job) = (ctx.clone(), job.clone());
        let work = move || in_child(&mut ports_io(&ctx), &job) as i32;
        start(SpawnSpec {
            log_file: LOG_FILE.into(),
            nice: if gives_way { 10 } else { 0 },
            ioprio_idle: gives_way,
            ..SpawnSpec::of_work(["thimsy-ports-image"], work)
        })
    }

    fn job_ended(&mut self) {
        // A job that was killed while it filled a new image: the drive must not stay in use.
        let _ = detach_image(&work_place());
    }

    fn waited_for(&mut self, pid: i32) {
        set_session_nice(pid, 0, b"");
    }

    fn cancel_job(&mut self, pid: i32) {
        let _ = send_signal(-pid, SIGKILL);
    }

    fn unmount(&mut self, wait: Duration) -> Done {
        unmount_image(PORTS_DIR.as_bytes(), wait)
    }

    fn detach(&mut self) -> Done {
        detach_image(PORTS_DIR.as_bytes())
    }

    fn sync_soon(&mut self, ctx: &Context) {
        let work = || i32::from(sync_at(PORTS_DIR.as_bytes()).is_err());
        ctx.spawn(SpawnSpec {
            log_file: LOG_FILE.into(),
            ..SpawnSpec::of_work(["thimsy-ports-sync"], work)
        });
    }
}

// ---- The module -----------------------------------------------------------------------------------------------------

struct Running {
    pid: i32,
    goal: Goal,
    /// The drive's id
    drive: Vec<u8>,
    /// A port is parked in the plain folder: a job that leaves it there only waits for its end, and the next start
    /// tries again.
    parked: bool,
}

pub struct PortsImage {
    /// None with fake hardware: there the module does nothing.
    system: Option<Box<dyn PortsSystem>>,
    drives: Vec<Drive>,
    emulators_card: Vec<u8>,
    /// The drive's id; empty for the plain folder
    mounted_on: Vec<u8>,
    /// Drives whose image did not mount by itself, or could not be made
    left: BTreeSet<Vec<u8>>,
    first_frame: bool,
    job: Option<Running>,
    /// A launch waits for this.
    waiting: Option<Goal>,
}

/// The device's; with fake hardware the module does nothing.
pub fn make() -> Box<dyn Module> {
    Box::new(PortsImage::new(None))
}

impl PortsImage {
    pub fn new(system: Option<Box<dyn PortsSystem>>) -> Self {
        Self {
            system,
            drives: Vec::new(),
            emulators_card: Vec::new(),
            mounted_on: Vec::new(),
            left: BTreeSet::new(),
            first_frame: false,
            job: None,
            waiting: None,
        }
    }

    /// What changed about the drives.
    fn look(&mut self, ctx: &Context) {
        let Some(system) = &mut self.system else {
            return;
        };
        if let Some(text) = ctx.sysfs().read_all(VOLUMES_FILE) {
            self.drives = parse_drives(&text);
        }
        let there = |id: &[u8]| drive_by_id(&self.drives, id).is_some();
        if !self.mounted_on.is_empty() && !there(&self.mounted_on) {
            let detached = system.detach();
            let why = detached.map_or_else(|e| format!(": {}", strerror(e)), |()| String::new());
            ctx.log(format!(
                "the drive {} has gone, and the ports' image with it{why}",
                show(&self.mounted_on)
            ));
            self.set_mounted(ctx, Vec::new());
        }
        let Some(system) = &mut self.system else {
            return;
        };
        self.left.retain(|id| drive_by_id(&self.drives, id).is_some());
        if let Some(job) = &self.job {
            if drive_by_id(&self.drives, &job.drive).is_none() {
                let drive = show(&job.drive);
                ctx.log(format!("the drive {drive} has gone: its job is stopped"));
                system.cancel_job(job.pid);
            }
            return;
        }
        let stopping = ctx.is_on(SHUTDOWN_KEY);
        let idle = self.waiting.is_none() && self.mounted_on.is_empty();
        if !self.first_frame || !idle || stopping {
            return;
        }
        self.read_emulators_card(ctx);
        if let Some((drive, true)) = self.choose()
            && !self.left.contains(&drive.id)
        {
            self.start_job(ctx, Goal::Attach, drive.clone(), false);
        }
    }

    fn read_emulators_card(&mut self, ctx: &Context) {
        self.emulators_card = ctx.value(EMULATORS_CARD_KEY);
    }

    /// The drive, and whether it has an image.
    fn choose(&self) -> Option<(&Drive, bool)> {
        let has_image = |drive: &Drive| self.system.as_ref().is_some_and(|s| s.has_image(drive));
        choose_drive(&self.drives, &self.emulators_card, has_image)
    }

    fn ready(&self, ctx: &Context, goal: Goal) -> bool {
        let Some(system) = &self.system else {
            return true;
        };
        if !self.mounted_on.is_empty() {
            let on = drive_by_id(&self.drives, &self.mounted_on);
            return goal != Goal::Browser || on.is_none_or(|drive| !system.should_grow(drive));
        }
        // No image, and no drive for one or one that did not get one: the port is in the plain folder.
        match (goal, self.choose()) {
            (Goal::Port, Some((_, true))) => false,
            (Goal::Port, Some((drive, false))) => self.left.contains(&drive.id),
            (Goal::Port, None) => true,
            (_, Some(_)) => false,
            (_, None) => system.folder_serves(ctx),
        }
    }

    /// The write is lost when the child has not made its session yet, or lowers it right after.
    fn job_waited_for(&mut self, ctx: &Context) {
        if let (Some(system), Some(job)) = (&mut self.system, &self.job) {
            system.waited_for(job.pid);
            ctx.set_timer_in(WAITED_TIMER, WAITED_AGAIN_MS);
        }
    }

    /// The next step for the launch that waits.
    fn prepare(&mut self, ctx: &Context, goal: Goal) {
        if self.ready(ctx, goal) {
            self.finish(ctx, Ok(()));
            return;
        }
        if let Some(on) = drive_by_id(&self.drives, &self.mounted_on) {
            self.start_job(ctx, goal, on.clone(), true);
            return;
        }
        self.read_emulators_card(ctx);
        match self.choose() {
            Some((drive, _)) => self.start_job(ctx, goal, drive.clone(), false),
            None => self.told(ctx, goal, Outcome::NoRoom),
        }
    }

    fn start_job(&mut self, ctx: &Context, goal: Goal, drive: Drive, mounted: bool) {
        let id = drive.id.clone();
        let parked = ctx.sysfs().read_all(PARKED_FILE);
        let parked = parked.is_some_and(|list| ports_parked(&list));
        let job = Job {
            goal,
            drive: Some(drive),
            mounted,
            parked,
        };
        let start = |spec| {
            ctx.spawn_then::<Self>(spec, |me, ctx, _, status| {
                me.job_ended(ctx, Outcome::from_exit(exit_code(status)));
            })
        };
        let system = self.system.as_mut();
        let Some(pid) = system.and_then(|system| system.start_job(ctx, &job, &start)) else {
            ctx.log("the job for the ports' image could not start");
            if goal != Goal::Attach {
                self.told(ctx, goal, Outcome::Failed);
            }
            return;
        };
        ctx.set_timer_in(JOB_TIMER, JOB_LIMIT_MS);
        ctx.log(format!("ports' image, {}: {}", goal.name(), show(&id)));
        self.job = Some(Running {
            pid,
            goal,
            drive: id,
            parked,
        });
    }

    fn job_ended(&mut self, ctx: &Context, outcome: Outcome) {
        if let Some(system) = &mut self.system {
            system.job_ended();
        }
        let Some(job) = self.job.take() else {
            return; // the session stops
        };
        ctx.cancel_timer(JOB_TIMER);
        ctx.cancel_timer(WAITED_TIMER);
        // What is mounted decides: a job that was stopped may have come so far, or have unmounted it.
        self.find_mounted(ctx);
        let goal = job.goal.name();
        ctx.log(format!(
            "ports' image, {goal}: {} ({LOG_FILE})",
            outcome.name()
        ));
        let later = job.parked && outcome == Outcome::Folder;
        if outcome != Outcome::Mounted && !later {
            self.left.insert(job.drive); // not again by itself while the drive stays
        }
        match self.waiting {
            Some(goal) if job.goal == Goal::Attach => self.prepare(ctx, goal),
            Some(goal) if self.mounted_on.is_empty() => self.told(ctx, goal, outcome),
            Some(_) => self.finish(ctx, Ok(())),
            None => {}
        }
        self.look(ctx); // the drive may have gone while it ran
    }

    /// The launch that waits goes on, or the home says why it does not.
    fn told(&mut self, ctx: &Context, goal: Goal, outcome: Outcome) {
        let arg = match outcome {
            Outcome::Mounted | Outcome::Folder => return self.finish(ctx, Ok(())),
            Outcome::NoRoom => NOTICE_ROOM,
            Outcome::Damaged => NOTICE_DAMAGED,
            _ if goal == Goal::Browser => "app",
            _ => "",
        };
        write_notice(ctx, "launch_failed", arg, NOTICE_MS);
        self.finish(ctx, Err(format!("the ports' files: {}", outcome.name())));
    }

    fn finish(&mut self, ctx: &Context, result: Result<(), String>) {
        self.waiting = None;
        ctx.launch_files_done(result);
    }

    fn find_mounted(&mut self, ctx: &Context) {
        let image = self.system.as_ref().map(|system| system.mounted_image());
        let image = image.unwrap_or_default();
        let id = drive_of_image(&image).and_then(|drive| drive.rsplit(|c| *c == b'/').next());
        self.set_mounted(ctx, id.unwrap_or_default().to_vec());
    }

    fn set_mounted(&mut self, ctx: &Context, id: Vec<u8>) {
        if id != self.mounted_on {
            self.mounted_on = id;
            self.publish(ctx);
        }
    }

    fn publish(&self, ctx: &Context) {
        ctx.publish(IMAGE_KEY, &self.mounted_on);
    }
}

impl Module for PortsImage {
    fn name(&self) -> &'static str {
        "PortsImage"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants.watch(VOLUMES_KEY).watch(FIRST_FRAME_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        if self.system.is_none() {
            if ctx.fake_hw() {
                return true; // no loop device and no root there
            }
            self.system = Some(Box::new(DeviceSystem));
        }
        // A session started again finds the image mounted, and leaves it so.
        self.find_mounted(ctx);
        if !self.mounted_on.is_empty() {
            let drive = show(&self.mounted_on);
            ctx.log(format!("the image on {drive} is mounted already"));
        }
        self.publish(ctx);
        self.first_frame = ctx.is_on(FIRST_FRAME_KEY);
        self.look(ctx);
        true
    }

    fn stop(&mut self, _ctx: &Context) {
        if let (Some(system), Some(job)) = (&mut self.system, self.job.take()) {
            system.cancel_job(job.pid); // every step can be done again
        }
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        if key == FIRST_FRAME_KEY {
            self.first_frame |= value == b"1";
        }
        self.look(ctx);
    }

    fn on_timer(&mut self, ctx: &Context, id: i32) {
        match (id, &self.job) {
            (JOB_TIMER, Some(job)) => {
                ctx.log("the job does not end: it is stopped");
                if let Some(system) = &mut self.system {
                    system.cancel_job(job.pid);
                }
            }
            (ATTACH_TIMER, _) => self.look(ctx),
            (WAITED_TIMER, Some(_)) if self.waiting.is_some() => self.job_waited_for(ctx),
            _ => {}
        }
    }

    fn launch_files_ready(&mut self, ctx: &Context, game: &GameInfo) -> bool {
        match needs_ports(game) {
            Some(goal) if self.system.is_some() => self.job.is_none() && self.ready(ctx, goal),
            _ => true,
        }
    }

    fn prepare_launch_files(&mut self, ctx: &Context, game: &GameInfo) {
        let Some(goal) = needs_ports(game) else {
            ctx.launch_files_done(Ok(()));
            return;
        };
        self.waiting = Some(goal);
        if self.job.is_some() {
            // The mount after the drive came is under way: its end goes on here.
            self.job_waited_for(ctx);
        } else {
            self.prepare(ctx, goal);
        }
    }

    fn on_launch_ended(&mut self, ctx: &Context) {
        self.waiting = None; // called off (a power-off), or over
        if let Some(system) = &mut self.system
            && !self.mounted_on.is_empty()
            && self.job.is_none()
        {
            system.sync_soon(ctx);
        }
    }

    fn release_drive(&mut self, ctx: &Context, id: &[u8]) -> Result<(), String> {
        let Some(system) = &mut self.system else {
            return Ok(());
        };
        if self.job.as_ref().is_some_and(|job| job.drive == id) {
            return Err("PortMaster's files on it are being prepared".into());
        }
        if self.mounted_on != id {
            return Ok(());
        }
        if let Err(e) = system.unmount(EJECT_WAIT) {
            ctx.log(format!("the image stays mounted: {}", strerror(e)));
            return Err(match e {
                EBUSY => "a port or PortMaster uses it".into(),
                _ => "the ports' image could not be unmounted".into(),
            });
        }
        ctx.log(format!("the image is unmounted: {} is ejected", show(id)));
        self.set_mounted(ctx, Vec::new());
        ctx.set_timer_in(ATTACH_TIMER, ATTACH_AGAIN_MS); // if the drive stays after all
        Ok(())
    }

    fn close_game(&mut self, _ctx: &Context, now: bool) -> Closing {
        let waits = !now && self.job.is_some();
        Closing {
            wait: if waits { CLOSE_WAIT_MS } else { 0 },
            running: false,
        }
    }

    fn launch_open(&mut self, _ctx: &Context) -> bool {
        self.job.is_some()
    }
}
