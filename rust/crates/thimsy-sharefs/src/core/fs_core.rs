// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The file system the mount shows, over a [`Backend`] (linux/src/thimsy-sharefs/README.md, "What the mount does").
//! fuse.rs hands libfuse's calls here; this file has no libfuse in it, so the tests drive it with a fake backend.
//!
//!   - Attributes and listings come from [`AttrCache`] (10 s), filled a folder at a time.
//!   - Files are nano's and group library's (--gid; games and apps are in it): 0664, folders 0775 (the kernel checks
//!     them: default_permissions). A read-only share refuses every change with EROFS (the mount is read-only too).
//!   - Reading: one request per 256 KiB read ahead, per open file, so a sequential read (a game, a video) costs a request
//!     per 256 KiB, not one per kernel read. An answer shorter than asked is the file's end only where its size says so
//!     (fetch): a copy, or a file filled to be changed and sent back, never ends early without an error.
//!   - Writing: a file opened for writing is kept in an unlinked file in the spool folder (the data partition), filled
//!     from the server first unless it is truncated, and sent whole when it is flushed (close, fsync). A last send
//!     (release) that finds no server is tried again for some seconds: after it the content is gone, and not every
//!     program looks at what close() says. The spool leaves the data partition some room; a file one of whose writes was
//!     refused is not sent. A new file exists for the mount from its creation and on the server from its first flush. So
//!     a temporary file written and renamed over the old one, as ES-DE and Nano save, works: the rename replaces the
//!     target (WebDAV's Overwrite: T; FTP deletes the target and renames again when the server refuses to replace it).
//!     What was open under the replaced name is a removed file from then on: it neither writes over the new one nor reads
//!     it.
//!   - Removing a folder that is not empty is refused (ENOTEMPTY), as POSIX says: WebDAV's DELETE would take its
//!     contents. A file in it that is still being written counts.
//!   - chmod, chown and utimens succeed and change nothing (the servers keep no such thing), so programs that copy with
//!     attributes do not fail.
//!
//! One thread (libfuse's single-threaded loop), so nothing here locks.

use std::collections::BTreeMap;
use std::fs::File;
use std::os::unix::fs::{FileExt, MetadataExt};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use thimsy_base::sys::{
    self, EACCES, EBADF, EBUSY, EEXIST, EHOSTUNREACH, EINVAL, EIO, EISDIR, ENOENT, ENOSPC, ENOTDIR,
    ENOTEMPTY, EROFS, ETIMEDOUT, Room,
};

use crate::core::attr_cache::{self, AttrCache, Lookup};
use crate::core::backend::{Backend, Space, Upload};
use crate::core::types::{Entry, Result};
use crate::core::url::{base_name, parent_path, within};

/// 1 TiB: the size and free space that a server that does not say gets (never 0, which programs read as "full").
const UNKNOWN_SPACE: Space = Space {
    total: 1 << 40,
    available: 1 << 40,
};
/// A file opened for writing is filled from the server in pieces of this size.
const DOWNLOAD_CHUNK: u64 = 1024 * 1024;
/// How far the spool may grow between two looks at the room there is.
const SPOOL_STEP: u64 = 16 << 20;
/// A save is never refused for the room other programs are to have: only what is bigger asks.
const SMALL_SPOOL: u64 = 16 << 20;
/// The pauses between the tries of a last send that finds no server: Wi-Fi that comes back. Short, as every other
/// request of the share waits meanwhile; a server that is off takes its own time to fail each try, so none begins later
/// than `LAST_TRY_MS` after the first failed.
const LAST_PAUSES_MS: [u64; 3] = [2000, 3000, 5000];
const LAST_TRY_MS: i64 = 10000;
/// Only for a file the size of a save or a state: a game being copied is copied again.
const WAIT_FOR_SIZE: u64 = 64 << 20;

const READ_AHEAD: usize = 256 * 1024;
const TTL_MS: i64 = 10000;
const SPACE_TTL_MS: i64 = 30000;

