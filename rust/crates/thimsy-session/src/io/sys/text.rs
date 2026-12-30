// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The C library's readings of a text: numbers, a shell's patterns and regular expressions.

use std::ffi::{CString, c_char, c_int};
use std::ptr;

use thimsy_base::sys::c_string;

const REG_EXTENDED: c_int = 1;

/// glibc's regex_t on 64-bit Linux.
type RegexT = [u64; 8];

unsafe extern "C" {
    fn regcomp(to: *mut RegexT, pattern: *const c_char, flags: c_int) -> c_int;
    fn regexec(
        regex: *const RegexT,
        text: *const c_char,
        count: usize,
        matches: *mut [c_int; 2],
        flags: c_int,
    ) -> c_int;
    fn regfree(regex: *mut RegexT);
    fn __errno_location() -> *mut c_int;
    fn fnmatch(pattern: *const c_char, text: *const c_char, flags: c_int) -> c_int;
    fn strtod(text: *const c_char, end: *mut *mut c_char) -> f64;
}

/// strtod: the number that a text starts with ("7", " -0.5e3", "inf"), and what follows it. None when it starts with
/// none, or with one that an f64 has no place for (ERANGE).
pub fn number_and_rest(text: &[u8]) -> Option<(f64, &[u8])> {
    let text = thimsy_base::until_nul(text);
    let c_text = CString::new(text).ok()?;
    let mut end = ptr::null_mut();
    // SAFETY: a terminated text, which strtod only reads, a place for its end, and this thread's own errno.
    let (value, used, errno) = unsafe {
        let errno = __errno_location();
        *errno = 0;
        let value = strtod(c_text.as_ptr(), &raw mut end);
        (value, end.offset_from(c_text.as_ptr()), *errno)
    };
    let used = usize::try_from(used).ok().filter(|used| *used > 0)?;
    (errno == 0).then(|| (value, &text[used..]))
}

/// Whether the text matches a shell's pattern, as the kernel's modules.alias has them: `*`, `?` and `[0-9]`.
pub fn glob_matches(pattern: &[u8], text: &[u8]) -> bool {
    let (Ok(pattern), Ok(text)) = (c_string(pattern), c_string(text)) else {
        return false;
    };
    // SAFETY: two strings with their NULs.
    unsafe { fnmatch(pattern.as_ptr(), text.as_ptr(), 0) == 0 }
}

/// A POSIX extended regular expression, as busybox's mdev takes them.
pub struct Regex(Box<RegexT>);

impl Regex {
    /// None when the pattern is none.
    pub fn new(pattern: &[u8]) -> Option<Self> {
        let pattern = c_string(pattern).ok()?;
        let mut regex = Box::new([0; 8]);
        // SAFETY: room for one regex_t, which the call fills in, and a string with its NUL. One that fails leaves
        // nothing to free.
        let failed = unsafe { regcomp(&mut *regex, pattern.as_ptr(), REG_EXTENDED) };
        (failed == 0).then_some(Self(regex))
    }

    /// Whether the whole text matches.
    pub fn is_match(&self, text: &[u8]) -> bool {
        let Ok(text) = c_string(text) else {
            return false;
        };
        let mut found = [[-1; 2]];
        // SAFETY: what regcomp made, a string with its NUL, and room for the one match asked for.
        let none = unsafe { regexec(&*self.0, text.as_ptr(), 1, found.as_mut_ptr(), 0) };
        // Of the matches at the first place that has any, the longest is told.
        none == 0 && found[0][0] == 0 && usize::try_from(found[0][1]) == Ok(text.as_bytes().len())
    }
}

impl Drop for Regex {
    fn drop(&mut self) {
        // SAFETY: what regcomp made, freed once.
        unsafe { regfree(&mut *self.0) };
    }
}
