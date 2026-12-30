// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What a launch sees of the files (ROOT-ORDERS-2): every kind of drive, what each failing step does, and the order the
//! child mounts in. The system calls are fakes that record what they are asked. core/tests/launch_views.rs has the
//! plans.

use std::cell::{Cell, RefCell};
use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::io::{self, PipeWriter, Write};
use std::os::fd::{AsRawFd, BorrowedFd, OwnedFd};
use std::os::unix::fs::{MetadataExt, symlink};
use std::rc::Rc;

use thimsy_base::path;
use thimsy_base::sys::{EINVAL, EIO, ELOOP, ENOENT, ENOSPC, ENOTDIR, EPERM, code, strerror};

use crate::core::launch_views::*;
use crate::core::volume_policy::MountInfo;
use crate::io::idmap::MountSys;
use crate::io::launch_views::*;
use crate::io::sys::{MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_RDONLY};
use crate::io::usb::slot_mount_flags;
use crate::testing::{TempDir, closed_soon, text};

fn flag_text(flags: u64) -> String {
    let names = [
        (MS_RDONLY, " ro"),
        (MS_NOSUID, " nosuid"),
        (MS_NODEV, " nodev"),
        (MS_NOEXEC, " noexec"),
    ];
    let set = names.into_iter().filter(|(flag, _)| flags & flag != 0);
    set.map(|(_, name)| name).collect()
}

/// What both fakes were asked, in order. The descriptors they give are pipes' ends, numbered from 10.
struct Trace {
    calls: RefCell<Vec<String>>,
    /// By the call's start
    failures: RefCell<Vec<(String, i32)>>,
    next_fd: Cell<i32>,
    /// By the descriptor: its number here, and the path it was opened at
    names: RefCell<BTreeMap<i32, (i32, String)>>,
    given: RefCell<Vec<(i32, PipeWriter)>>,
}

impl Default for Trace {
    fn default() -> Self {
        Self {
            calls: RefCell::default(),
            failures: RefCell::default(),
            next_fd: Cell::new(10),
            names: RefCell::default(),
            given: RefCell::default(),
        }
    }
}

impl Trace {
    fn record(&self, call: String) -> io::Result<()> {
        let failures = self.failures.borrow();
        let failure = failures.iter().find(|(start, _)| call.starts_with(start));
        self.calls.borrow_mut().push(call);
        failure.map_or(Ok(()), |(_, e)| Err(io::Error::from_raw_os_error(*e)))
    }

    fn new_fd(&self, name: String) -> io::Result<OwnedFd> {
        let (reader, writer) = io::pipe()?;
        let number = self.next_fd.replace(self.next_fd.get() + 1);
        self.names
            .borrow_mut()
            .insert(reader.as_raw_fd(), (number, name));
        self.given.borrow_mut().push((number, writer));
        Ok(reader.into())
    }

    fn number(&self, fd: BorrowedFd) -> i32 {
        self.names.borrow()[&fd.as_raw_fd()].0
    }

    fn name(&self, fd: BorrowedFd) -> String {
        self.names.borrow()[&fd.as_raw_fd()].1.clone()
    }

    /// The numbers of the descriptors that are still open: a write to a pipe whose reader has gone fails.
    fn open(&self) -> Vec<i32> {
        let mut given = self.given.borrow_mut();
        let open = given
            .iter_mut()
            .filter_map(|(n, w)| w.write(&[0]).ok().map(|_| *n));
        open.collect()
    }

    fn assert_open(&self, what: &str, right: impl Fn(&[i32]) -> bool) {
        let mut open = Vec::new();
        let is_right = closed_soon(|| {
            open = self.open();
            right(&open)
        });
        assert!(is_right, "{what}: {open:?} still open");
    }

    fn fail(&self, failures: &[(&str, i32)]) {
        let failures = failures.iter().map(|(start, e)| (start.to_string(), *e));
        *self.failures.borrow_mut() = failures.collect();
    }

    fn count(&self, start: impl AsRef<str>) -> usize {
        let calls = self.calls.borrow();
        calls
            .iter()
            .filter(|c| c.starts_with(start.as_ref()))
            .count()
    }

    /// Where the first call starting so is.
    fn at(&self, start: impl AsRef<str>) -> Option<usize> {
        let calls = self.calls.borrow();
        calls.iter().position(|c| c.starts_with(start.as_ref()))
    }

    /// The first call starting so.
    fn call(&self, start: impl AsRef<str>) -> String {
        let start = start.as_ref();
        let at = self.at(start).unwrap_or_else(|| panic!("no call {start}"));
        self.calls.borrow()[at].clone()
    }

    fn assert_called(&self, start: impl AsRef<str>) {
        self.call(start);
    }
}

struct FakeMounts {
    t: Rc<Trace>,
    owners: BTreeMap<String, (u32, u32)>,
}

fn no_call<T>() -> io::Result<T> {
    Err(io::ErrorKind::Unsupported.into())
}

