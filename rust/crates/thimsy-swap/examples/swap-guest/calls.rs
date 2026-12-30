// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The guest's calls into the kernel. For the test in the virtual machine alone.

use std::ffi::{CString, c_char, c_int, c_long, c_ulong, c_void};
use std::fs::{File, OpenOptions};
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::OpenOptionsExt;
use std::path::Path;

use thimsy_base::sys::{O_CLOEXEC, O_DIRECTORY, O_NOFOLLOW, O_PATH, c_string, code, errno};

pub const MNT_DETACH: c_int = 2;
pub const UMOUNT_NOFOLLOW: c_int = 8;

const CLONE_NEWNS: c_int = 0x2_0000;
const CLONE_NEWUSER: c_int = 0x1000_0000;
const MS_BIND: c_ulong = 0x1000;
const MS_REC: c_ulong = 0x4000;
const MS_SLAVE: c_ulong = 0x8_0000;

const SYS_OPEN_TREE: c_long = 428;
const SYS_MOVE_MOUNT: c_long = 429;
const SYS_MOUNT_SETATTR: c_long = 442;
const OPEN_TREE_CLONE: c_int = 1;
const AT_EMPTY_PATH: c_int = 0x1000;
const AT_RECURSIVE: c_int = 0x8000;
const MOVE_MOUNT_BOTH_EMPTY_PATHS: c_long = 0x4 | 0x40;
const MOUNT_ATTR_NOSUID_NODEV_NOEXEC: u64 = 2 | 4 | 8;
const MOUNT_ATTR_NOSYMFOLLOW: u64 = 0x20_0000;

const FAT_IOCTL_GET_ATTRIBUTES: c_ulong = 0x8004_7210;

/// linux/mount.h: struct mount_attr.
#[repr(C)]
struct MountAttr {
    set: u64,
    clear: u64,
    propagation: u64,
    user_namespace: u64,
}

unsafe extern "C" {
    fn ioctl(fd: c_int, request: c_ulong, ...) -> c_int;
    fn mlockall(flags: c_int) -> c_int;
    fn mount(
        source: *const c_char,
        target: *const c_char,
        kind: *const c_char,
        flags: c_ulong,
        data: *const c_void,
    ) -> c_int;
    fn syscall(number: c_long, ...) -> c_long;
    fn umount2(path: *const c_char, flags: c_int) -> c_int;
    fn unshare(flags: c_int) -> c_int;
}

fn done(result: impl Into<i64>) -> Result<i64, i32> {
    let result = result.into();
    if result < 0 { Err(errno()) } else { Ok(result) }
}

fn c_path(path: &Path) -> Result<CString, i32> {
    c_string(path.as_os_str().as_bytes()).map_err(|e| code(&e))
}

pub fn lock_memory() {
    // SAFETY: a number: MCL_CURRENT and MCL_FUTURE.
    unsafe { mlockall(3) };
}

/// Mounts and users of its own.
pub fn own_namespaces() -> Result<(), i32> {
    // SAFETY: a number; this program has one thread.
    done(unsafe { unshare(CLONE_NEWUSER | CLONE_NEWNS) }).map(drop)
}

/// Mounts of its own, each following the one it is a copy of.
pub fn own_mounts() -> Result<(), i32> {
    let null = std::ptr::null();
    // SAFETY: a number; this program has one thread.
    done(unsafe { unshare(CLONE_NEWNS) })?;
    // SAFETY: a string with its NUL; the other three are not used with these flags.
    done(unsafe { mount(null, c"/".as_ptr(), null, MS_REC | MS_SLAVE, null.cast()) }).map(drop)
}

pub fn unmount(path: &Path, flags: c_int) -> Result<(), i32> {
    // SAFETY: a string with its NUL.
    done(unsafe { umount2(c_path(path)?.as_ptr(), flags) }).map(drop)
}

/// The mount at `from`, without what is mounted on it, at `to` too.
pub fn bind(from: &Path, to: &Path) -> Result<(), i32> {
    let (from, to, null) = (c_path(from)?, c_path(to)?, std::ptr::null());
    // SAFETY: strings with their NULs; the other two are not used with this flag.
    done(unsafe { mount(from.as_ptr(), to.as_ptr(), null, MS_BIND, null.cast()) }).map(drop)
}

/// The folder at `path`, for the calls below.
pub fn folder(path: &Path) -> Result<File, i32> {
    let mut options = OpenOptions::new();
    options
        .read(true)
        .custom_flags(O_PATH | O_DIRECTORY | O_NOFOLLOW);
    options.open(path).map_err(|e| code(&e))
}

/// A copy of the mount at the folder and of those on it, attached nowhere.
pub fn copy_with_mounts(at: &File) -> Result<File, i32> {
    let flags = OPEN_TREE_CLONE | AT_EMPTY_PATH | AT_RECURSIVE | O_CLOEXEC;
    let fd = c_long::from(at.as_raw_fd());
    // SAFETY: an empty string with its NUL, which names the descriptor itself.
    let tree = done(unsafe { syscall(SYS_OPEN_TREE, fd, c"".as_ptr(), c_long::from(flags)) })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(File::from(unsafe { OwnedFd::from_raw_fd(tree as c_int) }))
}

/// The copy gets what is mounted on the original and unmounted from it later; no set-user-ID, devices or programs.
pub fn follow_original(tree: &File) -> Result<(), i32> {
    let attributes = MountAttr {
        set: MOUNT_ATTR_NOSUID_NODEV_NOEXEC,
        clear: MOUNT_ATTR_NOSYMFOLLOW,
        propagation: MS_SLAVE,
        user_namespace: 0,
    };
    let (fd, flags) = (c_long::from(tree.as_raw_fd()), c_long::from(AT_EMPTY_PATH));
    // SAFETY: an empty string with its NUL, and one struct mount_attr with its size.
    let r = unsafe {
        syscall(
            SYS_MOUNT_SETATTR,
            fd,
            c"".as_ptr(),
            flags,
            &raw const attributes,
            size_of::<MountAttr>(),
        )
    };
    done(r).map(drop)
}

pub fn attach(tree: &File, at: &File) -> Result<(), i32> {
    let (tree, at) = (c_long::from(tree.as_raw_fd()), c_long::from(at.as_raw_fd()));
    // SAFETY: empty strings with their NULs, which name the two descriptors.
    let r = unsafe {
        syscall(
            SYS_MOVE_MOUNT,
            tree,
            c"".as_ptr(),
            at,
            c"".as_ptr(),
            MOVE_MOUNT_BOTH_EMPTY_PATHS,
        )
    };
    done(r).map(drop)
}

pub fn exfat_attributes(file: &File) -> Result<u32, i32> {
    let mut attributes = 0u32;
    // SAFETY: the request writes one u32.
    done(unsafe {
        ioctl(
            file.as_raw_fd(),
            FAT_IOCTL_GET_ATTRIBUTES,
            &raw mut attributes,
        )
    })?;
    Ok(attributes)
}
