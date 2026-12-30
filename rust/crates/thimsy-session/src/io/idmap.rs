// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! ext2/3/4 drives for a non-root Nano (OA-27, OA-29, OA-34). A drive made on a PC carries the PC user's uids, so Nano
//! (uid and gid 1000, `nano`) could not write it. The session mounts such a drive in steps:
//!
//!   0. once, before Nano starts ([`prepare_stage`], through io/mounter.rs): the stage directory becomes a private bind
//!      of itself. That bind is the one mount here that propagates (everything under the shared / does), so it is made
//!      while no namespace of Nano's exists to receive a copy, after detaching an earlier session's (the detach
//!      propagates too);
//!   1. the drive at a staging point under it, <stage>/<dev>, with the drive's usual options; nothing mounted there
//!      reaches Nano's namespace;
//!   2. reads the owner of the drive's top folder. A superblock that is read-only although the mount asked for writable
//!      (ext4 found errors while mounting, errors=remount-ro): the staging mount is moved to /storage/<id> as it is
//!      ([`NanoAccess::FsError`]). Owned by 1000 already: moved as it is ([`NanoAccess::Owned`]);
//!   3. else an idmapped mount (kernel 5.12 and later; ext4 has FS_ALLOW_IDMAP): a user namespace whose only mapping is
//!      the owner's uid and gid to 1000 (a child unshares its user namespace and waits while the session writes
//!      /proc/<pid>/setgroups "deny", uid_map and gid_map, then opens /proc/<pid>/ns/user), open_tree(OPEN_TREE_CLONE)
//!      of the staging mount, mount_setattr(MOUNT_ATTR_IDMAP) with that namespace, move_mount to /storage/<id>; the
//!      child and the staging mount are then cleaned up. The drive's files then look owned by `nano`, and what Nano
//!      creates is written as the owner's uid, so the PC sees nothing changed ([`NanoAccess::Idmapped`]);
//!   4. when any step of 3 fails (EINVAL, EPERM, ENOSYS or anything else), OA-29's fallback: the staging mount is made
//!      read-only (for this mount only, the superblock stays writable) and moved to /storage/<id>; the drive needs an
//!      ownership decision ([`NanoAccess::ReadOnly`]). If the user agrees, [`take_ext_ownership`] chowns the drive's
//!      top folder (only that folder) to 1000 and mounts the drive again writable.
//!
//! Every mount made here carries nosuid and nodev ([`DRIVE_FLAGS`]), whatever the options say: with the mapping "0 1000
//! 1" a uid-1000 process creates files stored as root on the drive, setuid ones included, and a device node on it must
//! stay inert (W8-IDMAP-13).
//!
//! Every system call goes through [`MountSys`], so the sequences are tested with a fake.

use std::cell::RefCell;
use std::collections::BTreeMap;
use std::fs::{self, File, OpenOptions};
use std::io::{self, PipeWriter, Write};
use std::os::fd::{AsFd, BorrowedFd, OwnedFd};
use std::os::unix::fs::MetadataExt;

use thimsy_base::sys::{EIO, code, strerror};
use thimsy_base::users::{GID_NANO, UID_NANO};
use thimsy_base::{atomic_file, path, show};

use super::mounter::split_mount_options;
use super::sys::{self, *};
use crate::core::volume_policy::{FsType, NotTaken, parse_mount_info, superblock_read_only_at};

/// The flags every drive mount carries, whatever its options say (W8-IDMAP-13).
pub const DRIVE_FLAGS: u64 = MS_NOSUID | MS_NODEV;

/// The session's private staging point (step 0), in a run folder only root can write. Others may look into the folder;
/// what is staged there reaches neither Nano's namespace nor a launch's.
pub const PRIVATE_STAGE_DIR: &str = "/run/thimsy/session/stage";

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum NanoAccess {
    /// The top folder belongs to 1000: mounted as it is
    Owned,
    /// The owner's uid and gid show as 1000 through an idmapped mount
    Idmapped,
    /// No idmapped mount, and why: read-only until the user lets Thimsy take the top folder
    ReadOnly(String),
    /// The superblock is read-only (ext4 found errors): read-only, nothing to decide
    FsError,
}

impl NanoAccess {
    pub fn name(&self) -> &'static str {
        match self {
            Self::Owned => "owned",
            Self::Idmapped => "idmapped",
            Self::ReadOnly(_) => "read-only",
            Self::FsError => "filesystem-error",
        }
    }
}

/// How a drive was mounted for Nano.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct NanoMount {
    pub access: NanoAccess,
    /// Of the drive's top folder, as read in step 2
    pub owner_uid: u32,
    pub owner_gid: u32,
}

