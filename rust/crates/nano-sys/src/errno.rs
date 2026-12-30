// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The numbers of errors, which C++ callers read from errno.

use std::io;

pub const EPERM: i32 = 1;
pub const ENOENT: i32 = 2;
pub const EINTR: i32 = 4;
pub const EIO: i32 = 5;
pub const ENXIO: i32 = 6;
pub const EACCES: i32 = 13;
pub const EBUSY: i32 = 16;
pub const EEXIST: i32 = 17;
pub const EXDEV: i32 = 18;
pub const ENOTDIR: i32 = 20;
pub const EISDIR: i32 = 21;
pub const EINVAL: i32 = 22;
pub const EFBIG: i32 = 27;
pub const ENOSPC: i32 = 28;
pub const EROFS: i32 = 30;
pub const ENAMETOOLONG: i32 = 36;
pub const ENOSYS: i32 = 38;
pub const ENOTEMPTY: i32 = 39;
pub const ELOOP: i32 = 40;
pub const EILSEQ: i32 = 84;
pub const EOPNOTSUPP: i32 = 95;
pub const ETIMEDOUT: i32 = 110;
pub const ECANCELED: i32 = 125;

/// The error with this number.
pub fn error(number: i32) -> io::Error {
    io::Error::from_raw_os_error(number)
}

/// The number of an error from the system. `write_all` and others make an error without one where a file takes nothing
/// more: EIO, as the C++ had it.
pub fn number(error: &io::Error) -> i32 {
    error.raw_os_error().unwrap_or(EIO)
}

/// C's strerror: "No such file or directory".
pub fn text(number: i32) -> String {
    let text = error(number).to_string();
    match text.strip_suffix(&format!(" (os error {number})")) {
        Some(plain) => plain.to_owned(),
        None => text,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_error_has_its_number_and_c_s_text() {
        assert_eq!(text(ENOENT), "No such file or directory");
        assert_eq!(number(&error(EXDEV)), EXDEV);
        assert_eq!(number(&io::Error::other("none")), EIO);
    }
}
