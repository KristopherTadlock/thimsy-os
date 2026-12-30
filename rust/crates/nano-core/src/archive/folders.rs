// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Paths under a folder that is held open, taken one part at a time and never through a link: whoever can write there can
//! put one in a folder's place at any moment.

use std::fs::Metadata;
use std::io;
use std::os::fd::{AsFd, BorrowedFd, OwnedFd};

use nano_sys::dir::{self, O_DIRECTORY, O_NOFOLLOW, O_RDONLY};
use nano_sys::errno::{self, EEXIST, ELOOP, ENOENT, ENOTDIR};

use crate::files::{folder_of, name_of};

/// The folder part of a path in an archive, "" for a name alone.
pub fn inside(path: &[u8]) -> &[u8] {
    match path.iter().rposition(|&c| c == b'/') {
        Some(slash) => &path[..slash],
        None => b"",
    }
}

/// Opens the folder `path` ("a/b", "" for `root` itself). ELOOP: a link is in the way, ENOTDIR: something else that is no
/// folder.
pub fn open_under(root: BorrowedFd, path: &[u8]) -> io::Result<OwnedFd> {
    walk(root, path, |_, _, _| Err(errno::error(ENOENT)))
}

/// The same, and makes what is missing of it. Each folder that it made is added to `made`.
pub fn make_under(root: BorrowedFd, path: &[u8], made: &mut Vec<Vec<u8>>) -> io::Result<OwnedFd> {
    walk(root, path, |folder, name, so_far| {
        match dir::make_folder_in(folder, name, 0o775) {
            Ok(()) => made.push(so_far.to_vec()),
            Err(e) if errno::number(&e) == EEXIST => {}
            Err(e) => return Err(e),
        }
        Ok(())
    })
}

/// `missing` gets the folder, the name in it that is not there, and the path with that name.
fn walk(
    root: BorrowedFd,
    path: &[u8],
    mut missing: impl FnMut(BorrowedFd, &[u8], &[u8]) -> io::Result<()>,
) -> io::Result<OwnedFd> {
    let mut folder = root.try_clone_to_owned()?;
    let mut end = 0;
    while end < path.len() {
        let start = if end == 0 { 0 } else { end + 1 };
        let rest = &path[start..];
        end = start + rest.iter().position(|&c| c == b'/').unwrap_or(rest.len());
        let name = &path[start..end];
        let open = |folder: &OwnedFd| {
            dir::open_in(folder.as_fd(), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0)
        };
        let mut next = open(&folder);
        if next.as_ref().is_err_and(|e| errno::number(e) == ENOENT) {
            missing(folder.as_fd(), name, &path[..end])?;
            next = open(&folder);
        }
        folder = next.map_err(|e| match errno::number(&e) {
            // The kernel gives one of the two for a link and for a file: tell them apart.
            ENOTDIR | ELOOP => {
                let link = dir::look_in(folder.as_fd(), name).is_ok_and(|m| m.is_symlink());
                errno::error(if link { ELOOP } else { ENOTDIR })
            }
            _ => e,
        })?;
    }
    Ok(folder)
}

/// What stands where a file would be written.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum There {
    Nothing,
    /// A file to keep, or a file where a folder is needed.
    Something,
    /// A link on the way.
    Link,
}

pub fn there(root: BorrowedFd, path: &[u8]) -> There {
    match open_under(root, inside(path)) {
        Ok(folder) if dir::look_in(folder.as_fd(), name_of(path)).is_ok() => There::Something,
        Ok(_) => There::Nothing,
        Err(e) => match errno::number(&e) {
            ELOOP => There::Link,
            ENOTDIR => There::Something,
            _ => There::Nothing,
        },
    }
}

/// Removes a file; whether that worked does not matter to those who clean up.
pub fn remove_file_under(root: BorrowedFd, path: &[u8]) {
    let _ = open_under(root, inside(path)).and_then(|f| dir::remove_in(f.as_fd(), name_of(path)));
}

/// The same for an empty folder.
pub fn remove_folder_under(root: BorrowedFd, path: &[u8]) {
    let _ = open_under(root, inside(path))
        .and_then(|f| dir::remove_folder_in(f.as_fd(), name_of(path)));
}

/// "folder/name", of a path's folder.
pub fn beside(path: &[u8], name: &[u8]) -> Vec<u8> {
    match folder_of(path) {
        b"/" => [b"/", name].concat(),
        folder => [folder, b"/", name].concat(),
    }
}

/// Names and what each is.
pub type Names = Vec<(Vec<u8>, Metadata)>;

/// What is in a folder that was opened to read; None when `stop` ended it. The error has the name that could not be
/// looked at.
pub fn listing(
    folder: OwnedFd,
    held: &OwnedFd,
    stop: impl Fn() -> bool,
) -> Result<Option<Names>, Vec<u8>> {
    let mut names = Names::new();
    let (mut stopped, mut failed) = (false, None);
    // Where the folder can't be read to its end, what was read counts.
    let _ = dir::each_name_of(folder, |name, _| {
        stopped = stop();
        if stopped {
            return false;
        }
        match dir::look_in(held.as_fd(), name) {
            Ok(what) => names.push((name.to_vec(), what)),
            Err(_) => failed = Some(name.to_vec()),
        }
        failed.is_none()
    });
    match failed {
        Some(name) => Err(name),
        None if stopped => Ok(None),
        None => Ok(Some(names)),
    }
}
