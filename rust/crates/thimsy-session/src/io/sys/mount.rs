// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Mounts, their namespaces, and the newer calls that make and move a mount without a path.

use std::ffi::{CStr, CString, c_char, c_int, c_long, c_uint, c_ulong, c_void};
use std::io::{self, PipeWriter, Read, Write};
use std::os::fd::{AsRawFd, BorrowedFd, FromRawFd, OwnedFd, RawFd};
use std::ptr;

use thimsy_base::process::{Wait, exit_now, fork_process, wait_child};
use thimsy_base::sys::{AT_FDCWD, O_CLOEXEC, c_string, check, code};

use super::file::AT_EMPTY_PATH;
use super::syscall;

pub const MS_RDONLY: c_ulong = 1;
pub const MS_NOSUID: c_ulong = 2;
pub const MS_NODEV: c_ulong = 4;
pub const MS_NOEXEC: c_ulong = 8;
pub const MS_SYNCHRONOUS: c_ulong = 16;
pub const MS_REMOUNT: c_ulong = 32;
pub const MS_DIRSYNC: c_ulong = 128;
/// Linux 5.10
pub const MS_NOSYMFOLLOW: c_ulong = 256;
pub const MS_NOATIME: c_ulong = 1024;
pub const MS_NODIRATIME: c_ulong = 2048;
pub const MS_BIND: c_ulong = 4096;
pub const MS_MOVE: c_ulong = 8192;
pub const MS_REC: c_ulong = 16384;
pub const MS_PRIVATE: c_ulong = 1 << 18;
pub const MS_SLAVE: c_ulong = 1 << 19;
pub const MS_SHARED: c_ulong = 1 << 20;
pub const MS_RELATIME: c_ulong = 1 << 21;
const MNT_DETACH: c_int = 2;
const UMOUNT_NOFOLLOW: c_int = 8;

const CLONE_NEWNS: c_int = 0x20000;
const CLONE_NEWUSER: c_int = 0x1000_0000;

// The newer mount calls (Linux 5.2: open_tree, move_mount, fsopen and its like; 5.12: mount_setattr). Both
// architectures have the numbers from 424 on in common.
const SYS_OPEN_TREE: c_long = 428;
const SYS_MOVE_MOUNT: c_long = 429;
const SYS_FSOPEN: c_long = 430;
const SYS_FSCONFIG: c_long = 431;
const SYS_FSMOUNT: c_long = 432;
const SYS_MOUNT_SETATTR: c_long = 442;
const OPEN_TREE_CLONE: c_uint = 1;
const AT_RECURSIVE: c_uint = 0x8000;
const FSOPEN_CLOEXEC: c_uint = 1;
const FSCONFIG_SET_FLAG: c_uint = 0;
const FSCONFIG_SET_STRING: c_uint = 1;
const FSCONFIG_CMD_CREATE: c_uint = 6;
const FSMOUNT_CLOEXEC: c_uint = 1;
const MOVE_MOUNT_F_EMPTY_PATH: c_uint = 4;
const MOVE_MOUNT_T_EMPTY_PATH: c_uint = 0x40;
pub const MOUNT_ATTR_RDONLY: u64 = 0x1;
pub const MOUNT_ATTR_NOSUID: u64 = 0x2;
pub const MOUNT_ATTR_NODEV: u64 = 0x4;
pub const MOUNT_ATTR_NOEXEC: u64 = 0x8;
/// Linux 5.14
pub const MOUNT_ATTR_NOSYMFOLLOW: u64 = 0x0020_0000;
const MOUNT_ATTR_IDMAP: u64 = 0x0010_0000;

/// struct mount_attr, MOUNT_ATTR_SIZE_VER0.
#[repr(C)]
#[derive(Default)]
struct MountAttr {
    attr_set: u64,
    attr_clr: u64,
    propagation: u64,
    userns_fd: u64,
}
same_in_c!(MountAttr, mount_attr, attr_clr, 8);
same_in_c!(MountAttr, mount_attr, propagation, 16);
same_in_c!(MountAttr, mount_attr, userns_fd, 24);
const _: () = assert!(size_of::<MountAttr>() == 32);

