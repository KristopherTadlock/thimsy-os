// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Programs: the emulators, cores, browser and PortMaster that are files on the games drive (linux/docs/programs.md 4;
//! DECISIONS.md CU-PROGRAMS). It does nothing on a system without the list [`LIST_FILE`], which has its programs in it.
//!
//!   - Once the menu has shown it looks which programs are there, by name and size alone, and writes [`LOOK_FILE`] for
//!     Nano. It looks again when the drives change, when the first start has prepared the drive, after a request of its
//!     own, after an update was kept or put back, and after a launch that found something wrong. No timer runs but
//!     while the first start is at work beyond the usual time.
//!   - For a launch it says what is wrong with the programs the command needs (program_trouble), and mounts them
//!     (mount_programs, io/program_mounts.rs). A block that is not the one the list names is a read error for the
//!     program; the module sees that once the launch is over (programs_done).
//!   - RetroArch's shaders are mounted for Nano too, over the system's empty folder, while the drive is there.
//!   - `programs:look`, `programs:remove:<group>` and `programs:get:<group>` or `:*` (thimsy-update programs).
//!   - Safely Remove: refused while a launch has a program of the drive mounted; else the shaders go first.
//!   - It makes the folder tree Linux/ on a games drive that has none.

use std::collections::{BTreeMap, BTreeSet};
use std::os::fd::AsFd;
use std::rc::{Rc, Weak};
use std::time::Duration;

use thimsy_base::atomic_file::{self, WriteOptions};
use thimsy_base::boot_marks::DEFERRED_DONE_KEY;
use thimsy_base::number::leading_long;
use thimsy_base::process::{SIGTERM, Status, send_signal};
use thimsy_base::sys::{code, strerror};
use thimsy_base::{path, show};

use crate::core::Ms;
use crate::core::module::{
    Answer, Context, Declarations, Module, Request, SpawnSpec, ok, refuse,
};
use crate::core::programs::{
    DriveState, GamesDrive, LIST_FILE, LOOK_FILE, Look, Need, Program, by_id, needed, parse_list,
    trouble,
};
use crate::io::idmap::PRIVATE_STAGE_DIR;
use crate::io::proc::{exit_code, run_wait};
use crate::io::program_files::{FileMark, Marks, look_at, make_tree, remove_group, tree_is_there};
use crate::io::program_mounts::{
    DEVICE_PREFIX, DeviceNames, FailureKind, MountedPrograms, ProgramDevices, ProgramFailure,
    ProgramSys, RealProgramSys, mount_programs, remove_left_devices,
};
use crate::modules::ports_image::{VOLUMES_FILE, VOLUMES_KEY};
use crate::modules::update;

pub fn make() -> Box<dyn Module> {
    make_with(None)
}

/// With another kernel's side: a test's, which also runs on fake hardware.
pub fn make_with(sys: Option<Rc<dyn ProgramSys>>) -> Box<dyn Module> {
    Box::new(Programs {
        sys,
        list: None,
        menu: false,
        looked: false,
        written: false,
        look: Look::default(),
        writable: false,
        first_start: false,
        damaged: Marks::new(),
        names: DeviceNames::new(DEVICE_PREFIX),
        live: Vec::new(),
        loops: BTreeMap::new(),
        shaders: None,
        tree_for: Vec::new(),
        getting: None,
    })
}

const VERB: &str = "programs";
/// Raised after each change of [`LOOK_FILE`]
pub const REV_KEY: &str = "sys.thimsy.programs.rev";
/// thimsy-update's, while it copies
pub const STATE_KEY: &str = "sys.thimsy.programs.state";
pub const SOURCE_FILE: &str = "/run/thimsy/update/programs-source";
pub const README_FILE: &str = "/usr/share/thimsy/linux-folder/README.txt";
/// D60firstboot's
pub const FIRST_BOOT_LOCK: &str = "/run/thimsy/boot/firstboot.lock";
pub const SHADERS: &str = "retroarch-shaders";
const SHADER_FOLDER: &str = "/usr/share/retroarch/shaders";
pub const IN_USE: &str = "A program on this card is running. Close it and try again.";