/// The system calls of the sequences.
pub trait MountSys {
    /// mount(2); an empty source, filesystem or data is passed as NULL.
    fn mount(&self, source: &[u8], dir: &[u8], fs: &str, flags: u64, data: &str) -> io::Result<()>;
    /// umount2(2); `detach`: MNT_DETACH.
    fn unmount(&self, dir: &[u8], detach: bool) -> io::Result<()>;
    /// mkdir -p.
    fn make_dir(&self, dir: &[u8]) -> io::Result<()>;
    /// The uid and the gid.
    fn owner_of(&self, path: &[u8]) -> io::Result<(u32, u32)>;
    /// Whether the mount at the path is read-only: statvfs's ST_RDONLY (the mount's own flag or its superblock's), or
    /// that ext4 stopped writing after an error (volume_policy's superblock_takes_no_writes).
    fn is_read_only(&self, path: &[u8]) -> io::Result<bool>;
    fn chown(&self, path: &[u8], uid: u32, gid: u32) -> io::Result<()>;
    /// The pid of a child process that has unshared its user namespace (CLONE_NEWUSER) and waits for
    /// [`Self::end_userns_child`]. When the namespace was refused, the child is gone.
    fn start_userns_child(&self) -> io::Result<i32>;
    /// Lets the child exit, and reaps it.
    fn end_userns_child(&self, pid: i32);
    /// Writes text to an existing file (a /proc map file) in one write.
    fn write_file(&self, path: &str, text: &str) -> io::Result<()>;
    fn open_read(&self, path: &str) -> io::Result<OwnedFd>;
    /// open_tree(OPEN_TREE_CLONE): a detached copy of the mount, which goes with its last descriptor.
    fn open_tree(&self, path: &[u8]) -> io::Result<OwnedFd>;
    /// mount_setattr(MOUNT_ATTR_IDMAP) with the namespace, setting with it those of MS_NOSUID, MS_NODEV and MS_NOEXEC
    /// that are in `flags` (MOUNT_ATTR_NOSUID and so on).
    fn set_idmap(&self, tree: BorrowedFd<'_>, userns: BorrowedFd<'_>, flags: u64)
    -> io::Result<()>;
    /// move_mount: attaches the detached mount at the folder.
    fn move_mount(&self, tree: BorrowedFd<'_>, dir: &[u8]) -> io::Result<()>;
}

/// The kernel's. The children that still wait when it goes are ended.
#[derive(Default)]
pub struct RealMountSys {
    /// A waiting child, and the session's end of its pipe
    waiting: RefCell<BTreeMap<i32, PipeWriter>>,
}

impl Drop for RealMountSys {
    fn drop(&mut self) {
        for (pid, hold) in std::mem::take(self.waiting.get_mut()) {
            sys::end_waiting_child(pid, hold);
        }
    }
}

impl MountSys for RealMountSys {
    fn mount(&self, source: &[u8], dir: &[u8], fs: &str, flags: u64, data: &str) -> io::Result<()> {
        sys::mount_at(source, dir, fs, flags, data)
    }

    fn unmount(&self, dir: &[u8], detach: bool) -> io::Result<()> {
        sys::unmount(dir, detach)
    }

    fn make_dir(&self, dir: &[u8]) -> io::Result<()> {
        atomic_file::make_dirs(dir, 0o755)
    }

    fn owner_of(&self, name: &[u8]) -> io::Result<(u32, u32)> {
        let about = fs::metadata(path(name))?;
        Ok((about.uid(), about.gid()))
    }

    fn is_read_only(&self, name: &[u8]) -> io::Result<bool> {
        if sys::is_read_only(name)? {
            return Ok(true);
        }
        // Newer kernels' ext4 says it only in the superblock's options.
        let mounts = atomic_file::read(b"/proc/self/mountinfo").unwrap_or_default();
        Ok(superblock_read_only_at(&parse_mount_info(&mounts), name))
    }

    fn chown(&self, name: &[u8], uid: u32, gid: u32) -> io::Result<()> {
        std::os::unix::fs::chown(path(name), Some(uid), Some(gid))
    }

    fn start_userns_child(&self) -> io::Result<i32> {
        let (pid, hold) = sys::child_in_own_userns()?;
        self.waiting.borrow_mut().insert(pid, hold);
        Ok(pid)
    }

    fn end_userns_child(&self, pid: i32) {
        if let Some(hold) = self.waiting.borrow_mut().remove(&pid) {
            sys::end_waiting_child(pid, hold);
        }
    }

    fn write_file(&self, name: &str, text: &str) -> io::Result<()> {
        let mut file = OpenOptions::new().write(true).open(name)?;
        if file.write(text.as_bytes())? == text.len() {
            Ok(())
        } else {
            Err(io::Error::from_raw_os_error(EIO))
        }
    }