impl MountSys for FakeMounts {
    fn mount(&self, source: &[u8], dir: &[u8], fs: &str, flags: u64, _: &str) -> io::Result<()> {
        let (source, dir, flags) = (text(source), text(dir), flag_text(flags));
        self.t.record(format!("mount {source} {dir} {fs}{flags}"))
    }
    fn unmount(&self, dir: &[u8], _: bool) -> io::Result<()> {
        self.t.record(format!("umount {}", text(dir)))
    }
    fn make_dir(&self, dir: &[u8]) -> io::Result<()> {
        self.t.record(format!("stage-dir {}", text(dir)))
    }
    fn owner_of(&self, path: &[u8]) -> io::Result<(u32, u32)> {
        self.t.record(format!("owner {}", text(path)))?;
        Ok(*self.owners.get(&text(path)).unwrap_or(&(1000, 1000)))
    }
    fn is_read_only(&self, _: &[u8]) -> io::Result<bool> {
        Ok(false)
    }
    fn chown(&self, path: &[u8], _: u32, _: u32) -> io::Result<()> {
        self.t.record(format!("chown {}", text(path)))
    }
    fn start_userns_child(&self) -> io::Result<i32> {
        self.t.record("userns".into()).map(|()| 4242)
    }
    fn end_userns_child(&self, _: i32) {}
    fn write_file(&self, path: &str, text: &str) -> io::Result<()> {
        let name = path.rsplit('/').next().unwrap_or_default();
        self.t.record(format!("write {name} {text}"))
    }
    fn open_read(&self, _: &str) -> io::Result<OwnedFd> {
        self.t.record(format!("open-ns {}", self.t.next_fd.get()))?;
        self.t.new_fd(String::new())
    }
    fn open_tree(&self, _: &[u8]) -> io::Result<OwnedFd> {
        no_call()
    }
    fn set_idmap(&self, _: BorrowedFd, _: BorrowedFd, _: u64) -> io::Result<()> {
        no_call()
    }
    fn move_mount(&self, _: BorrowedFd, _: &[u8]) -> io::Result<()> {
        no_call()
    }
}

struct FakeViews {
    t: Rc<Trace>,
    missing: RefCell<BTreeSet<String>>,
    zone: String,
}

impl FakeViews {
    fn lacks(&self, path: &str) {
        self.missing.borrow_mut().insert(path.into());
    }
}

impl ViewSys for FakeViews {
    fn open_folder(&self, path: &[u8]) -> io::Result<OwnedFd> {
        let path = text(path);
        self.t.record(format!("open {path}"))?;
        if self.missing.borrow().contains(&path) {
            return Err(io::Error::from_raw_os_error(ENOENT));
        }
        self.t.new_fd(path)
    }
    fn make_folder(&self, path: &[u8], (uid, gid): (u32, u32), mode: u32) -> io::Result<()> {
        let path = text(path);
        self.t
            .record(format!("folder {path} {uid}:{gid} {mode:o}"))?;
        self.missing.borrow_mut().remove(&path);
        Ok(())
    }
    fn give_folder(&self, path: &[u8], (uid, gid): (u32, u32)) -> io::Result<()> {
        self.t.record(format!("give {} {uid}:{gid}", text(path)))
    }
    fn clone_tree(&self, folder: BorrowedFd, with_mounts: bool) -> io::Result<OwnedFd> {
        let name = self.t.name(folder);
        let with = if with_mounts { " with mounts" } else { "" };
        self.t.record(format!("clone {name}{with}"))?;
        self.t.new_fd(name)
    }
    fn set_tree(
        &self,
        tree: BorrowedFd,
        userns: Option<BorrowedFd>,
        flags: u64,
        follow: bool,
    ) -> io::Result<()> {
        let ns = userns.map_or(-1, |fd| self.t.number(fd));
        let (name, flags) = (self.t.name(tree), flag_text(flags));
        let follow = if follow { " follow" } else { "" };
        self.t.record(format!("set {name} ns={ns}{flags}{follow}"))
    }
    fn read_link(&self, path: &[u8]) -> io::Result<Vec<u8>> {
        self.t.record(format!("readlink {}", text(path)))?;
        if self.zone.is_empty() {
            return Err(io::Error::from_raw_os_error(ENOENT));
        }
        Ok(self.zone.clone().into())
    }
    fn new_namespace(&self) -> io::Result<()> {
        self.t.record("namespace".into())
    }
    fn attach(&self, tree: BorrowedFd, path: &[u8]) -> io::Result<()> {
        let name = self.t.name(tree);
        self.t.record(format!("attach {name} {}", text(path)))
    }
    fn mount_tmpfs(&self, path: &[u8], flags: u64, _: &str) -> io::Result<()> {
        let flags = flag_text(flags);
        self.t.record(format!("tmpfs {}{flags}", text(path)))
    }
    fn make_read_only(&self, path: &[u8]) -> io::Result<()> {
        self.t.record(format!("read-only {}", text(path)))
    }
    fn make_dir(&self, path: &[u8]) -> io::Result<()> {
        self.t.record(format!("mkdir {}", text(path)))
    }
    fn make_link(&self, target: &[u8], path: &[u8]) -> io::Result<()> {
        self.t
            .record(format!("link {} {}", text(path), text(target)))
    }
    fn detach(&self, path: &[u8]) -> io::Result<()> {
        self.t.record(format!("detach {}", text(path)))
    }
    fn cover_drive(&self, path: &[u8]) -> io::Result<()> {
        self.t.record(format!("cover {}", text(path)))
    }
}