unsafe extern "C" {
    fn mount(
        source: *const c_char,
        target: *const c_char,
        fs: *const c_char,
        flags: c_ulong,
        data: *const c_void,
    ) -> c_int;
    fn setns(fd: c_int, kind: c_int) -> c_int;
    fn umount2(target: *const c_char, flags: c_int) -> c_int;
    fn unshare(flags: c_int) -> c_int;
    fn statvfs(path: *const c_char, out: *mut [u64; STATVFS_WORDS]) -> c_int;
}

/// mount(2). An empty source, filesystem or data is C's NULL. The data may hold a password: it is bytes.
pub fn mount_at(
    source: &[u8],
    target: &[u8],
    fs: &str,
    flags: c_ulong,
    data: impl AsRef<[u8]>,
) -> io::Result<()> {
    let string = |text: &[u8]| (!text.is_empty()).then(|| c_string(text)).transpose();
    let (source, fs, data) = (
        string(source)?,
        string(fs.as_bytes())?,
        string(data.as_ref())?,
    );
    let pointer = |text: &Option<CString>| text.as_ref().map_or(ptr::null(), |t| t.as_ptr());
    let target = c_string(target)?;
    // SAFETY: each is null or a string with its NUL that lives through the call.
    check(unsafe {
        mount(
            pointer(&source),
            target.as_ptr(),
            pointer(&fs),
            flags,
            pointer(&data).cast(),
        )
    })
    .map(drop)
}

fn umount(target: &[u8], flags: c_int) -> io::Result<()> {
    let target = c_string(target)?;
    // SAFETY: a string with its NUL.
    check(unsafe { umount2(target.as_ptr(), flags) }).map(drop)
}

/// umount2. `detach`: at once, whoever still uses it.
pub fn unmount(target: &[u8], detach: bool) -> io::Result<()> {
    umount(target, if detach { MNT_DETACH } else { 0 })
}

/// The same, but never through a link at the path's end.
pub fn unmount_no_follow(target: &[u8], detach: bool) -> io::Result<()> {
    umount(
        target,
        UMOUNT_NOFOLLOW | if detach { MNT_DETACH } else { 0 },
    )
}

/// A mount namespace of this process's own.
pub fn own_mount_namespace() -> io::Result<()> {
    // SAFETY: a number.
    check(unsafe { unshare(CLONE_NEWNS) }).map(drop)
}

/// This process goes into another's mount namespace (its /proc/<pid>/ns/mnt), to that one's root folder. For a child
/// with one thread.
pub fn enter_mount_namespace(namespace: BorrowedFd<'_>) -> io::Result<()> {
    // SAFETY: an open descriptor and a number.
    check(unsafe { setns(namespace.as_raw_fd(), CLONE_NEWNS) }).map(drop)
}

/// The same in a user namespace of its own too, for a test that mounts without being root.
#[cfg(test)]
pub fn own_user_and_mount_namespace() -> io::Result<()> {
    // SAFETY: a number.
    check(unsafe { unshare(CLONE_NEWUSER | CLONE_NEWNS) }).map(drop)
}

// ---- Detached mounts ------------------------------------------------------------------------------------------------

/// A system call's result, which is an int or a descriptor.
fn small(result: c_long) -> io::Result<c_int> {
    check(c_int::try_from(result).unwrap_or(-1))
}

