// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Files that C++ opened and keeps: it gives the number of the descriptor. One that is no open file's gives EBADF, and
//! nothing here closes it.

use std::ffi::{c_int, c_void};
use std::io;
use std::os::fd::{FromRawFd, OwnedFd, RawFd};

const F_DUPFD_CLOEXEC: c_int = 1030;

unsafe extern "C" {
    fn pread(fd: c_int, to: *mut c_void, size: usize, at: i64) -> isize;
    fn fcntl(fd: c_int, command: c_int, ...) -> c_int;
}

/// What the file has at `at`: how many bytes came, 0 at its end.
pub fn read_at(fd: RawFd, to: &mut [u8], at: i64) -> io::Result<usize> {
    // SAFETY: the kernel writes at most `to`'s length there. Another number than an open file's is refused.
    let got = unsafe { pread(fd, to.as_mut_ptr().cast(), to.len(), at) };
    usize::try_from(got).map_err(|_| io::Error::last_os_error())
}

/// The same open file under a descriptor of its own.
pub fn duplicate(fd: RawFd) -> io::Result<OwnedFd> {
    // SAFETY: no memory is passed.
    match unsafe { fcntl(fd, F_DUPFD_CLOEXEC, 0 as c_int) } {
        // SAFETY: a new descriptor that nothing else owns.
        new if new >= 0 => Ok(unsafe { OwnedFd::from_raw_fd(new) }),
        _ => Err(io::Error::last_os_error()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::fd::AsRawFd;

    #[test]
    fn a_descriptor_is_read_and_stays_open() {
        let file = std::fs::File::open("/proc/self/exe").unwrap();
        let mut head = [0; 4];
        assert_eq!(read_at(file.as_raw_fd(), &mut head, 0).unwrap(), 4);
        assert_eq!(&head, b"\x7fELF");
        let other = duplicate(file.as_raw_fd()).unwrap();
        assert_ne!(other.as_raw_fd(), file.as_raw_fd());
        drop(other);
        assert_eq!(read_at(file.as_raw_fd(), &mut head, 1 << 50).unwrap(), 0);
        assert_eq!(
            read_at(-1, &mut head, 0).unwrap_err().raw_os_error(),
            Some(9)
        );
        assert!(duplicate(-1).is_err());
    }
}