const STAGE_ROOT: &str = "/run/thimsy/session/stage";
const DRIVE: &str = "/storage/1234-ABCD";
const VIEW_STAGE: &str = "/run/thimsy/session/stage/view-sda1";
const HOME: &str = "/storage/.config/exampleds";

fn mount_of(
    at: &'static str,
    options: &'static str,
    fs: &'static str,
    dev: &'static str,
) -> MountInfo<'static> {
    MountInfo {
        mount_point: at.as_bytes(),
        mount_options: options.as_bytes(),
        fs_type: fs.as_bytes(),
        source: dev.as_bytes(),
        super_options: b"rw",
    }
}

struct Bench {
    t: Rc<Trace>,
    mounts: FakeMounts,
    views: FakeViews,
    namespaces: ViewNamespaces,
    info: Vec<MountInfo<'static>>,
    log: RefCell<Vec<String>>,
}

impl Default for Bench {
    fn default() -> Self {
        let t = Rc::<Trace>::default();
        Self {
            mounts: FakeMounts {
                t: Rc::clone(&t),
                owners: BTreeMap::new(),
            },
            views: FakeViews {
                t: Rc::clone(&t),
                missing: RefCell::default(),
                zone: "/usr/share/zoneinfo/Europe/Oslo".into(),
            },
            t,
            namespaces: ViewNamespaces::default(),
            info: vec![mount_of(STAGE_ROOT, "rw", "tmpfs", "tmpfs")],
            log: RefCell::default(),
        }
    }
}

fn plan(kind: &str) -> LaunchViewPlan {
    plan_launch_views(kind.as_bytes(), b"x", false).expect("a plan")
}

/// A definition of the user's own.
fn own_plan(id: &str) -> LaunchViewPlan {
    plan_launch_views(b"standalone", id.as_bytes(), true).expect("a plan")
}

fn plan_with_home() -> LaunchViewPlan {
    LaunchViewPlan {
        emulator_home: Some(HOME.into()),
        ..own_plan("exampleds")
    }
}

impl Bench {
    /// With one more mount.
    fn with(mount: MountInfo<'static>) -> Self {
        let mut bench = Self::default();
        bench.info.push(mount);
        bench
    }

    fn prepare(&self, plan: &LaunchViewPlan) -> Result<PreparedViews, String> {
        let ctx = ViewContext {
            sys: &self.views,
            mounts: &self.mounts,
            namespaces: &self.namespaces,
            mount_info: &self.info,
            stage_root: STAGE_ROOT.as_bytes(),
            log: &|line| self.log.borrow_mut().push(line.into()),
        };
        prepare_launch_views(&ctx, plan)
    }

    /// The child's calls alone.
    fn apply(&self, prepared: &PreparedViews) -> Result<(), String> {
        self.apply_in(prepared, false)
    }

    fn apply_in(&self, prepared: &PreparedViews, in_namespace: bool) -> Result<(), String> {
        self.t.calls.borrow_mut().clear();
        apply_launch_views(&self.views, prepared, in_namespace)
    }
}

// ---- Before the fork ------------------------------------------------------------------------------------------------

#[test]
fn each_folder_is_made_nanos_and_mapped() {
    let b = Bench::default();
    let v = b.prepare(&plan("port")).unwrap();
    b.t.assert_called("folder /storage/ports 1000:1000 755");
    b.t.assert_called("folder /storage/.cache/cog 1000:1000 700");
    b.t.assert_called("set /storage/ports ns=10 nosuid nodev");
    b.t.assert_called("set /storage/.cache/thimsy ns=10 ro nosuid nodev");
    assert_eq!(b.t.count("clone /storage/.cache/cog"), 0); // hidden: nothing of it is opened
    assert_eq!(b.t.count("clone /storage/.config/thimsy"), 0);
    assert_eq!(text(&v.zone), "/usr/share/zoneinfo/Europe/Oslo");
    // Ports are programs on /storage: no noexec there.
    assert!(!b.t.call("set /storage/ports").contains("noexec"));
}

#[test]
fn the_tmp_folder_is_the_users_own() {
    let b = Bench::default();
    b.prepare(&plan("port")).unwrap();
    b.t.assert_called("folder /run/thimsy-tmp 0:0 711");
    b.t.assert_called("folder /run/thimsy-tmp/1001 1001:1001 700");
    b.t.assert_called("folder /run/thimsy-tmp/1001/dbus 0:0 755");
    // Its ids are its own already.
    b.t.assert_called("set /run/thimsy-tmp/1001 ns=-1 nosuid nodev");
    b.prepare(&plan("app")).unwrap();
    b.t.assert_called("folder /run/thimsy-tmp/1002 1002:1002 700");
}

