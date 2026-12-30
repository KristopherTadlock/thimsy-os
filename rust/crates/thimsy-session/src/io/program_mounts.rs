// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Mounts programs from their files on the games drive (linux/docs/programs.md 4.1), in two halves:
//!
//!   [`mount_programs`], before the fork: each file on a read-only loop device with direct I/O, a dm-verity device over
//!   it with the digest from the system's list, and a detached mount of its EROFS image, which is attached nowhere.
//!   From then on the kernel cleans up by itself, also when the session dies: the last mount and descriptor take the
//!   device, and that takes the loop device.
//!
//!   [`ProgramTrees::apply`], in the child, in its own mount namespace and still root: the mounts go to /opt/<id>, on a
//!   small read-only tmpfs, and an overlay on /usr shows them together with the system.
//!
//! Each block a program reads is checked by the kernel, so the file may be anybody's to write.

use std::cell::RefCell;
use std::fs::{self, DirBuilder, File};
use std::io;
use std::os::fd::{AsFd, AsRawFd, BorrowedFd};
use std::os::unix::fs::DirBuilderExt;
use std::rc::Rc;

use thimsy_base::path as as_path;
use thimsy_base::sys::{
    AT_FDCWD, EBUSY, EEXIST, EINVAL, EIO, ENOENT, O_DIRECTORY, O_NOFOLLOW, O_NONBLOCK, O_PATH,
    O_RDONLY, c_string, code, open_at, strerror,
};
use thimsy_swap::device_mapper::{DeviceMapper, DmTarget, READ_ONLY};

use super::launch_views::{RealViewSys, bind_following};
use super::loop_device::{attach_loop_to_read, loop_file};
use super::sys::{self, ENXIO, MS_BIND, MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_RDONLY, MS_REMOUNT};
use crate::core::bytes::{contains, is_numbered};
use crate::core::programs::{Need, Program};

/// What a program has open, closed as it is dropped: a file, or a test's record of one
pub type Held = Box<dyn AsFd>;

/// The system calls.
pub trait ProgramSys {
    /// The program's file below the drive, no link followed, and its size; EINVAL when it is no regular file.
    fn open_file(&self, drive: &[u8], path: &str) -> io::Result<(Held, u64)>;
    /// A read-only loop device for it, which goes once nothing uses it, and its node.
    fn attach_loop(&self, file: BorrowedFd, name: &str) -> io::Result<(Held, String)>;
    /// EBUSY: the name is taken. ENXIO: the kernel has no device mapper, or its module is not loaded.
    fn create_device(&self, name: &str) -> io::Result<()>;
    /// EINVAL: also when there is no such target.
    fn load_table(&self, name: &str, table: DmTarget) -> io::Result<()>;
    fn resume_device(&self, name: &str) -> io::Result<()>;
    /// The device's own descriptor, and its node.
    fn open_device(&self, name: &str) -> io::Result<(Held, String)>;
    /// A detached, read-only mount of the EROFS image on the node.
    fn mount_image(&self, node: &str) -> io::Result<Held>;
    /// The device goes, at once or with its last user.
    fn remove_device(&self, name: &str) -> io::Result<()>;
    /// The device has met a block that is not the one the list names.
    fn bad_block(&self, name: &str) -> bool;
    /// The kernel's dm-verity module, and with it device mapper's: whether they are loaded then.
    fn load_verity(&self) -> bool;
    /// Shows the folder `folder` of the mounted image at `at`, read-only, in this namespace and the ones that follow
    /// it. `stage`: a folder of the session's own, for the moment.
    fn bind_folder(
        &self,
        tree: BorrowedFd,
        stage: &[u8],
        folder: &str,
        at: &[u8],
    ) -> io::Result<()>;
    /// The place is itself again.
    fn unbind(&self, at: &[u8]);
    /// The loop device still has the program's file of that name. The kernel gives a free one to anybody.
    fn loop_has(&self, node: &str, file: &str) -> bool;
    // ---- In the child ----
    fn mount_tmpfs(&self, at: &str, flags: u64, options: &str) -> io::Result<()>;
    fn make_dir(&self, at: &str) -> io::Result<()>;
    fn attach(&self, tree: BorrowedFd, at: &str) -> io::Result<()>;
    fn make_read_only(&self, at: &str) -> io::Result<()>;
    fn overlay(&self, lower: &str, at: &str) -> io::Result<()>;
}

/// The kernel's. `modprobe` loads the module of that name, and says whether it could.
pub struct RealProgramSys<F> {
    modprobe: F,
    dm: RefCell<DeviceMapper>,
}

