// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! ext2/3/4 drives for Nano (OA-29): the staging, owner check, idmapped mount and read-only fallback sequences, taking
//! a drive's top folder, nosuid and nodev on every mount and the private staging point, over a fake MountSys that
//! records every call and keeps a simple table of what is mounted where.

use std::cell::{Cell, RefCell};
use std::collections::BTreeSet;
use std::io::{self, PipeReader};
use std::os::fd::{AsRawFd, BorrowedFd, OwnedFd, RawFd};
use std::path::PathBuf;
use std::rc::Rc;

use thimsy_base::sys::{EACCES, EBUSY, EINVAL, EIO, ENOENT, EPERM, EROFS, strerror};

use crate::core::volume_policy::{FsType, NotTaken};
use crate::io::idmap::*;
use crate::io::mounter::{Mounter, SyscallMounter};
use crate::io::sys::*;
use crate::testing::text;

const OPTIONS: &str = "noatime,nodev,nosuid,noexec,nosymfollow"; // the volume policy's ext4 options
const STAGE: &str = "/run/thimsy/session/stage/sda1";
const DIR: &str = "/storage/0b1c2d3e-0000-4000-8000-00000000abcd";
const ENOSYS: i32 = 38;

fn flag_names(flags: u64) -> String {
    let names = [
        (MS_BIND, "bind"),
        (MS_PRIVATE, "private"),
        (MS_MOVE, "move"),
        (MS_REMOUNT, "remount"),
        (MS_RDONLY, "ro"),
        (MS_NOSUID, "nosuid"),
        (MS_NODEV, "nodev"),
        (MS_NOEXEC, "noexec"),
        (MS_NOATIME, "noatime"),
        (MS_DIRSYNC, "dirsync"),
        (MS_NOSYMFOLLOW, "nosymfollow"),
    ];
    let set = names.into_iter().filter(|(bit, _)| flags & bit != 0);
    set.map(|(_, name)| name).collect::<Vec<_>>().join(",")
}

/// A descriptor given out: a pipe's end, so that it is told from whatever takes its number once it is closed.
struct Given {
    number: i32,
    raw: RawFd,
    pipe: PathBuf,
    _other_end: PipeReader,
}

fn what_is_open(fd: RawFd) -> Option<PathBuf> {
    std::fs::read_link(format!("/proc/self/fd/{fd}")).ok()
}

struct FakeSys {
    calls: RefCell<Vec<String>>,
    /// A call whose text starts with the first fails with the second (the call is recorded).
    failures: RefCell<Vec<(String, i32)>>,
    mounted: RefCell<BTreeSet<String>>,
    given: RefCell<Vec<Given>>,
    children: RefCell<BTreeSet<i32>>,
    owner: (u32, u32),
    /// What statvfs says of any path (a superblock gone read-only)
    read_only: bool,
    next_pid: Cell<i32>,
    next_fd: Cell<i32>,
}

impl Default for FakeSys {
    /// A drive made by root on a PC: the top folder is 0:0.
    fn default() -> Self {
        Self {
            calls: RefCell::default(),
            failures: RefCell::default(),
            mounted: RefCell::default(),
            given: RefCell::default(),
            children: RefCell::default(),
            owner: (0, 0),
            read_only: false,
            next_pid: Cell::new(4242),
            next_fd: Cell::new(10),
        }
    }
}

fn error<T>(code: i32) -> io::Result<T> {
    Err(io::Error::from_raw_os_error(code))
}

impl FakeSys {
    fn owned_by(uid: u32, gid: u32) -> Self {
        Self {
            owner: (uid, gid),
            ..Self::default()
        }
    }

    fn failing(call: impl Into<String>, code: i32) -> Self {
        let sys = Self::default();
        sys.fail(call, code);
        sys
    }

    fn fail(&self, call: impl Into<String>, code: i32) {
        self.failures.borrow_mut().push((call.into(), code));
    }

    fn with_mount(self, dir: &str) -> Self {
        self.mounted.borrow_mut().insert(dir.into());
        self
    }

    /// Records the descriptors closed since the last call, the newest first.
    fn note_closed(&self) {
        let mut given = self.given.borrow_mut();
        for i in (0..given.len()).rev() {
            if what_is_open(given[i].raw).as_ref() != Some(&given[i].pipe) {
                let closed = given.remove(i);
                self.calls
                    .borrow_mut()
                    .push(format!("close {}", closed.number));
            }
        }
    }