#[test]
fn an_image_with_no_bus_has_no_bus_folder() {
    let b = Bench::default();
    b.views.lacks(BUS_ID_FOLDER);
    let v = b.prepare(&plan("app")).unwrap();
    assert!(v.bus_id.is_none());
    assert_eq!(b.t.count("folder /run/thimsy-tmp/1002/dbus"), 0);
}

#[test]
fn a_users_namespace_is_made_once() {
    let b = Bench::default();
    b.prepare(&plan("port")).unwrap();
    b.prepare(&plan("retroarch")).unwrap();
    assert_eq!(b.t.count("userns"), 1);
    b.prepare(&plan("app")).unwrap();
    assert_eq!(b.t.count("userns"), 2);
    // Every view went with its launch.
    b.t.assert_open("the two namespaces", |open| open.len() == 2);
}

#[test]
fn a_failed_step_refuses_the_launch_and_leaves_nothing_open() {
    for step in [
        "userns",
        "write uid_map",
        "write gid_map",
        "open-ns",
        "folder /storage/ports",
        "open /storage/ports",
        "clone /storage/ports",
        "set /storage/ports",
        "open /storage/.config/thimsy",
        "folder /run/thimsy-tmp 0:0",
        "folder /run/thimsy-tmp/1001 ",
        "clone /run/thimsy-tmp/1001",
        "clone /tmp/dbus",
    ] {
        let b = Bench::default();
        b.t.fail(&[(step, EPERM)]);
        let why = b.prepare(&plan("port")).unwrap_err();
        assert!(why.contains(&strerror(EPERM)), "{step}: {why}");
        // At most the kept namespace
        b.t.assert_open(step, |open| open.iter().all(|fd| *fd == 10));
    }
}

#[test]
fn the_users_definition_gets_its_folder_and_no_other() {
    const MINE: &str = "/storage/.config/thimsy/emulators/mine";
    let b = Bench::default();
    let v = b.prepare(&own_plan("mine")).unwrap();
    assert_eq!(v.emulator.map(|(dir, _)| text(dir)).as_deref(), Some(MINE));
    b.t.assert_called(format!("set {MINE} ns=10 nosuid nodev"));

    // A definition of the user's for a program of the image has no folder: nothing to open.
    let none = Bench::default();
    none.views.lacks(MINE);
    let v = none.prepare(&own_plan("mine")).unwrap();
    assert!(v.emulator.is_none());

    // A link in its place is refused (ELOOP, or ENOTDIR with O_DIRECTORY).
    let link = Bench::default();
    link.t.fail(&[(&format!("open {MINE}"), ENOTDIR)]);
    assert!(link.prepare(&own_plan("mine")).is_err());
}

/// mods/emulators/README.md's sample keeps its settings and saves in /storage/.config/exampleds, which only root can
/// make.
#[test]
fn a_users_emulator_can_write_its_settings_folder() {
    let plan = plan_with_home();
    let first = Bench::default(); // before its first game there is none
    first.views.lacks(HOME);
    let v = first.prepare(&plan).unwrap();
    assert_eq!(first.t.count(format!("folder {HOME} 1000:1000 755")), 1);
    first
        .t
        .assert_called(format!("set {HOME} ns=10 nosuid nodev"));
    first.apply(&v).unwrap();
    first.t.assert_called(format!("attach {HOME} {HOME}"));

    let later = Bench::default();
    later.prepare(&plan).unwrap();
    assert_eq!(later.t.count(format!("folder {HOME}")), 0);
    assert_eq!(later.t.count(format!("set {HOME} ns=10")), 1);
    assert_eq!(later.t.count("give "), 0); // nano's already: nothing is walked at every game
    assert!(later.log.borrow().is_empty());

    let full = Bench::default(); // nowhere to save: said before the game, not after it
    full.views.lacks(HOME);
    full.t.fail(&[(&format!("folder {HOME}"), ENOSPC)]);
    let why = full.prepare(&plan).unwrap_err();
    assert!(why.contains(HOME), "{why}");
}