impl<F: Fn(&str) -> bool> RealProgramSys<F> {
    pub fn new(modprobe: F) -> Self {
        Self {
            modprobe,
            dm: RefCell::default(),
        }
    }
}

fn error(code: i32) -> io::Error {
    io::Error::from_raw_os_error(code)
}

impl<F: Fn(&str) -> bool> ProgramSys for RealProgramSys<F> {
    fn open_file(&self, drive: &[u8], path: &str) -> io::Result<(Held, u64)> {
        let mut at = open_at(AT_FDCWD, &c_string(drive)?, O_PATH | O_DIRECTORY)?;
        let (folders, name) = path.rsplit_once('/').ok_or(error(EINVAL))?;
        for folder in folders.split('/') {
            let folder = c_string(folder.as_bytes())?;
            at = open_at(at.as_raw_fd(), &folder, O_PATH | O_DIRECTORY | O_NOFOLLOW)?;
        }
        // A FIFO is not waited for.
        let flags = O_RDONLY | O_NONBLOCK | O_NOFOLLOW;
        let file = File::from(open_at(at.as_raw_fd(), &c_string(name.as_bytes())?, flags)?);
        let about = file.metadata()?;
        if !about.is_file() {
            return Err(error(EINVAL));
        }
        Ok((Box::new(file), about.len()))
    }

    fn attach_loop(&self, file: BorrowedFd, name: &str) -> io::Result<(Held, String)> {
        let attached = attach_loop_to_read(file, name.as_bytes())?;
        Ok((Box::new(attached.device), attached.node))
    }

    fn create_device(&self, name: &str) -> io::Result<()> {
        self.dm.borrow_mut().create(name, READ_ONLY).map_err(error)
    }

    fn load_table(&self, name: &str, table: DmTarget) -> io::Result<()> {
        let mut dm = self.dm.borrow_mut();
        dm.load(name, &[table], READ_ONLY).map_err(error)
    }

    fn resume_device(&self, name: &str) -> io::Result<()> {
        self.dm.borrow_mut().resume(name).map_err(error)
    }

    fn open_device(&self, name: &str) -> io::Result<(Held, String)> {
        let minor = self.dm.borrow_mut().table(name).map_err(error)?.minor;
        let node = format!("/dev/dm-{minor}");
        Ok((Box::new(File::open(&node)?), node))
    }

    fn mount_image(&self, node: &str) -> io::Result<Held> {
        let attributes = sys::MOUNT_ATTR_RDONLY | sys::MOUNT_ATTR_NOSUID | sys::MOUNT_ATTR_NODEV;
        let tree = sys::mount_image(c"erofs", &c_string(node.as_bytes())?, attributes)?;
        Ok(Box::new(tree))
    }

    fn remove_device(&self, name: &str) -> io::Result<()> {
        self.dm.borrow_mut().remove(name, true).map_err(error)
    }

    fn bad_block(&self, name: &str) -> bool {
        let status = self.dm.borrow_mut().status(name);
        status.is_ok_and(|s| s.table.first().is_some_and(|t| t.params.starts_with('C')))
    }

    fn load_verity(&self) -> bool {
        (self.modprobe)("dm_verity")
    }

    fn bind_folder(
        &self,
        tree: BorrowedFd,
        stage: &[u8],
        folder: &str,
        at: &[u8],
    ) -> io::Result<()> {
        match DirBuilder::new().mode(0o700).create(as_path(stage)) {
            Err(e) if code(&e) == EEXIST => {}
            made => made?,
        }
        sys::attach_mount(tree, stage)?;
        let flags = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC;
        let from = [stage, folder.as_bytes()].concat();
        let bound = bind_following(&RealViewSys, &from, at, flags);
        let _ = sys::unmount_no_follow(stage, true);
        let _ = fs::remove_dir(as_path(stage));
        bound
    }

    fn unbind(&self, at: &[u8]) {
        // One of an earlier session's may be below it.
        for _ in 0..4 {
            if sys::unmount_no_follow(at, true).is_err() {
                return;
            }
        }
    }

    fn loop_has(&self, node: &str, file: &str) -> bool {
        let behind = loop_file(b"/sys/block", node.as_bytes());
        behind.is_some_and(|behind| contains(&behind, format!("/{file}")))
    }

    fn mount_tmpfs(&self, at: &str, flags: u64, options: &str) -> io::Result<()> {
        sys::mount_at(b"tmpfs", at.as_bytes(), "tmpfs", flags, options)
    }

    fn make_dir(&self, at: &str) -> io::Result<()> {
        DirBuilder::new().mode(0o755).create(at)
    }

    fn attach(&self, tree: BorrowedFd, at: &str) -> io::Result<()> {
        sys::attach_mount(tree, at.as_bytes())
    }

