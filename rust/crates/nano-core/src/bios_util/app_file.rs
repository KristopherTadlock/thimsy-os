// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! An app's settings files, read and replaced as root: no link is followed on the way, and a file that is replaced stays
//! the app's.

use std::fs::{File, Permissions};
use std::io::{self, Write};
use std::os::fd::{AsFd, BorrowedFd, OwnedFd};
use std::os::unix::fs::{MetadataExt, PermissionsExt, fchown};

use nano_sys::dir::{
    self, O_CREAT, O_DIRECTORY, O_EXCL, O_NOFOLLOW, O_NONBLOCK, O_RDONLY, O_WRONLY, Rename,
};
use nano_sys::{errno, label};

use crate::files::read_whole;

use super::{
    APP_DATA, base_name, dir_name, exists, holder, is_inside, look_in, open_dir, part_after,
};

/// One that is as large is not read.
const TOO_LARGE: u64 = 64 << 20;

/// The app folder that a path is in.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AppFolder {
    /// It is in none.
    None,
    /// It is not there, or it is a link: nothing in it is trusted.
    Untrusted,
    /// The app's: this user's.
    Of(u32),
}

pub fn app_folder(path: &[u8], root: &[u8]) -> AppFolder {
    for place in [APP_DATA, b"/data/media/0/Android/data"] {
        let place = [root, place].concat();
        if !is_inside(path, &place) {
            continue;
        }
        let package = part_after(path, &place);
        if matches!(package, b"" | b"." | b"..") {
            return AppFolder::Untrusted;
        }
        let folder = [&place, &b"/"[..], package].concat();
        return match std::fs::symlink_metadata(crate::path(&folder)) {
            Ok(m) if m.is_dir() => AppFolder::Of(m.uid()),
            _ => AppFolder::Untrusted,
        };
    }
    AppFolder::None
}

/// The file's text. Its owner is not looked at: in the app's own folder a file may be MediaProvider's (written over MTP),
/// and following no link is what keeps root inside that folder.
pub fn read(path: &[u8], root: &[u8]) -> Option<Vec<u8>> {
    if app_folder(path, root) == AppFolder::Untrusted {
        return None;
    }
    let folder = open_dir(dir_name(path)).ok()?;
    let flags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK;
    let file = File::from(dir::open_in(folder.as_fd(), base_name(path), flags, 0).ok()?);
    let metadata = file.metadata().ok()?;
    if !metadata.is_file() || metadata.len() >= TOO_LARGE {
        return None;
    }
    read_whole(&file, metadata.len())
}

/// Whether Android would put the file's .bak back over it, as SharedPreferences does in its own folder. Beside any other
/// file (scummvm.ini, config.yml) a .bak is a copy that somebody made: not read, and kept.
fn restores_backup(path: &[u8]) -> bool {
    base_name(dir_name(path)) == b"shared_prefs"
}

fn backup_of(path: &[u8]) -> Vec<u8> {
    [path, b".bak"].concat()
}

pub fn is_backup_there(path: &[u8]) -> bool {
    restores_backup(path) && exists(&backup_of(path))
}

/// A settings file as the app would load it.
pub fn read_prefs(path: &[u8], root: &[u8]) -> Option<Vec<u8>> {
    if is_backup_there(path) {
        read(&backup_of(path), root)
    } else {
        read(path, root)
    }
}

/// Renames in the folder only while `to` is free. Where the file system has no such rename, a hard link does it, which
/// fails on a taken name just the same.
pub fn move_if_free(folder: BorrowedFd, from: &[u8], to: &[u8]) -> io::Result<()> {
    match dir::rename_with(folder, from, folder, to, Rename::New) {
        Err(e) if [errno::EINVAL, errno::ENOSYS].contains(&errno::number(&e)) => {
            dir::link_in(folder, from, folder, to)?;
            let _ = dir::remove_in(folder, from);
            Ok(())
        }
        result => result,
    }
}