/// Made over SSH it is root's; the user may have tried chown game:game or chown nano (which leaves the group) since:
/// the view would let nobody write there.
#[test]
fn a_settings_folder_that_is_not_nanos_is_given_to_nano() {
    let plan = plan_with_home();
    for owner in [(0, 0), (1001, 1001), (1000, 0)] {
        let mut b = Bench::default();
        b.mounts.owners.insert(HOME.into(), owner);
        let v = b.prepare(&plan).unwrap();
        assert_eq!(b.t.count(format!("give {HOME} 1000:1000")), 1, "{owner:?}");
        assert_eq!(b.log.borrow().len(), 1);
        assert!(b.log.borrow()[0].contains(HOME), "{:?}", b.log);
        b.apply(&v).unwrap();
        assert_eq!(b.t.count(format!("attach {HOME}")), 1);
    }

    // It keeps the plain mount, where a folder open to all can still be written, and is named.
    let mut bad = Bench::default();
    bad.mounts.owners.insert(HOME.into(), (0, 0));
    bad.t.fail(&[(&format!("give {HOME}"), EIO)]);
    let v = bad.prepare(&plan).unwrap();
    assert_eq!(bad.log.borrow().len(), 1);
    let hint = format!("chown -R nano:nano {HOME}");
    assert!(bad.log.borrow()[0].contains(&hint), "{:?}", bad.log);
    bad.apply(&v).unwrap();
    assert_eq!(bad.t.count(format!("attach {HOME}")), 0);
    drop(v);
    bad.t
        .assert_open("the kept namespace", |open| open.len() == 1);
}

/// The real walk. Only root can give files away, so the owners are looked at only then; the rest holds for anybody, who
/// may give a file to themselves.
#[test]
fn giving_a_folder_follows_no_link() {
    let top = TempDir::new();
    let (home, outside) = (top.at("/home"), top.at("/outside"));
    top.write("/home/saves/a.sav", "");
    top.write("/outside", "");
    let inside = |name: &str| [&home[..], name.as_bytes()].concat();
    symlink(path(&outside), path(&inside("/link"))).unwrap();
    symlink("/nowhere/at/all", path(&inside("/dangling"))).unwrap();
    symlink(path(&home), path(&top.at("/other"))).unwrap();
    fs::hard_link(path(&outside), path(&inside("/second-name"))).unwrap();

    let about = fs::metadata(path(&outside)).unwrap();
    let root = about.uid() == 0;
    let owner = match root {
        true => (1000, 1000),
        false => (about.uid(), about.gid()),
    };
    let give = |at: Vec<u8>| RealViewSys.give_folder(&at, owner).map_err(|e| code(&e));
    assert_eq!(give(home.clone()), Ok(()));
    assert!(give(top.at("/other")).is_err()); // a link in the folder's place
    assert_eq!(give(top.at("/none")), Err(ENOENT));
    if root {
        for name in ["", "/saves", "/saves/a.sav", "/link", "/dangling"] {
            let about = fs::symlink_metadata(path(&inside(name))).unwrap();
            assert_eq!((about.uid(), about.gid()), (1000, 1000), "{name}");
        }
        assert_eq!(fs::metadata(path(&outside)).unwrap().uid(), 0);
    }
    for name in [
        "/home/saves/a.sav",
        "/home/link",
        "/home/dangling",
        "/home/second-name",
        "/outside",
        "/other",
    ] {
        fs::remove_file(path(&top.at(name))).unwrap();
    }
    for name in ["/home/saves", "/home"] {
        fs::remove_dir(path(&top.at(name))).unwrap();
    }
}

#[test]
fn a_users_link_for_its_settings_folder_stays() {
    for e in [ENOTDIR, ELOOP] {
        let b = Bench::default();
        b.t.fail(&[(&format!("open {HOME}"), e)]);
        let v = b.prepare(&plan_with_home()).unwrap();
        assert_eq!(b.t.count(format!("folder {HOME}")), 0); // which would remove the link
        assert_eq!(b.log.borrow().len(), 1);
        b.apply(&v).unwrap();
        assert_eq!(b.t.count(format!("attach {HOME}")), 0);
    }
}

#[test]
fn no_time_zone_link_is_utc() {
    let mut b = Bench::default();
    b.views.zone.clear();
    let v = b.prepare(&plan("port")).unwrap();
    assert_eq!(text(&v.zone), ZONE_UTC);
}

// ---- Each kind of drive ---------------------------------------------------------------------------------------------

#[test]
fn fat_and_exfat_are_mapped_as_nanos_files() {
    for fs in ["vfat", "exfat", "ntfs"] {
        let b = Bench::with(mount_of(DRIVE, "rw", fs, "/dev/sda1"));
        let v = b.prepare(&plan("port")).unwrap();
        assert_eq!(v.drives.len(), 1, "{fs}");
        b.t.assert_called(format!("set {DRIVE} ns=10 nosuid nodev noexec"));
        assert_eq!(b.t.count(format!("owner {DRIVE}")), 0, "{fs}"); // its owner is a mount option
        assert_eq!(b.t.count("userns"), 1, "{fs}");
    }
}

#[test]
fn an_ext_drive_of_nanos_uses_the_same_map() {
    for fs in ["ext2", "ext3", "ext4"] {
        let b = Bench::with(mount_of(DRIVE, "rw", fs, "/dev/sda1"));
        let v = b.prepare(&plan("port")).unwrap();
        assert_eq!(v.drives.len(), 1, "{fs}");
        assert_eq!(b.t.count("userns"), 1, "{fs}");
        assert_eq!(b.t.count("mount "), 0, "{fs}");
    }
}

