// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The file system over a fake server.

use std::cell::{Cell, RefCell, RefMut};
use std::collections::{BTreeMap, BTreeSet};
use std::fs::{self, File};
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::FileExt;
use std::path::PathBuf;
use std::rc::Rc;
use std::sync::atomic::{AtomicU32, Ordering};

use thimsy_base::sys::{
    EACCES, EBADF, EBUSY, EEXIST, EHOSTUNREACH, EINVAL, EIO, EISDIR, ENOENT, ENOSPC, ENOTDIR,
    ENOTEMPTY, EROFS, Room,
};

use super::name;
use crate::core::backend::{Backend, Space, Unreached, Upload};
use crate::core::fs_core::{
    FsCore, FsOptions, Host, RENAME_EXCHANGE, RENAME_NOREPLACE, S_IFDIR, S_IFREG, spool_keeps,
};
use crate::core::types::{Entry, Result};
use crate::core::url::{base_name, parent_path};

const MIB: usize = 1 << 20;

#[derive(Clone)]
struct Node {
    dir: bool,
    data: Vec<u8>,
}

fn data(content: &[u8]) -> Node {
    Node {
        dir: false,
        data: content.to_vec(),
    }
}

const FOLDER: Node = Node {
    dir: true,
    data: vec![],
};

/// What the last upload asked for.
#[derive(Clone, Copy, Default)]
struct Asked {
    keep_old: bool,
    content: u64,
}

pub struct Fake {
    nodes: BTreeMap<String, Node>,
    /// the nodes that are links, shown as what they point to
    links: BTreeSet<String>,
    /// the nodes that are named but not described
    refused: BTreeSet<String>,
    lists: u32,
    reads: u32,
    uploads: u32,
    dir_removals: u32,
    /// uploads fail with this
    upload_error: Option<i32>,
    /// of a failed upload, as FTP
    leaves_part: bool,
    last: Asked,
    /// what the last rename asked for
    may_replace: bool,
    /// sends as much as it is asked for, wherever
    endless: bool,
    /// for a rename
    case_blind: bool,
    /// a file no listing has
    unlisted: Option<String>,
    /// None: does not say
    pub space: Option<Space>,
    /// sends no more than this for one request
    most_per_read: usize,
    /// sends nothing from here on, whatever the file's size
    stops_at: usize,
    clock: Rc<Cell<i64>>,
    /// how far the clock goes while a listing or an upload is under way
    list_ms: i64,
    upload_ms: i64,
}

fn text(path: &[u8]) -> String {
    String::from_utf8(path.to_vec()).unwrap()
}

impl Fake {
    fn entry(&self, path: &str) -> Result<Entry> {
        let node = self.nodes.get(path).ok_or(ENOENT)?;
        Ok(Entry {
            name: base_name(path.as_bytes()).to_vec(),
            dir: node.dir,
            size: node.data.len() as u64,
            ..Entry::default()
        })
    }

    pub fn data(&self, path: &str) -> &str {
        str::from_utf8(&self.nodes[path].data).unwrap()
    }

    pub fn has(&self, path: &str) -> bool {
        self.nodes.contains_key(path)
    }
}

/// The server, which the test looks at while the file system has it.
struct Shared(Rc<RefCell<Fake>>);

impl Backend for Shared {
    fn probe(&mut self) -> std::result::Result<(), Unreached> {
        Ok(())
    }

    fn stat(&mut self, path: &[u8]) -> Result<Entry> {
        self.0.borrow().entry(&text(path))
    }

    fn list(&mut self, dir: &[u8]) -> Result<Vec<Entry>> {
        let mut s = self.0.borrow_mut();
        s.lists += 1;
        if !s.entry(&text(dir))?.dir {
            return Err(ENOTDIR);
        }
        let here = |path: &&String| {
            *path != "/" && parent_path(path.as_bytes()) == dir && s.unlisted.as_ref() != Some(path)
        };
        let list = s.nodes.keys().filter(here).map(|path| Entry {
            link: s.links.contains(path),
            error: s.refused.contains(path).then_some(EACCES),
            ..s.entry(path).unwrap()
        });
        let list = list.collect();
        s.clock.set(s.clock.get() + s.list_ms);
        Ok(list)
    }

    fn read(&mut self, path: &[u8], off: u64, len: usize) -> Result<Vec<u8>> {
        let mut s = self.0.borrow_mut();
        s.reads += 1;
        let node = s.nodes.get(&text(path)).ok_or(ENOENT)?;
        if s.endless {
            return Ok(vec![b'e'; len]);
        }
        let there = &node.data[..node.data.len().min(s.stops_at)];
        let rest = there.get(off as usize..).unwrap_or_default();
        Ok(rest[..rest.len().min(len).min(s.most_per_read)].to_vec())
    }

    fn upload(&mut self, path: &[u8], u: Upload) -> Result<()> {
        let mut s = self.0.borrow_mut();
        s.uploads += 1;
        s.last = Asked {
            keep_old: u.keep_old,
            content: u.content,
        };
        s.clock.set(s.clock.get() + s.upload_ms);
        if let Some(e) = s.upload_error {
            if s.leaves_part {
                s.nodes.insert(text(path), data(b"ha"));
            }
            return Err(e);
        }
        let mut content = vec![0; u.size as usize];
        u.file.read_exact_at(&mut content, 0).unwrap();
        s.nodes.insert(text(path), data(&content));
        Ok(())
    }

