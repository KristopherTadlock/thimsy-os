// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The calls into the kernel that only this program makes, for a block device's node (<linux/fs.h>) and a file's cache,
//! each behind a function that is safe to call.

use std::ffi::{c_int, c_ulong};
use std::fs::File;
use std::io;
use std::os::fd::AsRawFd;

use thimsy_base::sys;

const BLKFLSBUF: c_ulong = 0x1261;
const BLKSSZGET: c_ulong = 0x1268;
const BLKGETSIZE64: c_ulong = 0x8008_1272;

unsafe extern "C" {
    fn posix_fadvise(fd: c_int, offset: i64, length: i64, advice: c_int) -> c_int;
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