    fn record(&self, call: String) -> io::Result<()> {
        self.note_closed();
        let failures = self.failures.borrow();
        let failure = failures.iter().find(|(start, _)| call.starts_with(start));
        self.calls.borrow_mut().push(call);
        failure.map_or(Ok(()), |(_, code)| error(*code))
    }

    fn give(&self) -> io::Result<OwnedFd> {
        let (other_end, end) = io::pipe()?;
        let number = self.next_fd.replace(self.next_fd.get() + 1);
        let raw = end.as_raw_fd();
        self.given.borrow_mut().push(Given {
            number,
            raw,
            pipe: what_is_open(raw).expect("a pipe"),
            _other_end: other_end,
        });
        Ok(end.into())
    }

    fn number(&self, fd: BorrowedFd<'_>) -> i32 {
        let given = self.given.borrow();
        let it = given.iter().find(|g| g.raw == fd.as_raw_fd());
        it.expect("a descriptor given out").number
    }

    fn calls(&self) -> Vec<String> {
        self.note_closed();
        self.calls.borrow().clone()
    }

    fn called(&self, start: &str) -> bool {
        self.calls().iter().any(|call| call.starts_with(start))
    }

    fn count(&self, call: &str) -> usize {
        self.calls().iter().filter(|c| *c == call).count()
    }

    fn mounted(&self) -> Vec<String> {
        self.mounted.borrow().iter().cloned().collect()
    }

    /// No descriptor is open and no child waits.
    #[track_caller]
    fn assert_nothing_left(&self) {
        self.note_closed();
        assert!(self.given.borrow().is_empty());
        assert!(self.children.borrow().is_empty());
    }
}

impl MountSys for FakeSys {
    fn mount(&self, source: &[u8], dir: &[u8], fs: &str, flags: u64, data: &str) -> io::Result<()> {
        let (source, dir) = (text(source), text(dir));
        let from = if source.is_empty() { "-" } else { &source };
        let data = Some(data)
            .filter(|d| !d.is_empty())
            .map(|d| format!("data={d}"));
        let mut call = format!("mount {from} {dir}");
        for word in [fs, &flag_names(flags), &data.unwrap_or_default()] {
            if !word.is_empty() {
                call += &format!(" {word}");
            }
        }
        self.record(call)?;
        let mut mounted = self.mounted.borrow_mut();
        let there = if flags & MS_MOVE != 0 {
            mounted.remove(&source)
        } else {
            flags & (MS_REMOUNT | MS_PRIVATE) == 0 || mounted.contains(&dir)
        };
        if !there {
            return error(EINVAL);
        }
        mounted.insert(dir);
        Ok(())
    }

    fn unmount(&self, dir: &[u8], detach: bool) -> io::Result<()> {
        let dir = text(dir);
        self.record(format!(
            "umount {dir}{}",
            if detach { " detach" } else { "" }
        ))?;
        if self.mounted.borrow_mut().remove(&dir) {
            Ok(())
        } else {
            error(EINVAL)
        }
    }

    fn make_dir(&self, dir: &[u8]) -> io::Result<()> {
        self.record(format!("mkdir {}", text(dir)))
    }

    fn owner_of(&self, path: &[u8]) -> io::Result<(u32, u32)> {
        let path = text(path);
        self.record(format!("owner {path}"))?;
        if self.mounted.borrow().contains(&path) {
            Ok(self.owner)
        } else {
            error(ENOENT)
        }
    }

    fn is_read_only(&self, path: &[u8]) -> io::Result<bool> {
        self.record(format!("statvfs {}", text(path)))?;
        Ok(self.read_only)
    }

    fn chown(&self, path: &[u8], uid: u32, gid: u32) -> io::Result<()> {
        self.record(format!("chown {} {uid}:{gid}", text(path)))
    }

    fn start_userns_child(&self) -> io::Result<i32> {
        self.record("userns".into())?;
        let pid = self.next_pid.replace(self.next_pid.get() + 1);
        self.children.borrow_mut().insert(pid);
        Ok(pid)
    }

    fn end_userns_child(&self, pid: i32) {
        let _ = self.record(format!("end {pid}"));
        self.children.borrow_mut().remove(&pid);
    }

    fn write_file(&self, path: &str, text: &str) -> io::Result<()> {
        self.record(format!("write {path} {text}"))
    }

    fn open_read(&self, path: &str) -> io::Result<OwnedFd> {
        self.record(format!("open {path}"))?;
        self.give()
    }