    fn make_dir(&mut self, path: &[u8]) -> Result<()> {
        let mut s = self.0.borrow_mut();
        if s.has(&text(path)) {
            return Err(EEXIST);
        }
        s.nodes.insert(text(path), FOLDER);
        Ok(())
    }

    fn remove_file(&mut self, path: &[u8]) -> Result<()> {
        let removed = self.0.borrow_mut().nodes.remove(&text(path));
        removed.map(drop).ok_or(ENOENT)
    }

    fn remove_dir(&mut self, path: &[u8]) -> Result<()> {
        self.0.borrow_mut().dir_removals += 1;
        self.remove_file(path)
    }

    fn rename(&mut self, from: &[u8], to: &[u8], _: bool, replace: bool) -> Result<()> {
        let mut s = self.0.borrow_mut();
        let (from, to) = (text(from), text(to));
        if s.case_blind {
            if from != to && from.eq_ignore_ascii_case(&to) {
                if !replace {
                    return Err(EEXIST);
                }
                s.nodes.remove(&from); // what is there under the new name goes first
                return Err(ENOENT);
            }
            let other = |path: &&String| **path != to && path.eq_ignore_ascii_case(&to);
            let other = s.nodes.keys().find(other).cloned();
            if let Some(other) = other {
                if !replace {
                    return Err(EEXIST);
                }
                s.nodes.remove(&other);
            }
        }
        s.may_replace = replace;
        if !replace && s.has(&to) {
            return Err(EEXIST);
        }
        let within = format!("{from}/");
        let moved: Vec<_> = s
            .nodes
            .extract_if(.., |path, _| *path == from || path.starts_with(&within))
            .collect();
        if moved.is_empty() {
            return Err(ENOENT);
        }
        for (path, node) in moved {
            s.nodes.insert(to.clone() + &path[from.len()..], node);
        }
        Ok(())
    }

    fn space(&mut self) -> Option<Space> {
        self.0.borrow().space
    }
}

/// The time, the pauses and the free space as the test has them.
#[derive(Clone)]
struct FakeHost {
    server: Rc<RefCell<Fake>>,
    clock: Rc<Cell<i64>>,
    spool_free: Rc<Cell<u64>>,
    spool_total: Rc<Cell<u64>>,
    pauses: Rc<Cell<u32>>,
    /// after so many pauses the server takes uploads again
    back_after: Rc<Cell<Option<u32>>>,
}

impl Host for FakeHost {
    fn now(&self) -> i64 {
        self.clock.get()
    }

    fn pause(&self, _: u64) {
        self.pauses.set(self.pauses.get() + 1);
        if self.back_after.get() == Some(self.pauses.get()) {
            self.server.borrow_mut().upload_error = None;
        }
    }

    fn spool_partition(&self, _: &File) -> Option<Room> {
        Some(Room {
            free: self.spool_free.get(),
            total: self.spool_total.get(),
        })
    }
}

pub struct Rig {
    host: FakeHost,
    spool: PathBuf,
    pub fs: FsCore,
}

impl Drop for Rig {
    /// Nothing is ever left in the spool folder.
    fn drop(&mut self) {
        let removed = fs::remove_dir(&self.spool);
        if !std::thread::panicking() {
            removed.unwrap();
        }
    }
}

impl Rig {
    fn new() -> Self {
        Self::with(false)
    }

    fn with(read_only: bool) -> Self {
        Self::owned_by(read_only, 1000, 1003)
    }

    pub fn owned_by(read_only: bool, uid: u32, gid: u32) -> Self {
        static COUNT: AtomicU32 = AtomicU32::new(0);
        let count = COUNT.fetch_add(1, Ordering::Relaxed);
        let name = format!("thimsy-sharefs-{}-{count}", std::process::id());
        let spool = std::env::temp_dir().join(name);
        fs::create_dir(&spool).unwrap();
        let clock = Rc::new(Cell::new(0));
        let server = Rc::new(RefCell::new(Fake {
            nodes: BTreeMap::from([
                ("/".to_owned(), FOLDER),
                ("/games".to_owned(), FOLDER),
                ("/games/a.bin".to_owned(), data(&[b'a'; 600 * 1024])),
                ("/es_settings.xml".to_owned(), data(b"old")),
            ]),
            links: BTreeSet::new(),
            refused: BTreeSet::new(),
            lists: 0,
            reads: 0,
            uploads: 0,
            dir_removals: 0,
            upload_error: None,
            leaves_part: false,
            last: Asked::default(),
            may_replace: false,
            endless: false,
            case_blind: false,
            unlisted: None,
            space: None,
            most_per_read: usize::MAX,
            stops_at: usize::MAX,
            clock: Rc::clone(&clock),
            list_ms: 0,
            upload_ms: 0,
        }));
        let host = FakeHost {
            server: Rc::clone(&server),
            clock,
            spool_free: Rc::new(Cell::new(1 << 40)),
            spool_total: Rc::new(Cell::new(1 << 40)),
            pauses: Rc::default(),
            back_after: Rc::default(),
        };
        let options = FsOptions {
            read_only,
            spool_dir: spool.as_os_str().as_bytes().to_vec(),
            uid,
            gid,
        };
        Self {
            fs: FsCore::new(Box::new(Shared(server)), options, Box::new(host.clone())),
            host,
            spool,
        }
    }