/// Linux's renameat2 flags (FUSE passes them through).
pub const RENAME_NOREPLACE: u32 = 1;
#[cfg(test)]
pub const RENAME_EXCHANGE: u32 = 2;

pub struct FsOptions {
    pub read_only: bool,
    pub spool_dir: Vec<u8>,
    /// who the files belong to (the client's own user, nano)
    pub uid: u32,
    pub gid: u32,
}

/// What the spool leaves free on the data partition, where settings and saves are, by its size: a quarter, 128 MiB at
/// most. The partition has 128 MiB (CU-ONE-COPY), of which about 91 are free on a new card, so about 62 are the spool's.
pub const fn spool_keeps(total: u64) -> u64 {
    const MOST: u64 = 128 << 20;
    if total / 4 < MOST { total / 4 } else { MOST }
}

/// The time, a pause and the room for the spool: the tests have their own.
pub trait Host {
    /// a monotonic clock in milliseconds
    fn now(&self) -> i64;
    fn pause(&self, ms: u64);
    /// the room on the partition that `spool` is on; None: not known
    fn spool_partition(&self, spool: &File) -> Option<Room>;
}

pub struct System;

impl Host for System {
    fn now(&self) -> i64 {
        sys::monotonic_ms()
    }
    fn pause(&self, ms: u64) {
        std::thread::sleep(Duration::from_millis(ms));
    }
    fn spool_partition(&self, spool: &File) -> Option<Room> {
        sys::partition_room(spool).ok()
    }
}

/// What stat says of a file or folder.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Attributes {
    pub mode: u32,
    pub links: u32,
    pub uid: u32,
    pub gid: u32,
    pub size: u64,
    pub mtime: i64,
}

pub const S_IFDIR: u32 = 0o040000;
pub const S_IFREG: u32 = 0o100000;

/// A file opened for writing: its content.
struct Spool {
    file: File,
    /// it may grow to here without a look at the free space
    room_to: u64,
}

impl Spool {
    fn size(&self) -> Result<u64> {
        self.file.metadata().map(|m| m.len()).map_err(errno)
    }

    /// Whether it may grow to `end` bytes; `room_to` moves on.
    fn room(&mut self, end: u64, host: &dyn Host) -> Result<()> {
        if end <= self.room_to {
            return Ok(());
        }
        let have = self.size()?;
        if end <= have {
            return Ok(());
        }
        let Some(partition) = host.spool_partition(&self.file) else {
            return Ok(()); // the write itself says when it is full
        };
        let room = partition
            .free
            .checked_sub(spool_keeps(partition.total))
            .ok_or(ENOSPC)?;
        if end - have > room {
            return Err(ENOSPC);
        }
        self.room_to = end.max(have + room.min(SPOOL_STEP));
        Ok(())
    }

    fn write(&mut self, data: &[u8], off: u64, host: &dyn Host) -> Result<()> {
        self.room(off.saturating_add(data.len() as u64), host)?;
        self.file.write_all_at(data, off).map_err(errno)
    }
}

/// What was read ahead.
struct Ahead {
    start: u64,
    data: Vec<u8>,
    /// it ends where the file does
    at_end: bool,
}

impl Ahead {
    /// What it has of a read: None when that asks for more than is here.
    fn part(&self, off: u64, size: usize) -> Option<&[u8]> {
        let from = usize::try_from(off.checked_sub(self.start)?).ok()?;
        let rest = self.data.get(from..)?;
        match rest.get(..size) {
            Some(whole) => Some(whole),
            None => self.at_end.then_some(rest),
        }
    }
}

/// A write that failed (a full partition): what the spool has is not the program's file, and is not sent.
#[derive(Clone, Copy)]
struct Lost {
    error: i32,
    from: u64,
}