    fn open_tree(&self, path: &[u8]) -> io::Result<OwnedFd> {
        let path = text(path);
        self.record(format!("open_tree {path}"))?;
        if !self.mounted.borrow().contains(&path) {
            return error(EINVAL);
        }
        self.give()
    }

    fn set_idmap(
        &self,
        tree: BorrowedFd<'_>,
        userns: BorrowedFd<'_>,
        flags: u64,
    ) -> io::Result<()> {
        let (tree, userns) = (self.number(tree), self.number(userns));
        self.record(format!("setattr {tree} {userns} {}", flag_names(flags)))
    }

    fn move_mount(&self, tree: BorrowedFd<'_>, dir: &[u8]) -> io::Result<()> {
        let dir = text(dir);
        self.record(format!("move_mount {} {dir}", self.number(tree)))?;
        self.mounted.borrow_mut().insert(dir);
        Ok(())
    }
}

/// The calls until the staged drive's owner is known, and then these.
fn staged_and(more: &[String]) -> Vec<String> {
    let staged = [
        format!("mkdir {STAGE}"),
        format!("mount /dev/sda1 {STAGE} ext4 nosuid,nodev,noexec,noatime,nosymfollow"),
        format!("owner {STAGE}"),
        format!("statvfs {STAGE}"),
    ];
    [&staged[..], more].concat()
}

fn mount_with(sys: &FakeSys, options: &str) -> Result<NanoMount, String> {
    let (stage, dir) = (STAGE.as_bytes(), DIR.as_bytes());
    mount_ext_for_nano(sys, stage, b"/dev/sda1", dir, FsType::Ext4, options)
}

fn mount(sys: &FakeSys) -> Result<NanoMount, String> {
    mount_with(sys, OPTIONS)
}

/// How the drive was mounted.
#[track_caller]
fn access(result: Result<NanoMount, String>) -> NanoAccess {
    result.expect("a mount").access
}

fn take_with(sys: &FakeSys, options: &str) -> Result<(), NotTaken> {
    let (stage, dir) = (STAGE.as_bytes(), DIR.as_bytes());
    take_ext_ownership(sys, stage, b"/dev/sda1", dir, FsType::Ext4, options)
}

#[test]
fn a_drive_whose_top_folder_is_nanos_is_moved_as_it_is() {
    let sys = FakeSys::owned_by(1000, 100);
    let want = NanoMount {
        access: NanoAccess::Owned,
        owner_uid: 1000,
        owner_gid: 100,
    };
    assert_eq!(mount(&sys), Ok(want));
    let moved = format!("mount {STAGE} {DIR} move");
    assert_eq!(sys.calls(), staged_and(&[moved]));
    assert_eq!(sys.mounted(), [DIR]);
}

#[test]
fn a_pc_drive_gets_an_idmapped_mount_of_its_owner_to_nano() {
    let sys = FakeSys::default();
    assert_eq!(access(mount(&sys)), NanoAccess::Idmapped);
    let mapped = [
        "userns".into(),
        "write /proc/4242/setgroups deny".into(),
        "write /proc/4242/uid_map 0 1000 1\n".into(),
        "write /proc/4242/gid_map 0 1000 1\n".into(),
        "open /proc/4242/ns/user".into(),
        "end 4242".into(),
        format!("open_tree {STAGE}"),
        "setattr 11 10 nosuid,nodev,noexec".into(),
        format!("move_mount 11 {DIR}"),
        "close 11".into(),
        "close 10".into(),
        format!("umount {STAGE} detach"),
    ];
    assert_eq!(sys.calls(), staged_and(&mapped));
    assert_eq!(sys.mounted(), [DIR]);
    sys.assert_nothing_left();
}

#[test]
fn the_owners_own_uid_and_gid_are_mapped() {
    let sys = FakeSys::owned_by(1001, 100);
    assert_eq!(access(mount(&sys)), NanoAccess::Idmapped);
    assert_eq!(sys.count("write /proc/4242/uid_map 1001 1000 1\n"), 1);
    assert_eq!(sys.count("write /proc/4242/gid_map 100 1000 1\n"), 1);
}

