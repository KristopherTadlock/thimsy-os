// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The one call that the standard library has not. mkfifo(1) would be a program started in the middle of other tests; see
//! release.rs.

use std::ffi::{CString, c_char, c_int, c_uint};
use std::os::unix::ffi::OsStrExt;
use std::path::Path;

unsafe extern "C" {
    fn mkfifo(path: *const c_char, mode: c_uint) -> c_int;
}

pub fn make(path: &Path) {
    let path = CString::new(path.as_os_str().as_bytes()).unwrap();
    // SAFETY: a string with its NUL.
    let done = unsafe { mkfifo(path.as_ptr(), 0o600) };
    assert_eq!(done, 0, "{}", std::io::Error::last_os_error());
}
