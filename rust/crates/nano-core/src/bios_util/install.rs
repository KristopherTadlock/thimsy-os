// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! New files in emulators' folders: made beside their place and moved there once they are whole, never over a file.

use std::fs::File;
use std::io::{self, Read, Write};
use std::os::fd::{AsFd, OwnedFd};
use std::sync::atomic::{AtomicBool, Ordering};

use nano_sys::dir::{self, O_CREAT, O_DIRECTORY, O_EXCL, O_NOFOLLOW, O_RDONLY, O_WRONLY, Rename};
use nano_sys::errno;

use super::owner::{Maker, Owner, owner_for};
use super::{APP_DATA, CARDS, MEDIA, base_name, dir_name, look_in, open_regular, walk};

/// What is copied, and what is written of a file in memory, before the stop is looked at again.
const PIECE: usize = 64 * 1024;
const LARGE_PIECE: usize = 1 << 20;

fn refused() -> io::Error {
    errno::error(errno::EPERM)
}

fn go_on(stop: &AtomicBool) -> io::Result<()> {
    if stop.load(Ordering::Relaxed) {
        return Err(errno::error(errno::ECANCELED));
    }
    Ok(())
}

impl Maker<'_> {
    /// As [`super::open_dir`], and makes the parts that are missing, each owned as its place wants. The topmost one made
    /// goes to `top`, unless there is one already.
    pub fn open_dir(&self, path: &[u8], top: &mut Vec<u8>) -> io::Result<OwnedFd> {
        walk(path, |folder, part, error| {
            if errno::number(&error) != errno::ENOENT || self.is_storage(part) {
                return Err(error);
            }
            let made = self.make_folder(folder, part)?;
            if made.1 && top.is_empty() {
                part.clone_into(top);
            }
            Ok(made.0)
        })
    }

    /// A card that is not in, the storage itself or an app's folder: never made here.
    fn is_storage(&self, path: &[u8]) -> bool {
        let is = |path: &[u8], place| path.strip_prefix(self.root) == Some(place);
        is(dir_name(path), CARDS) || is(path, MEDIA) || is(dir_name(path), APP_DATA)
    }

    /// The folder, and whether it was made here: one that someone else made meanwhile is used and not owned.
    fn make_folder(&self, parent: &OwnedFd, path: &[u8]) -> io::Result<(OwnedFd, bool)> {
        const FOLDER: i32 = O_DIRECTORY | O_NOFOLLOW;
        let owner = owner_for(path, self.package, self.root);
        if owner == Owner::Refused {
            return Err(refused());
        }
        let (parent_fd, name) = (parent.as_fd(), base_name(path));
        match dir::make_folder_in(parent_fd, name, 0o700) {
            Err(e) if errno::number(&e) == errno::EEXIST => {
                let theirs = dir::open_in(parent_fd, name, dir::O_PATH | FOLDER, 0)?;
                return Ok((theirs, false));
            }
            result => result?,
        }
        let made = File::from(dir::open_in(parent_fd, name, O_RDONLY | FOLDER, 0)?);
        if !self.give(&made, owner, parent) {
            return Err(refused());
        }
        Ok((made.into(), true))
    }

    /// Copies a file to a new one at a real path. EEXIST: a file is there; ECANCELED: `stop` was set.
    pub fn copy(
        &self,
        from: &[u8],
        to: &[u8],
        stop: &AtomicBool,
        top: &mut Vec<u8>,
    ) -> io::Result<()> {
        if owner_for(to, self.package, self.root) == Owner::Refused {
            return Err(refused());
        }
        let mut from = open_regular(from)?;
        let mut piece = vec![0; PIECE];
        self.make_file(to, top, |out| {
            loop {
                go_on(stop)?;
                match from.read(&mut piece) {
                    Ok(0) => return Ok(()),
                    Ok(n) => out.write_all(&piece[..n])?,
                    Err(e) if e.kind() == io::ErrorKind::Interrupted => {}
                    Err(e) => return Err(e),
                }
            }
        })
    }

    /// The same with the file's bytes in memory.
    pub fn write(
        &self,
        data: &[u8],
        to: &[u8],
        stop: &AtomicBool,
        top: &mut Vec<u8>,
    ) -> io::Result<()> {
        self.make_file(to, top, |out| {
            data.chunks(LARGE_PIECE).try_for_each(|piece| {
                go_on(stop)?;
                out.write_all(piece)
            })
        })
    }

    /// A temporary file in the folder of `path` that `fill` writes, on the disk, with its owner, and then its name.
    fn make_file(
        &self,
        path: &[u8],
        top: &mut Vec<u8>,
        fill: impl FnOnce(&mut File) -> io::Result<()>,
    ) -> io::Result<()> {
        let owner = owner_for(path, self.package, self.root);
        if owner == Owner::Refused {
            return Err(refused());
        }
        let folder = self.open_dir(dir_name(path), top)?;
        let name = base_name(path);
        let temp = [b".nanobios-", name, b".tmp"].concat();
        let _ = dir::remove_in(folder.as_fd(), &temp);
        let flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW;
        let mut out = File::from(dir::open_in(folder.as_fd(), &temp, flags, 0o600)?);
        let filled = fill(&mut out).and_then(|()| out.sync_all()).and_then(|()| {
            match self.give(&out, owner, &folder) {
                true => Ok(()),
                false => Err(refused()),
            }
        });
        let closed = dir::close_checked(out);
        let done = filled
            .and(closed)
            .and_then(|()| name_new(&folder, &temp, name));
        if done.is_err() {
            let _ = dir::remove_in(folder.as_fd(), &temp);
        }
        done
    }
}

/// Renames in the folder, never over something. EEXIST: the name is taken.
fn name_new(folder: &OwnedFd, temp: &[u8], name: &[u8]) -> io::Result<()> {
    let dir = folder.as_fd();
    match dir::rename_with(dir, temp, dir, name, Rename::New) {
        // A file system without it: a look, then a rename.
        Err(e) if [errno::EINVAL, errno::ENOSYS].contains(&errno::number(&e)) => {
            if look_in(folder, name).is_ok() {
                return Err(errno::error(errno::EEXIST));
            }
            dir::rename_in(dir, temp, dir, name)
        }
        result => result,
    }
}