pub const FIRST_BOOT_POLL: Ms = 5000;
/// After a drive was let go that stays after all
pub const LOOK_AGAIN: Ms = 3000;
/// The kernel frees the loop devices a moment after their last user.
const RELEASE_WAIT: Ms = 2000;
const RELEASE_POLL: Ms = 20;
const MODPROBE_WAIT: Ms = 5000;

const TIMER_LOOK: i32 = 1;

struct Programs {
    /// None on fake hardware: launches run without mounts there
    sys: Option<Rc<dyn ProgramSys>>,
    /// None in a system that has its programs in it; empty when the list there is cannot be used
    list: Option<Rc<Vec<Program>>>,
    /// It has shown.
    menu: bool,
    looked: bool,
    written: bool,
    look: Look,
    /// The drive of that look can be written to.
    writable: bool,
    /// D60firstboot was at work at the last look.
    first_start: bool,
    damaged: Marks,
    names: DeviceNames,
    /// The launches', parked ones' too
    live: Vec<Weak<ProgramDevices>>,
    /// Each loop device's node, and the file that it was last given; it may not be free yet.
    loops: BTreeMap<String, String>,
    shaders: Option<Rc<ProgramDevices>>,
    /// The drive whose folders were tried
    tree_for: Vec<u8>,
    /// thimsy-update programs, while it runs
    getting: Option<i32>,
}

/// thimsy-update writes a system.
fn update_runs(ctx: &Context) -> bool {
    let state = ctx.value(update::STATE_KEY);
    matches!(&state[..], b"checking" | b"writing" | b"verifying")
}

fn why(e: &std::io::Error) -> String {
    strerror(code(e))
}

impl Programs {
    /// The programs of the list; none without one.
    fn list(&self) -> Rc<Vec<Program>> {
        self.list.clone().unwrap_or_default()
    }

