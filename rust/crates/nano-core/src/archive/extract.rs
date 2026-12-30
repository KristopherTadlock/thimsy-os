// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! An archive's files onto a drive (nanoarc::extract).

use std::collections::BTreeSet;
use std::fs::File;
use std::io::{self, Write};
use std::os::fd::{AsFd, OwnedFd};

use nano_sys::dir::{self, O_CREAT, O_DIRECTORY, O_EXCL, O_NOFOLLOW, O_RDONLY, O_WRONLY};
use nano_sys::errno::{self, EEXIST, EILSEQ, EINVAL, ELOOP, ENAMETOOLONG, ENOTDIR};
use nano_sys::{space, zlib};

use super::folders::{self, There, beside, inside, make_under};
use super::names::{MOST_NUMBERED, Name, clean, numbered};
use super::{Archive, Ended, Fault, Format, Library, Watch, memory};
use crate::files::{Places, folder_of, name_of};

/// Spare room, as the copy of a folder keeps it.
const SPACE_MARGIN: u64 = 8 << 20;
/// The names of all the folders that one extraction makes: a small archive could declare them without end.
const MAX_FOLDER_BYTES: usize = 64 << 20;
/// What a folder takes beside its name.
const FOLDER_COST: usize = 32;
/// PATH_MAX
const LONGEST_PATH: usize = 4096;
/// How much is written between two looks at whether to stop.
const PIECE: usize = 1 << 20;

/// nanoarc::ExtractResult
#[derive(Debug)]
pub struct Extracted {
    pub ended: Ended,
    /// Where it went.
    pub dest: Vec<u8>,
    /// For Write: the file and the reason.
    pub detail: Vec<u8>,
    pub extracted: usize,
    pub existing: usize,
    pub unsafe_names: usize,
    pub links: usize,
    pub encrypted: usize,
    pub unsupported: usize,
    pub bad_names: usize,
    pub rolled_back: bool,
    pub need_bytes: u64,
    pub free_bytes: u64,
    pub fits_when_free: bool,
}
crate::wire_struct!(Extracted {
    ended,
    dest,
    detail,
    extracted,
    existing,
    unsafe_names,
    links,
    encrypted,
    unsupported,
    bad_names,
    rolled_back,
    need_bytes,
    free_bytes,
    fits_when_free
});

/// An entry that is extracted, and where to under the destination.
struct Item {
    entry: usize,
    path: Vec<u8>,
}

/// What is taken of the archive.
struct Chosen {
    files: Vec<Item>,
    folders: Vec<Item>,
}

/// The folder that is written to.
enum Into {
    /// One that is there.
    Given(OwnedFd),
    /// A new one, to be made in this.
    NewIn(OwnedFd),
}

/// What this run made in a new folder, to take it back.
#[derive(Default)]
struct Made {
    files: Vec<Vec<u8>>,
    folders: Vec<Vec<u8>>,
}

/// Extracts `inner` ("" for everything). `format` is by the archive's name.
pub fn extract(
    library: impl Library,
    format: Format,
    watch: &impl Watch,
    places: &Places,
    inner: &[u8],
    dest: &[u8],
    new_folder: bool,
) -> Extracted {
    let mut result = Extracted {
        ended: Ended(Ok(())),
        dest: Vec::new(),
        detail: Vec::new(),
        extracted: 0,
        existing: 0,
        unsafe_names: 0,
        links: 0,
        encrypted: 0,
        unsupported: 0,
        bad_names: 0,
        rolled_back: false,
        need_bytes: 0,
        free_bytes: 0,
        fits_when_free: false,
    };
    let ended = Archive::open(library, format).and_then(|archive| {
        Extraction {
            archive,
            watch,
            result: &mut result,
        }
        .run(places, inner, dest, new_folder)
    });
    result.ended = Ended(ended);
    result
}

struct Extraction<'a, L, W> {
    archive: Archive<L>,
    watch: &'a W,
    result: &'a mut Extracted,
}

