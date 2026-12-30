// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Folders and files under /run/thimsy that the session (root) shares with Nano's user (OA-27; W40-D14c). /run/thimsy
//! is root:nano 1775: nano can make a name there, and it can rename or replace a folder it owns (the sticky bit only
//! protects what root owns). So root never gives a name there to chown, chmod or a plain open: a link nano left in its
//! place would be followed with root's rights, and a FIFO would hold the session's loop. Every call here opens the name
//! itself without following a link (O_NOFOLLOW) and then works on the descriptor.

use std::ffi::CString;
use std::fs::{File, Metadata, OpenOptions, Permissions};
use std::io::{self, Read};
use std::os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt, PermissionsExt, fchown};

use thimsy_base::sys::{
    EEXIST, EISDIR, ELOOP, O_DIRECTORY, O_NOCTTY, O_NOFOLLOW, O_NONBLOCK, c_string, code,
    effective_ids, strerror,
};
use thimsy_base::{path as as_path, show};

use super::sys::{ENXIO, O_APPEND, O_CREAT, O_EXCL, O_WRONLY, open_in, remove_in};
use crate::core::node_policy::Owner;

fn failed(what: &str, name: &[u8]) -> impl Fn(io::Error) -> String {
    move |e| format!("{what} {}: {}", show(name), strerror(code(&e)))
}

/// The folder itself, never what a link in its place names.
fn open_dir(dir: &[u8]) -> Result<File, String> {
    OpenOptions::new()
        .read(true)
        .custom_flags(O_DIRECTORY | O_NOFOLLOW)
        .open(as_path(dir))
        .map_err(|e| {
            let (dir, why) = (show(dir), strerror(code(&e)));
            format!("open {dir} as a folder, no link followed: {why}")
        })
}

fn make_dir(dir: &[u8], mode: u32) -> Result<(), String> {
    let made = std::fs::DirBuilder::new().mode(mode).create(as_path(dir));
    match made {
        Err(e) if code(&e) != EEXIST => Err(failed("make", dir)(e)),
        _ => Ok(()),
    }
}

fn mode_of(about: &Metadata) -> u32 {
    about.mode() & 0o7777
}

fn others_may_write(about: &Metadata) -> bool {
    about.mode() & 0o022 != 0
}

fn owner_text(about: &Metadata) -> String {
    format!("owner {}, mode {:04o}", about.uid(), mode_of(about))
}

/// Sets an open file's or folder's owner and mode where they differ.
fn set_owner(file: &File, about: &Metadata, name: &[u8], want: Owner) -> Result<(), String> {
    if (about.uid(), about.gid()) != (want.uid, want.gid) {
        fchown(file, Some(want.uid), Some(want.gid)).map_err(failed("chown", name))?;
    }
    if mode_of(about) != want.mode {
        file.set_permissions(Permissions::from_mode(want.mode))
            .map_err(failed("chmod", name))?;
    }
    Ok(())
}

/// A folder with this owner and mode (Nano's heartbeat folder, the shader compiler's job folder). Makes the last part
/// of the path when it is missing (its parents must be there), opens it as a folder without following a link, and sets
/// the owner and the mode on the descriptor. An error when the name is a link or not a folder, or a call fails; nothing
/// is changed then.
pub fn own_dir(dir: &[u8], want: Owner) -> Result<(), String> {
    make_dir(dir, want.mode)?;
    let folder = open_dir(dir)?;
    let about = folder.metadata().map_err(failed("stat", dir))?;
    set_owner(&folder, &about, dir, want)
}

/// A folder only the session may change (the Syncthing module's and the USB module's run folders): owned by this
/// process's user, not writable by its group or by others, and not a link; an error otherwise. With `make`, its last
/// part is made first (0755) when missing. Once it is so, a name inside is the session's to open by path: nano can
/// neither write in the folder nor, under /run/thimsy's sticky bit, replace it.
pub fn trusted_dir(dir: &[u8], make: bool) -> Result<(), String> {
    if make {
        make_dir(dir, 0o755)?;
    }
    let about = open_dir(dir)?.metadata().map_err(failed("stat", dir))?;
    if about.uid() == effective_ids().0 && !others_may_write(&about) {
        return Ok(());
    }
    let (dir, owner) = (show(dir), owner_text(&about));
    Err(format!(
        "{dir} is not the session's own folder ({owner}), left alone"
    ))
}

/// A name in a folder, for openat.
fn name_in_folder(name: &[u8]) -> Result<CString, String> {
    let whole = !name.is_empty() && !name.contains(&b'/');
    let name_for_c = c_string(name).ok().filter(|_| whole);
    name_for_c.ok_or_else(|| format!("not a file name: {}", show(name)))
}