/// What a write asks of its caller.
#[derive(Clone, Copy)]
pub struct Calls<'a> {
    /// Writes a line to the log.
    pub warn: &'a dyn Fn(&[u8]),
    /// Gives a path its SELinux label again; false where that failed.
    pub restore_label: &'a dyn Fn(&[u8]) -> bool,
}

/// What is there may be replaced, or the file has to be new.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum How {
    Replace,
    /// Only where neither the file nor its .bak is there, up to the last step: one that the app saves meanwhile is kept.
    Create,
}

/// Puts `text` in an app's settings file, through a file beside it that takes its name. None: it is as it was.
pub fn write(path: &[u8], text: &[u8], root: &[u8], how: How, calls: Calls) -> Option<()> {
    let warn = |text: &[u8], path: &[u8], end: &[u8]| {
        (calls.warn)(&[b"appfile: ", text, path, end].concat());
    };
    if app_folder(path, root) == AppFolder::Untrusted {
        return None;
    }
    let (folder_path, name) = (dir_name(path), base_name(path));
    let folder = match open_dir(folder_path) {
        // The app never made it, as it never started.
        Err(e) if errno::number(&e) == errno::ENOENT => {
            let owned = make_folder(folder_path)?;
            if !owned {
                warn(b"chown ", folder_path, b" failed");
            }
            (calls.restore_label)(folder_path);
            open_dir(folder_path)
        }
        opened => opened,
    };
    let folder = File::from(folder.ok()?);
    let owner = folder.metadata().ok()?;
    let old = look_in(&folder, name);
    if old.as_ref().is_ok_and(|m| !m.is_file()) {
        // A link, or anything else, in its place is never written through.
        warn(b"", path, b" is not a file");
        return None;
    }
    let is_free = |result: io::Result<_>| {
        result.is_err_and(|e: io::Error| errno::number(&e) == errno::ENOENT)
    };
    let mode = old.as_ref().map_or(0o600, |m| m.mode() & 0o777);
    if how == How::Create && (old.is_ok() || !is_free(look_in(&folder, &backup_of(name)))) {
        return None;
    }

    // Named for this thread: two that write one file never share a temporary one, which either could rename while it is
    // half written. The settings sync never copies a name that ends so.
    let own = format!(".{}-{}.nanotmp", std::process::id(), label::thread_number());
    let temp = [name, own.as_bytes()].concat();
    let folder = folder.as_fd();
    let _ = dir::remove_in(folder, &temp);
    let flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW;
    let mut file = File::from(dir::open_in(folder, &temp, flags, 0o600).ok()?);
    let written = file.write_all(text).and_then(|()| file.sync_all());
    // A file that the app cannot read is as bad as none: it would ask for its folder again.
    let (user, group) = holder(&owner);
    let owned = fchown(&file, user, group);
    if owned.is_err() {
        warn(b"chown ", path, b" failed");
    }
    let done = written
        .and(owned)
        .and(file.set_permissions(Permissions::from_mode(mode)))
        .and(dir::close_checked(file))
        .and_then(|()| match how {
            How::Create => move_if_free(folder, &temp, name),
            How::Replace => dir::rename_in(folder, &temp, folder, name),
        });
    if done.is_err() {
        let _ = dir::remove_in(folder, &temp);
        return None;
    }
    if how == How::Replace && restores_backup(path) {
        let _ = dir::remove_in(folder, &backup_of(name));
    }
    if !(calls.restore_label)(path) {
        warn(b"restorecon ", path, b" failed");
    }
    Some(())
}

/// A missing folder of the app's, made as the one it is in: whether it could be given to the app. None: it was not made.
fn make_folder(path: &[u8]) -> Option<bool> {
    let parent = File::from(open_dir(dir_name(path)).ok()?);
    let owner = parent.metadata().ok()?;
    let name = base_name(path);
    dir::make_folder_in(parent.as_fd(), name, 0o771).ok()?;
    let flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
    let made: io::Result<OwnedFd> = dir::open_in(parent.as_fd(), name, flags, 0);
    let (user, group) = holder(&owner);
    Some(made.and_then(|made| fchown(made, user, group)).is_ok())
}
