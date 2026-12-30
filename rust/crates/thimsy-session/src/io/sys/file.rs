// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Folders and their files, what a file system holds of them, and message queues.

use std::ffi::{CStr, c_char, c_int, c_uint, c_ulong};
use std::fs::File;
use std::io;
use std::os::fd::{AsRawFd, BorrowedFd, FromRawFd, OwnedFd};

use thimsy_base::sys::{O_CLOEXEC, O_NONBLOCK, c_string, check};

use super::ioctl;

pub const O_WRONLY: c_int = 1;
pub const O_CREAT: c_int = 0o100;
pub const O_EXCL: c_int = 0o200;
pub const O_TRUNC: c_int = 0o1000;
pub const O_APPEND: c_int = 0o2000;
const AT_SYMLINK_NOFOLLOW: c_int = 0x100;
const AT_REMOVEDIR: c_int = 0x200;
pub(super) const AT_EMPTY_PATH: c_int = 0x1000;

pub const X_OK: c_int = 1;
pub const W_OK: c_int = 2;
pub const R_OK: c_int = 4;

const SEEK_DATA: c_int = 3;
const SEEK_HOLE: c_int = 4;

const FS_IOC_GETFLAGS: c_ulong = 0x8008_6601;
const FS_IOC_SETFLAGS: c_ulong = 0x4008_6602;
const FS_IMMUTABLE_FL: c_int = 0x10;

unsafe extern "C" {
    fn access(path: *const c_char, mode: c_int) -> c_int;
    fn fallocate(fd: c_int, mode: c_int, offset: i64, length: i64) -> c_int;
    fn fchownat(dir: c_int, path: *const c_char, uid: c_uint, gid: c_uint, flags: c_int) -> c_int;
    fn lseek(fd: c_int, offset: i64, whence: c_int) -> i64;
    fn mkdirat(dir: c_int, path: *const c_char, mode: c_uint) -> c_int;
    fn mkfifo(path: *const c_char, mode: c_uint) -> c_int;
    fn mq_open(name: *const c_char, flags: c_int, ...) -> c_int;
    fn mq_send(queue: c_int, text: *const c_char, length: usize, priority: c_uint) -> c_int;
    fn mq_unlink(name: *const c_char) -> c_int;
    fn openat(dir: c_int, path: *const c_char, flags: c_int, ...) -> c_int;
    fn renameat(old_dir: c_int, old: *const c_char, new_dir: c_int, new: *const c_char) -> c_int;
    fn sync();
    fn syncfs(fd: c_int) -> c_int;
    fn unlinkat(dir: c_int, path: *const c_char, flags: c_int) -> c_int;
}

/// openat with a mode, for a file that may be made: a name in the open folder.
pub fn open_in(dir: &File, name: &CStr, flags: c_int, mode: u32) -> io::Result<File> {
    // SAFETY: a string with its NUL, and numbers.
    let fd = check(unsafe {
        openat(
            dir.as_raw_fd(),
            name.as_ptr(),
            flags | O_CLOEXEC,
            c_uint::from(mode),
        )
    })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(unsafe { File::from_raw_fd(fd) })
}

/// Removes a name in the open folder: a file's, or with `folder` an empty folder's.
pub fn remove_in(dir: &File, name: &CStr, folder: bool) -> io::Result<()> {
    let flags = if folder { AT_REMOVEDIR } else { 0 };
    // SAFETY: a string with its NUL, and numbers.
    check(unsafe { unlinkat(dir.as_raw_fd(), name.as_ptr(), flags) }).map(drop)
}

/// Gives a name in the open folder's file another name there, in place of what has that one.
pub fn rename_in(dir: &File, old: &CStr, new: &CStr) -> io::Result<()> {
    let dir = dir.as_raw_fd();
    // SAFETY: two strings with their NULs, and numbers.
    check(unsafe { renameat(dir, old.as_ptr(), dir, new.as_ptr()) }).map(drop)
}

/// mkdirat: a folder of that name in the open one.
pub fn make_dir_in(dir: BorrowedFd<'_>, name: &CStr, mode: u32) -> io::Result<()> {
    // SAFETY: a string with its NUL, and numbers.
    check(unsafe { mkdirat(dir.as_raw_fd(), name.as_ptr(), mode) }).map(drop)
}