    pub fn server(&self) -> RefMut<'_, Fake> {
        self.host.server.borrow_mut()
    }

    fn put(&self, path: &str, content: &[u8]) {
        self.server().nodes.insert(path.to_owned(), data(content));
    }

    fn wait(&self, ms: i64) {
        self.host.clock.set(self.host.clock.get() + ms);
    }

    fn pauses(&self) -> u32 {
        self.host.pauses.get()
    }

    fn size(&mut self, path: &str) -> Result<u64> {
        self.fs.getattr(path.as_bytes(), 0).map(|a| a.size)
    }

    fn list(&mut self, path: &str) -> Result<Vec<Entry>> {
        self.fs.readdir(path.as_bytes())
    }

    fn open(&mut self, path: &str) -> Result<u64> {
        self.fs.open(path.as_bytes(), false, false)
    }

    fn open_to_change(&mut self, path: &str) -> Result<u64> {
        self.fs.open(path.as_bytes(), true, false)
    }

    /// O_WRONLY | O_TRUNC
    fn open_anew(&mut self, path: &str) -> Result<u64> {
        self.fs.open(path.as_bytes(), true, true)
    }

    fn create(&mut self, path: &str) -> Result<u64> {
        self.fs.create(path.as_bytes())
    }

    fn read(&mut self, fh: u64, size: usize, off: u64) -> Result<Vec<u8>> {
        let mut buf = vec![0; size];
        let n = self.fs.read(fh, &mut buf, off)?;
        buf.truncate(n);
        Ok(buf)
    }

    fn rename(&mut self, from: &str, to: &str) -> Result<()> {
        self.fs.rename(from.as_bytes(), to.as_bytes(), 0)
    }

    fn rename_with(&mut self, from: &str, to: &str, flags: u32) -> Result<()> {
        self.fs.rename(from.as_bytes(), to.as_bytes(), flags)
    }

    fn unlink(&mut self, path: &str) -> Result<()> {
        self.fs.unlink(path.as_bytes())
    }

    fn mkdir(&mut self, path: &str) -> Result<()> {
        self.fs.mkdir(path.as_bytes())
    }

    fn rmdir(&mut self, path: &str) -> Result<()> {
        self.fs.rmdir(path.as_bytes())
    }

    fn truncate(&mut self, path: &str, size: u64, fh: u64) -> Result<()> {
        self.fs.truncate(path.as_bytes(), size, fh)
    }
}

const SETTINGS: &str = "/es_settings.xml";
const A: &str = "/games/a.bin";

#[test]
fn attributes_come_a_folder_at_a_time() {
    let mut r = Rig::new();
    let own = r.fs.getattr(b"/", 0).unwrap();
    assert_eq!(own.mode, S_IFDIR | 0o775);
    assert_eq!((own.uid, own.gid), (1000, 1003));
    let a = r.fs.getattr(A.as_bytes(), 0).unwrap();
    assert_eq!(a.mode, S_IFREG | 0o664);
    assert_eq!(a.size, 600 * 1024);
    assert_eq!(r.server().lists, 1);
    assert_eq!(r.size("/games/missing"), Err(ENOENT));
    assert_eq!(r.server().lists, 1); // the listing answered
    assert_eq!(r.list("/games").unwrap().len(), 1);
    assert_eq!(r.server().lists, 1);
    assert_eq!(r.list(SETTINGS), Err(ENOTDIR));
    r.wait(10000); // expired: asked again
    assert!(r.size(A).is_ok());
    assert_eq!(r.server().lists, 3); // "/" for es_settings.xml's folder before, "/games" now
}

#[test]
fn reads_ahead() {
    const PART: usize = 128 * 1024;
    let mut r = Rig::new();
    let fh = r.open(A).unwrap();
    for i in 0..4 {
        assert_eq!(r.read(fh, PART, i * PART as u64).unwrap().len(), PART);
    }
    assert_eq!(r.server().reads, 2); // 256 KiB at a time
    let end = r.read(fh, PART, 512 * 1024).unwrap();
    assert_eq!(end, vec![b'a'; 88 * 1024]);
    assert_eq!(r.read(fh, PART, 600 * 1024).unwrap(), b"");
    assert_eq!(r.server().reads, 3);
    assert_eq!(r.fs.release(fh), Ok(()));
    assert_eq!(r.read(fh, 1, 0), Err(EBADF));
    assert_eq!(r.open("/games"), Err(EISDIR));
}

#[test]
fn a_server_that_sends_less_than_asked_ends_no_file_early() {
    let mut r = Rig::new();
    let mut content: Vec<u8> = (0..600 * 1024).map(|i| b'a' + (i % 23) as u8).collect();
    r.put(A, &content);
    r.server().most_per_read = 100 * 1024;
    let fh = r.open(A).unwrap();
    let mut got = vec![];
    loop {
        let part = r.read(fh, 128 * 1024, got.len() as u64).unwrap();
        if part.is_empty() {
            break;
        }
        got.extend(part);
    }
    assert!(got == content);
    r.fs.release(fh).unwrap();
    // Changed in place (a memory card): the whole file goes back, not its first part.
    let fh = r.open_to_change(A).unwrap();
    assert_eq!(r.fs.write(fh, b"X", 0), Ok(1));
    r.fs.release(fh).unwrap();
    content[0] = b'X';
    assert!(r.server().nodes[A].data == content);
}