#[derive(Default)]
struct Handle {
    /// empty: the file was removed or replaced
    path: Vec<u8>,
    /// None: opened for reading
    spool: Option<Spool>,
    /// changed since it was last sent
    dirty: bool,
    /// made here and never sent whole: the server had no such file
    unsent: bool,
    /// a send failed: of an unsent file the server may have a part
    tried: bool,
    /// the server's file is a link: written through, never replaced
    link: bool,
    lost: Option<Lost>,
    /// another number after every change
    content: u64,
    /// reading: the file's size, as last heard
    size: u64,
    /// reading
    ahead: Option<Ahead>,
}

impl Handle {
    /// The size and time of what is being written.
    fn written(&self) -> Option<Result<Entry>> {
        let spool = self.spool.as_ref()?;
        Some(spool.file.metadata().map_err(errno).map(|m| Entry {
            name: base_name(&self.path).to_vec(),
            size: m.len(),
            mtime: m.mtime(),
            ..Entry::default()
        }))
    }
}

pub struct FsCore {
    backend: Box<dyn Backend>,
    options: FsOptions,
    host: Box<dyn Host>,
    cache: AttrCache,
    handles: BTreeMap<u64, Handle>,
    /// the last one given
    last_fh: u64,
    /// `Handle::content`'s last number
    contents: u64,
    /// no send has worked since a last one was given up
    waited_in_vain: bool,
    /// the server's, once it said
    space: Option<Space>,
    /// None: ask at the next look
    space_expires: Option<i64>,
}

fn errno(e: std::io::Error) -> i32 {
    sys::code(&e)
}

fn time() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |t| t.as_secs() as i64)
}

/// Whether a server that does not tell capitals apart could take both for one file. It may know the capitals of other
/// alphabets too, so only the ASCII of a name decides.
fn may_be_one_file(a: &[u8], b: &[u8]) -> bool {
    let plain = |s: &[u8]| -> Vec<u8> {
        s.iter()
            .filter(|c| c.is_ascii())
            .map(u8::to_ascii_lowercase)
            .collect()
    };
    plain(a) == plain(b)
}

/// Reads `len` bytes at `off`, fewer only at the file's end. `size` is its size as last heard; when the server gives
/// nothing before that, it is asked for the size again (the file may be shorter by now) and `size` updated, or the read
/// fails (EIO).
fn fetch(
    backend: &mut dyn Backend,
    cache: &mut AttrCache,
    path: &[u8],
    off: u64,
    len: usize,
    size: &mut u64,
) -> Result<Vec<u8>> {
    let mut out = vec![];
    loop {
        let at = off + out.len() as u64;
        let part = backend.read(path, at, len - out.len())?;
        let nothing = part.is_empty();
        if out.is_empty() {
            out = part;
        } else {
            out.extend(part);
        }
        let at = off + out.len() as u64;
        if out.len() >= len || at >= *size {
            return Ok(out);
        }
        if !nothing {
            continue; // a server may answer a range in part (RFC 9110, 15.3.7): the rest
        }
        // Nothing where there should be more: a shorter file by now, or a server that fails.
        let e = backend.stat(path)?;
        cache.forget(path);
        if e.dir || at < e.size {
            return Err(EIO);
        }
        *size = e.size;
        return Ok(out);
    }
}

impl FsCore {
    pub fn new(backend: Box<dyn Backend>, options: FsOptions, host: Box<dyn Host>) -> Self {
        Self {
            backend,
            options,
            host,
            cache: AttrCache::new(TTL_MS, attr_cache::MOST),
            handles: BTreeMap::new(),
            last_fh: 0,
            contents: 0,
            waited_in_vain: false,
            space: None,
            space_expires: None,
        }
    }

    pub fn open_handles(&self) -> usize {
        self.handles.len()
    }