/// Gives what a descriptor holds, an O_PATH one too, to a user and a group.
pub fn give_open(file: BorrowedFd<'_>, (uid, gid): (u32, u32)) -> io::Result<()> {
    let flags = AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW;
    // SAFETY: an empty string with its NUL, which names the descriptor itself, and numbers.
    check(unsafe { fchownat(file.as_raw_fd(), c"".as_ptr(), uid, gid, flags) }).map(drop)
}

/// Sets the immutable flag of an open file or folder (ext4's chattr +i).
pub fn make_immutable(file: &File) -> io::Result<()> {
    // The kernel reads and writes an int, whatever the call's declared size.
    let mut flags: c_int = 0;
    // SAFETY: an open descriptor and one int, which the call writes.
    check(unsafe { ioctl(file.as_raw_fd(), FS_IOC_GETFLAGS, &mut flags) })?;
    if flags & FS_IMMUTABLE_FL == 0 {
        flags |= FS_IMMUTABLE_FL;
        // SAFETY: an open descriptor and one int, which the call reads.
        check(unsafe { ioctl(file.as_raw_fd(), FS_IOC_SETFLAGS, &flags) })?;
    }
    Ok(())
}

pub fn make_fifo(path: &[u8], mode: u32) -> io::Result<()> {
    let path = c_string(path)?;
    // SAFETY: a string with its NUL.
    check(unsafe { mkfifo(path.as_ptr(), mode) }).map(drop)
}

/// Whether this process's real user may do all of `mode` (access).
pub fn may(path: &[u8], mode: c_int) -> bool {
    // SAFETY: a string with its NUL, and a number.
    c_string(path).is_ok_and(|path| unsafe { access(path.as_ptr(), mode) } == 0)
}

// ---- What is written, and where -------------------------------------------------------------------------------------

/// A size or a place in a file, as C has it.
fn offset(bytes: u64) -> io::Result<i64> {
    i64::try_from(bytes).map_err(|_| io::ErrorKind::FileTooLarge.into())
}

/// Takes the room for a file of this size, which it then has, tried again after a signal.
pub fn reserve(file: &File, bytes: u64) -> io::Result<()> {
    let bytes = offset(bytes)?;
    loop {
        // SAFETY: an open descriptor and numbers.
        match check(unsafe { fallocate(file.as_raw_fd(), 0, 0, bytes) }) {
            Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
            result => return result.map(drop),
        }
    }
}

fn seek(file: &File, from: u64, whence: c_int) -> io::Result<u64> {
    // SAFETY: an open descriptor and numbers.
    let place = unsafe { lseek(file.as_raw_fd(), offset(from)?, whence) };
    u64::try_from(place).map_err(|_| io::Error::last_os_error())
}

/// Where the next data of a file begins, from a place on; ENXIO when there is none.
pub fn next_data(file: &File, from: u64) -> io::Result<u64> {
    seek(file, from, SEEK_DATA)
}

/// Where the next hole begins, the file's end when there is none.
pub fn next_hole(file: &File, from: u64) -> io::Result<u64> {
    seek(file, from, SEEK_HOLE)
}

/// Writes out the file system that an open file is on.
pub fn sync_file_system(file: &File) -> io::Result<()> {
    // SAFETY: an open descriptor.
    check(unsafe { syncfs(file.as_raw_fd()) }).map(drop)
}

/// Every file system's data to its device.
pub fn sync_all() {
    // SAFETY: no arguments.
    unsafe { sync() };
}

// ---- Message queues -------------------------------------------------------------------------------------------------

/// A POSIX message queue that is there, for writing only, never waiting for room.
pub fn open_queue(name: &CStr) -> io::Result<OwnedFd> {
    // SAFETY: a string with its NUL, and a number.
    let fd = check(unsafe { mq_open(name.as_ptr(), O_WRONLY | O_NONBLOCK | O_CLOEXEC) })?;
    // SAFETY: a new descriptor that nothing else owns; Linux closes a queue as any file.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

/// Puts a message with its NUL into the queue.
pub fn send_to_queue(queue: &OwnedFd, text: &CStr) -> io::Result<()> {
    let bytes = text.to_bytes_with_nul();
    // SAFETY: as many bytes as the length says.
    check(unsafe { mq_send(queue.as_raw_fd(), text.as_ptr(), bytes.len(), 0) }).map(drop)
}

pub fn remove_queue(name: &CStr) -> io::Result<()> {
    // SAFETY: a string with its NUL.
    check(unsafe { mq_unlink(name.as_ptr()) }).map(drop)
}