/// Reads the regular file `name` in the folder `dir`: neither the folder nor the file may be a link, a FIFO or a device
/// there is refused without waiting on it, and a file over `max` bytes is refused.
pub fn read_regular_in(dir: &[u8], name: &[u8], max: usize) -> Result<Vec<u8>, String> {
    let c_name = name_in_folder(name)?;
    let folder = open_dir(dir)?;
    let path = [dir, b"/", name].concat();
    // O_NONBLOCK: a FIFO without a writer opens at once instead of holding the caller.
    let flags = O_NOFOLLOW | O_NONBLOCK | O_NOCTTY;
    let file = open_in(&folder, &c_name, flags, 0).map_err(failed("open", &path))?;
    let about = file.metadata().map_err(failed("stat", &path))?;
    if !about.is_file() {
        return Err(format!("{} is not a regular file", show(&path)));
    }
    let too_long = || format!("{} is longer than {max} bytes", show(&path));
    if about.len() > max as u64 {
        return Err(too_long());
    }
    let mut text = Vec::new();
    file.take((max as u64).saturating_add(1))
        .read_to_end(&mut text)
        .map_err(failed("read", &path))?;
    // It grew while it was read.
    if text.len() > max {
        return Err(too_long());
    }
    Ok(text)
}

/// A regular file `name` with this owner and mode, in a folder only its owner may write (the session's own, or the
/// file's owner's as Nano's log folder log/nano is nano's 0700; on the descriptor): made when missing, never a link,
/// never a file with a second name (a hard link).
///
/// A planted name (a link, a FIFO, a folder, a hard link to another file, or a regular file of somebody else's renamed
/// in: the folder's owner can rename a root file from a neighbouring folder it may write, e.g. /run/thimsy/props, into
/// log/nano) is dropped and the file remade, once, so the log is repaired rather than left unmade until the folder is
/// cleared: the name is the session's to repair in a folder only its owner writes. Dropping a hard link or a renamed
/// file removes only this name; the file keeps its owner and mode. Ownership changes only on a file this call created
/// (O_EXCL) or one already the owner's: an existing file of another owner's is never handed over, however it got its
/// one name. A second planted name in a row is refused: the owner is swapping names under the session, and no log is
/// worth chasing it.
///
/// For the log files Nano's programs append to in /run/thimsy/log/nano, where Nano's ring can rename; root opens them
/// there only without following a link (io/proc.rs). S00base makes only the folder: a shell chown by name there could
/// hand a planted hard link's file to nano.
pub fn give_file_in(dir: &[u8], name: &[u8], want: Owner) -> Result<(), String> {
    let c_name = name_in_folder(name)?;
    let folder = open_dir(dir)?;
    let about = folder.metadata().map_err(failed("stat", dir))?;
    // Nobody else can swap a name in it then, and the file itself is opened without following a link and worked on by
    // descriptor, so its owner swapping it mid-call can only substitute another file of their own for the chown to that
    // same owner.
    let owners = [effective_ids().0, want.uid];
    if !owners.contains(&about.uid()) || others_may_write(&about) {
        let (dir, owner) = (show(dir), owner_text(&about));
        let name = show(name);
        return Err(format!(
            "{dir} is not a folder only its owner can write ({owner}), {name} not made"
        ));
    }
    let path = [dir, b"/", name].concat();
    let open = || {
        let flags = O_WRONLY | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY;
        match open_in(&folder, &c_name, flags | O_CREAT | O_EXCL, want.mode) {
            Err(e) if code(&e) == EEXIST => {
                open_in(&folder, &c_name, flags, 0).map(|file| (file, false))
            }
            made => made.map(|file| (file, true)),
        }
    };
    let odd = || format!("{} is not a regular file with one name", show(&path));
    for may_repair in [true, false] {
        let (file, made) = match open() {
            Ok(opened) => opened,
            // ELOOP a link, ENXIO a FIFO with no reader, EISDIR a folder.
            Err(e) if may_repair && matches!(code(&e), ELOOP | ENXIO | EISDIR) => {
                if remove_in(&folder, &c_name, false).is_err()
                    && remove_in(&folder, &c_name, true).is_err()
                {
                    return Err(failed("open", &path)(e));
                }
                continue;
            }
            Err(e) => return Err(failed("open", &path)(e)),
        };
        let about = file.metadata().map_err(failed("stat", &path))?;
        let planted = if !about.is_file() || about.nlink() != 1 {
            odd()
        } else if !made && about.uid() != want.uid {
            let (path, uid) = (show(&path), want.uid);
            format!("{path} is another owner's file, not {uid}'s log")
        } else {
            return set_owner(&file, &about, &path, want);
        };
        if !may_repair {
            return Err(planted);
        }
        remove_in(&folder, &c_name, false).map_err(failed("drop the planted name", &path))?;
    }
    Err(odd())
}