    fn make_read_only(&self, at: &str) -> io::Result<()> {
        let flags = MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC;
        sys::mount_at(b"", at.as_bytes(), "", flags, "")
    }

    fn overlay(&self, lower: &str, at: &str) -> io::Result<()> {
        let flags = MS_RDONLY | MS_NOSUID | MS_NODEV;
        sys::mount_at(
            b"programs",
            at.as_bytes(),
            "overlay",
            flags,
            format!("lowerdir={lower}"),
        )
    }
}

// ---- Before the fork ------------------------------------------------------------------------------------------------

/// A mounted program's device, which is there for as long as this is
pub struct ProgramDevice {
    pub id: String,
    /// The file's name
    pub file: String,
    pub name: String,
    /// The loop device's node
    pub node: String,
    /// The device's own descriptor
    pub hold: Held,
}

/// What a launch's programs are read from. The session keeps it until the last process of the launch has gone, to ask
/// then whether a block was wrong.
pub struct ProgramDevices {
    pub drive: Vec<u8>,
    pub all: Vec<ProgramDevice>,
}

impl ProgramDevices {
    pub fn has(&self, id: &str) -> bool {
        self.all.iter().any(|d| d.id == id)
    }
}

/// The detached mounts, by the programs' ids. They are for the child: the session drops its own once it has forked.
pub struct ProgramTrees {
    pub sys: Rc<dyn ProgramSys>,
    pub all: Vec<(String, Held)>,
}

/// What [`mount_programs`] made
pub struct MountedPrograms {
    pub trees: ProgramTrees,
    pub devices: Rc<ProgramDevices>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FailureKind {
    Missing,
    Damaged,
    Failed,
}

impl FailureKind {
    /// As core/programs.rs's trouble has it (linux/docs/programs.md 4.4)
    pub fn name(self) -> &'static str {
        match self {
            Self::Missing => "missing",
            Self::Damaged => "damaged",
            Self::Failed => "failed",
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ProgramFailure {
    pub id: String,
    pub why: FailureKind,
    /// For the log
    pub detail: String,
}

/// A device that goes with this, until it is told to go with its last user.
struct Created<'a> {
    sys: &'a dyn ProgramSys,
    name: String,
    armed: bool,
}

impl Created<'_> {
    fn go_with_last_user(&mut self) -> io::Result<()> {
        self.sys.remove_device(&self.name)?;
        self.armed = false;
        Ok(())
    }
}

impl Drop for Created<'_> {
    fn drop(&mut self) {
        if self.armed {
            let _ = self.sys.remove_device(&self.name);
        }
    }
}

const NUMBER_TRIES: u32 = 256;

pub const DEVICE_PREFIX: &str = "thimsy-prog-";

/// The next device's name, `prefix` and a number. A number is never used twice.
pub struct DeviceNames {
    prefix: String,
    next: u32,
}

impl DeviceNames {
    pub fn new(prefix: impl Into<String>) -> Self {
        Self {
            prefix: prefix.into(),
            next: 1,
        }
    }

    /// The number that the next one has
    pub fn next_number(&self) -> u32 {
        self.next
    }

    fn take(&mut self) -> String {
        let name = format!("{}{}", self.prefix, self.next);
        self.next += 1;
        name
    }

    fn create<'a>(&mut self, sys: &'a dyn ProgramSys) -> io::Result<Created<'a>> {
        // A session that died may have left one of a name behind until its games have gone.
        for _ in 0..NUMBER_TRIES {
            let name = self.take();
            let made = match sys.create_device(&name) {
                // No device mapper yet: before D15swap has loaded it. dm-verity's module brings it along.
                Err(e) if code(&e) == ENXIO && sys.load_verity() => sys.create_device(&name),
                made => made,
            };
            match made {
                Err(e) if code(&e) == EBUSY => {}
                made => {
                    return made.map(|()| Created {
                        sys,
                        name,
                        armed: true,
                    });
                }
            }
        }
        Err(error(EBUSY))
    }
}

/// What failed, as a kind and a line for the log
type Failed = (FailureKind, String);

fn failed(step: impl std::fmt::Display) -> impl FnOnce(io::Error) -> Failed {
    move |e| {
        (
            FailureKind::Failed,
            format!("{step}: {}", strerror(code(&e))),
        )
    }
}

