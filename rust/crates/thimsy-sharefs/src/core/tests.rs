// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! thimsy-sharefs without a server or a mount: the command line and the errors the session reads, URLs and hrefs,
//! PROPFIND's multistatus, FTP listings, the attribute cache, how new content takes a file's place, and the file system
//! over a fake server (reads ahead, writes kept and sent whole, a temporary file renamed over the old one, folders that
//! are not empty, read-only shares).

mod beside;
mod cache;
mod dav;
pub mod fs;
mod ftp;
mod session;
mod url;

use crate::core::types::Entry;

fn file(name: &str, size: u64) -> Entry {
    Entry {
        name: name.into(),
        size,
        ..Entry::default()
    }
}

fn folder(name: &str) -> Entry {
    Entry {
        name: name.into(),
        dir: true,
        ..Entry::default()
    }
}

/// An entry's name, for a comparison.
fn name(e: &Entry) -> &str {
    str::from_utf8(&e.name).unwrap()
}
