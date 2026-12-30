// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Paths, ownership and apps' settings files for the BIOS installer, the microSD moves and others that write in apps'
//! folders as root (nano/NanoBiosUtil.h, which says what each is for).
//!
//! `root`: a folder that every fixed path (/data/media/0, /data/data, /mnt/media_rw) is taken under; empty on a device.

pub mod app_file;
pub mod ini;
pub mod install;
pub mod owner;

use std::fs::File;
use std::io::{self, Read};
use std::os::fd::{AsFd, OwnedFd};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::os::unix::fs::MetadataExt;

use nano_sys::dir::{self, O_DIRECTORY, O_NOFOLLOW, O_NONBLOCK, O_PATH, O_RDONLY};
use nano_sys::errno;

use crate::bytes::{lines, trim_slashes};
use crate::files::is_under;
use crate::number;

pub const MEDIA: &[u8] = b"/data/media/0";
pub const APP_DATA: &[u8] = b"/data/data";
pub const CARDS: &[u8] = b"/mnt/media_rw";
const EMULATED: &[u8] = b"/storage/emulated/0";

/// The last part of a path: all of it without a slash.
pub fn base_name(path: &[u8]) -> &[u8] {
    crate::files::name_of(path)
}

/// The folder of a path from the root.
pub fn dir_name(path: &[u8]) -> &[u8] {
    match path.iter().rposition(|c| *c == b'/') {
        None | Some(0) => b"/",
        Some(slash) => &path[..slash],
    }
}

/// Something has this name, a link that leads nowhere too.
pub fn exists(path: &[u8]) -> bool {
    std::fs::symlink_metadata(crate::path(path)).is_ok()
}

pub fn is_dir(path: &[u8]) -> bool {
    crate::path(path).is_dir()
}

/// A raw path as apps see it.
pub fn app_view(path: &[u8]) -> Vec<u8> {
    if is_under(path, MEDIA) {
        [EMULATED, &path[MEDIA.len()..]].concat()
    } else if let Some(card) = path.strip_prefix(b"/mnt/media_rw/") {
        [b"/storage/", card].concat()
    } else {
        path.to_vec()
    }
}

/// The raw spelling of a path that apps write.
pub fn raw_view(path: &[u8]) -> Vec<u8> {
    let below = |root: &[u8]| is_under(path, root).then(|| &path[root.len()..]);
    if let Some(rest) = below(EMULATED)
        .or_else(|| below(b"/storage/self/primary"))
        .or_else(|| below(b"/sdcard"))
    {
        return [MEDIA, rest].concat();
    }
    // Another user's.
    if let Some(rest) = below(b"/storage/emulated") {
        return [b"/data/media", rest].concat();
    }
    if let Some(rest) = below(b"/data/user/0") {
        return [APP_DATA, rest].concat();
    }
    match path.strip_prefix(b"/storage/") {
        Some(card) if !card.is_empty() && below(b"/storage/self").is_none() => {
            [b"/mnt/media_rw/", card].concat()
        }
        _ => path.to_vec(),
    }
}

/// The deepest folder of the path that exists, with links resolved, and the rest as it is.
pub fn canonical(path: &[u8]) -> Vec<u8> {
    let mut head = path;
    let mut tail = Vec::new();
    while head.len() > 1 && !exists(head) {
        tail = [b"/", base_name(head), &tail].concat();
        head = dir_name(head);
    }
    let resolved = std::fs::canonicalize(crate::path(head));
    let head = resolved.map_or_else(|_| head.to_vec(), |p| p.into_os_string().into_vec());
    if head == b"/" {
        return tail;
    }
    [head, tail].concat()
}

/// `path` is inside `folder`, not the folder itself.
pub fn is_inside(path: &[u8], folder: &[u8]) -> bool {
    path.len() > folder.len() && is_under(path, folder)
}

/// From the root, with no tab, line's end or NUL and no "." or ".." part. No path here reaches a shell, so a quote, a
/// space or a & is fine.
pub fn is_safe(path: &[u8]) -> bool {
    path.first() == Some(&b'/')
        && !path.iter().any(|c| matches!(c, b'\t' | b'\n' | b'\r' | 0))
        && !path
            .split(|c| *c == b'/')
            .any(|part| part == b"." || part == b"..")
}

pub fn is_in_system(path: &[u8]) -> bool {
    [&b"/proc"[..], b"/sys", b"/dev"]
        .iter()
        .any(|folder| is_under(path, folder))
}

/// The first part of `path` below `prefix`, which it is under: a package, or a card.
pub fn part_after<'a>(path: &'a [u8], prefix: &[u8]) -> &'a [u8] {
    let rest = path.get(prefix.len() + 1..).unwrap_or_default();
    rest.split(|c| *c == b'/').next().unwrap_or_default()
}

/// `n` as whole blocks of `block` bytes.
pub fn round_up(n: u64, block: u64) -> u64 {
    match block {
        0 => n,
        _ => n.wrapping_add(block - 1) / block * block,
    }
}

/// How much is taken on a drive with `available` bytes once `n` more are, where that leaves `spare`; else None. Nothing
/// here can overflow.
pub fn admit(admitted: u64, n: u64, spare: u64, available: u64) -> Option<u64> {
    let room = available.checked_sub(n)?.checked_sub(spare)?;
    (admitted <= room).then(|| admitted + n)
}

