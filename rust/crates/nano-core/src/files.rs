// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Replacing a whole file, and files in folders that other programs may write too (nano/NanoAtomicFile.h and
//! nano/NanoSharedFiles.h, which say what each is for).
//!
//! A temporary file in the same folder takes the name by a rename once it is whole, so a reader and a power cut see the
//! old file or the new one. It is this call's own (".<name>.<pid>-<n>.tmp", made new and never through a link). A
//! leading dot and ".tmp" are what the folder scans and the emulator sync skip.

use std::fs::{File, Permissions};
use std::io::{self, ErrorKind, Read, Write};
use std::os::fd::{AsFd, AsRawFd, OwnedFd, RawFd};
use std::os::unix::ffi::OsStringExt;
use std::os::unix::fs::PermissionsExt;
use std::sync::atomic::{AtomicU32, Ordering};

use nano_sys::dir::{
    self, O_CREAT, O_DIRECTORY, O_EXCL, O_NOCTTY, O_NOFOLLOW, O_NONBLOCK, O_RDONLY, O_WRONLY,
};
use nano_sys::errno;

const NEW: i32 = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW;
/// What a copy reads at once.
const PIECE: usize = 128 * 1024;

/// How sure a write is when it returns (atomicfile::Sync).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Sync {
    /// A file that can be made again, or is on a tmpfs.
    None,
    /// After a power cut the target is whole: the old text or the new.
    File,
    /// And the new text is there once this returns.
    Folder,
}
crate::wire_enum!(Sync { None = 0, File = 1, Folder = 2 });

/// The folder part with its slash ("" for a name alone) and the name.
fn split(path: &[u8]) -> (&[u8], &[u8]) {
    let name = path.iter().rposition(|&c| c == b'/').map_or(0, |i| i + 1);
    path.split_at(name)
}

/// The folder a path is in: "." for a name alone, "/" for one at the root.
pub fn folder_of(path: &[u8]) -> &[u8] {
    match split(path).0 {
        b"" => b".",
        b"/" => b"/",
        folder => &folder[..folder.len() - 1],
    }
}

pub fn name_of(path: &[u8]) -> &[u8] {
    split(path).1
}

/// A name in the same folder that no other call has.
pub fn own_temp_name(name: &[u8]) -> Vec<u8> {
    static COUNTER: AtomicU32 = AtomicU32::new(0);
    let own = format!(
        ".{}-{}.tmp",
        std::process::id(),
        COUNTER.fetch_add(1, Ordering::Relaxed)
    );
    [b".", name, own.as_bytes()].concat()
}

/// Fills `out` with everything from `from`.
fn copy_all(from: &mut File, out: &mut File) -> io::Result<()> {
    let mut piece = vec![0; PIECE];
    loop {
        match from.read(&mut piece) {
            Ok(0) => return Ok(()),
            Ok(n) => out.write_all(&piece[..n])?,
            Err(e) if e.kind() == ErrorKind::Interrupted => {}
            Err(e) => return Err(e),
        }
    }
}

/// Reads as many bytes as the file had when it was opened; None where it does not have them any more.
pub fn read_whole(mut file: &File, size: u64) -> Option<Vec<u8>> {
    let mut text = vec![0; usize::try_from(size).ok()?];
    file.read_exact(&mut text).ok()?;
    Some(text)
}

/// A new file beside `path` under a name of this call's own, and that name.
pub fn open_temp(path: &[u8]) -> (io::Result<File>, Vec<u8>) {
    let (folder, name) = split(path);
    let temp = [folder, &own_temp_name(name)].concat();
    // An earlier process's of the same pid.
    let _ = std::fs::remove_file(crate::path(&temp));
    (dir::open(&temp, NEW, 0o600).map(File::from), temp)
}

/// A temporary file beside its target. Unless it is put in place, nothing of it is left.
struct Beside<'a> {
    target: &'a [u8],
    path: Vec<u8>,
    file: Option<File>,
}

impl<'a> Beside<'a> {
    fn new(target: &'a [u8]) -> io::Result<Self> {
        let (file, path) = open_temp(target);
        Ok(Self {
            target,
            path,
            file: Some(file?),
        })
    }

    fn file(&mut self) -> &mut File {
        self.file.as_mut().expect("put_in_place takes it")
    }

    fn put_in_place(mut self, mode: u32, sync: bool) -> io::Result<()> {
        let file = self.file.take().expect("this is the one that takes it");
        // A FAT card has no modes: refused there, which is no failure.
        let _ = file.set_permissions(Permissions::from_mode(mode));
        let synced = if sync { file.sync_all() } else { Ok(()) };
        let closed = dir::close_checked(file);
        synced?;
        closed?;
        std::fs::rename(crate::path(&self.path), crate::path(self.target))?;
        self.path.clear();
        Ok(())
    }
}