#[test]
fn an_ext_drive_of_nanos_with_a_pcs_group_has_that_group_in_its_map() {
    let mut b = Bench::with(mount_of(DRIVE, "rw", "ext4", "/dev/sda1"));
    b.mounts.owners.insert(DRIVE.into(), (1000, 100));
    let v = b.prepare(&plan("port")).unwrap();
    assert_eq!(v.drives.len(), 1);
    // nano's own group too: a save folder Nano or File Transfer made on the drive is 1000:1000.
    let map = "write gid_map 100 1001 1\n1003 1003 1\n1000 1000 1\n";
    assert_eq!(b.t.count(map), 1);
    assert_eq!(b.t.count(format!("set {DRIVE} ns=10")), 0);
}

/// `sudo chown 1000 /media/card` on a PC leaves the group root's.
#[test]
fn an_ext_drive_chowned_to_nano_alone_lets_a_game_write_what_nano_made() {
    let mut b = Bench::with(mount_of(DRIVE, "rw", "ext4", "/dev/sda1"));
    b.mounts.owners.insert(DRIVE.into(), (1000, 0));
    let v = b.prepare(&plan("standalone")).unwrap();
    assert_eq!(v.drives.len(), 1);
    let map = "write gid_map 0 1001 1\n1003 1003 1\n1000 1000 1\n";
    assert_eq!(b.t.count(map), 1);
}

#[test]
fn an_ext_drive_made_elsewhere_is_mounted_again_and_mapped() {
    let mut b = Bench::with(mount_of(DRIVE, "rw,nosuid,idmapped", "ext4", "/dev/sda1"));
    b.mounts.owners.insert(VIEW_STAGE.into(), (501, 20));
    let v = b.prepare(&plan("app")).unwrap();
    assert_eq!(v.drives.len(), 1);
    assert_eq!(text(&v.drives[0].0), DRIVE);
    b.t.assert_called(format!(
        "mount /dev/sda1 {VIEW_STAGE} ext4 nosuid nodev noexec"
    ));
    assert_eq!(b.t.count("write uid_map 501 1002 1\n"), 1);
    let map = "write gid_map 20 1002 1\n1003 1003 1\n1000 1000 1\n";
    assert_eq!(b.t.count(map), 1);
    let set = b.t.at(format!("set {VIEW_STAGE}"));
    assert!(b.t.at(format!("umount {VIEW_STAGE}")) > set);
}

#[test]
fn a_read_only_drive_stays_read_only_in_its_second_mount() {
    let b = Bench::with(mount_of(DRIVE, "ro,nosuid,idmapped", "ext4", "/dev/sda1"));
    b.prepare(&plan("port")).unwrap();
    b.t.assert_called(format!("mount /dev/sda1 {VIEW_STAGE} ext4 ro nosuid"));
}

#[test]
fn a_drive_that_fails_keeps_its_mount_and_the_game_starts() {
    let second = "mount /dev/sda1".to_string();
    let at = |step: &str| format!("{step} {VIEW_STAGE}");
    for step in [&second, &at("owner"), &at("open"), &at("clone"), &at("set")] {
        let b = Bench::with(mount_of(DRIVE, "rw,idmapped", "ext4", "/dev/sda1"));
        b.t.fail(&[(step, EINVAL)]);
        let v = b.prepare(&plan("port")).unwrap();
        assert!(v.drives.is_empty(), "{step}");
        assert_eq!(b.log.borrow().len(), 1, "{step}");
        assert!(b.log.borrow()[0].contains(DRIVE), "{step}");
        // The second mount never outlives the attempt.
        let unmounted = usize::from(*step != second);
        assert_eq!(b.t.count(at("umount")), unmounted, "{step}");
    }
    let fat = Bench::with(mount_of(DRIVE, "rw", "vfat", "/dev/sda1"));
    fat.t.fail(&[(&format!("set {DRIVE}"), EINVAL)]);
    let v = fat.prepare(&plan("port")).unwrap();
    assert!(v.drives.is_empty());
    assert_eq!(fat.log.borrow().len(), 1);
}

#[test]
fn without_the_private_staging_point_no_second_mount_is_made() {
    let b = Bench {
        info: vec![mount_of(DRIVE, "rw,idmapped", "ext4", "/dev/sda1")],
        ..Bench::default()
    };
    let v = b.prepare(&plan("port")).unwrap();
    assert!(v.drives.is_empty());
    assert_eq!(b.t.count("mount "), 0);
}

#[test]
fn syncthings_folders_are_noexec_and_its_home_must_open() {
    let b = Bench::default();
    b.prepare(&plan_syncthing_views()).unwrap();
    for dir in [
        "/storage/ports",
        "/storage/emulated/0",
        "/storage/.config/thimsy/syncthing",
        "/run/thimsy-tmp/1004",
    ] {
        let call = b.t.call(format!("set {dir}"));
        assert!(call.contains("noexec"), "{call}");
    }
    let link = Bench::default();
    link.t
        .fail(&[("open /storage/.config/thimsy/syncthing", ENOTDIR)]);
    assert!(link.prepare(&plan_syncthing_views()).is_err());
}