    pub fn attributes(&self, e: &Entry) -> Attributes {
        let (mode, links) = match (e.dir, self.options.read_only) {
            (true, false) => (S_IFDIR | 0o775, 2),
            (true, true) => (S_IFDIR | 0o555, 2),
            (false, false) => (S_IFREG | 0o664, 1),
            (false, true) => (S_IFREG | 0o444, 1),
        };
        Attributes {
            mode,
            links,
            uid: self.options.uid,
            gid: self.options.gid,
            size: if e.dir { 0 } else { e.size },
            mtime: e.mtime,
        }
    }

    fn may_change(&self) -> Result<()> {
        if self.options.read_only {
            return Err(EROFS);
        }
        Ok(())
    }

    /// The open handle that writes `path`, if any.
    fn writer(&self, path: &[u8]) -> Option<u64> {
        if path.is_empty() {
            return None; // a removed file has no name: not another removed one's writer
        }
        self.handles
            .iter()
            .find(|(_, h)| h.spool.is_some() && h.path == path)
            .map(|(fh, _)| *fh)
    }

    /// The writing handle that a call on `path` and perhaps an open file (`fh`, 0 for none) is about.
    fn writer_of(&self, path: &[u8], fh: u64) -> Option<u64> {
        let own = self.handles.get(&fh).is_some_and(|h| h.spool.is_some());
        if own { Some(fh) } else { self.writer(path) }
    }

    /// Whether a file somewhere in the folder is open for writing and not on the server as it is.
    fn writing_in(&self, dir: &[u8]) -> bool {
        self.handles
            .values()
            .any(|h| h.spool.is_some() && (h.dirty || h.unsent) && within(&h.path, dir))
    }

    /// The file at `path` is gone from there: its open handles keep what they have, without a name.
    fn detach(&mut self, path: &[u8]) {
        for h in self.handles.values_mut() {
            if h.path == path {
                h.path.clear();
            }
        }
    }

    fn next_content(&mut self) -> u64 {
        self.contents += 1;
        self.contents
    }

    fn keep(&mut self, h: Handle) -> u64 {
        self.last_fh += 1;
        self.handles.insert(self.last_fh, h);
        self.last_fh
    }

    fn put(&mut self, path: &[u8], e: Entry) {
        self.cache.put(path, e, self.host.now());
    }

    /// What a server answers is kept from when the answer came: a big folder's listing can take longer than the cache
    /// keeps it, and counted from the request it would have expired on arrival.
    fn lookup(&mut self, path: &[u8]) -> Result<Entry> {
        if path.is_empty() {
            return Err(ENOENT); // a file removed while it was open
        }
        match self.cache.lookup(path, self.host.now()) {
            Lookup::Found(e) => return e.described(),
            Lookup::Missing => return Err(ENOENT),
            Lookup::Unknown => {}
        }
        if path == b"/" {
            let mut e = self.backend.stat(b"/")?;
            e.dir = true;
            self.put(b"/", e.clone());
            return Ok(e);
        }
        // A folder at a time: the next lookups in it are answered from the listing.
        let dir = parent_path(path);
        let list = self.list(&dir)?;
        let name = base_name(path);
        list.into_iter()
            .find(|e| e.name == name)
            .ok_or(ENOENT)?
            .described()
    }

    /// Asks the server, and keeps the answer.
    fn list(&mut self, dir: &[u8]) -> Result<Vec<Entry>> {
        let list = self.backend.list(dir)?;
        self.cache.put_listing(dir, &list, self.host.now());
        Ok(list)
    }

    pub fn getattr(&mut self, path: &[u8], fh: u64) -> Result<Attributes> {
        let writer = self.writer_of(path, fh);
        // Being written: what the mount has, not what the server has yet.
        if let Some(written) = writer.and_then(|fh| self.handles[&fh].written()) {
            return Ok(self.attributes(&written?));
        }
        let e = self.lookup(path)?;
        Ok(self.attributes(&e))
    }