impl Drop for Beside<'_> {
    fn drop(&mut self) {
        if !self.path.is_empty() {
            let _ = std::fs::remove_file(crate::path(&self.path));
        }
    }
}

/// Puts `text` in `path` with this mode, whatever the umask. After an error the target is as it was.
pub fn write_file(path: &[u8], text: &[u8], mode: u32, sync: Sync) -> io::Result<()> {
    let mut new = Beside::new(path)?;
    new.file().write_all(text)?;
    new.put_in_place(mode, sync != Sync::None)?;
    if sync == Sync::Folder {
        let folder = match split(path).0 {
            b"" => b".".as_slice(),
            folder => folder,
        };
        // The new file has its name already: only how sure that is can still go wrong.
        let _ = dir::open(folder, O_RDONLY | O_DIRECTORY, 0).and_then(|d| File::from(d).sync_all());
    }
    Ok(())
}

/// Copies the regular file `from` over `to` the same way, synced. EINVAL: `from` is no regular file.
pub fn copy_file(from: &[u8], to: &[u8], mode: u32) -> io::Result<()> {
    // Without waiting, a FIFO answers at once.
    let mut from = File::from(dir::open(from, O_RDONLY | O_NONBLOCK, 0)?);
    if !from.metadata()?.is_file() {
        return Err(errno::error(errno::EINVAL));
    }
    let mut new = Beside::new(to)?;
    copy_all(&mut from, new.file())?;
    new.put_in_place(mode, true)
}

/// The folders that no link in a shared folder may lead Nano's writes and reads into: the platform's
/// (nano/platform/seams/PrivatePlaces.h), which the C++ gives.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Places {
    /// The settings store and the run folder.
    pub private: Vec<Vec<u8>>,
    /// Nano's own tree, whose name leads into the settings store.
    pub own_tree: Vec<u8>,
    /// Internal shared storage inside it, which every game writes.
    pub shared_in_own_tree: Vec<u8>,
}
crate::wire_struct!(Places {
    private,
    own_tree,
    shared_in_own_tree
});

/// Whether `path` is `root` or in it.
pub fn is_under(path: &[u8], root: &[u8]) -> bool {
    path.strip_prefix(root)
        .is_some_and(|rest| matches!(rest.first(), None | Some(b'/')))
}

impl Places {
    pub fn is_private(&self, path: &[u8]) -> bool {
        self.private.iter().any(|root| is_under(path, root))
    }

    /// Whether a path that was asked for may lead to `real`: one that names a private place itself, or Nano's own tree
    /// but for the shared storage's place in it.
    pub fn may_lead_to(&self, asked: &[u8], real: &[u8]) -> bool {
        if !self.is_private(real) {
            return true;
        }
        if asked.windows(4).any(|part| part == b"/../") {
            return false;
        }
        self.is_private(asked)
            || (is_under(asked, &self.own_tree) && !is_under(asked, &self.shared_in_own_tree))
    }

    /// ELOOP: a link led out of bounds, or the kernel does not say where this is.
    fn check(&self, asked: &[u8], fd: OwnedFd) -> io::Result<OwnedFd> {
        match real_path(fd.as_raw_fd()) {
            Some(real) if self.may_lead_to(asked, &real) => Ok(fd),
            _ => Err(errno::error(errno::ELOOP)),
        }
    }

    /// The folder, to use its names through.
    pub fn open_folder(&self, folder: &[u8]) -> io::Result<OwnedFd> {
        self.check(folder, dir::hold(folder)?)
    }