#[test]
fn a_server_that_stops_before_the_end_is_an_error() {
    let mut r = Rig::new();
    r.server().stops_at = 300 * 1024; // of 600
    let fh = r.open(A).unwrap();
    assert_eq!(r.read(fh, 128 * 1024, 0).unwrap().len(), 128 * 1024);
    assert_eq!(r.read(fh, 128 * 1024, 256 * 1024), Err(EIO));
    r.fs.release(fh).unwrap();
    // Nothing is sent back from half a file.
    assert_eq!(r.open_to_change(A), Err(EIO));
    assert_eq!(r.truncate(A, 400 * 1024, 0), Err(EIO));
    assert_eq!(r.fs.open_handles(), 0);
    assert_eq!(r.server().uploads, 0);
}

#[test]
fn a_file_made_shorter_on_the_server_ends_where_it_ends_now() {
    let mut r = Rig::new();
    let fh = r.open(A).unwrap();
    r.put(A, b"short");
    assert_eq!(r.read(fh, 16, 0).unwrap(), b"short");
    assert_eq!(r.read(fh, 16, 5).unwrap(), b"");
    assert_eq!(r.size(A), Ok(5));
    assert_eq!(r.fs.release(fh), Ok(()));
}

#[test]
fn a_slow_listing_is_kept_from_when_it_came() {
    let mut r = Rig::new();
    r.server().list_ms = 12000; // longer than a listing is kept
    r.list("/games").unwrap();
    assert_eq!(r.server().lists, 2); // "/" for the folder itself, then its own
    assert!(r.size(A).is_ok());
    assert_eq!(r.size("/games/missing"), Err(ENOENT));
    assert_eq!(r.server().lists, 2);
}

/// libfuse gives no path for such a file (fuse.rs makes it empty), only the handle.
#[test]
fn a_file_removed_while_it_is_open() {
    let mut r = Rig::new();
    let reader = r.open(A).unwrap();
    r.unlink(A).unwrap();
    assert_eq!(r.read(reader, 1, 0), Err(ENOENT));
    assert_eq!(r.server().reads, 0); // an empty path is the share's folder: never asked for
    assert_eq!(r.fs.getattr(b"", reader), Err(ENOENT));
    assert_eq!(r.fs.release(reader), Ok(()));
    // Two new files, removed before they were ever sent: each handle keeps its own content.
    let one = r.create("/one").unwrap();
    let two = r.create("/two").unwrap();
    assert_eq!(r.fs.write(one, b"1", 0), Ok(1));
    assert_eq!(r.fs.write(two, b"22", 0), Ok(2));
    assert_eq!(r.unlink("/one"), Ok(()));
    assert_eq!(r.unlink("/two"), Ok(()));
    assert_eq!(r.fs.getattr(b"", two).unwrap().size, 2);
    assert_eq!(r.size("/two"), Err(ENOENT));
    assert_eq!(r.fs.release(one), Ok(()));
    assert_eq!(r.fs.release(two), Ok(()));
    assert_eq!(r.server().uploads, 0);
}

/// ES-DE and Nano save a settings file this way.
#[test]
fn a_temporary_file_renamed_over_the_old_one() {
    const TEMPORARY: &str = "/es_settings.xml.tmp";
    let mut r = Rig::new();
    let fh = r.create(TEMPORARY).unwrap();
    assert!(r.size(TEMPORARY).is_ok()); // there before it is sent
    let list = r.list("/").unwrap();
    assert!(list.iter().any(|e| name(e) == "es_settings.xml.tmp"));
    assert_eq!(r.fs.write(fh, b"new settings", 0), Ok(12));
    assert_eq!(r.fs.getattr(TEMPORARY.as_bytes(), fh).unwrap().size, 12);
    assert_eq!(r.server().uploads, 0);
    r.fs.flush(fh).unwrap(); // close()
    assert_eq!(r.server().uploads, 1);
    assert_eq!(r.server().data(TEMPORARY), "new settings");
    r.fs.release(fh).unwrap();
    assert_eq!(r.server().uploads, 1); // nothing changed since
    r.rename(TEMPORARY, SETTINGS).unwrap();
    assert_eq!(r.server().data(SETTINGS), "new settings");
    assert!(!r.server().has(TEMPORARY));
    assert_eq!(r.size(SETTINGS), Ok(12));
    assert_eq!(r.size(TEMPORARY), Err(ENOENT));
}

#[test]
fn a_rename_of_a_file_still_being_written_sends_it_first() {
    let mut r = Rig::new();
    let fh = r.create("/new.txt").unwrap();
    assert_eq!(r.fs.write(fh, b"abc", 0), Ok(3));
    r.rename("/new.txt", "/moved.txt").unwrap();
    assert_eq!(r.server().data("/moved.txt"), "abc");
    assert_eq!(r.fs.write(fh, b"d", 3), Ok(1));
    r.fs.release(fh).unwrap(); // the handle followed the rename
    assert_eq!(r.server().data("/moved.txt"), "abcd");
    assert!(!r.server().has("/new.txt"));
}