    pub fn readdir(&mut self, path: &[u8]) -> Result<Vec<Entry>> {
        let mut out = match self.cache.listing(path, self.host.now()) {
            Some(list) => list.to_vec(),
            None => {
                if !self.lookup(path)?.dir {
                    return Err(ENOTDIR);
                }
                self.list(path)?
            }
        };
        out.retain(|e| e.error.is_none());
        // A new file being written is the mount's before it is the server's, and one that is written over is as long as
        // getattr says: the kernel takes a file's size from a listing too, and would let an append start at the old end.
        for h in self.handles.values() {
            if h.path.is_empty() || parent_path(&h.path) != path {
                continue;
            }
            let Some(written) = h.written() else {
                continue;
            };
            let name = base_name(&h.path);
            let i = out.iter().position(|e| e.name == name).unwrap_or_else(|| {
                out.push(Entry {
                    name: name.to_vec(),
                    ..Entry::default()
                });
                out.len() - 1
            });
            if let Ok(written) = written {
                out[i].size = written.size;
                out[i].mtime = written.mtime;
            }
        }
        Ok(out)
    }

    fn new_spool(&self) -> Result<Spool> {
        if self.options.spool_dir.is_empty() {
            return Err(EROFS);
        }
        // Nothing is left behind, whatever happens to this process.
        let file = sys::unlinked_file(&self.options.spool_dir, "write-").map_err(errno)?;
        Ok(Spool {
            file,
            room_to: SMALL_SPOOL,
        })
    }

    /// Fills a spool from the server's file, `size` bytes long as last heard, with its first `most` bytes.
    fn download(&mut self, path: &[u8], mut size: u64, most: u64, spool: &mut Spool) -> Result<()> {
        // One that cannot fit is refused before it is fetched.
        spool.room(size.min(most), &*self.host)?;
        let mut off = 0;
        while off < most {
            let want = DOWNLOAD_CHUNK.min(most - off) as usize;
            let data = fetch(
                &mut *self.backend,
                &mut self.cache,
                path,
                off,
                want,
                &mut size,
            )?;
            if !data.is_empty() {
                spool.write(&data, off, &*self.host)?;
            }
            off += data.len() as u64;
            if data.len() < want {
                return Ok(());
            }
            if off <= size {
                continue;
            }
            // More than the file had when last heard: it grew, or the server sends without an end.
            let e = self.backend.stat(path)?;
            self.cache.forget(path);
            if e.dir || off > e.size {
                return Err(EIO);
            }
            size = e.size;
        }
        Ok(())
    }

    /// `write`: opened to be written to, or truncated.
    pub fn open(&mut self, path: &[u8], write: bool, truncate: bool) -> Result<u64> {
        // Another handle writing it first sends what it has, so this one starts from that, reading or writing. A new
        // file not sent yet exists only in its writer's spool: once its attributes left the cache, the server's listing
        // would not have it (CU-WEBDAV-15).
        self.send_first(path)?;
        let e = self.lookup(path)?;
        if e.dir {
            return Err(EISDIR); // folders are opened with opendir, which libfuse answers itself
        }
        let mut h = Handle {
            path: path.to_vec(),
            size: e.size,
            link: e.link,
            ..Handle::default()
        };
        if write || truncate {
            self.may_change()?;
            let mut spool = self.new_spool()?;
            if truncate {
                h.dirty = true;
                h.content = self.next_content();
            } else {
                self.download(path, e.size, u64::MAX, &mut spool)?;
            }
            h.spool = Some(spool);
        }
        Ok(self.keep(h))
    }

    pub fn create(&mut self, path: &[u8]) -> Result<u64> {
        self.may_change()?;
        let h = Handle {
            path: path.to_vec(),
            spool: Some(self.new_spool()?),
            dirty: true, // an empty file is still sent
            unsent: true,
            content: self.next_content(),
            ..Handle::default()
        };
        let fh = self.keep(h);
        self.cache.forget(path);
        let e = Entry {
            name: base_name(path).to_vec(),
            mtime: time(),
            ..Entry::default()
        };
        self.put(path, e);
        Ok(fh)
    }

