// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Crash-safe whole-file writes: a temp file in the same directory, fsync, a rename over the target, an fsync
//! of the directory. A reader sees the old file or the new one, never a mix; a writer killed before the
//! rename leaves the old file and a stray temp file (".<name>.tmp.<pid>.<n>").

use std::fs::{File, OpenOptions, Permissions};
use std::io::{self, Read, Write};
use std::os::fd::OwnedFd;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt, PermissionsExt};
use std::sync::RwLock;
use std::sync::atomic::{AtomicU32, Ordering};

use crate::{path as as_path, sys};

#[derive(Clone, Copy, Debug)]
pub struct WriteOptions {
    /// Applied with fchmod, so the umask does not widen or narrow it.
    pub mode: u32,
    /// fsync the file and the directory; false for tmpfs (the run dir).
    pub durable: bool,
    /// When the target exists, the new file takes its owner and group (fchown before the rename), so root's
    /// write does not take a file away from its owner: the persist file is nano's (OA-27) and root's services
    /// write it too. A process that may not (not root) keeps its own.
    pub keep_owner: bool,
}

impl Default for WriteOptions {
    fn default() -> Self {
        Self {
            mode: 0o644,
            durable: true,
            keep_owner: false,
        }
    }
}

/// What went wrong and with which file: "create /x/.y.tmp.1.0: Permission denied".
#[derive(Debug, PartialEq, Eq)]
pub struct WriteError {
    pub text: Vec<u8>,
    pub errno: i32,
}

impl WriteError {
    fn new(what: &str, path: &[u8], error: &io::Error) -> Self {
        let errno = sys::code(error);
        let why = sys::strerror(errno);
        Self {
            text: [what.as_bytes(), b" ", path, b": ", why.as_bytes()].concat(),
            errno,
        }
    }
}

impl std::fmt::Display for WriteError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&crate::show(&self.text))
    }
}

/// Called with the temp path after the temp file is complete and before the rename.
pub type WriteHook = std::sync::Arc<dyn Fn(&[u8]) + Send + Sync>;

static HOOK: RwLock<Option<WriteHook>> = RwLock::new(None);
static COUNTER: AtomicU32 = AtomicU32::new(0);

/// A test's way into [`write`]: tests use it to kill a writer mid-write. For the whole process; None (the
/// default) turns it off.
pub fn set_test_hook(hook: Option<WriteHook>) {
    *HOOK.write().unwrap() = hook;
}

/// The directory and the name, as dirname and basename: "." for a name alone.
pub(crate) fn split(path: &[u8]) -> (&[u8], &[u8]) {
    match path.iter().rposition(|&c| c == b'/') {
        None => (b".", path),
        Some(0) => (b"/", &path[1..]),
        Some(slash) => (&path[..slash], &path[slash + 1..]),
    }
}

/// The start of the temp names [`write`] uses for `path` (".<basename>.tmp."): callers that hold a lock over
/// the file may remove stale ones left by a killed writer.
pub fn temp_prefix(path: &[u8]) -> Vec<u8> {
    [b".", split(path).1, b".tmp."].concat()
}

/// Replaces `path` with `data`. On an error the target is unchanged.
pub fn write(path: &[u8], data: &[u8], options: &WriteOptions) -> Result<(), WriteError> {
    let (dir, base) = split(path);
    if base.is_empty() {
        return Err(WriteError {
            text: [b"no file name in ", path].concat(),
            errno: sys::EINVAL,
        });
    }
    let mut temp = if dir == b"/" {
        Vec::new()
    } else {
        dir.to_vec()
    };
    temp.push(b'/');
    temp.extend_from_slice(&temp_prefix(path));
    let number = COUNTER.fetch_add(1, Ordering::Relaxed);
    temp.extend_from_slice(format!("{}.{}", std::process::id(), number).as_bytes());

    let file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .mode(options.mode & 0o777)
        .open(as_path(&temp))
        .map_err(|e| WriteError::new("create", &temp, &e))?;
    let remove_temp = || drop(std::fs::remove_file(as_path(&temp)));
    if let Err(e) = fill(file, path, data, options) {
        remove_temp();
        return Err(WriteError::new("write", &temp, &e));
    }
    let hook = HOOK.read().unwrap().clone();
    if let Some(hook) = hook {
        hook(&temp);
    }
    if let Err(e) = std::fs::rename(as_path(&temp), as_path(path)) {
        remove_temp();
        return Err(WriteError::new("rename to", path, &e));
    }
    if options.durable {
        // The new file is in place; a failed directory fsync only weakens durability.
        let _ = OpenOptions::new()
            .read(true)
            .custom_flags(sys::O_DIRECTORY)
            .open(as_path(dir))
            .and_then(|d| d.sync_all());
    }
    Ok(())
}