/// CU-WEBDAV-15: a new file not sent yet is only in its writer's spool; once its attributes left the cache, a second
/// open still finds it, reading or writing.
#[test]
fn opening_a_file_still_being_written_sends_it_first() {
    let mut r = Rig::new();
    let writer = r.create("/new.txt").unwrap();
    assert_eq!(r.fs.write(writer, b"abc", 0), Ok(3));
    r.wait(10000); // the attribute create() put has expired
    let reader = r.open("/new.txt").unwrap();
    assert_eq!(r.server().uploads, 1);
    assert_eq!(r.server().data("/new.txt"), "abc");
    assert_eq!(r.read(reader, 8, 0).unwrap(), b"abc");
    r.fs.release(reader).unwrap();
    assert_eq!(r.fs.write(writer, b"d", 3), Ok(1));
    r.wait(10000);
    let second = r.open_to_change("/new.txt").unwrap(); // starts from what the first one had
    assert_eq!(r.server().data("/new.txt"), "abcd");
    assert_eq!(r.fs.write(second, b"X", 0), Ok(1));
    r.fs.release(second).unwrap();
    assert_eq!(r.server().data("/new.txt"), "Xbcd");
    r.fs.release(writer).unwrap(); // nothing written since its last send: not sent again
    assert_eq!(r.server().data("/new.txt"), "Xbcd");
}

#[test]
fn opening_for_writing_starts_from_the_servers_file() {
    let mut r = Rig::new();
    let fh = r.open_to_change(SETTINGS).unwrap();
    assert_eq!(r.fs.write(fh, b"n", 0), Ok(1));
    r.fs.release(fh).unwrap();
    assert_eq!(r.server().data(SETTINGS), "nld");
    let fh = r.open_anew(SETTINGS).unwrap();
    r.fs.release(fh).unwrap(); // truncated: sent empty even with nothing written
    assert_eq!(r.server().data(SETTINGS), "");
    // A failed send is the close's error.
    r.server().upload_error = Some(EIO);
    let fh = r.open_to_change(SETTINGS).unwrap();
    assert_eq!(r.fs.write(fh, b"x", 0), Ok(1));
    assert_eq!(r.fs.flush(fh), Err(EIO));
    assert_eq!(r.fs.release(fh), Err(EIO));
    assert_eq!(r.fs.open_handles(), 0);
}

#[test]
fn truncate_without_a_handle() {
    let mut r = Rig::new();
    r.truncate(SETTINGS, 1, 0).unwrap();
    assert_eq!(r.server().data(SETTINGS), "o");
    r.truncate(SETTINGS, 0, 0).unwrap();
    assert_eq!(r.server().data(SETTINGS), "");
    assert_eq!(r.truncate("/games", 0, 0), Err(EISDIR));
}

#[test]
fn folders_and_removals() {
    let mut r = Rig::new();
    r.mkdir("/saves").unwrap();
    assert!(r.server().nodes["/saves"].dir);
    assert_eq!(r.mkdir("/saves"), Err(EEXIST));
    assert_eq!(r.rmdir("/games"), Err(ENOTEMPTY)); // never a DELETE of a folder with things in it
    assert_eq!(r.server().dir_removals, 0);
    assert_eq!(r.rmdir(SETTINGS), Err(ENOTDIR));
    assert_eq!(r.unlink("/games"), Err(EISDIR));
    r.unlink(A).unwrap();
    r.rmdir("/games").unwrap();
    assert!(!r.server().has("/games"));
    assert_eq!(r.size("/games"), Err(ENOENT));
    assert_eq!(r.rmdir("/"), Err(EBUSY));
}

/// A save the server holds back for now must not read as missing: the emulator would start a new one.
#[test]
fn a_file_the_server_refuses_is_neither_shown_nor_missing() {
    let mut r = Rig::new();
    r.server().refused.insert(A.to_owned());
    assert_eq!(r.list("/games"), Ok(vec![]));
    assert_eq!(r.size(A), Err(EACCES)); // from the listing kept
    r.wait(10000);
    assert_eq!(r.size(A), Err(EACCES)); // asked again
    assert_eq!(r.rename(SETTINGS, A), Err(EACCES));
    assert_eq!(r.server().data(SETTINGS), "old");
    // The folder looks empty, but is not.
    assert_eq!(r.rmdir("/games"), Err(ENOTEMPTY));
    r.mkdir("/other").unwrap();
    assert_eq!(r.rename("/other", "/games"), Err(ENOTEMPTY));
    assert_eq!(r.server().dir_removals, 0);
    assert!(r.server().has(A));
}

#[test]
fn removing_a_linked_folder_removes_only_the_link() {
    let mut r = Rig::new();
    r.server().links.insert("/games".to_owned());
    // In use, and not empty: neither matters, and what it holds stays.
    assert_eq!(r.rmdir("/games"), Ok(()));
    assert_eq!(r.server().dir_removals, 0);
    assert!(!r.server().has("/games"));
    assert!(r.server().has(A));
    assert_eq!(r.size("/games"), Err(ENOENT));
}

#[test]
fn rename_rules() {
    let mut r = Rig::new();
    assert_eq!(r.rename(SETTINGS, "/games"), Err(EISDIR));
    assert_eq!(r.rename("/games", SETTINGS), Err(ENOTDIR));
    assert_eq!(r.rename_with(SETTINGS, A, RENAME_NOREPLACE), Err(EEXIST));
    assert_eq!(r.rename_with(SETTINGS, "/x", RENAME_EXCHANGE), Err(EINVAL));
    assert_eq!(r.rename("/games", "/games/inner"), Err(EINVAL));
    assert_eq!(r.rename("/missing", "/x"), Err(ENOENT));
    r.rename("/games", "/roms").unwrap();
    assert!(r.server().has("/roms/a.bin"));
    assert!(r.size("/roms/a.bin").is_ok());
    assert_eq!(r.size(A), Err(ENOENT));
}