    pub fn read(&mut self, fh: u64, buf: &mut [u8], off: u64) -> Result<usize> {
        let h = self.handles.get_mut(&fh).ok_or(EBADF)?;
        if let Some(spool) = &h.spool {
            return loop {
                match spool.file.read_at(buf, off) {
                    Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
                    other => break other.map_err(errno),
                }
            };
        }
        if h.ahead
            .as_ref()
            .and_then(|a| a.part(off, buf.len()))
            .is_none()
        {
            if h.path.is_empty() {
                return Err(ENOENT); // removed while open (an empty path is the share's folder)
            }
            h.ahead = None;
            let want = buf.len().max(READ_AHEAD);
            let data = fetch(
                &mut *self.backend,
                &mut self.cache,
                &h.path,
                off,
                want,
                &mut h.size,
            )?;
            h.ahead = Some(Ahead {
                start: off,
                at_end: data.len() < want,
                data,
            });
        }
        let part = h.ahead.as_ref().and_then(|a| a.part(off, buf.len()));
        let part = part.unwrap_or_default();
        buf[..part.len()].copy_from_slice(part);
        Ok(part.len())
    }

    pub fn write(&mut self, fh: u64, data: &[u8], off: u64) -> Result<usize> {
        let content = self.next_content();
        let h = self.handles.get_mut(&fh).ok_or(EBADF)?;
        let spool = h.spool.as_mut().ok_or(EBADF)?;
        if let Err(error) = spool.write(data, off, &*self.host) {
            let from = h.lost.map_or(off, |lost| lost.from.min(off));
            h.lost = Some(Lost { error, from });
            return Err(error);
        }
        h.dirty = true;
        h.content = content;
        Ok(data.len())
    }

    pub fn truncate(&mut self, path: &[u8], size: u64, fh: u64) -> Result<()> {
        self.may_change()?;
        let content = self.next_content();
        if let Some(h) = self
            .writer_of(path, fh)
            .and_then(|fh| self.handles.get_mut(&fh))
            && let Some(spool) = &h.spool
        {
            spool.file.set_len(size).map_err(errno)?;
            h.lost = h.lost.filter(|lost| size > lost.from); // or what is missing is cut off
            h.dirty = true;
            h.content = content;
            return Ok(());
        }
        let e = self.lookup(path)?;
        if e.dir {
            return Err(EISDIR);
        }
        let mut spool = self.new_spool()?;
        self.download(path, e.size, size, &mut spool)?; // no more of it than stays
        spool.file.set_len(size).map_err(errno)?;
        let u = Upload {
            file: &spool.file,
            size,
            keep_old: !e.link,
            content,
        };
        let sent = self.backend.upload(path, u);
        if sent.is_ok() {
            self.note_written(path, size, e.link);
        } else {
            self.cache.forget(path);
        }
        sent
    }

    fn note_written(&mut self, path: &[u8], size: u64, link: bool) {
        self.cache.forget(path);
        let e = Entry {
            name: base_name(path).to_vec(),
            size,
            link,
            mtime: time(),
            ..Entry::default()
        };
        self.put(path, e);
        self.space_expires = None;
        // Who has it open for reading goes on with what is there now, not with what was read ahead.
        for h in self.handles.values_mut() {
            if h.spool.is_none() && h.path == path {
                h.size = size;
                h.ahead = None;
            }
        }
    }