    /// A regular file to read. EINVAL: something else, such as a FIFO or a folder.
    pub fn open_read(&self, path: &[u8]) -> io::Result<File> {
        let file = File::from(dir::open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY, 0)?);
        if !file.metadata().is_ok_and(|m| m.is_file()) {
            return Err(errno::error(errno::EINVAL));
        }
        self.check(path, file.into()).map(File::from)
    }

    /// A new file under the name itself; what has the name now is removed first.
    pub fn create_new(&self, path: &[u8], mode: u32) -> io::Result<File> {
        let folder = self.open_folder(folder_of(path))?;
        let _ = dir::remove_in(folder.as_fd(), name_of(path));
        dir::open_in(folder.as_fd(), name_of(path), NEW, mode).map(File::from)
    }

    /// Whether what is written in this folder stays out of Nano's own places.
    pub fn may_write_in(&self, folder: &[u8]) -> io::Result<()> {
        self.open_folder(folder).map(drop)
    }

    /// A file that takes the place of `path` once it is whole. With a suffix it is made as `path` and the suffix, for
    /// one whose growing file is looked at; else under this call's own name. EISDIR: the path names no file.
    pub fn new_file(&self, path: &[u8], mode: u32, suffix: &[u8]) -> io::Result<NewFile> {
        let name = name_of(path).to_vec();
        if name.is_empty() {
            return Err(errno::error(errno::EISDIR));
        }
        let temp = if suffix.is_empty() {
            own_temp_name(&name)
        } else {
            [&name, suffix].concat()
        };
        let folder = self.open_folder(folder_of(path))?;
        // An earlier try's, or whatever somebody left there.
        let _ = dir::remove_in(folder.as_fd(), &temp);
        let file = File::from(dir::open_in(folder.as_fd(), &temp, NEW, mode)?);
        // Whatever the umask; a FAT card has no modes, which is no failure.
        let _ = file.set_permissions(Permissions::from_mode(mode));
        Ok(NewFile {
            folder,
            name,
            temp,
            file: Some(file),
            made: true,
        })
    }

    /// The whole text as `path`. The folder must be there. `sync` and `sync_folder` as in [`NewFile::commit`].
    pub fn replace(
        &self,
        path: &[u8],
        text: &[u8],
        mode: u32,
        sync: bool,
        sync_folder: bool,
    ) -> io::Result<()> {
        let mut new = self.new_file(path, mode, b"")?;
        new.write(text)?;
        new.commit(sync, sync_folder)
    }

    /// `open_read`'s file over `to`, synced.
    pub fn copy(&self, from: &[u8], to: &[u8], mode: u32) -> io::Result<()> {
        let mut from = self.open_read(from)?;
        let mut new = self.new_file(to, mode, b"")?;
        copy_all(&mut from, new.file()?)?;
        new.commit(true, false)
    }

    /// A rename on one file system, else a copy; the source stays whole on any failure.
    pub fn move_file(&self, from: &[u8], to: &[u8]) -> io::Result<()> {
        let source = self.open_folder(folder_of(from))?;
        let target = self.open_folder(folder_of(to))?;
        let (old, new) = (name_of(from), name_of(to));
        match dir::rename_in(source.as_fd(), old, target.as_fd(), new) {
            Err(e) if errno::number(&e) == errno::EXDEV => {
                self.copy(from, to, 0o600)?;
                let _ = dir::remove_in(source.as_fd(), old);
                Ok(())
            }
            result => result,
        }
    }
}

/// Where an open descriptor really is; None when the kernel does not say.
pub fn real_path(fd: RawFd) -> Option<Vec<u8>> {
    let link = std::fs::read_link(format!("/proc/self/fd/{fd}")).ok()?;
    let link = link.into_os_string().into_vec();
    // The C++ had room for PATH_MAX, and took a name that filled it for one that was cut.
    (!link.is_empty() && link.len() < 4096).then_some(link)
}

/// [`Places::new_file`]'s. Until [`NewFile::commit`] the old file stays; without it nothing is left behind.
pub struct NewFile {
    folder: OwnedFd,
    name: Vec<u8>,
    temp: Vec<u8>,
    file: Option<File>,
    made: bool,
}

impl NewFile {
    /// EINVAL once it was put in place, or that failed.
    pub fn file(&mut self) -> io::Result<&mut File> {
        self.file
            .as_mut()
            .ok_or_else(|| errno::error(errno::EINVAL))
    }

    pub fn write(&mut self, data: &[u8]) -> io::Result<()> {
        self.file()?.write_all(data)
    }

    /// Gives it the name. `sync`: it is on the disk before that. `sync_folder`: and the new name too, once this returns
    /// (a power off, or a card pulled out, right after).
    pub fn commit(&mut self, sync: bool, sync_folder: bool) -> io::Result<()> {
        self.file()?;
        let file = self.file.take().expect("it was there above");
        let synced = if sync { file.sync_all() } else { Ok(()) };
        let closed = dir::close_checked(file);
        synced?;
        closed?;
        let folder = self.folder.as_fd();
        dir::rename_in(folder, &self.temp, folder, &self.name)?;
        self.made = false;
        if sync_folder {
            let _ = dir::sync_names(folder);
        }
        Ok(())
    }
}

impl Drop for NewFile {
    fn drop(&mut self) {
        if self.made {
            let _ = dir::remove_in(self.folder.as_fd(), &self.temp);
        }
    }
}

#[cfg(test)]
mod tests;
