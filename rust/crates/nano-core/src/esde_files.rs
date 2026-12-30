// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Reading the ES-DE folder's files (nano/NanoEsdeFiles.h). Anything can write to the card they are on, and Nano reads
//! them as root: only a regular file of a sensible size is read, and a game's path stays below its ROM folder.

use std::collections::{HashMap, HashSet};
use std::fs::File;
use std::io::{self, Read};
use std::os::fd::{AsFd, OwnedFd};

use nano_sys::dir::{self, Kind, O_DIRECTORY, O_NONBLOCK, O_RDONLY};
use nano_sys::errno;

/// A file of this size or more is not read.
const MAX_BYTES: u64 = 64 << 20;

/// Whether a file is one that Nano reads.
pub fn is_readable(is_file: bool, size: i64) -> bool {
    is_file && u64::try_from(size).is_ok_and(|size| size < MAX_BYTES)
}

/// The whole file. None: not there, not such a file, or not read to its end.
pub fn read_file(path: &[u8]) -> Option<Vec<u8>> {
    // Without waiting, a FIFO answers at once.
    let file = File::from(dir::open(path, O_RDONLY | O_NONBLOCK, 0).ok()?);
    let metadata = file.metadata().ok()?;
    let size = metadata.len();
    if !is_readable(metadata.is_file(), i64::try_from(size).ok()?) {
        return None;
    }
    let mut text = Vec::with_capacity(size as usize);
    file.take(size).read_to_end(&mut text).ok()?;
    (text.len() as u64 == size).then_some(text)
}

/// Whether a folder holds anything. One that is there and cannot be listed counts as holding something.
pub fn folder_holds(path: &[u8]) -> bool {
    let folder = match open_names(path) {
        Ok(folder) => folder,
        Err(e) => return ![errno::ENOENT, errno::ENOTDIR].contains(&errno::number(&e)),
    };
    let mut any = false;
    let _ = dir::each_name(folder.as_fd(), |_, _| {
        any = true;
        false
    });
    any
}

fn open_names(folder: &[u8]) -> io::Result<OwnedFd> {
    dir::open(folder, O_RDONLY | O_DIRECTORY | O_NONBLOCK, 0)
}

/// The names in the media folders that a search over many games goes through. Each folder is read once, when it is
/// first asked for, so a game costs a look in memory and not one on the card for each type of file. Upper and lower
/// case are the same (ASCII), as on a card: what is found here is still to be looked for by its path.
#[derive(Default)]
pub struct FolderNames {
    folders: HashMap<Vec<u8>, Names>,
}

#[derive(Default)]
struct Names {
    /// Without their extension; one that has none is left out.
    files: HashSet<Vec<u8>>,
    folders: HashSet<Vec<u8>>,
}

impl FolderNames {
    /// Whether the folder holds a file of this name with an extension. The name can have folders ("Game/EBOOT").
    pub fn has(&mut self, folder: &[u8], name: &[u8]) -> bool {
        let mut folder = folder.to_vec();
        let mut name = name;
        loop {
            if !self.folders.contains_key(&folder) {
                self.folders.insert(folder.clone(), Names::read(&folder));
            }
            let names = &self.folders[&folder];
            let Some(slash) = name.iter().position(|&c| c == b'/') else {
                return names.files.contains(&name.to_ascii_lowercase());
            };
            // A folder below is opened only when it is there: a system can have one for each game.
            let below = &name[..slash];
            if !names.folders.contains(&below.to_ascii_lowercase()) {
                return false;
            }
            folder = [&folder, b"/".as_slice(), below].concat();
            name = &name[slash + 1..];
        }
    }
}

impl Names {
    fn read(folder: &[u8]) -> Self {
        let mut names = Self::default();
        let Ok(folder) = open_names(folder) else {
            return names;
        };
        // What was read before an error counts.
        let _ = dir::each_name(folder.as_fd(), |name, kind| {
            let name = name.to_ascii_lowercase();
            // A link, or a file system that does not tell: it can be either.
            if kind != Kind::Folder
                && let Some(dot) = name.iter().rposition(|&c| c == b'.')
            {
                names.files.insert(name[..dot].to_vec());
            }
            if kind != Kind::File {
                names.folders.insert(name);
            }
            true
        });
        names
            .folders
            .extend([b".".as_slice(), b".."].map(<[u8]>::to_vec));
        names
    }
}

/// A game's path as a gamelist or a collection gives it, below its ROM folder: it names something, and no folder in it
/// is "..".
pub fn is_game_path(path: &[u8]) -> bool {
    let parts = || path.split(|&c| c == b'/');
    parts().all(|part| part != b"..") && parts().any(|part| !part.is_empty() && part != b".")
}

#[cfg(test)]
mod tests;