#[test]
fn a_read_only_share_refuses_changes() {
    let mut r = Rig::with(true);
    let a = r.fs.getattr(SETTINGS.as_bytes(), 0).unwrap();
    assert_eq!(a.mode, S_IFREG | 0o444);
    assert_eq!(r.open_to_change(SETTINGS), Err(EROFS));
    assert_eq!(r.create("/x"), Err(EROFS));
    assert_eq!(r.mkdir("/x"), Err(EROFS));
    assert_eq!(r.unlink(SETTINGS), Err(EROFS));
    assert_eq!(r.rename(SETTINGS, "/y"), Err(EROFS));
    assert_eq!(r.truncate(SETTINGS, 0, 0), Err(EROFS));
    let fh = r.open(SETTINGS).unwrap();
    assert_eq!(r.fs.release(fh), Ok(()));
}

#[test]
fn space_is_never_zero() {
    let mut r = Rig::new();
    let unknown = Space {
        total: 1 << 40,
        available: 1 << 40,
    };
    assert_eq!(r.fs.statfs(), unknown);
}

/// The File Explorer replaces a save (written beside it, then renamed over it) while a game has it open.
#[test]
fn what_was_open_under_a_replaced_name_neither_writes_nor_reads_the_new_file() {
    let mut r = Rig::new();
    let game = r.open_to_change(SETTINGS).unwrap();
    let reader = r.open(SETTINGS).unwrap();
    assert_eq!(r.fs.write(game, b"game", 0), Ok(4));
    let copy = r.create("/copy.tmp").unwrap();
    assert_eq!(r.fs.write(copy, b"pasted", 0), Ok(6));
    r.fs.release(copy).unwrap();
    r.rename("/copy.tmp", SETTINGS).unwrap();
    assert_eq!(r.fs.release(game), Ok(()));
    assert_eq!(r.server().data(SETTINGS), "pasted");
    assert_eq!(r.read(reader, 1, 0), Err(ENOENT));
    assert_eq!(r.fs.release(reader), Ok(()));
}

#[test]
fn a_reader_goes_on_with_what_was_sent_since() {
    let mut r = Rig::new();
    let reader = r.open(SETTINGS).unwrap();
    assert_eq!(r.read(reader, 8, 0).unwrap(), b"old");
    let writer = r.open_anew(SETTINGS).unwrap();
    assert_eq!(r.fs.write(writer, b"newer", 0), Ok(5));
    r.fs.release(writer).unwrap();
    assert_eq!(r.read(reader, 8, 0).unwrap(), b"newer");
    assert_eq!(r.fs.release(reader), Ok(()));
}

/// A save written as the Wi-Fi drops: the content is gone after the last close.
#[test]
fn a_last_send_waits_for_the_server() {
    let mut r = Rig::new();
    let fh = r.open_anew(SETTINGS).unwrap();
    assert_eq!(r.fs.write(fh, b"saved", 0), Ok(5));
    r.server().upload_error = Some(EIO);
    r.host.back_after.set(Some(2));
    assert_eq!(r.fs.flush(fh), Err(EIO));
    assert_eq!(r.pauses(), 0); // a program that looks at close's answer has it at once
    assert_eq!(r.fs.release(fh), Ok(()));
    assert_eq!(r.pauses(), 2);
    assert_eq!(r.server().data(SETTINGS), "saved");
    // A server that stays away holds up one file, not every one after it.
    r.host.back_after.set(None);
    r.host.pauses.set(0);
    r.server().upload_error = Some(EIO);
    for _ in 0..2 {
        let fh = r.open_anew(SETTINGS).unwrap();
        assert_eq!(r.fs.release(fh), Err(EIO));
        assert_eq!(r.pauses(), 3);
    }
}

/// A server that is off takes 10 s to say so, each time, and the share answers nothing meanwhile.
#[test]
fn a_last_send_begins_no_try_after_ten_seconds() {
    let mut r = Rig::new();
    r.server().upload_error = Some(EHOSTUNREACH);
    r.server().upload_ms = 10000;
    let fh = r.open_anew(SETTINGS).unwrap();
    assert_eq!(r.fs.release(fh), Err(EHOSTUNREACH));
    assert_eq!(r.server().uploads, 2);
    assert_eq!(r.pauses(), 1);
}

#[test]
fn a_last_send_is_tried_again_when_busy_and_not_when_refused() {
    let mut r = Rig::new();
    r.server().upload_error = Some(EACCES);
    let fh = r.open_anew(SETTINGS).unwrap();
    assert_eq!(r.fs.release(fh), Err(EACCES));
    assert_eq!(r.pauses(), 0);
    r.server().upload_error = Some(EBUSY);
    r.host.back_after.set(Some(1));
    let fh = r.open_anew(SETTINGS).unwrap();
    assert_eq!(r.fs.write(fh, b"saved", 0), Ok(5));
    assert_eq!(r.fs.release(fh), Ok(()));
    assert_eq!(r.pauses(), 1);
    assert_eq!(r.server().data(SETTINGS), "saved");
}

