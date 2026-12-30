// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! For the tests of programs on the games drive: a list with five programs, their files in a folder, and the kernel's
//! side as a fake that records what it is asked and knows which devices, mounts and descriptors are left.

use std::cell::{Cell, RefCell};
use std::collections::{BTreeMap, BTreeSet};
use std::fs::File;
use std::io;
use std::os::fd::{AsFd, BorrowedFd};
use std::rc::Rc;

use thimsy_base::sys::EINVAL;
use thimsy_swap::device_mapper::DmTarget;

use super::write;
use crate::io::program_mounts::{Held, ProgramSys};

pub const PPSSPP_FILE: &str = "Linux/opt/ppsspp/ppsspp-111111111111.img";
pub const RETROARCH_FILE: &str = "Linux/opt/retroarch/retroarch-222222222222.img";
pub const CORE_FILE: &str = "Linux/opt/retroarch/cores/core-fceumm-333333333333.img";
pub const CORE2_FILE: &str = "Linux/opt/retroarch/cores/core-gambatte-444444444444.img";
pub const SHADERS_FILE: &str = "Linux/opt/retroarch/retroarch-shaders-555555555555.img";

/// What the list says that each file's size is
pub const SIZE: usize = 12288;

fn entry(id: &str, kind: &str, group: &str, folder: &str, hash: &str, provides: &str) -> String {
    let root = "a".repeat(64);
    format!(
        r#"{{"id":"{id}","kind":"{kind}","group":"{group}","name":"{id}","version":"1","folder":"{folder}","file":"{id}-{hash}.img","size":{SIZE},"sha256":"","data_blocks":2,"root":"{root}","provides":[{provides}],"with":[]}}"#
    )
}

