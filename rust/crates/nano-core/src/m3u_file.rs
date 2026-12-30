// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Reads the player's .m3u playlists and writes changes into them (nano/NanoM3uFile.h). The file may be on a slow card or
//! on a network share.

use std::fs::{File, Metadata, Permissions};
use std::io::{self, ErrorKind, Read};
use std::os::fd::AsRawFd;
use std::os::unix::fs::{DirBuilderExt, MetadataExt, PermissionsExt, fchown};

use nano_sys::{errno, user};

use crate::files::{Places, real_path};
use crate::m3u::{self, CARD_FOLDER, Change, Edit, Playlist, StorageNames};

const LARGEST: usize = 8 << 20;

/// What a playlist's file is.
#[derive(Debug, Default)]
pub struct Text {
    pub bytes: Vec<u8>,
    /// Where it really is; empty when the kernel does not say.
    pub place: Vec<u8>,
    pub was: Option<Metadata>,
}

/// The whole file. What came before an error is in `text` too.
pub fn read(places: &Places, path: &[u8], text: &mut Text) -> io::Result<()> {
    let mut file = places.open_read(path)?;
    text.place = real_path(file.as_raw_fd()).unwrap_or_default();
    let was = file.metadata()?;
    let size = was.len();
    text.was = Some(was);
    if size > LARGEST as u64 {
        return Err(errno::error(errno::EFBIG));
    }
    // One byte more shows that it has grown meanwhile.
    file.by_ref()
        .take(LARGEST as u64 + 1)
        .read_to_end(&mut text.bytes)?;
    if text.bytes.len() > LARGEST {
        return Err(errno::error(errno::EFBIG));
    }
    Ok(())
}

/// The mode of a file whose owner or group could not be kept: who had the old one as its owner or through its group reads
/// and writes the new one through its group, or else as anybody.
pub fn mode_without(was: u32, owner_kept: bool, group_kept: bool) -> u32 {
    let owner = if owner_kept { 0 } else { was >> 6 & 0o6 };
    let group = if group_kept { 0 } else { was >> 3 & 0o6 };
    let lost = owner | group;
    was & 0o777 | if group_kept { lost << 3 } else { lost }
}

/// Whether something is mounted at `folder`: an empty folder for a card that is out is on the device itself.
pub fn is_mounted(folder: &[u8]) -> bool {
    let device = |path: &[u8]| std::fs::metadata(crate::path(path)).map(|m| m.dev());
    match (device(folder), device(&[folder, b"/.."].concat())) {
        (Ok(at), Ok(above)) => at != above,
        _ => false,
    }
}

/// What a write asks its caller.
pub trait Ask {
    fn is_mounted(&mut self, folder: &[u8]) -> bool;
    /// The new file is whole and on the disk, and the old one is looked at next.
    fn before_check(&mut self);
}

/// The file of a playlist made in Nano, in its folder on the card, with these changes. Only the two folders below the
/// card itself are made.
fn make(
    places: &Places,
    names: &StorageNames,
    path: &[u8],
    edits: &[Edit],
    left: &mut Option<Vec<Edit>>,
    ask: &mut impl Ask,
) -> io::Result<()> {
    if !m3u::in_card_folder(path) {
        return Err(errno::error(errno::ENOENT));
    }
    let folder = m3u::folder_of(path);
    let card = &folder[..folder.len() - CARD_FOLDER.len() - 1];
    if !ask.is_mounted(card) {
        return Err(errno::error(errno::ENXIO));
    }
    for (at, _) in CARD_FOLDER.iter().enumerate().filter(|(_, c)| **c == b'/') {
        make_folder(&[card, b"/", &CARD_FOLDER[..at]].concat())?;
    }
    let mut list = Playlist::new(b"#EXTM3U\n", path, names.clone());
    *left = Some(list.apply_all(edits));
    places.replace(path, &list.text(), 0o664, true, true)
}

