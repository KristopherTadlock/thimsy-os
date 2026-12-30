// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A server the mount talks to: WebDAV (net/dav.rs) or FTP (net/ftp.rs), both on libcurl. Paths are the mount's ("/" is
//! the share's folder). None keeps state that the file system layer (fs_core.rs) relies on, which caches.

use std::fs::File;

use crate::core::types::{Entry, Error, Result};

/// A file's whole new content.
#[derive(Clone, Copy)]
pub struct Upload<'a> {
    /// read from its start
    pub file: &'a File,
    pub size: u64,
    /// A file is there, and stays as it is until the new content is on the server whole (store_beside.rs). Not for a
    /// link: its target is written.
    pub keep_old: bool,
    /// the same number for the same content sent again; 0: not known
    pub content: u64,
}

/// The share's size and free space, in bytes.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Space {
    pub total: u64,
    pub available: u64,
}

/// Why a share could not be reached.
pub struct Unreached {
    pub error: Error,
    /// More for the log (never the password).
    pub detail: Vec<u8>,
}

pub trait Backend {
    /// Reaches the share's folder and signs in. Ok when it is there and is a folder.
    fn probe(&mut self) -> std::result::Result<(), Unreached>;
    /// One path's attributes (the share's folder included).
    fn stat(&mut self, path: &[u8]) -> Result<Entry>;
    /// A folder's entries. A link on an FTP server is what it points to (`Entry::link` stays set); one that points to
    /// nothing, leads round in a circle or is refused is not there, here and in stat. Never fewer than the server has
    /// without an error: rmdir believes an empty one.
    fn list(&mut self, dir: &[u8]) -> Result<Vec<Entry>>;
    /// Up to `len` bytes from offset `off` (fewer at the end of the file; none past it).
    fn read(&mut self, path: &[u8], off: u64, len: usize) -> Result<Vec<u8>>;
    /// Replaces (or makes) the file.
    fn upload(&mut self, path: &[u8], u: Upload) -> Result<()>;
    fn make_dir(&mut self, path: &[u8]) -> Result<()>;
    fn remove_file(&mut self, path: &[u8]) -> Result<()>;
    /// An empty folder only: the caller checks (a WebDAV DELETE would take everything in it).
    fn remove_dir(&mut self, path: &[u8]) -> Result<()>;
    /// `dir`: `from` is a folder. `replace`: a file at `to` is replaced (else EEXIST when one is there).
    fn rename(&mut self, from: &[u8], to: &[u8], dir: bool, replace: bool) -> Result<()>;
    /// None when the server does not say.
    fn space(&mut self) -> Option<Space>;
}