/// open_tree with OPEN_TREE_CLONE: a detached copy of the mount at `path` in `dir`.
fn open_tree(dir: RawFd, path: &CStr, flags: c_uint) -> io::Result<OwnedFd> {
    let flags = OPEN_TREE_CLONE | O_CLOEXEC.cast_unsigned() | flags;
    // SAFETY: a string with its NUL, and numbers.
    let fd = small(unsafe { syscall(SYS_OPEN_TREE, dir, path.as_ptr(), flags) })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

/// A detached copy of the mount at the path.
pub fn copy_of_mount(path: &[u8]) -> io::Result<OwnedFd> {
    open_tree(AT_FDCWD, &c_string(path)?, 0)
}

/// A detached copy of the mount at an open folder, with those below it when asked.
pub fn copy_of_open_mount(folder: BorrowedFd<'_>, with_mounts: bool) -> io::Result<OwnedFd> {
    let below = if with_mounts { AT_RECURSIVE } else { 0 };
    open_tree(
        folder.as_raw_fd(),
        c"",
        AT_EMPTY_PATH.cast_unsigned() | below,
    )
}

/// A detached, read-only mount of the file system on a device, with these MOUNT_ATTR_ flags.
pub fn mount_image(fs: &CStr, device: &CStr, attributes: u64) -> io::Result<OwnedFd> {
    let owned = |result| {
        // SAFETY: a new descriptor that nothing else owns.
        small(result).map(|fd| unsafe { OwnedFd::from_raw_fd(fd) })
    };
    // SAFETY: a string with its NUL, and a number.
    let context = owned(unsafe { syscall(SYS_FSOPEN, fs.as_ptr(), FSOPEN_CLOEXEC) })?;
    let set = |what: c_uint, key: Option<&CStr>, value: Option<&CStr>| {
        let pointer = |text: Option<&CStr>| text.map_or(ptr::null(), CStr::as_ptr);
        let (fd, key, value) = (context.as_raw_fd(), pointer(key), pointer(value));
        let auxiliary: c_int = 0;
        // SAFETY: each is null or a string with its NUL, and numbers.
        small(unsafe { syscall(SYS_FSCONFIG, fd, what, key, value, auxiliary) })
    };
    set(FSCONFIG_SET_STRING, Some(c"source"), Some(device))?;
    set(FSCONFIG_SET_FLAG, Some(c"ro"), None)?;
    set(FSCONFIG_CMD_CREATE, None, None)?;
    // SAFETY: an open descriptor, and numbers.
    owned(unsafe {
        syscall(
            SYS_FSMOUNT,
            context.as_raw_fd(),
            FSMOUNT_CLOEXEC,
            attributes,
        )
    })
}

fn set_attributes(tree: BorrowedFd<'_>, attributes: &MountAttr) -> io::Result<()> {
    // SAFETY: an empty string with its NUL, which names the descriptor itself, and the struct with its size.
    small(unsafe {
        syscall(
            SYS_MOUNT_SETATTR,
            tree.as_raw_fd(),
            c"".as_ptr(),
            AT_EMPTY_PATH,
            ptr::from_ref(attributes),
            size_of::<MountAttr>(),
        )
    })
    .map(drop)
}

/// mount_setattr on a detached mount: its files' owners as the user namespace maps them (MOUNT_ATTR_IDMAP), and the
/// MOUNT_ATTR_ flags in `also`.
pub fn map_owners(tree: BorrowedFd<'_>, userns: BorrowedFd<'_>, also: u64) -> io::Result<()> {
    set_attributes(
        tree,
        &MountAttr {
            attr_set: MOUNT_ATTR_IDMAP | also,
            userns_fd: userns.as_raw_fd() as u64, // never below 0
            ..MountAttr::default()
        },
    )
}

/// mount_setattr on a detached mount: the MOUNT_ATTR_ flags to set and to clear, its owners as a user namespace maps
/// them when one is given, and whether it follows what is mounted below its source later (a slave) or not (a private
/// mount).
pub fn set_mount(
    tree: BorrowedFd<'_>,
    userns: Option<BorrowedFd<'_>>,
    set: u64,
    clear: u64,
    follow: bool,
) -> io::Result<()> {
    set_attributes(
        tree,
        &MountAttr {
            attr_set: set | userns.map_or(0, |_| MOUNT_ATTR_IDMAP),
            attr_clr: clear,
            propagation: if follow { MS_SLAVE } else { MS_PRIVATE },
            userns_fd: userns.map_or(0, |fd| fd.as_raw_fd() as u64), // never below 0
        },
    )
}

/// move_mount: attaches a detached mount at `path` in `dir`.
fn move_mount(tree: BorrowedFd<'_>, dir: RawFd, path: &CStr, flags: c_uint) -> io::Result<()> {
    // SAFETY: two strings with their NULs, the empty one naming the detached mount itself, and numbers.
    small(unsafe {
        syscall(
            SYS_MOVE_MOUNT,
            tree.as_raw_fd(),
            c"".as_ptr(),
            dir,
            path.as_ptr(),
            MOVE_MOUNT_F_EMPTY_PATH | flags,
        )
    })
    .map(drop)
}

/// Attaches a detached mount at the folder.
pub fn attach_mount(tree: BorrowedFd<'_>, dir: &[u8]) -> io::Result<()> {
    move_mount(tree, AT_FDCWD, &c_string(dir)?, 0)
}

/// Attaches a detached mount over an open folder.
pub fn attach_over(tree: BorrowedFd<'_>, folder: BorrowedFd<'_>) -> io::Result<()> {
    move_mount(tree, folder.as_raw_fd(), c"", MOVE_MOUNT_T_EMPTY_PATH)
}

/// Starts a child in a user namespace of its own, which waits until its pipe is closed, and then ends. The child is to
/// be reaped ([`end_waiting_child`]). An error when the namespace was refused; the child is gone then.
pub fn child_in_own_userns() -> io::Result<(i32, PipeWriter)> {
    let (mut ready, mut say_ready) = io::pipe()?;
    let (mut held, hold) = io::pipe()?;
    // SAFETY: the child only makes system calls, allocates nothing and ends in exit_now.
    let pid = unsafe { fork_process() }?;
    if pid == 0 {
        drop((ready, hold));
        // SAFETY: a number.
        let result = check(unsafe { unshare(CLONE_NEWUSER) });
        let status = result.err().map_or(0, |e| code(&e) as u8); // an error number is below 256
        if say_ready.write_all(&[status]).is_err() {
            exit_now(1);
        }
        // Nothing is ever written: this returns when the session's end is closed.
        let _ = held.read_exact(&mut [0]);
        exit_now(0);
    }
    drop((say_ready, held));
    let mut status = [0];
    const ECHILD: i32 = 10;
    let error = match ready.read_exact(&mut status) {
        Ok(()) if status[0] == 0 => return Ok((pid, hold)),
        Ok(()) => status[0].into(),
        Err(_) => ECHILD,
    };
    end_waiting_child(pid, hold);
    Err(io::Error::from_raw_os_error(error))
}

/// Lets a child of [`child_in_own_userns`] end, and reaps it.
pub fn end_waiting_child(pid: i32, hold: PipeWriter) {
    drop(hold);
    let _ = wait_child(pid, Wait::End);
}

// ---- About a mount --------------------------------------------------------------------------------------------------

/// glibc's struct statvfs on 64-bit Linux, as numbers.
const STATVFS_WORDS: usize = 14;
const STATVFS_FRAGMENT: usize = 1;
const STATVFS_BLOCKS: usize = 2;
const STATVFS_FREE: usize = 4;
const STATVFS_FLAG: usize = 9;
const ST_RDONLY: u64 = 1;

fn about_mount(path: &[u8]) -> io::Result<[u64; STATVFS_WORDS]> {
    let path = c_string(path)?;
    let mut about = [0; STATVFS_WORDS];
    // SAFETY: a string with its NUL, and room for one struct statvfs, which the call writes.
    check(unsafe { statvfs(path.as_ptr(), &mut about) })?;
    Ok(about)
}

/// Whether the mount at the path, or its superblock, is read-only (statvfs).
pub fn is_read_only(path: &[u8]) -> io::Result<bool> {
    Ok(about_mount(path)?[STATVFS_FLAG] & ST_RDONLY != 0)
}

/// The size of the file system at the path, and what is free of it for a user, in bytes.
pub fn space(path: &[u8]) -> io::Result<(u64, u64)> {
    let about = about_mount(path)?;
    let bytes = |blocks: usize| about[blocks].saturating_mul(about[STATVFS_FRAGMENT]);
    Ok((bytes(STATVFS_BLOCKS), bytes(STATVFS_FREE)))
}