/// With "0 1000 1" a uid-1000 process writes root-owned files; setuid ones must stay inert.
#[test]
fn every_mount_is_nosuid_and_nodev_whatever_the_options_say() {
    let first = |flags: &str| format!("mount /dev/sda1 {STAGE} ext4 {flags}");
    let sys = FakeSys::default(); // idmapped
    assert_eq!(access(mount_with(&sys, "noatime")), NanoAccess::Idmapped);
    assert_eq!(sys.count(&first("nosuid,nodev,noatime")), 1);
    assert_eq!(sys.count("setattr 11 10 nosuid,nodev"), 1);

    // The read-only fallback: a bind remount sets every per-mount flag anew.
    let sys = FakeSys::failing("setattr", EINVAL);
    let read_only = access(mount_with(&sys, ""));
    assert!(matches!(read_only, NanoAccess::ReadOnly(_)));
    let remount = format!("mount - {STAGE} bind,remount,ro,nosuid,nodev");
    assert_eq!(sys.count(&remount), 1);

    let sys = FakeSys::owned_by(1000, 0); // owned: the staging mount itself moves
    mount_with(&sys, "").expect("a mount");
    assert_eq!(sys.count(&first("nosuid,nodev")), 1);

    let sys = FakeSys::default().with_mount(DIR); // taking the top folder
    assert_eq!(take_with(&sys, "ro,noatime"), Ok(()));
    assert_eq!(sys.count(&first("nosuid,nodev,noatime")), 1);

    let sys = Rc::new(FakeSys::default()); // the plain mount of every other drive
    let m = SyscallMounter::new("/st", sys.clone());
    let mounted = m.mount(b"/dev/sdc1", b"/storage/C", FsType::Vfat, "utf8,noatime");
    assert_eq!(mounted, Ok(()));
    assert_eq!(
        sys.calls(),
        ["mount /dev/sdc1 /storage/C vfat nosuid,nodev,noatime data=utf8"]
    );
    assert_eq!(m.unmount(b"/storage/C", true), Ok(()));
    let last = sys.calls().pop();
    assert_eq!(last.as_deref(), Some("umount /storage/C detach"));
}

#[test]
fn a_superblock_gone_read_only_is_a_filesystem_error_not_a_decision() {
    let gone = |owner| FakeSys {
        owner,
        read_only: true,
        ..FakeSys::default()
    };
    let sys = gone((0, 0)); // ext4 found errors while mounting (errors=remount-ro)
    assert_eq!(access(mount(&sys)), NanoAccess::FsError);
    let moved = format!("mount {STAGE} {DIR} move");
    assert_eq!(sys.calls(), staged_and(&[moved]));
    assert!(!sys.called("userns"));
    assert_eq!(sys.mounted(), [DIR]);

    // The same on a drive whose top folder is nano's: still an error, not "owned".
    assert_eq!(access(mount(&gone((1000, 0)))), NanoAccess::FsError);

    // Read-only because the options asked for it: no error, the usual steps.
    let asked = mount_with(&gone((0, 0)), &format!("ro,{OPTIONS}"));
    assert_eq!(access(asked), NanoAccess::Idmapped);

    // statvfs fails: taken as writable.
    let unknown = FakeSys::failing("statvfs", EIO);
    assert_eq!(access(mount(&unknown)), NanoAccess::Idmapped);

    let stuck = gone((0, 0)); // and it cannot be moved: nothing is left mounted
    stuck.fail(format!("mount {STAGE} {DIR}"), EBUSY);
    assert!(mount(&stuck).is_err());
    assert!(stuck.mounted().is_empty());
}

#[test]
fn any_failed_step_falls_back_to_read_only() {
    for (call, code, why) in [
        ("userns", EPERM, "unshare(CLONE_NEWUSER): "),
        (
            "write /proc/4242/setgroups",
            EACCES,
            "/proc/4242/setgroups: ",
        ),
        ("write /proc/4242/uid_map", EPERM, "/proc/4242/uid_map: "),
        ("write /proc/4242/gid_map", EPERM, "/proc/4242/gid_map: "),
        ("open /proc/4242/ns/user", ENOENT, "/proc/4242/ns/user: "),
        ("open_tree", ENOSYS, "open_tree: "),
        ("setattr", EINVAL, "mount_setattr(MOUNT_ATTR_IDMAP): "),
        ("move_mount", EPERM, "move_mount: "),
    ] {
        let sys = FakeSys::failing(call, code);
        let want = NanoAccess::ReadOnly(why.to_owned() + &strerror(code));
        assert_eq!(access(mount(&sys)), want, "{call}");
        let calls = sys.calls();
        let last_two = [
            format!("mount - {STAGE} bind,remount,ro,nosuid,nodev,noexec,noatime,nosymfollow"),
            format!("mount {STAGE} {DIR} move"),
        ];
        assert_eq!(calls[calls.len() - 2..], last_two, "{call}");
        assert_eq!(sys.mounted(), [DIR], "{call}");
        sys.assert_nothing_left();
        // The child is ended whenever it was started.
        assert_eq!(sys.called("end "), call != "userns", "{call}");
    }
}