impl<L: Library, W: Watch> Extraction<'_, L, W> {
    fn run(
        &mut self,
        places: &Places,
        inner: &[u8],
        dest: &[u8],
        new_folder: bool,
    ) -> Result<(), Fault> {
        let chosen = self.choose(inner, dest)?;
        self.check_blocks(&chosen.files)?;
        let into = self.open_target(places, dest, new_folder)?;
        let files = self.check_space(&chosen, &into)?;
        self.watch.go_on()?;
        self.watch.total(files.iter().fold(0, |sum: u64, file| {
            sum.saturating_add(self.archive.entries[file.entry].size)
        }));
        let some_file = !chosen.files.is_empty();
        match into {
            Into::Given(root) => {
                self.result.dest = dest.to_vec();
                self.write(&root, &files, some_file, &chosen.folders, None)
            }
            Into::NewIn(parent) => {
                let name = self.make_new(&parent, name_of(dest))?;
                self.result.dest = beside(dest, &name);
                let flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
                let root = dir::open_in(parent.as_fd(), &name, flags, 0)
                    .map_err(|e| self.failed(&self.result.dest.clone(), &e, Some(Fault::Write)))?;
                let mut made = Made::default();
                let written =
                    self.write(&root, &files, some_file, &chosen.folders, Some(&mut made));
                if written.is_err() {
                    self.take_back(&parent, &name, &root, &made);
                }
                written
            }
        }
    }

    /// Notes what failed and why. By the error's number, unless the fault is given.
    fn failed(&mut self, what: &[u8], error: &io::Error, fault: Option<Fault>) -> Fault {
        let number = errno::number(error);
        self.result.detail = [what, b": ", errno::text(number).as_bytes()].concat();
        fault.unwrap_or_else(|| Fault::of_write(number))
    }

    /// Picks what is extracted. A selected file or folder lands under its own name: "a/b" as "b".
    fn choose(&mut self, inner: &[u8], dest: &[u8]) -> Result<Chosen, Fault> {
        let strip = inner.len() - name_of(inner).len();
        let mut chosen = Chosen {
            files: Vec::new(),
            folders: Vec::new(),
        };
        let result = &mut *self.result;
        for (at, entry) in self.archive.entries.iter().enumerate() {
            let clean = match clean(&entry.name) {
                Name::Path(path) => path,
                Name::Nothing => continue,
                Name::Unsafe => {
                    if inner.is_empty() {
                        result.unsafe_names += 1;
                    }
                    continue;
                }
            };
            let in_it = clean.strip_prefix(inner).map(<[u8]>::first);
            if !inner.is_empty() && !matches!(in_it, Some(None | Some(b'/'))) {
                continue;
            }
            if entry.is_link {
                result.links += 1;
                continue;
            }
            let path = clean[strip..].to_vec();
            // Folders could be made one by one past what a path can name, and then not be deleted again.
            if dest.len() + 1 + path.len() >= LONGEST_PATH {
                result.bad_names += 1;
                continue;
            }
            let item = Item { entry: at, path };
            if entry.is_dir {
                chosen.folders.push(item);
            } else if entry.encrypted {
                result.encrypted += 1;
            } else if entry.unsupported {
                result.unsupported += 1;
            } else {
                chosen.files.push(item);
            }
        }
        if !chosen.files.is_empty() {
            return Ok(chosen);
        }
        match (result.encrypted, result.unsupported) {
            (0, 0) if chosen.folders.is_empty() => Err(Fault::Nothing),
            (0, 0) => Ok(chosen),
            (encrypted, unsupported) if encrypted >= unsupported => Err(Fault::Encrypted),
            _ => Err(Fault::Method),
        }
    }

    /// Whether the largest solid block among them fits in memory.
    fn check_blocks(&mut self, files: &[Item]) -> Result<(), Fault> {
        let blocks = files
            .iter()
            .map(|file| self.archive.entries[file.entry].block_bytes());
        let largest = blocks.max().unwrap_or(0);
        if largest <= self.archive.block_cap {
            return Ok(());
        }
        self.result.need_bytes = largest;
        self.result.free_bytes = self.archive.block_cap;
        let total_kb = self.archive.library.total_kb();
        self.result.fits_when_free = largest <= memory::solid_block_cap(total_kb);
        Err(Fault::BlockTooBig)
    }

    /// Opens the folder that is written to, or the one that the new folder goes in. Looked up once, so that a link put in
    /// its place later leads nowhere; one into Nano's own places is refused.
    fn open_target(&mut self, places: &Places, dest: &[u8], new: bool) -> Result<Into, Fault> {
        let folder = if new { folder_of(dest) } else { dest };
        let opened = places
            .open_folder(folder)
            .and_then(|at| dir::open_in(at.as_fd(), b".", O_RDONLY | O_DIRECTORY, 0));
        match opened {
            Ok(fd) if new => Ok(Into::NewIn(fd)),
            Ok(fd) => Ok(Into::Given(fd)),
            Err(e) => Err(self.failed(folder, &e, Some(Fault::Write))),
        }
    }

    /// Room for everything that will be written, before anything is: each file rounded up to the drive's cluster, a cluster
    /// for each folder, and the margin. The files that are to be written: one that is there already is skipped.
    fn check_space<'c>(&mut self, chosen: &'c Chosen, into: &Into) -> Result<Vec<&'c Item>, Fault> {
        let (folder, given) = match into {
            Into::Given(root) => (root, true),
            Into::NewIn(parent) => (parent, false),
        };
        let space = space::of_file(folder.as_fd()).ok();
        let cluster = space.map_or(0, |s| s.block);
        let cluster = if cluster == 0 { 4096 } else { cluster };
        let free = space.map_or(0, |s| s.available_bytes());

        let mut need = SPACE_MARGIN;
        let mut folders = Folders::default();
        let mut todo = Vec::new();
        for file in &chosen.files {
            if given {
                match folders::there(folder.as_fd(), &file.path) {
                    There::Nothing => {}
                    There::Something => {
                        self.result.existing += 1;
                        continue;
                    }
                    There::Link => {
                        self.result.unsafe_names += 1;
                        continue;
                    }
                }
            }
            let size = self.archive.entries[file.entry].size;
            // The size is whatever the archive says. One that alone is more than the drive has ends it here.
            if space.is_some() && size > free {
                need = size;
                break;
            }
            folders.add_all_of(inside(&file.path))?;
            let clusters = size.div_ceil(cluster).saturating_mul(cluster);
            need = need.saturating_add(clusters);
            todo.push(file);
        }
        for item in &chosen.folders {
            folders.add(&item.path)?;
        }
        need = need.saturating_add((folders.names.len() as u64).saturating_mul(cluster));
        self.watch.room(need, free);
        if space.is_some() && need > free {
            self.result.need_bytes = need;
            self.result.free_bytes = free;
            return Err(Fault::NoSpaceCheck);
        }
        Ok(todo)
    }

    /// Makes the new folder under the first name that is free.
    fn make_new(&mut self, parent: &OwnedFd, base: &[u8]) -> Result<Vec<u8>, Fault> {
        for number in 1..=MOST_NUMBERED {
            let name = numbered(base, "", number);
            match dir::make_folder_in(parent.as_fd(), &name, 0o775) {
                Ok(()) => return Ok(name),
                Err(e) if errno::number(&e) == EEXIST => {}
                Err(e) => return Err(self.failed(&name, &e, None)),
            }
        }
        Err(Fault::NoFreeName)
    }

    /// Writes the files, then makes the folders. `some_file`: there were files, if none is left to write.
    fn write(
        &mut self,
        root: &OwnedFd,
        files: &[&Item],
        some_file: bool,
        folders: &[Item],
        mut made: Option<&mut Made>,
    ) -> Result<(), Fault> {
        let mut unkept = Vec::new();
        for file in files {
            self.watch.go_on()?;
            let made_folders = made.as_mut().map_or(&mut unkept, |made| &mut made.folders);
            if self.write_file(root, file, made_folders)?
                && let Some(made) = &mut made
            {
                made.files.push(file.path.clone());
            }
        }
        // Each was turned down: a link in the way, a name the drive refuses, a method that the decoder lacks after all.
        if some_file && self.result.extracted == 0 && self.result.existing == 0 {
            return Err(if self.result.unsupported > 0 {
                Fault::Method
            } else {
                Fault::Nothing
            });
        }
        // Files make their own folders, so this adds the empty ones, and a failure at the first file leaves no folders.
        for folder in folders {
            let made_folders = made.as_mut().map_or(&mut unkept, |made| &mut made.folders);
            if let Err(e) = make_under(root.as_fd(), &folder.path, made_folders) {
                self.folder_failed(&folder.path, &e)?;
            }
        }
        // On its drive before it is called done: a card often says only now that it did not take the data, and the player
        // may delete the archive next.
        if self.result.extracted > 0 {
            dir::sync_file_system(root.as_fd())
                .map_err(|e| self.failed(&self.result.dest.clone(), &e, None))?;
        }
        Ok(())
    }

    /// Whether the file was written. One that is skipped is counted; an error stops the extraction.
    fn write_file(
        &mut self,
        root: &OwnedFd,
        file: &Item,
        made: &mut Vec<Vec<u8>>,
    ) -> Result<bool, Fault> {
        let folder = match make_under(root.as_fd(), inside(&file.path), made) {
            Ok(folder) => folder,
            Err(e) => return self.folder_failed(inside(&file.path), &e).map(|()| false),
        };
        let name = name_of(&file.path);
        let flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW;
        let mut out = match dir::open_in(folder.as_fd(), name, flags, 0o664) {
            Ok(fd) => File::from(fd),
            Err(e) => {
                match errno::number(&e) {
                    EEXIST => self.result.existing += 1,
                    number if name_refused(number) => self.result.bad_names += 1,
                    _ => return Err(self.failed(&file.path, &e, None)),
                }
                return Ok(false);
            }
        };
        let mut error = None;
        let mut written = self.fill(file.entry, &mut out, &mut error);
        if let Err(e) = dir::close_checked(out)
            && written.is_ok()
        {
            written = Err(Fault::of_write(errno::number(&e)));
            error = Some(e);
        }
        let Err(fault) = written else {
            self.result.extracted += 1;
            return Ok(true);
        };
        // Never leave part of a file behind.
        let _ = dir::remove_in(folder.as_fd(), name);
        match (fault, error) {
            (Fault::Method, _) => {
                self.result.unsupported += 1;
                Ok(false)
            }
            (Fault::Write, Some(e)) => Err(self.failed(&file.path, &e, None)),
            (fault, _) => Err(fault),
        }
    }

    /// Writes an entry's bytes to `out`. `error` gets the one of a write that failed.
    fn fill(
        &mut self,
        entry: usize,
        out: &mut File,
        error: &mut Option<io::Error>,
    ) -> Result<(), Fault> {
        let crc = self.archive.entries[entry].crc;
        let mut sum = 0;
        let cap = self.archive.block_cap;
        self.archive.decode(entry, cap, &mut |bytes| {
            for piece in bytes.chunks(PIECE) {
                if let Err(e) = out.write_all(piece) {
                    let fault = Fault::of_write(errno::number(&e));
                    *error = Some(e);
                    return Err(fault);
                }
                if crc.is_some() {
                    sum = zlib::crc(sum, piece);
                }
                self.watch.step(piece.len())?;
            }
            Ok(())
        })?;
        // A damaged file, above all one that is only stored, can come out whole in length and wrong in content.
        if crc.is_some_and(|crc| crc != sum) {
            return Err(Fault::Corrupt);
        }
        Ok(())
    }

    /// A folder could not be made. A link in the way is skipped as unsafe, a file as something that is there already, a
    /// name that the drive refuses as such; anything else ends the extraction.
    fn folder_failed(&mut self, path: &[u8], error: &io::Error) -> Result<(), Fault> {
        match errno::number(error) {
            ELOOP => self.result.unsafe_names += 1,
            ENOTDIR | EEXIST => self.result.existing += 1,
            number if name_refused(number) => self.result.bad_names += 1,
            _ => return Err(self.failed(path, error, None)),
        }
        Ok(())
    }

    /// Takes back what was written to a new folder: its files, then its folders, deepest first (each was made after the one
    /// it is in), then the folder itself. Only what this run made is touched, and no link is followed to it.
    fn take_back(&mut self, parent: &OwnedFd, name: &[u8], root: &OwnedFd, made: &Made) {
        for file in &made.files {
            folders::remove_file_under(root.as_fd(), file);
        }
        for folder in made.folders.iter().rev() {
            folders::remove_folder_under(root.as_fd(), folder);
        }
        self.result.rolled_back = dir::remove_folder_in(parent.as_fd(), name).is_ok();
        if self.result.rolled_back {
            self.result.extracted = 0;
        }
    }
}

/// The drive does not take this name (exFAT and vfat refuse ':' and others) or it is too long: the entry is skipped, and
/// not the whole archive given up.
fn name_refused(number: i32) -> bool {
    matches!(number, EINVAL | ENAMETOOLONG | EILSEQ)
}

/// The folders that an extraction makes, each once.
#[derive(Default)]
struct Folders<'a> {
    names: BTreeSet<&'a [u8]>,
    bytes: usize,
}

impl<'a> Folders<'a> {
    /// Whether it is new.
    fn add(&mut self, path: &'a [u8]) -> Result<bool, Fault> {
        let new = self.names.insert(path);
        if new {
            self.bytes += path.len() + FOLDER_COST;
        }
        if self.bytes > MAX_FOLDER_BYTES {
            return Err(Fault::TooBig);
        }
        Ok(new)
    }

    /// With the folders it is in. Where one is known, those above it are.
    fn add_all_of(&mut self, mut path: &'a [u8]) -> Result<(), Fault> {
        while !path.is_empty() && self.add(path)? {
            path = inside(path);
        }
        Ok(())
    }
}