/// ENOTDIR for a link, which leads elsewhere.
fn make_folder(path: &[u8]) -> io::Result<()> {
    let path = crate::path(path);
    match std::fs::DirBuilder::new().mode(0o775).create(path) {
        Err(e) if e.kind() != ErrorKind::AlreadyExists => return Err(e),
        _ => {}
    }
    match std::fs::symlink_metadata(path) {
        Ok(m) if m.is_dir() => Ok(()),
        _ => Err(errno::error(errno::ENOTDIR)),
    }
}

/// Gives the new file the old one's owner. Another one would lock out the program that made the playlist. Without root
/// (Linux) no file can be given away, and an NFS share shows the server's owners: the mode lets the old one in then.
fn keep_owner(file: &File, was: &Metadata) -> io::Result<()> {
    let made = file.metadata()?;
    if (made.uid(), made.gid()) == (was.uid(), was.gid()) {
        return Ok(());
    }
    match fchown(file, Some(was.uid()), Some(was.gid())) {
        Err(e) if errno::number(&e) == errno::EPERM && !user::is_root() => {
            let group = made.gid() == was.gid() || fchown(file, None, Some(was.gid())).is_ok();
            let mode = mode_without(was.mode(), made.uid() == was.uid(), group);
            file.set_permissions(Permissions::from_mode(mode))
        }
        result => result,
    }
}

/// Makes the changes in the file as it is now, not as the last scan saw it. The old file stays until the new one is whole
/// and on the disk; the new one has its owner and mode, and a link to a playlist stays a link. Fine too when there was
/// nothing to change; after an error the file is as it was. `left`: the changes the file cannot hold, which do not keep
/// the others out of it. A file that is not there is made only for a playlist made in Nano ([`Change::Make`]), never one
/// that was deleted.
pub fn write_edits(
    places: &Places,
    names: &StorageNames,
    path: &[u8],
    edits: &[Edit],
    left: &mut Option<Vec<Edit>>,
    ask: &mut impl Ask,
) -> io::Result<()> {
    const TRIES: usize = 3;
    for _ in 0..TRIES {
        let mut old = Text::default();
        if let Err(e) = read(places, path, &mut old) {
            let is_new = errno::number(&e) == errno::ENOENT
                && edits.iter().any(|e| e.change == Change::Make);
            return if is_new {
                make(places, names, path, edits, left, ask)
            } else {
                Err(e)
            };
        }
        let Some(was) = old.was.filter(|_| !old.place.is_empty()) else {
            return Err(errno::error(errno::EIO));
        };
        let mut list = Playlist::new(&old.bytes, path, names.clone());
        *left = Some(list.apply_all(edits));
        let now = list.text();
        if now == old.bytes {
            return Ok(());
        }
        let mut new = places.new_file(&old.place, was.mode() & 0o777, b"")?;
        keep_owner(new.file()?, &was)?;
        // To the disk before the look at the old file: on a slow card or a share that takes seconds, and only the rename
        // may come between the look and the new file.
        new.write(&now)?;
        new.file()?.sync_all()?;
        ask.before_check();
        // Deleted meanwhile: it stays deleted.
        let current = std::fs::metadata(crate::path(&old.place))?;
        let state = |m: &Metadata| (m.len(), m.mtime(), m.mtime_nsec());
        if state(&current) == state(&was) {
            return new.commit(false, true);
        }
        // Another program wrote it meanwhile: its changes count too.
    }
    Err(errno::error(errno::EBUSY))
}

/// Deletes the playlist's file for good, never a folder. Fine when it is gone.
pub fn remove(path: &[u8]) -> io::Result<()> {
    let path = crate::path(path);
    let gone = |e: io::Error| {
        if e.kind() == ErrorKind::NotFound {
            Ok(())
        } else {
            Err(e)
        }
    };
    match std::fs::symlink_metadata(path) {
        Err(e) => gone(e),
        Ok(m) if m.is_dir() => Err(errno::error(errno::EISDIR)),
        Ok(_) => std::fs::remove_file(path).or_else(gone),
    }
}

#[cfg(test)]
mod tests;