/// On an error nothing is left of it: each part goes as it is dropped, the mount and the device's descriptor before
/// the device, and the device before the loop device.
fn mount_one(
    sys: &dyn ProgramSys,
    drive: &[u8],
    program: &Program,
    names: &mut DeviceNames,
) -> Result<(ProgramDevice, Held), Failed> {
    let path = program.path();
    let (file, size) = sys.open_file(drive, &path).map_err(|e| {
        let (_, detail) = failed(&path)(io::Error::from_raw_os_error(code(&e)));
        let why = match code(&e) {
            ENOENT => FailureKind::Missing,
            EIO | EINVAL => FailureKind::Damaged,
            _ => FailureKind::Failed,
        };
        (why, detail)
    })?;
    if size != program.size {
        let detail = format!("{path} has {size} bytes, not {}", program.size);
        return Err((FailureKind::Damaged, detail));
    }
    let attached = sys.attach_loop(file.as_fd(), &path);
    let (_loop_device, node) = attached.map_err(failed("a loop device"))?;
    let mut device = names.create(sys).map_err(failed("a mapped device"))?;
    let name = device.name.clone();
    let load = || sys.load_table(&name, program.verity_target(&node));
    let loaded = match load() {
        Err(e) if code(&e) == EINVAL && sys.load_verity() => load(),
        loaded => loaded,
    };
    loaded.map_err(failed("dm-verity"))?;
    let resumed = sys.resume_device(&name);
    resumed.map_err(failed(format!("{name} could not be started")))?;
    let opened = sys.open_device(&name);
    let (hold, device_node) = opened.map_err(failed(format!("{name} could not be opened")))?;
    let tree = sys.mount_image(&device_node).map_err(|e| {
        let (why, detail) = failed(format!("mounting {}", program.file))(e);
        match sys.bad_block(&name) {
            true => (FailureKind::Damaged, detail),
            false => (why, detail),
        }
    })?;
    let going = device.go_with_last_user();
    going.map_err(failed(format!("{name} does not go by itself")))?;
    let made = ProgramDevice {
        id: program.id.clone(),
        file: program.file.clone(),
        name,
        node,
        hold,
    };
    Ok((made, tree))
}

/// An error when a required program could not be mounted, and nothing is left of the others then. One that is not
/// required is left out (told to `log`).
pub fn mount_programs(
    sys: &Rc<dyn ProgramSys>,
    drive: &[u8],
    needs: &[Need],
    names: &mut DeviceNames,
    log: impl Fn(&str),
) -> Result<MountedPrograms, ProgramFailure> {
    let (mut devices, mut trees) = (Vec::new(), Vec::new());
    for need in needs {
        let id = &need.program.id;
        match mount_one(&**sys, drive, need.program, names) {
            Ok((device, tree)) => {
                devices.push(device);
                trees.push((id.clone(), tree));
            }
            Err((why, detail)) if need.required => {
                return Err(ProgramFailure {
                    id: id.clone(),
                    why,
                    detail,
                });
            }
            Err((_, detail)) => log(&format!("{id} is left out: {detail}")),
        }
    }
    Ok(MountedPrograms {
        devices: Rc::new(ProgramDevices {
            drive: drive.to_vec(),
            all: devices,
        }),
        trees: ProgramTrees {
            sys: Rc::clone(sys),
            all: trees,
        },
    })
}

// ---- In the child ---------------------------------------------------------------------------------------------------

const OPT: &str = "/opt";
const USR: &str = "/usr";

impl ProgramTrees {
    /// As root, in a mount namespace of the child's own. On an error the program must not start.
    pub fn apply(&self) -> Result<(), String> {
        if self.all.is_empty() {
            return Ok(());
        }
        let sys = &*self.sys;
        let why = |what: &str| {
            let what = what.to_owned();
            move |e: io::Error| format!("{what}: {}", strerror(code(&e)))
        };
        sys.mount_tmpfs(OPT, MS_NOSUID | MS_NODEV | MS_NOEXEC, "size=64k,mode=0755")
            .map_err(why(OPT))?;
        let mut lower = String::new();
        for (id, tree) in &self.all {
            let at = format!("{OPT}/{id}");
            sys.make_dir(&at)
                .and_then(|()| sys.attach(tree.as_fd(), &at))
                .map_err(why(&at))?;
            lower += &format!("{at}{USR}:");
        }
        sys.make_read_only(OPT)
            .map_err(why(&format!("{OPT} read-only")))?;
        sys.overlay(&(lower + USR), USR)
            .map_err(why(&format!("the programs on {USR}")))
    }
}

/// Devices that a session left behind that died while it made them: they go. `prefix` and a number, no others.
pub fn remove_left_devices(prefix: &str) {
    let mut dm = DeviceMapper::default();
    for name in dm.list().unwrap_or_default() {
        if is_numbered(name.as_bytes(), prefix) {
            let _ = dm.remove(&name, true);
        }
    }
}