    fn needs<'a>(&self, list: &'a [Program], argv: &[Vec<u8>]) -> Vec<Need<'a>> {
        needed(list, argv, |id| self.look.is_ok(id))
    }

    // ---- The looks ----

    /// The games drive as it is now. Names and sizes only.
    fn seen(&mut self, ctx: &Context) -> Look {
        let working = ctx.sysfs().exists(FIRST_BOOT_LOCK);
        let volumes = atomic_file::read(&ctx.path(VOLUMES_FILE)).unwrap_or_default();
        let drive = GamesDrive::in_volumes(&volumes);
        if std::mem::replace(&mut self.first_start, working) && !working {
            ctx.doze_reason_changed();
        }
        // It may end without a new drive, long after the session has stopped waiting for the services.
        if working && self.menu {
            ctx.set_timer_in(TIMER_LOOK, FIRST_BOOT_POLL);
        }
        let away = |state| Look {
            state,
            ..Look::default()
        };
        self.writable = false;
        match drive {
            GamesDrive::Mounted { path, writable, .. } => {
                self.writable = writable;
                let programs = look_at(&ctx.path(&path), &self.list(), &mut self.damaged);
                Look {
                    state: DriveState::of(&programs),
                    drive: path,
                    programs,
                }
            }
            GamesDrive::Checking => away(DriveState::Preparing),
            GamesDrive::Away if working || !ctx.is_on(DEFERRED_DONE_KEY) => {
                away(DriveState::Preparing)
            }
            GamesDrive::Away => away(DriveState::NoDrive),
        }
    }

    fn menu_shown(&mut self, ctx: &Context) {
        self.menu = true;
        if !ctx.fake_hw() {
            remove_left_devices(DEVICE_PREFIX);
        }
        self.look(ctx);
    }

    fn look(&mut self, ctx: &Context) {
        self.note_shaders(ctx);
        let now = self.seen(ctx);
        let changed = !self.written || now != self.look;
        self.look = now;
        self.looked = true;
        if changed {
            ctx.log(format!("the programs: {}", self.said()));
            self.publish(ctx);
        }
        let drive = !self.look.drive.is_empty();
        if !drive || !self.look.is_ok(SHADERS) {
            self.drop_shaders(ctx);
        }
        if drive {
            self.make_folders(ctx);
            self.mount_shaders(ctx);
        } else {
            self.tree_for.clear();
        }
    }

    /// The last look, for the log: with each program that is not as it has to be, on a drive that has some
    fn said(&self) -> String {
        let look = &self.look;
        let mut said = look.state.name().to_owned();
        if !look.drive.is_empty() {
            said += &format!(" on {}", show(&look.drive));
        }
        if look.state == DriveState::Ready {
            for (id, state) in look.programs.iter().filter(|(id, _)| !look.is_ok(id)) {
                said += &format!(", {id} {}", state.name());
            }
        }
        said
    }

    fn publish(&mut self, ctx: &Context) {
        let options = WriteOptions {
            durable: false, // the run directory is a tmpfs
            ..WriteOptions::default()
        };
        let written = atomic_file::write(&ctx.path(LOOK_FILE), &self.look.json(), &options);
        self.written = written.is_ok();
        if let Err(why) = written {
            ctx.log(format!("{LOOK_FILE} not written: {why}"));
            return;
        }
        let rev = leading_long(&ctx.value(REV_KEY)).wrapping_add(1);
        ctx.set(REV_KEY, rev.to_string());
    }

    /// The file is damaged until it is another one.
    fn mark(&mut self, drive: &[u8], program: &Program) {
        if let Ok(mark) = FileMark::of(drive, program) {
            self.damaged.insert(program.file.clone(), mark);
        }
    }

    // ---- The mounts ----

    fn mount(
        &mut self,
        ctx: &Context,
        sys: &Rc<dyn ProgramSys>,
        wanted: &[Need],
    ) -> Result<MountedPrograms, ProgramFailure> {
        let drive = ctx.path(&self.look.drive);
        let log = |line: &str| ctx.log(line);
        let mounted = mount_programs(sys, &drive, wanted, &mut self.names, log)?;
        for device in &mounted.devices.all {
            self.loops.insert(device.node.clone(), device.file.clone());
        }
        Ok(mounted)
    }

    /// The programs of the launches that are still there.
    fn live_ids(&mut self) -> BTreeSet<String> {
        self.live.retain(|devices| devices.strong_count() > 0);
        let live: Vec<_> = self.live.iter().filter_map(Weak::upgrade).collect();
        let devices = live.iter().flat_map(|devices| &devices.all);
        devices.map(|device| device.id.clone()).collect()
    }

    fn wait_for_loops(&mut self, ctx: &Context, sys: &dyn ProgramSys) {
        let mut waited = 0;
        loop {
            self.loops.retain(|node, file| sys.loop_has(node, file));
            if self.loops.is_empty() {
                return;
            }
            if waited >= RELEASE_WAIT {
                return ctx.log("a loop device of a program is still in use");
            }
            std::thread::sleep(Duration::from_millis(RELEASE_POLL.unsigned_abs()));
            waited += RELEASE_POLL;
        }
    }

    // ---- The shaders, for Nano ----

    fn mount_shaders(&mut self, ctx: &Context) {
        let list = self.list();
        let shaders = by_id(&list, SHADERS).filter(|_| self.look.is_ok(SHADERS));
        let (None, Some(program), Some(sys)) = (&self.shaders, shaders, self.sys.clone()) else {
            return;
        };
        let need = Need {
            program,
            required: true,
        };
        let mounted = match self.mount(ctx, &sys, &[need]) {
            Ok(mounted) => mounted,
            Err(failure) => {
                ctx.log(format!("the shaders are not mounted: {}", failure.detail));
                if failure.why == FailureKind::Damaged {
                    self.mark(&ctx.path(&self.look.drive), program);
                }
                return;
            }
        };
        let stage = [&ctx.path(PRIVATE_STAGE_DIR)[..], b"/shaders"].concat();
        for (_, tree) in &mounted.trees.all {
            let at = ctx.path(SHADER_FOLDER);
            if let Err(e) = sys.bind_folder(tree.as_fd(), &stage, SHADER_FOLDER, &at) {
                return ctx.log(format!("the shaders are not mounted: {}", why(&e)));
            }
        }
        self.shaders = Some(mounted.devices);
    }

    fn drop_shaders(&mut self, ctx: &Context) {
        if let (Some(_), Some(sys)) = (&self.shaders, &self.sys) {
            sys.unbind(&ctx.path(SHADER_FOLDER));
            self.shaders = None;
        }
    }

    /// Whether Nano has met a block of theirs that is wrong
    fn note_shaders(&mut self, ctx: &Context) {
        let (Some(shaders), Some(sys)) = (&self.shaders, &self.sys) else {
            return;
        };
        if shaders.all.iter().any(|d| sys.bad_block(&d.name))
            && let Some(program) = by_id(&self.list(), SHADERS)
        {
            self.mark(&ctx.path(&self.look.drive), program);
        }
    }

    // ---- The folders ----

    fn make_folders(&mut self, ctx: &Context) {
        let drive = &self.look.drive;
        let at = ctx.path(drive);
        if !self.writable || self.tree_for == *drive || tree_is_there(&at) {
            return;
        }
        self.tree_for = drive.clone(); // once: a drive that is full stays as it is until it comes again
        let name = show(drive);
        ctx.log(match make_tree(&at, &ctx.path(README_FILE)) {
            Ok(()) => format!("made the folder Linux on {name}"),
            Err(e) => format!("the folder Linux on {name} is not complete: {}", why(&e)),
        });
        ctx.cover_drive(drive, true);
    }

    // ---- The requests ----

    fn remove(&mut self, ctx: &Context, group: &[u8]) -> Answer {
        let list = self.list();
        let Some(program) = list.iter().find(|p| p.group.as_bytes() == group) else {
            return refuse(format!("no program {}", show(group)));
        };
        let group = &program.group;
        self.look(ctx);
        if self.look.drive.is_empty() {
            return refuse("nodrive");
        }
        let of_group = |id: &str| by_id(&list, id).is_some_and(|p| p.group == *group);
        if self.getting.is_some()
            || update_runs(ctx)
            || self.live_ids().iter().any(|id| of_group(id))
        {
            return refuse("busy");
        }
        if of_group(SHADERS) {
            self.drop_shaders(ctx);
        }
        let removed = remove_group(&ctx.path(&self.look.drive), &list, group);
        let removed = removed.map_err(|e| why(&e));
        ctx.log(match &removed {
            Ok(()) => format!("removed {group}"),
            Err(why) => format!("removing {group}: {why}"),
        });
        self.look(ctx);
        removed.map_or_else(refuse, |()| ok())
    }

    fn get(&mut self, ctx: &Context, group: &[u8]) -> Answer {
        let every = group == b"*";
        if !every && !self.list().iter().any(|p| p.group.as_bytes() == group) {
            return refuse(format!("no program {}", show(group)));
        }
        if self.getting.is_some() {
            return refuse("busy"); // the one that runs goes on writing the state
        }
        if update_runs(ctx) {
            ctx.set(STATE_KEY, "failed:busy");
            return refuse("busy");
        }
        let file = update::source_named_in(ctx, SOURCE_FILE).unwrap_or_else(|why| {
            ctx.log(format!("no update file is named: {why}"));
            Vec::new()
        });
        let there = || std::fs::metadata(path(&ctx.path(&file))).is_ok_and(|m| m.is_file());
        if !update::acceptable_path(&file) || !there() {
            ctx.set(STATE_KEY, "failed:nofile");
            return refuse("not an update file under /storage");
        }
        ctx.set(STATE_KEY, "copying:0");
        let mut spec = SpawnSpec::new([
            ctx.tool(update::TOOL),
            b"programs".to_vec(),
            ctx.path(&file),
            group.to_vec(),
        ]);
        spec.log_file = ctx.path(update::LOG_FILE);
        let started = ctx.spawn_then::<Self>(spec, |me, ctx, _, how| me.got(ctx, how));
        if started.is_none() {
            ctx.set(STATE_KEY, "failed:io");
            return refuse("could not start thimsy-update");
        }
        self.getting = started;
        ctx.doze_reason_changed();
        let what = if every { "every program".into() } else { show(group) };
        ctx.log(format!("getting {what} back from {}", show(&file)));
        ok()
    }

    fn got(&mut self, ctx: &Context, how: Status) {
        self.getting = None;
        ctx.doze_reason_changed();
        self.look(ctx); // before the state says it is over: who waits for that reads the list then
        let code = exit_code(how);
        if code != 0 && !ctx.value(STATE_KEY).starts_with(b"failed:") {
            ctx.set(STATE_KEY, "failed:io");
        }
        let state = ctx.value(STATE_KEY);
        ctx.log(format!(
            "thimsy-update programs exited {code} ({})",
            show(&state)
        ));
    }
}

