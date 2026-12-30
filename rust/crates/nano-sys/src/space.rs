// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A file system's kind and its room.

use std::ffi::{CString, c_char, c_int};
use std::io;
use std::os::fd::{AsRawFd, BorrowedFd};

/// struct statvfs, the same on both C libraries on 64-bit.
#[repr(C)]
#[derive(Default)]
struct StatVfs {
    f_bsize: u64,
    f_frsize: u64,
    f_blocks: u64,
    f_bfree: u64,
    f_bavail: u64,
    f_files: u64,
    f_ffree: u64,
    f_favail: u64,
    f_fsid: u64,
    f_flag: u64,
    f_namemax: u64,
    reserved: [u32; 6],
}
const _: () = assert!(size_of::<StatVfs>() == 112);
same_in_c!(StatVfs, statvfs, f_bsize, 0);
same_in_c!(StatVfs, statvfs, f_frsize, 8);
same_in_c!(StatVfs, statvfs, f_blocks, 16);
same_in_c!(StatVfs, statvfs, f_bfree, 24);
same_in_c!(StatVfs, statvfs, f_bavail, 32);
same_in_c!(StatVfs, statvfs, f_flag, 72);

/// struct statfs, the kernel's on 64-bit.
#[repr(C)]
#[derive(Default)]
struct StatFs {
    f_type: i64,
    rest: [u64; 14],
}
const _: () = assert!(size_of::<StatFs>() == 120);
same_in_c!(StatFs, statfs, f_type, 0);

const FALLOC_FL_KEEP_SIZE: c_int = 1;
const FALLOC_FL_PUNCH_HOLE: c_int = 2;

unsafe extern "C" {
    fn statvfs(path: *const c_char, to: *mut StatVfs) -> c_int;
    fn fstatvfs(fd: c_int, to: *mut StatVfs) -> c_int;
    fn statfs(path: *const c_char, to: *mut StatFs) -> c_int;
    fn fstatfs(fd: c_int, to: *mut StatFs) -> c_int;
    fn fallocate(fd: c_int, mode: c_int, offset: i64, length: i64) -> c_int;
}

/// What statvfs says, in the units it has.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Space {
    pub block: u64,
    pub fragment: u64,
    pub blocks: u64,
    pub free: u64,
    /// Free for others than root.
    pub available: u64,
    /// ST_RDONLY and the like.
    pub flags: u64,
}

impl Space {
    /// The bytes free for others than root: f_bavail * f_frsize.
    pub fn available_bytes(&self) -> u64 {
        self.available.saturating_mul(self.fragment)
    }
}

fn answer(result: c_int, s: StatVfs) -> io::Result<Space> {
    if result != 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(Space {
        block: s.f_bsize,
        fragment: s.f_frsize,
        blocks: s.f_blocks,
        free: s.f_bfree,
        available: s.f_bavail,
        flags: s.f_flag,
    })
}

fn c_path(path: &[u8]) -> io::Result<CString> {
    CString::new(path).map_err(|_| super::errno::error(super::errno::EINVAL))
}

pub fn of(path: &[u8]) -> io::Result<Space> {
    let path = c_path(path)?;
    let mut to = StatVfs::default();
    // SAFETY: the path ends with a NUL, and `to` is the struct it fills.
    let result = unsafe { statvfs(path.as_ptr(), &mut to) };
    answer(result, to)
}

pub fn of_file(file: BorrowedFd) -> io::Result<Space> {
    let mut to = StatVfs::default();
    // SAFETY: an open descriptor, and `to` is the struct it fills.
    let result = unsafe { fstatvfs(file.as_raw_fd(), &mut to) };
    answer(result, to)
}

/// The number of the file system's kind, as linux/magic.h has them.
pub fn kind(path: &[u8]) -> io::Result<i64> {
    let path = c_path(path)?;
    let mut to = StatFs::default();
    // SAFETY: the path ends with a NUL, and `to` is the struct it fills.
    match unsafe { statfs(path.as_ptr(), &mut to) } {
        0 => Ok(to.f_type),
        _ => Err(io::Error::last_os_error()),
    }
}

pub fn kind_of_file(file: BorrowedFd) -> io::Result<i64> {
    let mut to = StatFs::default();
    // SAFETY: an open descriptor, and `to` is the struct it fills.
    match unsafe { fstatfs(file.as_raw_fd(), &mut to) } {
        0 => Ok(to.f_type),
        _ => Err(io::Error::last_os_error()),
    }
}

/// Takes the room for `length` bytes at `offset`. The file is as long as before with `keep_size`, else at least that
/// long.
pub fn reserve(file: BorrowedFd, offset: i64, length: i64, keep_size: bool) -> io::Result<()> {
    let mode = if keep_size { FALLOC_FL_KEEP_SIZE } else { 0 };
    // SAFETY: no memory is passed.
    match unsafe { fallocate(file.as_raw_fd(), mode, offset, length) } {
        0 => Ok(()),
        _ => Err(io::Error::last_os_error()),
    }
}

/// Gives the room of `length` bytes at `offset` back. They read as zeros; the file is as long as before. EOPNOTSUPP where
/// the file system cannot.
pub fn give_back(file: BorrowedFd, offset: i64, length: i64) -> io::Result<()> {
    let mode = FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE;
    // SAFETY: no memory is passed.
    match unsafe { fallocate(file.as_raw_fd(), mode, offset, length) } {
        0 => Ok(()),
        _ => Err(io::Error::last_os_error()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::fd::AsFd;

    #[test]
    fn the_space_and_the_kind_of_proc() {
        let space = of(b"/").unwrap();
        assert!(space.fragment >= 512 && space.blocks >= space.available);
        assert_eq!(kind(b"/proc").unwrap(), 0x9fa0);
        let file = std::fs::File::open("/proc/self/status").unwrap();
        assert_eq!(kind_of_file(file.as_fd()).unwrap(), 0x9fa0);
        assert_eq!(of_file(file.as_fd()).unwrap(), of(b"/proc").unwrap());
        assert_eq!(
            of(b"/no\0t").unwrap_err().raw_os_error(),
            Some(crate::errno::EINVAL)
        );
        assert_eq!(
            of(b"/not/there").unwrap_err().raw_os_error(),
            Some(crate::errno::ENOENT)
        );
    }
}
