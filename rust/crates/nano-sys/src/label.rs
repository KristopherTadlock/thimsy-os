// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A file's extended attributes, for SELinux's label, and the number of this thread.

use std::ffi::{CStr, CString, c_char, c_int, c_void};
use std::io;
use std::os::fd::{AsRawFd, BorrowedFd};

unsafe extern "C" {
    fn getxattr(path: *const c_char, name: *const c_char, value: *mut c_void, size: usize)
    -> isize;
    fn fsetxattr(
        fd: c_int,
        name: *const c_char,
        value: *const c_void,
        size: usize,
        flags: c_int,
    ) -> c_int;
    fn gettid() -> c_int;
}

/// The attribute `name` of what `file` is, which may be open with O_PATH: fgetxattr refuses that, its link in /proc
/// reaches the same file. ERANGE for one longer than `most`.
pub fn attribute(file: BorrowedFd, name: &CStr, most: usize) -> io::Result<Vec<u8>> {
    let link = CString::new(format!("/proc/self/fd/{}", file.as_raw_fd()))?;
    let mut value = vec![0u8; most];
    // SAFETY: both texts end with a NUL, and at most the buffer's length is written to it.
    let size = unsafe {
        getxattr(
            link.as_ptr(),
            name.as_ptr(),
            value.as_mut_ptr().cast(),
            value.len(),
        )
    };
    let size = usize::try_from(size).map_err(|_| io::Error::last_os_error())?;
    value.truncate(size);
    Ok(value)
}

pub fn set_attribute(file: BorrowedFd, name: &CStr, value: &[u8]) -> io::Result<()> {
    // SAFETY: the name ends with a NUL; the value is a slice and its length.
    let result = unsafe {
        fsetxattr(
            file.as_raw_fd(),
            name.as_ptr(),
            value.as_ptr().cast(),
            value.len(),
            0,
        )
    };
    match result {
        0 => Ok(()),
        _ => Err(io::Error::last_os_error()),
    }
}

/// The kernel's number of this thread: no other thread of the system has it.
pub fn thread_number() -> i32 {
    // SAFETY: it takes nothing and always works.
    unsafe { gettid() }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::fd::AsFd;

    #[test]
    fn an_attribute_that_is_not_there_is_an_error() {
        let file = std::fs::File::open("/proc/self/status").unwrap();
        assert!(attribute(file.as_fd(), c"user.nano", 256).is_err());
        assert!(set_attribute(file.as_fd(), c"user.nano", b"x").is_err());
    }

    #[test]
    fn threads_have_numbers_of_their_own() {
        let mine = thread_number();
        assert!(mine > 0);
        let other = std::thread::spawn(thread_number).join().unwrap();
        assert_ne!(mine, other);
    }
}