#[test]
fn after_a_failed_send_the_server_is_asked() {
    let mut r = Rig::new();
    r.server().upload_error = Some(EIO);
    r.server().leaves_part = true;
    let fh = r.open_anew(SETTINGS).unwrap();
    assert_eq!(r.fs.release(fh), Err(EIO));
    assert_eq!(r.size(SETTINGS), Ok(2)); // not the 3 of before
    // A copy that failed removes its new file: the part of it on the server goes too.
    let fh = r.create("/copy.tmp").unwrap();
    assert_eq!(r.fs.flush(fh), Err(EIO));
    assert!(r.server().has("/copy.tmp"));
    assert_eq!(r.unlink("/copy.tmp"), Ok(()));
    assert!(!r.server().has("/copy.tmp"));
    assert_eq!(r.fs.release(fh), Ok(()));
}

#[test]
fn an_old_file_is_kept_until_the_new_one_is_there_but_a_link_is_written_through() {
    let mut r = Rig::new();
    let fh = r.create("/new.sav").unwrap();
    r.fs.release(fh).unwrap();
    assert!(!r.server().last.keep_old);
    let fh = r.open_anew("/new.sav").unwrap();
    r.fs.release(fh).unwrap();
    assert!(r.server().last.keep_old);
    r.server().links.insert(SETTINGS.to_owned());
    r.wait(10000);
    for _ in 0..2 {
        // The second time from what the mount noted of the first.
        r.server().last.keep_old = true;
        let fh = r.open_anew(SETTINGS).unwrap();
        r.fs.release(fh).unwrap();
        assert!(!r.server().last.keep_old);
    }
}

/// The data partition has 128 MiB: a quarter stays free, not the 128 MiB of a large one, which no write could ever
/// leave.
#[test]
fn a_small_data_partition_keeps_a_quarter_free() {
    let mut r = Rig::new();
    r.put("/big.bin", &vec![b'b'; 17 * MIB]);
    r.host.spool_total.set(128 << 20);
    r.host.spool_free.set(48 << 20); // 32 are kept
    assert_eq!(r.open_to_change("/big.bin"), Err(ENOSPC));
    r.host.spool_free.set(50 << 20);
    let fh = r.open_to_change("/big.bin").unwrap();
    r.fs.release(fh).unwrap();
    assert_eq!(spool_keeps(1 << 40), 128 << 20);
}

#[test]
fn a_download_stays_within_the_servers_size_and_the_free_space() {
    let mut r = Rig::new();
    r.put("/big.bin", &vec![b'b'; 17 * MIB]);
    r.host.spool_free.set(130 << 20); // 128 are kept
    assert_eq!(r.open_to_change("/big.bin"), Err(ENOSPC));
    assert_eq!(r.server().reads, 0);
    r.truncate("/big.bin", 4, 0).unwrap(); // only what stays is fetched
    assert_eq!(r.server().data("/big.bin"), "bbbb");
    // A save is written however full the partition is; a game being copied stops.
    r.host.spool_free.set(0);
    let piece = vec![b'p'; MIB];
    let fh = r.create("/copy.tmp").unwrap();
    for i in 0..16 {
        assert_eq!(r.fs.write(fh, &piece, i * MIB as u64), Ok(MIB));
    }
    assert_eq!(r.fs.write(fh, &piece, 16 * MIB as u64), Err(ENOSPC));
    r.unlink("/copy.tmp").unwrap();
    r.fs.release(fh).unwrap();
    // Grown since it was looked up: whole. A server that never ends: an error.
    r.host.spool_free.set(1 << 40);
    assert!(r.size(A).is_ok());
    r.put(A, &vec![b'g'; 2 * MIB + 5]);
    let fh = r.open_to_change(A).unwrap();
    let a = r.fs.getattr(A.as_bytes(), fh).unwrap();
    assert_eq!(a.size, 2 * MIB as u64 + 5);
    r.fs.release(fh).unwrap();
    r.server().endless = true;
    assert_eq!(r.open_to_change(A), Err(EIO));
    assert_eq!(r.fs.open_handles(), 0);
}

#[test]
fn a_listing_has_the_size_of_a_file_being_written() {
    let mut r = Rig::new();
    let fh = r.open_to_change(SETTINGS).unwrap();
    assert_eq!(r.fs.write(fh, b" and more", 3), Ok(9));
    let list = r.list("/").unwrap();
    assert_eq!(list.len(), 2);
    let files: Vec<_> = list.iter().filter(|e| !e.dir).map(|e| e.size).collect();
    assert_eq!(files, [12]);
    r.fs.release(fh).unwrap();
}

#[test]
fn a_folder_with_a_file_being_written_is_not_empty() {
    let mut r = Rig::new();
    r.mkdir("/saves").unwrap();
    r.mkdir("/other").unwrap();
    let fh = r.create("/saves/new.sav").unwrap();
    assert_eq!(r.rmdir("/saves"), Err(ENOTEMPTY));
    assert_eq!(r.rename("/other", "/saves"), Err(ENOTEMPTY));
    r.fs.release(fh).unwrap();
    assert!(r.server().has("/saves/new.sav"));
}

/// Windows' FTP servers, and shares on a disk that does not tell capitals apart.
#[test]
fn changing_only_capitals_never_removes_the_file() {
    let mut r = Rig::new();
    r.server().case_blind = true;
    assert_eq!(r.rename(SETTINGS, "/ES_settings.xml"), Err(EEXIST));
    assert_eq!(r.server().data(SETTINGS), "old");
    // The server may know the capitals of other alphabets too.
    r.put("/Pok\u{e9}.sav", b"caught");
    r.wait(10000);
    assert_eq!(r.rename("/Pok\u{e9}.sav", "/POK\u{c9}.sav"), Ok(()));
    assert!(!r.server().may_replace);
}