    /// An error and nothing sent when a write to it failed: the server keeps what it has.
    fn send(&mut self, fh: u64) -> Result<()> {
        let h = self.handles.get_mut(&fh).ok_or(EBADF)?;
        let spool = h.spool.as_ref().ok_or(EBADF)?;
        if h.path.is_empty() {
            h.dirty = false; // removed while open: nothing to send
            return Ok(());
        }
        if let Some(lost) = h.lost {
            self.cache.forget(&h.path); // a new file: the server has none
            return Err(lost.error);
        }
        let size = spool.size()?;
        let u = Upload {
            file: &spool.file,
            size,
            keep_old: !h.unsent && !h.link, // the save there now stays whole until this one is
            content: h.content,
        };
        if let Err(e) = self.backend.upload(&h.path, u) {
            h.tried = true;
            self.cache.forget(&h.path); // the server may have a part of it, or all
            self.space_expires = None;
            return Err(e);
        }
        h.dirty = false;
        h.unsent = false;
        let (path, link) = (h.path.clone(), h.link);
        self.waited_in_vain = false;
        self.note_written(&path, size, link);
        Ok(())
    }

    /// Sends what the handle that writes `path` has, if there is one and it has something new.
    fn send_first(&mut self, path: &[u8]) -> Result<()> {
        match self.writer(path) {
            Some(fh) if self.handles[&fh].dirty => self.send(fh),
            _ => Ok(()),
        }
    }

    /// [`Self::send`], for a handle that is going away: tried again for some seconds.
    fn send_at_last(&mut self, fh: u64) -> Result<()> {
        let mut sent = self.send(fh);
        let h = &self.handles[&fh];
        let size = h.spool.as_ref().map(Spool::size);
        if sent.is_ok()
            || h.lost.is_some()
            || self.waited_in_vain
            || !matches!(size, Some(Ok(..=WAIT_FOR_SIZE)))
        {
            return sent;
        }
        let until = self.host.now() + LAST_TRY_MS;
        for ms in LAST_PAUSES_MS {
            // Refused, or sent by now. Busy (450, 423) passes: a server can hold a file for a while after the connection
            // that was writing it broke.
            if !matches!(sent, Err(EHOSTUNREACH | ETIMEDOUT | EIO | EBUSY)) {
                return sent;
            }
            if self.host.now() >= until {
                break;
            }
            self.host.pause(ms);
            sent = self.send(fh);
        }
        self.waited_in_vain = sent.is_err(); // a server that is gone holds up one file, not each of many
        sent
    }

    pub fn flush(&mut self, fh: u64) -> Result<()> {
        let h = self.handles.get(&fh).ok_or(EBADF)?;
        if h.spool.is_some() && h.dirty {
            return self.send(fh);
        }
        Ok(())
    }

    pub fn release(&mut self, fh: u64) -> Result<()> {
        let h = self.handles.get(&fh).ok_or(EBADF)?;
        let sent = if h.spool.is_some() && h.dirty {
            self.send_at_last(fh)
        } else {
            Ok(())
        };
        self.handles.remove(&fh);
        sent
    }

    pub fn mkdir(&mut self, path: &[u8]) -> Result<()> {
        self.may_change()?;
        match self.lookup(path) {
            Ok(_) => return Err(EEXIST),
            Err(ENOENT) => {}
            Err(e) => return Err(e),
        }
        self.backend.make_dir(path)?;
        self.cache.forget(path);
        let e = Entry {
            name: base_name(path).to_vec(),
            dir: true,
            mtime: time(),
            ..Entry::default()
        };
        self.put(path, e);
        Ok(())
    }

    pub fn unlink(&mut self, path: &[u8]) -> Result<()> {
        self.may_change()?;
        // A new file not sent yet exists only here: the server would refuse to remove it.
        if let Some(w) = self.writer(path).map(|fh| &self.handles[&fh])
            && w.unsent
        {
            if w.tried {
                let _ = self.backend.remove_file(path); // the part a failed send may have left there
            }
            self.detach(path);
            self.cache.forget(path);
            return Ok(());
        }
        if self.lookup(path)?.dir {
            return Err(EISDIR);
        }
        let removed = self.backend.remove_file(path);
        if !matches!(removed, Ok(()) | Err(ENOENT)) {
            return removed;
        }
        self.detach(path);
        self.cache.forget(path);
        self.space_expires = None; // room again: a copy that did not fit is tried again at once
        removed
    }