/// The cover over the swap file's folder: on the launch's copy too, and off it before an eject.
#[test]
fn a_drives_copy_has_its_mounts_and_follows_them_and_no_other_copy_does() {
    let b = Bench::with(mount_of(DRIVE, "rw,nosuid", "exfat", "/dev/mmcblk1p3"));
    b.prepare(&plan("retroarch")).unwrap();
    let calls = b.t.calls.borrow();
    for call in calls.iter() {
        let drive = call.contains(DRIVE);
        if call.starts_with("clone ") {
            assert_eq!(call.contains(" with mounts"), drive, "{call}");
        } else if call.starts_with("set ") {
            assert_eq!(call.contains(" follow"), drive, "{call}");
        }
    }
    assert!(calls.iter().filter(|c| c.contains(DRIVE)).count() >= 3);
}

// ---- A USB slot -----------------------------------------------------------------------------------------------------

#[test]
fn a_slot_has_the_drives_mounts_and_follows_them() {
    let b = Bench::default();
    let flags = MS_NOSUID | MS_RDONLY;
    bind_following(&b.views, DRIVE.as_bytes(), b"/run/slot", flags).unwrap();
    let calls = b.t.calls.borrow();
    assert_eq!(calls.len(), 4);
    assert_eq!(calls[1], format!("clone {DRIVE} with mounts"));
    assert!(calls[2].starts_with(&format!("set {DRIVE} ns=-1")));
    assert!(calls[2].contains(" follow"));
    assert_eq!(calls[3], format!("attach {DRIVE} /run/slot"));
    b.t.assert_open("none", <[_]>::is_empty);
}

/// The slot of an ext4 card or an NTFS drive follows no link; a launch's copy does, its saves are links.
#[test]
fn a_slot_follows_no_link_and_a_launch_does() {
    const NO_LINKS: u64 = 0x0020_0000; // MOUNT_ATTR_NOSYMFOLLOW
    // Read-only, nosuid, nodev, noexec
    assert_eq!(view_marks(slot_mount_flags(true)), (NO_LINKS | 0xF, 0));
    assert_eq!(view_marks(MS_NOSUID | MS_NODEV), (0x6, NO_LINKS));
}

#[test]
fn a_failed_step_leaves_nothing_open() {
    for step in ["open ", "clone ", "set ", "attach "] {
        let b = Bench::default();
        b.t.fail(&[(step, EPERM)]);
        let bound = bind_following(&b.views, DRIVE.as_bytes(), b"/run/slot", 0);
        assert!(bound.is_err(), "{step}");
        b.t.assert_open(step, <[_]>::is_empty);
    }
}

// ---- In the child ---------------------------------------------------------------------------------------------------

#[test]
fn the_order() {
    let b = Bench::with(mount_of(DRIVE, "rw", "vfat", "/dev/sda1"));
    let v = b.prepare(&own_plan("mine")).unwrap();
    b.apply(&v).unwrap();
    let order = [
        "namespace",
        "attach /storage/.config/retroarch /storage/.config/retroarch",
        "attach /storage/.local /storage/.local",
        "attach /storage/.local/share /storage/.local/share",
        "tmpfs /storage/.local/share/cog ro nosuid nodev noexec",
        "attach /storage/.cache /storage/.cache",
        "tmpfs /storage/.cache/cog ro nosuid nodev noexec",
        "attach /storage/.cache/thimsy /storage/.cache/thimsy",
        "attach /storage/emulated/0 /storage/emulated/0",
        "tmpfs /storage/.config/thimsy nosuid nodev noexec",
        "link /storage/.config/thimsy/localtime /usr/share/zoneinfo/Europe/Oslo",
        "link /storage/.config/thimsy/data/media/0 /storage/emulated/0",
        "attach /storage/.config/thimsy/emulators/mine /storage/.config/thimsy/emulators/mine",
        "read-only /storage/.config/thimsy",
        "attach /run/thimsy-tmp/1001 /tmp",
        "attach /tmp/dbus /tmp/dbus",
        "detach /storage/1234-ABCD",
        "attach /storage/1234-ABCD /storage/1234-ABCD",
    ];
    let places: Vec<_> = order.iter().map(|call| b.t.at(call)).collect();
    assert!(places[0].is_some());
    assert!(places.is_sorted_by(|a, b| a < b), "{places:?}");
}