#[test]
fn nothing_is_left_mounted_when_the_drive_cannot_be_mounted() {
    let sys = FakeSys::failing("mount /dev/sda1", EINVAL);
    assert_eq!(mount(&sys), Err(strerror(EINVAL)));
    assert!(sys.mounted().is_empty());
    assert!(!sys.called("owner"));

    let sys = FakeSys::failing("owner", EIO);
    let why = mount(&sys).expect_err("no owner");
    assert!(why.contains("owner"), "{why}");
    assert!(sys.mounted().is_empty());

    // No idmapped mount, and the read-only remount fails too.
    let sys = FakeSys::failing("setattr", EINVAL);
    sys.fail(format!("mount - {STAGE}"), EPERM);
    let why = mount(&sys).expect_err("no mount");
    assert!(why.contains("no idmapped mount"), "{why}");
    assert!(sys.mounted().is_empty());
    sys.assert_nothing_left();

    let sys = FakeSys::owned_by(1000, 0);
    sys.fail(format!("mount {STAGE} {DIR}"), EBUSY);
    assert!(mount(&sys).is_err());
    assert!(sys.mounted().is_empty());
}

#[test]
fn the_user_namespace_child_is_ended_on_every_path() {
    let last = |sys: &FakeSys| sys.calls().pop();
    let sys = FakeSys::failing("write /proc/4242/gid_map", EPERM);
    let why = nano_userns(&sys, 0, 0).expect_err("no namespace");
    assert_eq!(why, format!("/proc/4242/gid_map: {}", strerror(EPERM)));
    assert_eq!(last(&sys).as_deref(), Some("end 4242"));
    assert!(!sys.called("open "));

    let sys = FakeSys::default();
    let namespace = nano_userns(&sys, 1001, 1002).expect("a namespace");
    assert_eq!(last(&sys).as_deref(), Some("end 4242")); // the namespace outlives the child
    assert!(sys.children.borrow().is_empty());
    drop(namespace);
    sys.assert_nothing_left();
}

#[test]
fn taking_the_top_folder_chowns_only_it_and_remounts_writable() {
    let sys = FakeSys::default().with_mount(DIR); // the read-only mount
    // A stray "ro" in the options is dropped: the new mount is the writable one.
    assert_eq!(take_with(&sys, &format!("ro,{OPTIONS}")), Ok(()));
    let want = [
        format!("mkdir {STAGE}"),
        format!("mount /dev/sda1 {STAGE} ext4 nosuid,nodev,noexec,noatime,nosymfollow"),
        format!("chown {STAGE} 1000:1000"),
        format!("umount {DIR} detach"),
        format!("mount {STAGE} {DIR} move"),
    ];
    assert_eq!(sys.calls(), want);
    assert_eq!(sys.mounted(), [DIR]);
}

#[test]
fn taking_the_top_folder_fails() {
    let failing = |call: String, code| {
        let sys = FakeSys::failing(call, code).with_mount(DIR);
        let not = take_with(&sys, OPTIONS).expect_err("a failure");
        (sys, not)
    };
    // The drive was pulled while the question was on the screen.
    let (sys, not) = failing("mount /dev/sda1".into(), ENXIO);
    assert!(not.still_mounted); // so the removal still detaches it
    assert_eq!(sys.mounted(), [DIR]);
    assert!(!sys.called("chown"));

    let (sys, not) = failing("chown".into(), EROFS);
    assert!(not.still_mounted);
    let why = format!("chown of the top folder: {}", strerror(EROFS));
    assert_eq!(not.why, why);
    assert_eq!(sys.mounted(), [DIR]); // still the read-only one
    assert!(!sys.called(&format!("umount {DIR}")));

    let (sys, not) = failing(format!("mount {STAGE} {DIR}"), EBUSY);
    assert!(!not.still_mounted);
    assert!(sys.mounted().is_empty());
}