    /// Asked of the server, not the cache: a WebDAV DELETE takes everything in the folder.
    fn check_empty(&mut self, dir: &[u8]) -> Result<()> {
        if !self.backend.list(dir)?.is_empty() || self.writing_in(dir) {
            return Err(ENOTEMPTY);
        }
        Ok(())
    }

    pub fn rmdir(&mut self, path: &[u8]) -> Result<()> {
        self.may_change()?;
        if path == b"/" {
            return Err(EBUSY);
        }
        let e = self.lookup(path)?;
        if !e.dir {
            return Err(ENOTDIR);
        }
        if e.link {
            // Only the link goes, whatever is in the folder it points to.
            self.backend.remove_file(path)?;
        } else {
            self.check_empty(path)?;
            self.backend.remove_dir(path)?;
        }
        self.cache.forget(path);
        Ok(())
    }

    pub fn rename(&mut self, from: &[u8], to: &[u8], flags: u32) -> Result<()> {
        self.may_change()?;
        if flags & !RENAME_NOREPLACE != 0 {
            return Err(EINVAL); // RENAME_EXCHANGE among them
        }
        if from == b"/" || to == b"/" {
            return Err(EBUSY);
        }
        if within(to, from) {
            return Err(EINVAL); // a folder into itself
        }
        let no_replace = flags & RENAME_NOREPLACE != 0;
        // A file still being written goes to the server first, so there is something to rename.
        self.send_first(from)?;
        let src = self.lookup(from)?;
        let there = match self.lookup(to) {
            Ok(dst) => {
                if no_replace {
                    return Err(EEXIST);
                }
                if src.dir && !dst.dir {
                    return Err(ENOTDIR);
                }
                if !src.dir && dst.dir {
                    return Err(EISDIR);
                }
                if dst.dir {
                    self.check_empty(to)?;
                }
                true
            }
            Err(ENOENT) => false,
            Err(e) => return Err(e),
        };
        // A file at the new name is replaced, listed or not: the server may have it under other capitals ("ZELDA.srm"
        // where "Zelda.srm.tmp" becomes "Zelda.srm"). But "Zelda.sfc" renamed to "zelda.sfc" on such a server is refused
        // as taken, by the file itself, and taking away what is there would take the only one: there only what the
        // server lists under that very name is replaced.
        let itself = may_be_one_file(from, to);
        let mut renamed = self.backend.rename(
            from,
            to,
            src.dir,
            there || !no_replace && !src.dir && !itself,
        );
        if !there
            && !no_replace
            && !src.dir
            && itself
            && matches!(renamed, Err(EEXIST | EACCES | EINVAL))
        {
            self.cache.forget(to); // one that came since the folder was listed is replaced like any other
            if self.lookup(to).is_ok_and(|dst| !dst.dir) {
                renamed = self.backend.rename(from, to, false, true);
            }
        }
        // Also after a failure: the server may have done half of it, or all of it without an answer.
        self.cache.forget(from);
        self.cache.forget(to);
        renamed?;
        self.space_expires = None;
        // What was open as `to` is a removed file now: its content must not go over the new one's.
        self.detach(to);
        for h in self.handles.values_mut() {
            if h.path == from || src.dir && within(&h.path, from) {
                h.path.splice(..from.len(), to.iter().copied());
            }
        }
        Ok(())
    }

    /// Never 0 when the server does not say (1 TiB stands in).
    pub fn statfs(&mut self) -> Space {
        let now = self.host.now();
        if self.space_expires.is_none_or(|at| now >= at) {
            // Else what it said last: a full share is not an empty one.
            if let Some(said) = self.backend.space().filter(|s| s.total > 0) {
                self.space = Some(Space {
                    available: said.available.min(said.total),
                    ..said
                });
            }
            self.space_expires = Some(now + SPACE_TTL_MS);
        }
        self.space.unwrap_or(UNKNOWN_SPACE)
    }
}