/// A save copied from a PC is "ZELDA.srm" there, and the program here writes "Zelda.srm".
#[test]
fn a_temporary_file_replaces_the_old_one_under_other_capitals() {
    let mut r = Rig::new();
    r.server().case_blind = true;
    r.put("/ES_settings.xml.tmp", b"new");
    let (from, to) = ("/ES_settings.xml.tmp", "/ES_settings.xml");
    assert_eq!(r.rename_with(from, to, RENAME_NOREPLACE), Err(EEXIST));
    r.rename(from, to).unwrap();
    assert_eq!(r.server().data(to), "new");
    assert!(!r.server().has(SETTINGS));
}

#[test]
fn a_file_that_came_since_the_listing_is_replaced() {
    let mut r = Rig::new();
    assert!(r.size(SETTINGS).is_ok());
    r.put("/x.sav", b"from another device");
    assert_eq!(
        r.rename_with(SETTINGS, "/x.sav", RENAME_NOREPLACE),
        Err(EEXIST)
    );
    assert!(r.size(SETTINGS).is_ok());
    r.put("/y.sav", b"later still");
    r.rename(SETTINGS, "/y.sav").unwrap();
    assert_eq!(r.server().data("/y.sav"), "old");
    // Under a name that could be the file's own, only one that the server lists.
    assert!(r.size("/y.sav").is_ok());
    r.put("/Y.sav", b"another file");
    r.server().unlisted = Some("/Y.sav".to_owned());
    assert_eq!(r.rename("/y.sav", "/Y.sav"), Err(EEXIST));
    assert!(r.size("/y.sav").is_ok());
    r.server().unlisted = None;
    r.rename("/y.sav", "/Y.sav").unwrap();
    assert_eq!(r.server().data("/Y.sav"), "old");
}

/// 100 MiB free of which 128 are to stay: a state of 30 MiB written over an old one.
#[test]
fn a_file_with_a_refused_write_is_not_sent() {
    const STATE: &str = "/x.state";
    fn fill(r: &mut Rig, fh: u64) {
        let piece = vec![b'p'; MIB];
        for i in 0..16 {
            assert_eq!(r.fs.write(fh, &piece, i * MIB as u64), Ok(MIB));
        }
        assert_eq!(r.fs.write(fh, &piece, 16 * MIB as u64), Err(ENOSPC));
    }
    let mut r = Rig::new();
    r.put(STATE, b"old state");
    r.host.spool_free.set(100 << 20);
    let fh = r.open_anew(STATE).unwrap();
    fill(&mut r, fh);
    assert_eq!(r.fs.write(fh, b"end", 0), Ok(3)); // that later ones work changes nothing
    assert_eq!(r.fs.flush(fh), Err(ENOSPC));
    assert_eq!(r.fs.release(fh), Err(ENOSPC));
    assert_eq!(r.pauses(), 0);
    assert_eq!(r.server().uploads, 0);
    assert_eq!(r.server().data(STATE), "old state");
    assert_eq!(r.size(STATE), Ok(9));
    // A new one is not renamed over the old, and is gone once it is closed.
    let fh = r.create("/x.tmp").unwrap();
    fill(&mut r, fh);
    assert_eq!(r.rename("/x.tmp", STATE), Err(ENOSPC));
    assert_eq!(r.fs.release(fh), Err(ENOSPC));
    assert_eq!(r.rename("/x.tmp", STATE), Err(ENOENT));
    assert_eq!(r.server().data(STATE), "old state");
    // Started again, or without what is missing: sent.
    let fh = r.open_anew(STATE).unwrap();
    fill(&mut r, fh);
    r.truncate(STATE, 17 * MIB as u64, fh).unwrap();
    assert_eq!(r.fs.flush(fh), Err(ENOSPC));
    r.truncate(STATE, 0, fh).unwrap();
    assert_eq!(r.fs.write(fh, b"small", 0), Ok(5));
    assert_eq!(r.fs.release(fh), Ok(()));
    assert_eq!(r.server().data(STATE), "small");
}

/// By this the backend knows a second try.
#[test]
fn a_send_says_which_content_it_is() {
    let mut r = Rig::new();
    r.server().upload_error = Some(EIO);
    let fh = r.open_anew(SETTINGS).unwrap();
    assert_eq!(r.fs.write(fh, b"saved", 0), Ok(5));
    assert_eq!(r.fs.flush(fh), Err(EIO));
    let first = r.server().last.content;
    assert_ne!(first, 0);
    assert_eq!(r.fs.flush(fh), Err(EIO));
    assert_eq!(r.server().last.content, first);
    assert_eq!(r.fs.write(fh, b"S", 0), Ok(1));
    r.server().upload_error = None;
    assert_eq!(r.fs.flush(fh), Ok(()));
    assert_ne!(r.server().last.content, first);
    assert_eq!(r.fs.release(fh), Ok(()));
}

#[test]
fn space_stays_what_the_server_said_and_is_asked_again_after_a_delete() {
    let mut r = Rig::new();
    let said = |available| Space {
        total: 1000,
        available,
    };
    r.server().space = Some(said(10));
    assert_eq!(r.fs.statfs(), said(10));
    r.server().space = Some(said(500));
    r.unlink(A).unwrap();
    assert_eq!(r.fs.statfs(), said(500));
    r.server().space = None; // no answer
    r.wait(30000);
    assert_eq!(r.fs.statfs(), said(500));
}