#[test]
fn the_stage_is_a_private_bind_of_itself() {
    let sys = FakeSys::default();
    assert_eq!(prepare_stage(&sys, b"/st"), Ok(()));
    let want = [
        "mkdir /st",
        "umount /st detach",
        "mount /st /st bind",
        "mount - /st private",
    ];
    assert_eq!(sys.calls(), want);
    assert_eq!(sys.mounted(), ["/st"]);
    // A respawned session detaches its predecessor's bind first.
    sys.calls.borrow_mut().clear();
    assert_eq!(prepare_stage(&sys, b"/st"), Ok(()));
    assert_eq!(sys.count("umount /st detach"), 2);
    assert_eq!(sys.mounted(), ["/st"]);

    // A bind that cannot be made private is detached again: shared, it would pass on what is staged.
    let bad = FakeSys::failing("mount - /st private", EPERM);
    let why = prepare_stage(&bad, b"/st").expect_err("a failure");
    assert!(why.contains("private mount"), "{why}");
    let last = bad.calls().pop();
    assert_eq!(last.as_deref(), Some("umount /st detach"));
    assert!(bad.mounted().is_empty());

    let no_bind = FakeSys::failing("mount /st /st bind", EPERM);
    let why = prepare_stage(&no_bind, b"/st").expect_err("a failure");
    assert!(why.contains("cannot bind"), "{why}");
    assert!(!no_bind.called("mount - /st private"));
    assert!(no_bind.mounted().is_empty());
}

fn for_nano(m: &SyscallMounter, dev: &str, dir: &str) -> Result<NanoMount, String> {
    let (dev, dir) = (dev.as_bytes(), dir.as_bytes());
    m.mount_for_nano(dev, dir, FsType::Ext4, OPTIONS)
}

#[test]
fn the_syscall_mounter_stages_only_when_prepared_before_nano() {
    // Not prepared: refused, and the stage is not made now (its bind would reach Nano).
    let sys = Rc::new(FakeSys::default());
    let m = SyscallMounter::new("/st", sys.clone());
    let why = for_nano(&m, "/dev/sda1", "/storage/A").expect_err("a refusal");
    assert!(why.contains("not prepared"), "{why}");
    let not = m.take_ownership(b"/dev/sda1", b"/storage/A", FsType::Ext4, OPTIONS);
    assert!(not.expect_err("a refusal").still_mounted);
    assert!(sys.calls().is_empty());
    drop(m);
    assert!(sys.calls().is_empty()); // nothing to detach either

    let sys = Rc::new(FakeSys::failing("mount - /st private", EPERM));
    let m = SyscallMounter::new("/st", sys.clone());
    let why = m.prepare_for_nano().expect_err("a failure");
    assert!(why.contains("private mount"), "{why}");
    sys.failures.borrow_mut().clear();
    sys.calls.borrow_mut().clear();
    assert!(m.prepare_for_nano().is_err()); // tried once only
    let why = for_nano(&m, "/dev/sda1", "/storage/A").expect_err("a refusal");
    assert!(why.contains("private mount"), "{why}");
    drop(m);
    assert!(sys.calls().is_empty());
}

#[test]
fn the_syscall_mounter_stages_once_and_per_device() {
    let sys = Rc::new(FakeSys::default());
    let m = SyscallMounter::new("/st", sys.clone());
    assert_eq!(m.prepare_for_nano(), Ok(()));
    assert_eq!(m.prepare_for_nano(), Ok(())); // once
    let first = for_nano(&m, "/dev/sda1", "/storage/A");
    assert_eq!(access(first), NanoAccess::Idmapped);
    let next = ["mount - /st private", "mkdir /st/sda1"];
    assert_eq!(sys.calls()[3..5], next);
    sys.fail("setattr", EINVAL);
    let second = access(for_nano(&m, "/dev/sdb1", "/storage/B"));
    assert!(matches!(second, NanoAccess::ReadOnly(_)));
    assert_eq!(sys.count("mount /st /st bind"), 1);
    assert!(sys.called("mkdir /st/sdb1"));
    let taken = m.take_ownership(b"/dev/sdb1", b"/storage/B", FsType::Ext4, OPTIONS);
    assert_eq!(taken, Ok(()));
    assert_eq!(sys.count("chown /st/sdb1 1000:1000"), 1);
    assert_eq!(sys.mounted(), ["/st", "/storage/A", "/storage/B"]);
    // The session ends: the stage's bind is detached (the detach reaches Nano's copy too).
    drop(m);
    let last = sys.calls().pop();
    assert_eq!(last.as_deref(), Some("umount /st detach"));
}

#[test]
fn access_names() {
    assert_eq!(NanoAccess::Owned.name(), "owned");
    assert_eq!(NanoAccess::Idmapped.name(), "idmapped");
    assert_eq!(NanoAccess::ReadOnly(String::new()).name(), "read-only");
    assert_eq!(NanoAccess::FsError.name(), "filesystem-error");
}