fn fill(mut file: File, target: &[u8], data: &[u8], options: &WriteOptions) -> io::Result<()> {
    file.set_permissions(Permissions::from_mode(options.mode))?;
    if options.keep_owner
        && let Ok(old) = std::fs::metadata(as_path(target))
        && (old.uid(), old.gid()) != sys::effective_ids()
    {
        // Not an error when this process may not: the file is then its writer's, as without keep_owner.
        let _ = std::os::unix::fs::fchown(&file, Some(old.uid()), Some(old.gid()));
    }
    file.write_all(data)?;
    if options.durable {
        file.sync_all()?;
    }
    sys::close_checked(OwnedFd::from(file))
}

/// Reads a whole file.
pub fn read(path: &[u8]) -> io::Result<Vec<u8>> {
    let mut data = Vec::new();
    File::open(as_path(path))?.read_to_end(&mut data)?;
    Ok(data)
}

/// Reads a whole file whose name another user may have made or replaced (the persist file and the run keys:
/// their folders are writable by nano, and root reads them too). Only a regular file under that very name is
/// read: a link there is not followed (`ELOOP`), and a FIFO is neither waited on nor read, like anything else
/// that is not a regular file (`EINVAL`). A file of more than `max` bytes is refused too (`EFBIG`), so a name
/// another user can fill does not make the reader hold all of it.
pub fn read_regular(path: &[u8], max: u64) -> io::Result<Vec<u8>> {
    // O_NONBLOCK: a FIFO without a writer opens at once instead of holding the caller; it changes nothing for
    // a regular file.
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(sys::O_NOFOLLOW | sys::O_NONBLOCK | sys::O_NOCTTY)
        .open(as_path(path))?;
    let about = file.metadata()?;
    if !about.is_file() {
        return Err(io::Error::from_raw_os_error(sys::EINVAL));
    }
    let too_big = || io::Error::from_raw_os_error(sys::EFBIG);
    if about.len() > max {
        return Err(too_big());
    }
    // One that grows meanwhile.
    let mut data = Vec::new();
    file.take(max.saturating_add(1)).read_to_end(&mut data)?;
    if data.len() as u64 > max {
        return Err(too_big());
    }
    Ok(data)
}

/// Removes stale temp files of `path` (only while holding the file's writer lock).
pub fn remove_stale_temps(path: &[u8]) {
    let prefix = temp_prefix(path);
    let Ok(entries) = std::fs::read_dir(as_path(split(path).0)) else {
        return;
    };
    for entry in entries.flatten() {
        if entry.file_name().as_bytes().starts_with(&prefix) {
            let _ = std::fs::remove_file(entry.path());
        }
    }
}

/// Creates a directory and its parents, each with `mode`, as mkdir -p. Existing directories are fine.
pub fn make_dirs(dir: &[u8], mode: u32) -> io::Result<()> {
    if dir.is_empty() {
        return Err(io::Error::from_raw_os_error(sys::ENOENT));
    }
    let mut builder = std::fs::DirBuilder::new();
    builder.mode(mode);
    let ends = dir
        .iter()
        .enumerate()
        .filter(|&(i, &c)| c == b'/' && i > 0)
        .map(|(i, _)| i)
        .chain([dir.len()]);
    for end in ends {
        match builder.create(as_path(&dir[..end])) {
            Err(e) if e.raw_os_error() != Some(sys::EEXIST) => return Err(e),
            _ => {}
        }
    }
    if std::fs::metadata(as_path(dir))?.is_dir() {
        Ok(())
    } else {
        Err(io::Error::from_raw_os_error(sys::EEXIST))
    }
}
