// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The C interface under libthimsy's C++ headers: libthimsy/src/ffi.h declares what is here, and the .cpp files
//! beside it are its only callers. It goes when the last program in C++ that uses libthimsy does.
//!
//! What every function here relies on, and libthimsy's C++ keeps:
//!
//! - a [`Text`], a [`Ids`] and every other pointer with a count names that much memory, readable through the
//!   call. A null one has the count 0;
//! - a callback gets its own `context` back, and what it is given is valid until it returns. It does not throw;
//! - an object's pointer is one that its `_new` or `_open` returned and its `_free` has not taken.
//!
//! Text goes out through a [`Give`] callback, so neither side frees the other's memory.

// Each function here is unsafe for the one reason above.
#![allow(clippy::missing_safety_doc)]

mod files;
mod json;
mod kms;
mod store;

use std::ffi::{c_char, c_void};

/// Borrowed bytes.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Text {
    data: *const c_char,
    size: usize,
}

impl Text {
    fn new(bytes: &[u8]) -> Self {
        Self {
            data: bytes.as_ptr().cast(),
            size: bytes.len(),
        }
    }

    /// # Safety
    ///
    /// See the crate: the memory is there through the call that got this, which is as long as `'a` is used.
    unsafe fn bytes<'a>(self) -> &'a [u8] {
        // SAFETY: the caller's.
        unsafe { slice(self.data.cast(), self.size) }
    }
}

/// # Safety
///
/// As for [`Text::bytes`].
unsafe fn slice<'a, T>(data: *const T, count: usize) -> &'a [T] {
    if count == 0 {
        &[]
    } else {
        // SAFETY: the caller's; a pointer with a count above 0 is not null.
        unsafe { std::slice::from_raw_parts(data, count) }
    }
}

/// Takes a text, once.
pub type Give = unsafe extern "C" fn(context: *mut c_void, text: Text);

/// # Safety
///
/// `to` and `context` belong together, as the crate says.
unsafe fn give(to: Give, context: *mut c_void, bytes: &[u8]) {
    // SAFETY: the caller's; the bytes outlive the call.
    unsafe { to(context, Text::new(bytes)) }
}