impl Module for Programs {
    fn name(&self) -> &'static str {
        "Programs"
    }

    fn declare(&self, wants: &mut Declarations) {
        wants
            .verb(VERB)
            .watch(update::MENU_SHOWN_KEY)
            .watch(VOLUMES_KEY)
            .watch(DEFERRED_DONE_KEY);
    }

    fn start(&mut self, ctx: &Context) -> bool {
        if !ctx.sysfs().exists(LIST_FILE) {
            return true; // all programs are in the system
        }
        let text = atomic_file::read(&ctx.path(LIST_FILE)).map_err(|_| "not readable".to_owned());
        let list = text.and_then(|text| parse_list(&text));
        self.list = Some(Rc::new(list.unwrap_or_else(|why| {
            // Its programs are named nowhere else, so none of them starts.
            ctx.kmsg(format!("{LIST_FILE} cannot be used: {why}"));
            Vec::new()
        })));
        if self.sys.is_none() && !ctx.fake_hw() {
            let modprobe = ctx.tool("modprobe");
            self.sys = Some(Rc::new(RealProgramSys::new(move |module: &str| {
                let spec = SpawnSpec::new([&modprobe[..], module.as_bytes()]);
                run_wait(&spec, MODPROBE_WAIT).0 == 0
            })));
        }
        if let Some(sys) = &self.sys {
            sys.unbind(&ctx.path(SHADER_FOLDER)); // an earlier session's, whose drive may have gone
        }
        if ctx.is_on(update::MENU_SHOWN_KEY) {
            self.menu_shown(ctx);
        }
        true
    }

    fn stop(&mut self, ctx: &Context) {
        if let Some(tool) = self.getting {
            let _ = send_signal(-tool, SIGTERM);
        }
        self.drop_shaders(ctx);
    }

    fn on_key_changed(&mut self, ctx: &Context, key: &str, value: &[u8]) {
        if self.list.is_none() {
            return;
        }
        if key == update::MENU_SHOWN_KEY {
            if value == b"1" && !self.menu {
                self.menu_shown(ctx);
            }
        } else if self.menu {
            self.look(ctx);
        }
    }

    fn on_timer(&mut self, ctx: &Context, _id: i32) {
        if self.menu {
            self.look(ctx);
        }
    }

    fn on_request(&mut self, ctx: &Context, request: &Request) -> Answer {
        let mut parts = request.arg.splitn(2, |c| *c == b':');
        let (what, group) = (parts.next().unwrap_or_default(), parts.next());
        match (what, group.unwrap_or_default()) {
            (b"look", _) if group.is_none() => {
                if self.menu {
                    self.look(ctx);
                }
                ok()
            }
            _ if self.list.is_none() => refuse("the programs are part of this system"),
            (b"remove", group) => self.remove(ctx, group),
            (b"get", group) => self.get(ctx, group),
            _ => refuse("programs takes look, remove:<group> or get:<group>"),
        }
    }

    fn program_trouble(&mut self, ctx: &Context, argv: &[Vec<u8>]) -> Option<String> {
        let list = self.list.clone()?;
        if self.needs(&list, argv).is_empty() {
            return None;
        }
        let trouble = self.look.trouble_of(&self.needs(&list, argv));
        if self.looked && trouble.is_none() {
            return None;
        }
        // The user may have copied the file back meanwhile, or this launch comes before the first look.
        if self.menu {
            self.look(ctx);
        } else {
            self.look = self.seen(ctx);
            self.looked = true;
        }
        self.look.trouble_of(&self.needs(&list, argv))
    }

    fn mount_programs(
        &mut self,
        ctx: &Context,
        argv: &[Vec<u8>],
    ) -> Result<Option<MountedPrograms>, String> {
        if let Some(trouble) = self.program_trouble(ctx, argv) {
            return Err(trouble);
        }
        let list = self.list();
        let wanted = self.needs(&list, argv);
        let Some(sys) = self.sys.clone().filter(|_| !wanted.is_empty()) else {
            return Ok(None);
        };
        let since = ctx.now();
        match self.mount(ctx, &sys, &wanted) {
            Ok(mounted) => {
                let ids: String = mounted.devices.all.iter().map(|d| format!(" {}", d.id)).collect();
                ctx.log(format!("mounted in {} ms:{ids}", ctx.now() - since));
                self.live.push(Rc::downgrade(&mounted.devices));
                Ok(Some(mounted))
            }
            Err(ProgramFailure { id, why, detail }) => {
                ctx.kmsg(format!("{id} could not be mounted: {detail}"));
                if let (FailureKind::Damaged, Some(program)) = (why, by_id(&list, &id)) {
                    self.mark(&ctx.path(&self.look.drive), program);
                }
                if self.menu {
                    self.look(ctx);
                }
                Err(trouble(why.name(), &id))
            }
        }
    }

    fn programs_done(&mut self, ctx: &Context, programs: &ProgramDevices) -> Option<String> {
        let sys = self.sys.clone()?;
        let list = self.list();
        let mut first = None;
        for device in programs.all.iter().filter(|d| sys.bad_block(&d.name)) {
            ctx.kmsg(format!(
                "{} is damaged: the kernel found a block that is not the program's",
                device.file
            ));
            if let Some(program) = by_id(&list, &device.id) {
                self.mark(&programs.drive, program);
            }
            first.get_or_insert_with(|| trouble(FailureKind::Damaged.name(), &device.id));
        }
        if first.is_some() && self.menu {
            self.look(ctx);
        }
        first
    }

    fn release_drive(&mut self, ctx: &Context, id: &[u8]) -> Result<(), String> {
        let name = self.look.drive.rsplit(|c| *c == b'/').next();
        let Some(sys) = self.sys.clone() else {
            return Ok(());
        };
        if self.look.drive.is_empty() || name != Some(id) {
            return Ok(());
        }
        if !self.live_ids().is_empty() {
            return Err(IN_USE.into());
        }
        self.drop_shaders(ctx);
        self.wait_for_loops(ctx, &*sys);
        ctx.set_timer_in(TIMER_LOOK, LOOK_AGAIN); // if the drive stays after all
        Ok(())
    }

    fn doze_reason(&mut self, ctx: &Context) -> Option<String> {
        let first_start = || self.list.is_some() && ctx.sysfs().exists(FIRST_BOOT_LOCK);
        let copying = self.getting.is_some() || first_start();
        copying.then(|| "programs are being copied to the card".into())
    }
}