/// The ports' image is a mount of its own at /storage/ports: the view takes its place, so the image is not in use in
/// the launch after an unmount in the session's namespace took what lay at that place.
#[test]
fn a_folder_that_is_a_mount_goes_before_its_view() {
    const VIEW: &str = "attach /storage/ports /storage/ports";
    let image = || Bench::with(mount_of("/storage/ports", "rw", "ext4", "/dev/loop0"));
    let plain = Bench::default();
    plain.apply(&plain.prepare(&plan("port")).unwrap()).unwrap();
    assert_eq!(plain.t.at("detach /storage/ports"), None);

    let b = image();
    b.apply(&b.prepare(&plan("port")).unwrap()).unwrap();
    let detached = b.t.at("detach /storage/ports");
    assert!(detached.is_some() && b.t.at(VIEW) > detached);

    let bad = image();
    let refused = bad.prepare(&plan("port")).unwrap();
    bad.t.fail(&[("detach /storage/ports", EPERM)]);
    assert!(bad.apply(&refused).is_err());

    // The card was pulled since the view was made: the launch goes on without the ports.
    let pulled = image();
    let without = pulled.prepare(&plan("retroarch")).unwrap();
    pulled.t.fail(&[("detach /storage/ports", EINVAL)]);
    pulled.apply(&without).unwrap();
    assert_eq!(pulled.t.at(VIEW), None);
}

#[test]
fn syncthings_home_is_shown_through_the_cover() {
    let b = Bench::default();
    let v = b.prepare(&plan_syncthing_views()).unwrap();
    b.apply_in(&v, true).unwrap();
    let cover = b.t.at("tmpfs /storage/.config/thimsy nosuid nodev noexec");
    let home =
        b.t.at("attach /storage/.config/thimsy/syncthing /storage/.config/thimsy/syncthing");
    let closed = b.t.at("read-only /storage/.config/thimsy");
    assert!(cover.is_some() && home > cover && closed > home);
    b.t.assert_called("attach /run/thimsy-tmp/1004 /tmp");
}

#[test]
fn the_jails_namespace_is_used_when_there_is_one() {
    let b = Bench::default();
    let v = b.prepare(&plan("port")).unwrap();
    b.apply_in(&v, true).unwrap();
    assert_eq!(b.t.count("namespace"), 0);
}

#[test]
fn an_ejected_drive_stays_ejected() {
    for e in [EINVAL, ENOENT] {
        let b = Bench::with(mount_of(DRIVE, "rw", "vfat", "/dev/sda1"));
        let v = b.prepare(&plan("port")).unwrap();
        b.t.fail(&[("detach", e)]);
        b.apply(&v).unwrap();
        assert_eq!(b.t.count(format!("attach {DRIVE}")), 0);
    }
}

/// What of the system's is on a drive is hidden from every program (CU-PROGRAMS), last: over the drive as the launch
/// has it. Also on a drive that could not be mapped.
#[test]
fn the_systems_files_on_each_drive_are_covered() {
    const SECOND: &str = "/storage/AAAA-BBBB";
    let cover = format!("cover {DRIVE}");
    let sets = [DRIVE, SECOND].map(|drive| format!("set {drive} "));
    for mapped in [2, 0] {
        let mut b = Bench::with(mount_of(DRIVE, "rw", "vfat", "/dev/sda1"));
        b.info.push(mount_of(SECOND, "ro", "exfat", "/dev/sdb1"));
        if mapped == 0 {
            b.t.fail(&[(&sets[0], EPERM), (&sets[1], EPERM)]);
        }
        let mut plan = plan("standalone");
        let plain = b.prepare(&plan).unwrap();
        b.apply(&plain).unwrap();
        assert_eq!(b.t.count("cover"), 0); // a system without the list
        plan.cover_system = true;
        let v = b.prepare(&plan).unwrap();
        assert_eq!(v.drives.len(), mapped);
        b.t.calls.borrow_mut().clear();
        b.apply(&v).unwrap();
        assert_eq!(b.t.count("cover"), 2);
        let calls = b.t.calls.borrow().len();
        assert_eq!(b.t.at(&cover), Some(calls - 2)); // after every other mount
        // A cover that fails would show the programs to the game: it does not start.
        b.t.fail(&[(&cover, EPERM)]);
        let why = b.apply(&v).unwrap_err();
        assert!(why.contains(DRIVE), "{why}");
    }
}

#[test]
fn any_failed_step_keeps_the_program_from_starting() {
    for step in [
        "namespace",
        "attach /storage/ports",
        "tmpfs /storage/.cache/cog",
        "tmpfs /storage/.config/thimsy",
        "link /storage/.config/thimsy/localtime",
        "mkdir /storage/.config/thimsy/data",
        "link /storage/.config/thimsy/data/media/0",
        "mkdir /storage/.config/thimsy/emulators",
        "attach /storage/.config/thimsy/emulators/mine",
        "read-only /storage/.config/thimsy",
        "attach /run/thimsy-tmp/1001",
        "attach /tmp/dbus",
        "detach /storage/1234-ABCD",
        "attach /storage/1234-ABCD",
    ] {
        let b = Bench::with(mount_of(DRIVE, "rw", "vfat", "/dev/sda1"));
        let v = b.prepare(&own_plan("mine")).unwrap();
        b.t.fail(&[(step, EPERM)]);
        let why = b.apply(&v).unwrap_err();
        assert!(why.contains(&strerror(EPERM)), "{step}: {why}");
        let last = b.t.calls.borrow().len() - 1; // nothing after it
        assert_eq!(b.t.at(step), Some(last), "{step}");
    }
}
