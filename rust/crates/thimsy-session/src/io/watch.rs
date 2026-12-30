// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The folders the session watches (inotify), each known by the number that [`Watch::add`] gave it.

use std::fs::File;
use std::io::{self, Read};
use std::os::fd::{AsRawFd, RawFd};

use thimsy_base::sys;

// linux/inotify.h
pub const IN_CLOSE_WRITE: u32 = 0x8;
pub const IN_MOVED_TO: u32 = 0x80;
pub const IN_DELETE: u32 = 0x200;
/// struct inotify_event: wd, mask, cookie, len, then len bytes of name
const HEADER: usize = 16;

pub struct Watch(File);

impl Watch {
    pub fn new() -> io::Result<Self> {
        Ok(Self(sys::inotify()?.into()))
    }

    pub fn fd(&self) -> RawFd {
        self.0.as_raw_fd()
    }

    /// Watches a folder for the events in `mask`. Its number, which is the same for the same folder.
    pub fn add(&self, dir: &[u8], mask: u32) -> io::Result<i32> {
        sys::inotify_add(self.fd(), dir, mask)
    }

    /// Everything that waits: the folder's number and the name in it.
    pub fn read(&self) -> Vec<(i32, Vec<u8>)> {
        let mut out = Vec::new();
        let mut buffer = [0; 4096];
        while let Ok(n @ 1..) = (&self.0).read(&mut buffer) {
            names(&buffer[..n], &mut out);
        }
        out
    }
}

/// The events that name an entry, in what one read gave.
fn names(mut bytes: &[u8], out: &mut Vec<(i32, Vec<u8>)>) {
    while let Some((header, rest)) = bytes.split_first_chunk::<HEADER>() {
        let [w0, w1, w2, w3, .., l0, l1, l2, l3] = *header;
        let folder = i32::from_ne_bytes([w0, w1, w2, w3]);
        let length = u32::from_ne_bytes([l0, l1, l2, l3]);
        let Some((name, next)) = rest.split_at_checked(length as usize) else {
            return;
        };
        bytes = next;
        // The kernel fills the name up with NULs.
        let name = thimsy_base::until_nul(name);
        if !name.is_empty() {
            out.push((folder, name.to_vec()));
        }
    }
}