/// A regular file to read; EINVAL for something else, such as a FIFO, which is not waited for.
fn open_regular(path: &[u8]) -> io::Result<File> {
    let file = File::from(dir::open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0)?);
    if !file.metadata().is_ok_and(|m| m.is_file()) {
        return Err(errno::error(errno::EINVAL));
    }
    Ok(file)
}

/// Android's packages.list: each package and its user. None when it cannot be opened.
pub fn packages(path: &[u8]) -> Option<Vec<(Vec<u8>, u32)>> {
    /// It has a line of a hundred bytes or so for each app.
    const MOST: u64 = (16 << 20) + 8192;
    let mut text = Vec::new();
    // What was read before an error counts.
    let _ = open_regular(path).ok()?.take(MOST).read_to_end(&mut text);
    let one = |line: &[u8]| {
        let (package, rest) = crate::bytes::split_once(line, b' ')?;
        Some((package.to_vec(), number::leading_unsigned(rest, 10) as u32))
    };
    Some(lines(&text).filter_map(one).collect())
}

/// What `name` in the folder is, a link itself.
fn look_in(folder: impl AsFd, name: &[u8]) -> io::Result<std::fs::Metadata> {
    File::from(dir::open_in(folder.as_fd(), name, O_PATH | O_NOFOLLOW, 0)?).metadata()
}

/// Opens a folder by its real path, part after part from "/", following no link: the path was checked with its links
/// resolved, so a link met now was put there since and must not lead root somewhere else. EINVAL: not a safe path.
pub fn open_dir(path: &[u8]) -> io::Result<OwnedFd> {
    walk(path, |_, _, error| Err(error))
}

/// The walk of [`open_dir`]; `missing` is asked for a part that cannot be opened: the folder it is in, its path, the
/// error.
fn walk(
    path: &[u8],
    mut missing: impl FnMut(&OwnedFd, &[u8], io::Error) -> io::Result<OwnedFd>,
) -> io::Result<OwnedFd> {
    if !is_safe(path) {
        return Err(errno::error(errno::EINVAL));
    }
    let mut folder = dir::open(b"/", O_PATH | O_DIRECTORY, 0)?;
    let mut here = Vec::new();
    for part in path.split(|c| *c == b'/').filter(|part| !part.is_empty()) {
        here = [&here, &b"/"[..], part].concat();
        let next = dir::open_in(folder.as_fd(), part, O_PATH | O_DIRECTORY | O_NOFOLLOW, 0);
        folder = next.or_else(|e| missing(&folder, &here, e))?;
    }
    Ok(folder)
}

/// Removes a file, or with `folder` an empty folder, by its real path.
pub fn remove(path: &[u8], folder: bool) {
    let Ok(dir) = open_dir(dir_name(path)) else {
        return;
    };
    // Whatever is there already gone, or in use, stays so.
    let _ = if folder {
        dir::remove_folder_in(dir.as_fd(), base_name(path))
    } else {
        dir::remove_in(dir.as_fd(), base_name(path))
    };
}

/// A folder that the move to a card makes for an emulator there.
pub fn is_card_move_folder(path: &[u8]) -> bool {
    if !is_safe(path) {
        return false;
    }
    let parts: Vec<&[u8]> = path[1..].split(|c| *c == b'/').collect();
    if parts.iter().any(|part| part.is_empty()) {
        return false;
    }
    match parts.as_slice() {
        [b"storage", card, b"emulator_config", _, ..] => *card != b"emulated" && *card != b"self",
        [b"mnt", b"media_rw", _, b"emulator_config", _, ..] => true,
        _ => false,
    }
}

/// `path` with the move's links on the way replaced by the card's folder, up to four of them.
pub fn through_move_links(path: &[u8], root: &[u8]) -> Vec<u8> {
    let mut path = path.to_vec();
    for _ in 0..4 {
        if !is_safe(&path) || (!root.is_empty() && !is_inside(&path, root)) {
            return path;
        }
        match without_first_link(&path, root) {
            Some(other) => path = other,
            None => return path,
        }
    }
    path
}

/// None: there is no link on the way, or another one, or something is not there; the caller's checks decide then.
fn without_first_link(path: &[u8], root: &[u8]) -> Option<Vec<u8>> {
    // Each folder on the way below root, from the top, the path itself last.
    let ends = (root.len() + 1..path.len())
        .filter(|i| path[*i] == b'/')
        .chain([path.len()]);
    for end in ends {
        let folder = crate::path(&path[..end]);
        if !std::fs::symlink_metadata(folder).ok()?.is_symlink() {
            continue;
        }
        let target = std::fs::read_link(folder).ok()?;
        let target = trim_slashes(target.as_os_str().as_bytes());
        return is_card_move_folder(target)
            .then(|| [root, &raw_view(target), &path[end..]].concat());
    }
    None
}

/// Who a file is given to: its user and group.
fn holder(metadata: &std::fs::Metadata) -> (Option<u32>, Option<u32>) {
    (Some(metadata.uid()), Some(metadata.gid()))
}

#[cfg(test)]
mod tests;
