// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A zip of a file or a folder beside it (nanoarc::compressToZip).

use std::collections::{HashSet, VecDeque};
use std::fs::{File, Metadata};
use std::io::{ErrorKind, Read};
use std::os::fd::{AsFd, OwnedFd};
use std::os::unix::fs::MetadataExt;

use nano_sys::dir::{
    self, O_CREAT, O_DIRECTORY, O_EXCL, O_NOFOLLOW, O_NONBLOCK, O_RDONLY, O_WRONLY,
};
use nano_sys::errno::{self, EEXIST};
use nano_sys::space;

use super::folders::{self, beside, inside, open_under};
use super::names::{MOST_NUMBERED, is_utf8, numbered};
use super::{Ended, Fault, Watch};
use crate::files::{folder_of, name_of};

/// Folders inside each other that are gone into.
const DEEPEST: usize = 256;
const TMPFS: i64 = 0x0102_1994;
/// What is read of a file at once.
const PIECE: usize = 1 << 16;

/// The C++ side, which writes the zip (libziparchive's ZipWriter). Each answers None, or the number of the error.
pub trait Packer {
    /// The new file that all goes to, which is the packer's from here on.
    fn open(&self, file: OwnedFd) -> Option<i32>;
    /// A file, or a folder whose name ends with a slash.
    fn begin(&self, name: &[u8], folder: bool, modified: i64) -> Option<i32>;
    fn bytes(&self, bytes: &[u8]) -> Option<i32>;
    fn end(&self) -> Option<i32>;
    /// The zip's own list.
    fn finish(&self) -> Option<i32>;
    /// Closes the file; `keep`: once all of it is on the drive.
    fn close(&self, keep: bool) -> Option<i32>;
}

/// nanoarc::CompressResult
#[derive(Debug)]
pub struct Compressed {
    pub ended: Ended,
    pub path: Vec<u8>,
    /// What the error is about.
    pub detail: Vec<u8>,
    pub links: usize,
}
crate::wire_struct!(Compressed {
    ended,
    path,
    detail,
    links
});

/// What failed, and the text that goes with it.
type Failure = (Fault, Vec<u8>);

fn alone(fault: Fault) -> Failure {
    (fault, Vec::new())
}

/// Of a write that failed with this error number.
fn unwritten(number: i32) -> Failure {
    (Fault::of_write(number), errno::text(number).into_bytes())
}

struct Item {
    /// Where it is under the source, "" for the source itself.
    path: Vec<u8>,
    /// Its name in the zip.
    name: Vec<u8>,
    is_dir: bool,
    size: u64,
    modified: i64,
}

pub fn compress(packer: &impl Packer, watch: &impl Watch, source: &[u8]) -> Compressed {
    let mut zip = Zip {
        source,
        watch,
        root: None,
        items: Vec::new(),
        size: 0,
        overhead: 22,
        links: 0,
        path: Vec::new(),
    };
    let result = zip.make(packer);
    let (ended, detail) = match result {
        Ok(()) => (Ok(()), Vec::new()),
        Err((fault, detail)) => (Err(fault), detail),
    };
    Compressed {
        ended: Ended(ended),
        path: zip.path,
        detail,
        links: zip.links,
    }
}

struct Zip<'a, W> {
    source: &'a [u8],
    watch: &'a W,
    /// The source where it is a folder, held open: everything in it is reached from here and never through a link, so one
    /// put in a folder's place meanwhile cannot bring files from elsewhere into the zip.
    root: Option<OwnedFd>,
    items: Vec<Item>,
    /// All the files' bytes, and what the zip has beside them.
    size: u64,
    overhead: u64,
    links: usize,
    path: Vec<u8>,
}

