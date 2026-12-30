// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The calls into the kernel that only these programs make, for a block device's node (<linux/fs.h>), a file's cache and
//! the names in an open folder, each behind a function that is safe to call.

use std::ffi::{CStr, c_char, c_int, c_uint, c_ulong};
use std::fs::File;
use std::io;
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};

use thimsy_base::sys;

const BLKFLSBUF: c_ulong = 0x1261;
const BLKSSZGET: c_ulong = 0x1268;
const BLKGETSIZE64: c_ulong = 0x8008_1272;

unsafe extern "C" {
    fn fstatvfs(fd: c_int, out: *mut StatVfs) -> c_int;
    fn mkdirat(folder: c_int, name: *const c_char, mode: c_uint) -> c_int;
    fn openat(folder: c_int, name: *const c_char, flags: c_int, ...) -> c_int;
    fn posix_fadvise(fd: c_int, offset: i64, length: i64, advice: c_int) -> c_int;
    fn renameat(from: c_int, old: *const c_char, to: c_int, new: *const c_char) -> c_int;
    fn syncfs(fd: c_int) -> c_int;
    fn unlinkat(folder: c_int, name: *const c_char, flags: c_int) -> c_int;
}

/// <sys/statvfs.h> of a 64-bit glibc.
#[repr(C)]
#[derive(Default)]
struct StatVfs {
    block_size: c_ulong,
    fragment_size: c_ulong,
    blocks: u64,
    free: u64,
    available: u64,
    rest: [u64; 9],
}

/// The device's logical sector size.
pub fn sector_size(device: &File) -> io::Result<c_int> {
    let mut size: c_int = 0;
    // SAFETY: this request writes one int.
    let done = unsafe { sys::ioctl_retry(device.as_raw_fd(), BLKSSZGET, (&raw mut size).cast()) };
    sys::check(done).map(|_| size)
}

/// The device's size in bytes.
pub fn size(device: &File) -> io::Result<u64> {
    let mut size: u64 = 0;
    // SAFETY: this request writes one u64.
    let done =
        unsafe { sys::ioctl_retry(device.as_raw_fd(), BLKGETSIZE64, (&raw mut size).cast()) };
    sys::check(done).map(|_| size)
}

/// Drops the kernel's copy of what is on the device, so that the next read comes from it.
pub fn drop_buffers(device: &File) -> io::Result<()> {
    // SAFETY: this request takes no argument.
    sys::check(unsafe { sys::ioctl_retry(device.as_raw_fd(), BLKFLSBUF, std::ptr::null_mut()) })
        .map(drop)
}

/// The same for a file, as far as the kernel likes.
pub fn drop_cache(file: &File) {
    const POSIX_FADV_DONTNEED: c_int = 4;
    // SAFETY: no memory is passed.
    unsafe { posix_fadvise(file.as_raw_fd(), 0, 0, POSIX_FADV_DONTNEED) };
}

/// What is free on the file system of an open file or folder, in bytes, and what one file's length is rounded up to
/// there.
pub fn room(of: &impl AsRawFd) -> io::Result<(u64, u64)> {
    let mut about = StatVfs::default();
    // SAFETY: the call writes one struct, which is as large as the C library's.
    sys::check(unsafe { fstatvfs(of.as_raw_fd(), &raw mut about) })?;
    let free = about.available.saturating_mul(about.fragment_size);
    Ok((free, about.fragment_size.max(1)))
}

/// Everything written to that file system is on it.
pub fn sync_all(of: &impl AsRawFd) -> io::Result<()> {
    // SAFETY: no memory is passed.
    sys::check(unsafe { syncfs(of.as_raw_fd()) }).map(drop)
}

/// A folder, for everyone to read.
pub fn make_folder(within: &OwnedFd, name: &CStr) -> io::Result<()> {
    // SAFETY: a string with its NUL.
    sys::check(unsafe { mkdirat(within.as_raw_fd(), name.as_ptr(), 0o755) }).map(drop)
}

/// A new file, to read and write. Whatever has the name already, a link among it, is an error.
pub fn make_file(within: &OwnedFd, name: &CStr, mode: c_uint) -> io::Result<File> {
    const O_RDWR: c_int = 0o2;
    const O_CREAT: c_int = 0o100;
    const O_EXCL: c_int = 0o200;
    let flags = O_RDWR | O_CREAT | O_EXCL | sys::O_NOFOLLOW | sys::O_CLOEXEC;
    // SAFETY: a string with its NUL, and the mode that O_CREAT needs.
    let fd = sys::check(unsafe { openat(within.as_raw_fd(), name.as_ptr(), flags, mode) })?;
    // SAFETY: a new descriptor that nothing else owns.
    Ok(File::from(unsafe { OwnedFd::from_raw_fd(fd) }))
}

/// Within one folder, over what has the new name.
pub fn rename(within: &OwnedFd, from: &CStr, to: &CStr) -> io::Result<()> {
    let folder = within.as_raw_fd();
    // SAFETY: two strings with their NULs.
    sys::check(unsafe { renameat(folder, from.as_ptr(), folder, to.as_ptr()) }).map(drop)
}

/// A name that is no folder's, or an empty folder.
pub fn remove(within: &OwnedFd, name: &CStr, folder: bool) -> io::Result<()> {
    const AT_REMOVEDIR: c_int = 0x200;
    let flags = if folder { AT_REMOVEDIR } else { 0 };
    // SAFETY: a string with its NUL.
    sys::check(unsafe { unlinkat(within.as_raw_fd(), name.as_ptr(), flags) }).map(drop)
}