pub fn list_text() -> String {
    let core = |name: &str, hash| {
        let provides = format!(r#""/usr/lib/libretro/{name}_libretro.so""#);
        let id = format!("core-{name}");
        entry(
            &id,
            "core",
            "retroarch-cores",
            "retroarch/cores",
            hash,
            &provides,
        )
    };
    let program = |id, provides, hash| entry(id, "program", id, id, hash, provides);
    let programs = [
        program("ppsspp", r#""/usr/bin/PPSSPPSDL""#, "111111111111"),
        program("retroarch", r#""/usr/bin/retroarch""#, "222222222222"),
        core("fceumm", "333333333333"),
        core("gambatte", "444444444444"),
        entry(
            "retroarch-shaders",
            "data",
            "retroarch",
            "retroarch",
            "555555555555",
            "",
        ),
    ];
    format!(r#"{{"format":1,"programs":[{}]}}"#, programs.join(","))
}

/// Every listed file on the drive, of the size that the list says
pub fn fill_drive(drive: &[u8]) {
    for file in [
        PPSSPP_FILE,
        RETROARCH_FILE,
        CORE_FILE,
        CORE2_FILE,
        SHADERS_FILE,
    ] {
        write(&[drive, b"/", file.as_bytes()].concat(), &[b'x'; SIZE]);
    }
}

/// The time of a file's last change becomes another one.
pub fn change_time(file: &[u8]) {
    let time = std::time::UNIX_EPOCH + std::time::Duration::from_secs(2000);
    let file = File::options().write(true).open(thimsy_base::path(file));
    file.and_then(|f| f.set_modified(time))
        .expect("a file's time");
}

struct Failure {
    /// The call's start
    call: String,
    errno: i32,
    once: bool,
}

/// What is asked of the kernel, and what is left of what it gave
#[derive(Default)]
pub struct Kernel {
    pub calls: RefCell<Vec<String>>,
    failures: RefCell<Vec<Failure>>,
    /// Each open descriptor, by a number, and what it is
    open: RefCell<BTreeMap<u32, &'static str>>,
    /// The devices that nobody has asked to go
    devices: RefCell<BTreeSet<String>>,
    /// Those that met a wrong block
    pub bad: RefCell<BTreeSet<String>>,
    /// The file that each loop device's node has now
    pub loop_files: RefCell<BTreeMap<String, String>>,
    /// dm-verity's module is not loaded.
    pub no_verity: Cell<bool>,
    next: Cell<u32>,
    loops: Cell<u32>,
}

struct Open {
    kernel: Rc<Kernel>,
    number: u32,
    null: File,
}

impl AsFd for Open {
    fn as_fd(&self) -> BorrowedFd<'_> {
        self.null.as_fd()
    }
}

impl Drop for Open {
    fn drop(&mut self) {
        self.kernel.open.borrow_mut().remove(&self.number);
    }
}

impl Kernel {
    /// Every call that starts so fails from now on.
    pub fn fail(&self, call: impl Into<String>, errno: i32) {
        self.add_failure(call.into(), errno, false);
    }

    /// The next one alone.
    pub fn fail_once(&self, call: impl Into<String>, errno: i32) {
        self.add_failure(call.into(), errno, true);
    }

    fn add_failure(&self, call: String, errno: i32, once: bool) {
        self.failures
            .borrow_mut()
            .push(Failure { call, errno, once });
    }

    pub fn fail_no_more(&self) {
        self.failures.borrow_mut().clear();
    }

    fn record(&self, call: String) -> io::Result<()> {
        let mut failures = self.failures.borrow_mut();
        let failure = failures.iter().position(|f| call.starts_with(&f.call));
        self.calls.borrow_mut().push(call);
        let Some(i) = failure else { return Ok(()) };
        let errno = failures[i].errno;
        if failures[i].once {
            failures.remove(i);
        }
        Err(io::Error::from_raw_os_error(errno))
    }

    pub fn give(self: &Rc<Self>, what: &'static str) -> Held {
        let number = self.next.get();
        self.next.set(number + 1);
        self.open.borrow_mut().insert(number, what);
        Box::new(Open {
            kernel: Rc::clone(self),
            number,
            null: File::open("/dev/null").expect("/dev/null"),
        })
    }

    pub fn count(&self, start: &str) -> usize {
        let calls = self.calls.borrow();
        calls.iter().filter(|c| c.starts_with(start)).count()
    }

    /// What is open now, in the order it was opened
    pub fn open(&self) -> Vec<&'static str> {
        self.open.borrow().values().copied().collect()
    }

    /// No device is left that nobody has asked to go.
    pub fn no_device(&self) -> bool {
        self.devices.borrow().is_empty()
    }

    pub fn nothing_left(&self) -> bool {
        self.open.borrow().is_empty() && self.no_device()
    }
}

pub struct FakeProgramSys(pub Rc<Kernel>);

impl FakeProgramSys {
    pub fn of(kernel: &Rc<Kernel>) -> Rc<dyn ProgramSys> {
        Rc::new(Self(Rc::clone(kernel)))
    }
}

impl ProgramSys for FakeProgramSys {
    fn open_file(&self, drive: &[u8], path: &str) -> io::Result<(Held, u64)> {
        self.0.record(format!("file {path}"))?;
        let file = [drive, b"/", path.as_bytes()].concat();
        let about = std::fs::metadata(thimsy_base::path(&file))?;
        Ok((self.0.give("file"), about.len()))
    }

    fn attach_loop(&self, _file: BorrowedFd, _name: &str) -> io::Result<(Held, String)> {
        self.0.record("loop".into())?;
        let number = self.0.loops.replace(self.0.loops.get() + 1);
        Ok((self.0.give("loop"), format!("/dev/loop{number}")))
    }

    fn create_device(&self, name: &str) -> io::Result<()> {
        self.0.record(format!("create {name}"))?;
        self.0.devices.borrow_mut().insert(name.to_owned());
        Ok(())
    }

    fn load_table(&self, name: &str, table: DmTarget) -> io::Result<()> {
        self.0
            .record(format!("table {name} {} {}", table.kind, table.params))?;
        match self.0.no_verity.get() {
            true => Err(io::Error::from_raw_os_error(EINVAL)),
            false => Ok(()),
        }
    }

    fn resume_device(&self, name: &str) -> io::Result<()> {
        self.0.record(format!("resume {name}"))
    }

    fn open_device(&self, name: &str) -> io::Result<(Held, String)> {
        self.0.record(format!("open {name}"))?;
        let number = name.rsplit('-').next().ok_or(io::ErrorKind::InvalidInput)?;
        Ok((self.0.give("device"), format!("/dev/dm-{number}")))
    }

    fn mount_image(&self, node: &str) -> io::Result<Held> {
        self.0.record(format!("mount {node}"))?;
        Ok(self.0.give("mount"))
    }

    fn remove_device(&self, name: &str) -> io::Result<()> {
        let removed = self.0.record(format!("remove {name}"));
        self.0.devices.borrow_mut().remove(name);
        removed
    }

    fn bad_block(&self, name: &str) -> bool {
        self.0.bad.borrow().contains(name)
    }

    fn load_verity(&self) -> bool {
        let loaded = self.0.record("modprobe dm_verity".into()).is_ok();
        if loaded {
            self.0.no_verity.set(false);
        }
        loaded
    }

    fn bind_folder(
        &self,
        _tree: BorrowedFd,
        _stage: &[u8],
        folder: &str,
        _at: &[u8],
    ) -> io::Result<()> {
        self.0.record(format!("bind {folder}"))
    }

    fn unbind(&self, _at: &[u8]) {
        let _ = self.0.record("unbind".into());
    }

    fn loop_has(&self, node: &str, file: &str) -> bool {
        let _ = self.0.record(format!("loop has {node}"));
        let files = self.0.loop_files.borrow();
        files
            .get(node)
            .is_some_and(|has| has.contains(&format!("/{file}")))
    }

    fn mount_tmpfs(&self, at: &str, _flags: u64, options: &str) -> io::Result<()> {
        self.0.record(format!("tmpfs {at} {options}"))
    }

    fn make_dir(&self, at: &str) -> io::Result<()> {
        self.0.record(format!("mkdir {at}"))
    }

    fn attach(&self, _tree: BorrowedFd, at: &str) -> io::Result<()> {
        self.0.record(format!("attach {at}"))
    }

    fn make_read_only(&self, at: &str) -> io::Result<()> {
        self.0.record(format!("ro {at}"))
    }

    fn overlay(&self, lower: &str, at: &str) -> io::Result<()> {
        self.0.record(format!("overlay {lower} {at}"))
    }
}