impl<W: Watch> Zip<'_, W> {
    fn make(&mut self, packer: &impl Packer) -> Result<(), Failure> {
        self.collect()?;
        let file = self.create()?;
        if let Some(number) = packer.open(file) {
            self.remove();
            return Err((Fault::Write, errno::text(number).into_bytes()));
        }
        self.watch.total(self.size);
        let written = self.pack(packer);
        let closed = packer.close(written.is_ok());
        let result = written.and(closed.map_or(Ok(()), |number| Err(unwritten(number))));
        if result.is_err() {
            self.remove();
        }
        result
    }

    fn remove(&self) {
        let _ = std::fs::remove_file(crate::path(&self.path));
    }

    fn unreadable(&self, path: &[u8]) -> Failure {
        let detail = match path {
            b"" => self.source.to_vec(),
            path => [self.source, b"/", path].concat(),
        };
        (Fault::Read, detail)
    }

    /// Everything that goes into the zip.
    fn collect(&mut self) -> Result<(), Failure> {
        let source = crate::path(self.source);
        if std::fs::symlink_metadata(source).is_ok_and(|m| m.is_symlink()) {
            return Err(alone(Fault::Link));
        }
        let what = std::fs::metadata(source).ok();
        let what = what.filter(|m| m.is_dir() || m.is_file());
        let what = what.ok_or_else(|| self.unreadable(b""))?;
        // A storage root (/storage/emulated, a microSD) or a share is in a folder on a tmpfs: a zip beside it would be in
        // memory, take up to half of it, and be gone at the next start.
        if space::kind(folder_of(self.source)).is_ok_and(|kind| kind == TMPFS) {
            return Err(alone(Fault::TmpfsDest));
        }
        if what.is_dir() {
            let flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
            let root = dir::open(self.source, flags, 0).map_err(|_| self.unreadable(b""))?;
            self.root = Some(root);
        }
        let base = name_of(self.source).to_vec();
        self.add(Vec::new(), base, &what)?;
        if what.is_dir() {
            self.walk(&what)?;
        }
        Ok(())
    }

    /// ZipWriter has no zip64: every place and size must fit in 32 bits and the number of entries in 16. Looked at as the
    /// tree is walked, so that a huge folder, or a share whose server loops a link back to a parent, ends early. Deflate can
    /// make data that does not pack a little longer, which the 1% covers many times over.
    fn add(&mut self, path: Vec<u8>, name: Vec<u8>, what: &Metadata) -> Result<(), Failure> {
        if !is_utf8(&name) {
            return Err((Fault::BadName, name));
        }
        let size = if what.is_dir() { 0 } else { what.len() };
        self.size = self.size.saturating_add(size);
        self.overhead += 30 + 46 + 2 * (name.len() as u64 + 1) + 16;
        let most = self
            .size
            .saturating_add(self.size / 100)
            .saturating_add(self.overhead);
        if self.items.len() + 1 >= 65535 || most >= u64::from(u32::MAX) {
            return Err(alone(Fault::TooBig));
        }
        self.items.push(Item {
            path,
            name,
            is_dir: what.is_dir(),
            size,
            modified: what.mtime(),
        });
        Ok(())
    }

    /// The tree under the source, each folder's entries by name and a folder before what is in it.
    fn walk(&mut self, source: &Metadata) -> Result<(), Failure> {
        // A folder that is reached twice is a loop: it goes in once.
        let mut seen = HashSet::from([(source.dev(), source.ino())]);
        // For each open folder, outermost first, what of it is still to do.
        let mut open = vec![self.entries(&[], &self.items[0].name, 1)?];
        while let Some(folder) = open.last_mut() {
            let Some(entry) = folder.pop_front() else {
                open.pop();
                continue;
            };
            self.watch.go_on().map_err(alone)?;
            let Found { path, name, what } = entry;
            if what.is_symlink() {
                self.links += 1;
            } else if what.is_dir() {
                if what.ino() != 0 && !seen.insert((what.dev(), what.ino())) {
                    self.links += 1;
                    continue;
                }
                let inside = self.entries_after(path, name, &what, open.len() + 1)?;
                open.push(inside);
            } else if what.is_file() {
                self.add(path, name, &what)?;
            }
        }
        Ok(())
    }

    /// Adds a folder and gives what is in it.
    fn entries_after(
        &mut self,
        path: Vec<u8>,
        name: Vec<u8>,
        what: &Metadata,
        depth: usize,
    ) -> Result<VecDeque<Found>, Failure> {
        self.add(path.clone(), name.clone(), what)?;
        self.entries(&path, &name, depth)
    }

    /// What is in the folder `path` of the source, whose name in the zip is `name`.
    fn entries(&self, path: &[u8], name: &[u8], depth: usize) -> Result<VecDeque<Found>, Failure> {
        let root = self.root.as_ref().filter(|_| depth <= DEEPEST);
        let folder = root.and_then(|root| open_under(root.as_fd(), path).ok());
        let folder = folder.ok_or_else(|| self.unreadable(path))?;
        let join = |folder: &[u8], name: &[u8]| match folder {
            b"" => name.to_vec(),
            folder => [folder, b"/", name].concat(),
        };
        let reads = folder.try_clone().map_err(|_| self.unreadable(path))?;
        let found = folders::listing(reads, &folder, || self.watch.stopped());
        let mut found = found
            .map_err(|name| self.unreadable(&join(path, &name)))?
            .ok_or_else(|| alone(Fault::Cancelled))?;
        found.sort_by(|a, b| a.0.cmp(&b.0));
        let entry = |(own, what): (Vec<u8>, Metadata)| Found {
            path: join(path, &own),
            name: [name, b"/", &own].concat(),
            what,
        };
        Ok(found.into_iter().map(entry).collect())
    }

    /// The zip's file, under the first name that is free.
    fn create(&mut self) -> Result<OwnedFd, Failure> {
        for number in 1..=MOST_NUMBERED {
            let name = numbered(name_of(self.source), ".zip", number);
            self.path = beside(self.source, &name);
            let flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW;
            match dir::open(&self.path, flags, 0o664) {
                Ok(file) => return Ok(file),
                Err(e) if errno::number(&e) == EEXIST => {}
                Err(e) => return Err(unwritten(errno::number(&e))),
            }
        }
        let detail = errno::text(EEXIST).into_bytes();
        Err((Fault::NoFreeName, detail))
    }

    fn pack(&self, packer: &impl Packer) -> Result<(), Failure> {
        let done = |error: Option<i32>| error.map_or(Ok(()), |number| Err(unwritten(number)));
        let mut buffer = vec![0; PIECE];
        for item in &self.items {
            self.watch.go_on().map_err(alone)?;
            if item.is_dir {
                let name = [item.name.as_slice(), b"/"].concat();
                done(packer.begin(&name, true, item.modified))?;
                done(packer.end())?;
                continue;
            }
            let unreadable = || self.unreadable(&item.path);
            let mut file = self.open_file(&item.path).ok_or_else(unreadable)?;
            done(packer.begin(&item.name, false, item.modified))?;
            // No more than the size that the limits were checked against, should the file grow meanwhile.
            let mut left = item.size;
            while left > 0 {
                let most = buffer.len().min(usize::try_from(left).unwrap_or(PIECE));
                let read = match file.read(&mut buffer[..most]) {
                    Ok(0) => break,
                    Ok(read) => read,
                    Err(e) if e.kind() == ErrorKind::Interrupted => continue,
                    Err(_) => return Err(unreadable()),
                };
                done(packer.bytes(&buffer[..read]))?;
                left -= read as u64;
                self.watch.step(read).map_err(alone)?;
            }
            // One that grew or shrank would be in the zip cut short, and the player may delete the original next.
            if left > 0 || !file.metadata().is_ok_and(|m| m.len() == item.size) {
                return Err(unreadable());
            }
            done(packer.end())?;
        }
        done(packer.finish())
    }

    /// A regular file of the source. Never through a link that took a folder's place since the walk, and without waiting
    /// for a FIFO that took the file's.
    fn open_file(&self, path: &[u8]) -> Option<File> {
        let flags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK;
        let opened = match &self.root {
            None => dir::open(self.source, flags, 0),
            Some(root) => open_under(root.as_fd(), inside(path))
                .and_then(|folder| dir::open_in(folder.as_fd(), name_of(path), flags, 0)),
        };
        let file = File::from(opened.ok()?);
        file.metadata().is_ok_and(|m| m.is_file()).then_some(file)
    }
}

/// Something in a folder of the source.
struct Found {
    path: Vec<u8>,
    name: Vec<u8>,
    what: Metadata,
}