    fn open_read(&self, name: &str) -> io::Result<OwnedFd> {
        File::open(name).map(OwnedFd::from)
    }

    fn open_tree(&self, name: &[u8]) -> io::Result<OwnedFd> {
        sys::copy_of_mount(name)
    }

    fn set_idmap(
        &self,
        tree: BorrowedFd<'_>,
        userns: BorrowedFd<'_>,
        flags: u64,
    ) -> io::Result<()> {
        let also = [
            (MS_NOSUID, MOUNT_ATTR_NOSUID),
            (MS_NODEV, MOUNT_ATTR_NODEV),
            (MS_NOEXEC, MOUNT_ATTR_NOEXEC),
        ];
        let also = also.into_iter().filter(|(flag, _)| flags & flag != 0);
        sys::map_owners(tree, userns, also.map(|(_, attribute)| attribute).sum())
    }

    fn move_mount(&self, tree: BorrowedFd<'_>, dir: &[u8]) -> io::Result<()> {
        sys::attach_mount(tree, dir)
    }
}

fn why(e: &io::Error) -> String {
    strerror(code(e))
}

/// Step 0: makes the stage a private mount (a bind of itself, after detaching whatever an earlier session left there),
/// so mounts under it never propagate. The bind itself does propagate, so this runs before Nano's namespace exists. On
/// an error the bind is detached again.
pub fn prepare_stage(sys: &dyn MountSys, stage_root: &[u8]) -> Result<(), String> {
    let name = show(stage_root);
    sys.make_dir(stage_root)
        .map_err(|e| format!("cannot make {name}: {}", why(&e)))?;
    // An earlier session's bind, and anything it left staged under it (a few at most).
    for _ in 0..8 {
        if sys.unmount(stage_root, true).is_err() {
            break;
        }
    }
    sys.mount(stage_root, stage_root, "", MS_BIND, "")
        .map_err(|e| format!("cannot bind {name} to itself: {}", why(&e)))?;
    sys.mount(b"", stage_root, "", MS_PRIVATE, "").map_err(|e| {
        // A shared bind would pass on what is staged under it.
        let _ = sys.unmount(stage_root, true);
        format!("cannot make {name} a private mount: {}", why(&e))
    })
}

/// A user namespace with these two map files' whole text (step 3; a launch's views, core/launch_views.rs), as an open
/// /proc/<pid>/ns/user. The child it is made with is gone when this returns. An error names the step.
pub fn idmap_userns(sys: &dyn MountSys, uid_map: &str, gid_map: &str) -> Result<OwnedFd, String> {
    let pid = sys
        .start_userns_child()
        .map_err(|e| format!("unshare(CLONE_NEWUSER): {}", why(&e)))?;
    let make = || {
        let at = |name: &str| format!("/proc/{pid}/{name}");
        let failed = |step: &str, e: io::Error| format!("{step}: {}", why(&e));
        // setgroups first: gid_map needs it denied for an unprivileged writer, and it costs nothing here.
        for (name, text) in [
            ("setgroups", "deny"),
            ("uid_map", uid_map),
            ("gid_map", gid_map),
        ] {
            let step = at(name);
            sys.write_file(&step, text).map_err(|e| failed(&step, e))?;
        }
        let step = at("ns/user");
        sys.open_read(&step).map_err(|e| failed(&step, e))
    };
    let namespace = make();
    sys.end_userns_child(pid); // the namespace lives on in the descriptor
    namespace
}

/// The user namespace that shows one uid and one gid as nano's.
pub fn nano_userns(sys: &dyn MountSys, uid: u32, gid: u32) -> Result<OwnedFd, String> {
    let (to_uid, to_gid) = (UID_NANO, GID_NANO);
    idmap_userns(
        sys,
        &format!("{uid} {to_uid} 1\n"),
        &format!("{gid} {to_gid} 1\n"),
    )
}

/// Step 3: the idmapped copy of the staging mount, attached at the folder. An error names the step.
fn idmap_onto(
    sys: &dyn MountSys,
    stage: &[u8],
    dir: &[u8],
    (uid, gid): (u32, u32),
    flags: u64,
) -> Result<(), String> {
    // Set again with the mapping. The copy inherits them from the staging mount; setting them in the same call keeps
    // nosuid and nodev certain.
    const AGAIN: u64 = MS_NOSUID | MS_NODEV | MS_NOEXEC;
    let failed = |step: &'static str| move |e: io::Error| format!("{step}: {}", why(&e));
    let namespace = nano_userns(sys, uid, gid)?;
    let tree = sys.open_tree(stage).map_err(failed("open_tree"))?;
    sys.set_idmap(tree.as_fd(), namespace.as_fd(), flags & AGAIN)
        .map_err(failed("mount_setattr(MOUNT_ATTR_IDMAP)"))?;
    sys.move_mount(tree.as_fd(), dir)
        .map_err(failed("move_mount"))
}

/// Steps 1 to 4: the device at `stage`, then at `dir`. `options`: mount(8) style (volume_policy's). An error when the
/// drive could not be mounted at `dir` at all; nothing is then left mounted.
pub fn mount_ext_for_nano(
    sys: &dyn MountSys,
    stage: &[u8],
    dev: &[u8],
    dir: &[u8],
    fs: FsType,
    options: &str,
) -> Result<NanoMount, String> {
    /// The flags a MS_REMOUNT | MS_BIND sets on one mount (the rest belong to the superblock).
    const PER_MOUNT: u64 = MS_NOSUID
        | MS_NODEV
        | MS_NOEXEC
        | MS_NOATIME
        | MS_NODIRATIME
        | MS_RELATIME
        | MS_NOSYMFOLLOW;

    let (flags, data) = split_mount_options(options);
    let flags = flags | DRIVE_FLAGS;
    sys.make_dir(stage)
        .map_err(|e| format!("cannot make {}: {}", show(stage), why(&e)))?;
    sys.mount(dev, stage, fs.name(), flags, &data)
        .map_err(|e| why(&e))?;
    let undone = |why: String| {
        let _ = sys.unmount(stage, true);
        why
    };
    let owner @ (owner_uid, owner_gid) = sys
        .owner_of(stage)
        .map_err(|e| undone(format!("cannot read the top folder's owner: {}", why(&e))))?;
    let mounted = |access| NanoMount {
        access,
        owner_uid,
        owner_gid,
    };
    // Asked for writable but read-only: the superblock is (ext4 found errors). Unknown counts as writable.
    let read_only = sys.is_read_only(stage).unwrap_or(false);
    let fs_error = read_only && flags & MS_RDONLY == 0;
    if fs_error || owner_uid == UID_NANO {
        sys.mount(stage, dir, "", MS_MOVE, "")
            .map_err(|e| undone(format!("moving the mount to {}: {}", show(dir), why(&e))))?;
        return Ok(mounted(if fs_error {
            NanoAccess::FsError
        } else {
            NanoAccess::Owned
        }));
    }
    let Err(not_mapped) = idmap_onto(sys, stage, dir, owner, flags) else {
        let _ = sys.unmount(stage, true); // the superblock stays mounted through the copy at dir
        return Ok(mounted(NanoAccess::Idmapped));
    };
    // OA-29's fallback: read-only for Nano (this mount only) until the user decides.
    let read_only = MS_REMOUNT | MS_BIND | MS_RDONLY | (flags & PER_MOUNT);
    sys.mount(b"", stage, "", read_only, "")
        .and_then(|()| sys.mount(stage, dir, "", MS_MOVE, ""))
        .map_err(|e| {
            undone(format!(
                "no idmapped mount ({not_mapped}) and no read-only one: {}",
                why(&e)
            ))
        })?;
    Ok(mounted(NanoAccess::ReadOnly(not_mapped)))
}

/// After [`NanoAccess::ReadOnly`]: mounts the device again (writable) at `stage`, chowns its top folder to nano,
/// detaches the read-only mount at `dir` and moves the new one there.
pub fn take_ext_ownership(
    sys: &dyn MountSys,
    stage: &[u8],
    dev: &[u8],
    dir: &[u8],
    fs: FsType,
    options: &str,
) -> Result<(), NotTaken> {
    let failed = |still_mounted, what: &str, e: &io::Error| NotTaken {
        why: format!("{what}: {}", why(e)),
        still_mounted,
        fs_error: false,
    };
    let (flags, data) = split_mount_options(options);
    let flags = flags & !MS_RDONLY | DRIVE_FLAGS;
    sys.make_dir(stage)
        .map_err(|e| failed(true, &format!("cannot make {}", show(stage)), &e))?;
    // The same superblock again (it is writable; only the mount at dir is read-only).
    sys.mount(dev, stage, fs.name(), flags, &data)
        .map_err(|e| failed(true, "writable mount", &e))?;
    let undone = |still_mounted, what: &str, e: &io::Error| {
        let _ = sys.unmount(stage, true);
        failed(still_mounted, what, e)
    };
    sys.chown(stage, UID_NANO, GID_NANO)
        .map_err(|e| undone(true, "chown of the top folder", &e))?;
    // A per-mount flag does not propagate, so Nano's namespace gets the writable mount as a new one: the read-only
    // mount is detached (files open on it stay usable) and the new one moved in.
    sys.unmount(dir, true)
        .map_err(|e| undone(true, "detaching the read-only mount", &e))?;
    sys.mount(stage, dir, "", MS_MOVE, "")
        .map_err(|e| undone(false, &format!("moving the mount to {}", show(dir)), &e))
}
