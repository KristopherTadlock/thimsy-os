// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The system calls and programs of the ports' image (core/ports_image.rs has the steps): the loop device, the mounts,
//! the room, e2fsprogs. Everything here may block, so it runs in a child of the session; only [`unmount_image`] and
//! [`detach_image`] are for the session itself, and bounded.

use std::fs::{self, DirBuilder, File, OpenOptions, Permissions};
use std::io;
use std::os::fd::AsRawFd;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{
    DirBuilderExt, FileExt, MetadataExt, OpenOptionsExt, PermissionsExt, fchown, lchown,
};
use std::time::Duration;

use thimsy_base::atomic_file::{self, WriteOptions, make_dirs};
use thimsy_base::sys::{
    self as base, EBUSY, EEXIST, EINVAL, EIO, ENOENT, ENOTDIR, EPERM, O_DIRECTORY, O_NOFOLLOW,
    O_PATH, O_RDONLY, code, effective_ids, open_at,
};
use thimsy_base::users::{GID_NANO, UID_NANO};
use thimsy_base::{path as as_path, show};

use super::loop_device::{attach_loop, loop_file};
use super::proc::{SpawnSpec, run_wait};
use super::sys::{self, ENXIO, EOPNOTSUPP, MS_NOATIME, MS_NODEV, MS_NOSUID};
use crate::core::bytes::parent;
use crate::core::ports_image::{
    Done, FileKind, PORTS_DIR, PortsIo, SUPER_AT, SUPER_SIZE, mount_data,
};
use crate::core::volume_policy::parse_mount_info;

/// One program, at most; the module ends the whole job sooner (modules/ports_image.rs).
const TOOL_LIMIT_MS: i64 = 30 * 60 * 1000;
const BLOCK: usize = 4096;
const HEAD: usize = SUPER_AT + SUPER_SIZE;
const SYS_BLOCK: &[u8] = b"/sys/block";
/// How often an unmount is tried again
const POLL: Duration = Duration::from_millis(50);

/// A program's path (Services::tool)
type Tool = Box<dyn Fn(&str) -> Vec<u8>>;

/// The device's.
pub struct RealPortsIo {
    tool: Tool,
    /// Gets what the steps say
    say: Box<dyn Fn(&str)>,
    /// What the programs print
    tool_log: Vec<u8>,
}

impl RealPortsIo {
    pub fn new(
        tool: impl Fn(&str) -> Vec<u8> + 'static,
        say: impl Fn(&str) + 'static,
        tool_log: impl Into<Vec<u8>>,
    ) -> Self {
        Self {
            tool: Box::new(tool),
            say: Box::new(say),
            tool_log: tool_log.into(),
        }
    }
}

fn done(result: io::Result<()>) -> Done {
    result.map_err(|e| code(&e))
}

fn errno(code: i32) -> io::Error {
    io::Error::from_raw_os_error(code)
}

/// Opens the file itself, never what a link there names.
fn open(path: &[u8], options: &mut OpenOptions) -> io::Result<File> {
    options.custom_flags(O_NOFOLLOW).open(as_path(path))
}

fn read_only(path: &[u8]) -> io::Result<File> {
    open(path, OpenOptions::new().read(true))
}

fn folder(path: &[u8]) -> io::Result<File> {
    let flags = O_DIRECTORY | O_NOFOLLOW;
    let mut options = OpenOptions::new();
    options.read(true).custom_flags(flags).open(as_path(path))
}

/// fallocate itself: posix_fallocate would write every block where the file system has none.
fn allocate(path: &[u8], size: u64) -> io::Result<()> {
    let mut options = OpenOptions::new();
    let options = options.read(true).write(true).create(true).mode(0o600);
    let file = open(path, options)?;
    let about = file.metadata()?;
    if !about.is_file() {
        return Err(errno(EINVAL));
    }
    match sys::reserve(&file, size) {
        Err(e) if code(&e) == EOPNOTSUPP => {
            if about.len() < size {
                file.set_len(size)?;
            }
        }
        result => result?,
    }
    file.sync_all()
}

fn write_blocks(from: &[u8], to: &[u8]) -> io::Result<()> {
    let input = read_only(from)?;
    let output = open(to, OpenOptions::new().write(true))?;
    let mut buffer = vec![0; 64 * BLOCK];
    let mut at = 0;
    loop {
        at = match sys::next_data(&input, at) {
            Err(e) if code(&e) == ENXIO => break, // no more data
            start => start?,
        };
        let end = sys::next_hole(&input, at)?;
        while at < end {
            let want = buffer
                .len()
                .min(usize::try_from(end - at).unwrap_or(usize::MAX));
            let read = match input.read_at(&mut buffer[..want], at) {
                Ok(0) => return Err(errno(EIO)),
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                read => read?,
            };
            for (block, place) in buffer[..read].chunks(BLOCK).zip((at..).step_by(BLOCK)) {
                if block.iter().any(|byte| *byte != 0) {
                    output.write_all_at(block, place)?;
                }
            }
            at += read as u64; // no longer than the buffer
        }
    }
    output.sync_all()
}

/// Empties the open folder; no link is followed and no other file system entered. The last error of what stayed.
fn empty_folder(folder: &File, device: u64) -> Done {
    let names = fs::read_dir(format!("/proc/self/fd/{}", folder.as_raw_fd()));
    let names: Vec<_> = names.map_err(|e| code(&e))?.map_while(Result::ok).collect();
    let mut result = Ok(());
    for entry in names {
        let removed = remove_entry(folder, entry.file_name().as_bytes(), device);
        if removed.is_err() {
            result = removed;
        }
    }
    result
}

/// A name in the open folder, with everything in it.
fn remove_entry(folder: &File, name: &[u8], device: u64) -> Done {
    let name = base::c_string(name).map_err(|e| code(&e))?;
    let look = |flags| open_at(folder.as_raw_fd(), &name, flags | O_NOFOLLOW).map(File::from);
    let Ok(about) = look(O_PATH).and_then(|file| file.metadata()) else {
        return Ok(()); // gone meanwhile
    };
    let mut inside = Ok(());
    if about.is_dir() {
        if about.dev() != device {
            return Err(EBUSY);
        }
        let sub = look(O_RDONLY | O_DIRECTORY).map_err(|e| code(&e));
        inside = sub.and_then(|sub| empty_folder(&sub, device));
    }
    match sys::remove_in(folder, &name, about.is_dir()) {
        Err(e) if code(&e) != ENOENT => Err(code(&e)),
        _ => inside,
    }
}

/// The loop device that has the file, open (so it stays), with its node.
fn loop_of(file: &[u8]) -> Option<(File, Vec<u8>)> {
    let nodes = fs::read_dir(as_path(SYS_BLOCK)).ok()?;
    nodes.map_while(Result::ok).find_map(|entry| {
        let node = [b"/dev/", entry.file_name().as_bytes()].concat();
        let has_it = || loop_file(SYS_BLOCK, &node).is_some_and(|there| there == file);
        if !has_it() {
            return None;
        }
        let device = OpenOptions::new()
            .read(true)
            .write(true)
            .open(as_path(&node));
        // It may have been freed before the open.
        device
            .ok()
            .filter(|_| has_it())
            .map(|device| (device, node))
    })
}

impl PortsIo for RealPortsIo {
    fn kind(&mut self, path: &[u8]) -> FileKind {
        match fs::symlink_metadata(as_path(path)) {
            Ok(about) if about.is_file() => FileKind::File,
            Ok(about) if about.is_dir() => FileKind::Folder,
            Err(e) if matches!(code(&e), ENOENT | ENOTDIR) => FileKind::None,
            _ => FileKind::Other,
        }
    }

    fn free_bytes(&mut self, path: &[u8]) -> Option<u64> {
        free_bytes(path)
    }

    fn read_head(&mut self, path: &[u8]) -> Option<(Vec<u8>, u64)> {
        let file = read_only(path).ok()?;
        let about = file.metadata().ok().filter(|m| m.is_file())?;
        let mut head = vec![0; HEAD];
        file.read_exact_at(&mut head, 0).ok()?;
        Some((head, about.len()))
    }

    fn write_super(&mut self, path: &[u8], head: &[u8]) -> Done {
        let superblock = head.get(SUPER_AT..HEAD).ok_or(EINVAL)?;
        let file = open(path, OpenOptions::new().write(true)).map_err(|e| code(&e))?;
        let written = file.write_all_at(superblock, SUPER_AT as u64);
        done(written.and_then(|()| file.sync_all()))
    }

    fn make_folder(&mut self, path: &[u8], nanos: bool) -> Done {
        let path = as_path(path);
        let mode = if nanos { 0o755 } else { 0o700 };
        match DirBuilder::new().mode(mode).create(path) {
            Ok(()) if !nanos => Ok(()),
            // FAT and exFAT keep no owners: theirs show as nano's already.
            Ok(()) => match lchown(path, Some(UID_NANO), Some(GID_NANO)) {
                Err(e) if code(&e) != EPERM => Err(code(&e)),
                _ => Ok(()),
            },
            Err(e) if code(&e) == EEXIST => {
                let about = fs::symlink_metadata(path).map_err(|e| code(&e))?;
                if !about.is_dir() {
                    return Err(ENOTDIR);
                }
                // Root's own: nobody else made it, and nobody else sees into it.
                let own = about.uid() == effective_ids().0 && about.mode() & 0o077 == 0;
                if nanos || own { Ok(()) } else { Err(EPERM) }
            }
            Err(e) => Err(code(&e)),
        }
    }

    fn allocate(&mut self, path: &[u8], size: u64) -> Done {
        done(allocate(path, size))
    }

    fn make_sparse(&mut self, path: &[u8], size: u64) -> Done {
        let _ = fs::remove_file(as_path(path));
        let mut options = OpenOptions::new();
        let options = options.read(true).write(true).create_new(true).mode(0o600);
        done(open(path, options).and_then(|file| file.set_len(size)))
    }

    fn write_blocks(&mut self, from: &[u8], to: &[u8]) -> Done {
        done(write_blocks(from, to))
    }

    fn run(&mut self, argv: &[&[u8]]) -> i32 {
        let mut argv: Vec<Vec<u8>> = argv.iter().map(|arg| arg.to_vec()).collect();
        if let Some(program) = argv.first_mut() {
            *program = (self.tool)(&show(program));
        }
        let spec = SpawnSpec {
            log_file: self.tool_log.clone(),
            // The job's own group: it ends with the job.
            new_session: false,
            ..SpawnSpec::new(argv)
        };
        run_wait(&spec, TOOL_LIMIT_MS).0
    }

    fn mount_image(&mut self, image: &[u8], at: &[u8]) -> Done {
        // Two loop devices of one file would be two file systems that write over each other.
        let (_hold, node) = match loop_of(image) {
            Some(there) => there,
            None => match attach_loop(image, false) {
                Ok(made) => (made.device, made.node.into_bytes()),
                Err(why) => {
                    // The number of the call that failed: nothing after it fails.
                    let error = base::errno();
                    self.log(&why);
                    return Err(if error == 0 { EIO } else { error });
                }
            },
        };
        let mount = |optimize_scan| {
            let flags = MS_NOSUID | MS_NODEV | MS_NOATIME;
            sys::mount_at(&node, at, "ext4", flags, mount_data(optimize_scan))
        };
        done(match mount(true) {
            Err(e) if code(&e) == EINVAL => mount(false),
            result => result,
        })
    }

    fn in_use(&mut self, image: &[u8]) -> bool {
        loop_of(image).is_some()
    }

    fn unmount(&mut self, at: &[u8]) -> Done {
        unmount_image(at, Duration::from_secs(3))
    }

    fn give_to_nano(&mut self, path: &[u8]) -> Done {
        let give = || {
            let folder = folder(path)?;
            let about = folder.metadata()?;
            if (about.uid(), about.gid()) != (UID_NANO, GID_NANO) {
                fchown(&folder, Some(UID_NANO), Some(GID_NANO))?;
            }
            if about.mode() & 0o777 != 0o755 {
                folder.set_permissions(Permissions::from_mode(0o755))?;
            }
            Ok(())
        };
        done(give())
    }

    fn rename(&mut self, from: &[u8], to: &[u8]) -> Done {
        done(fs::rename(as_path(from), as_path(to)))
    }

    fn remove_file(&mut self, path: &[u8]) -> Done {
        done(fs::remove_file(as_path(path)))
    }

    fn remove_folder(&mut self, path: &[u8]) -> Done {
        let folder = folder(path).map_err(|e| code(&e))?;
        let about = folder.metadata().map_err(|e| code(&e))?;
        empty_folder(&folder, about.dev())?;
        done(fs::remove_dir(as_path(path)))
    }

    fn has_contents(&mut self, path: &[u8]) -> bool {
        fs::read_dir(as_path(path)).is_ok_and(|mut names| matches!(names.next(), Some(Ok(_))))
    }

    /// BusyBox's and coreutils' cp alike: links as links, owners, modes and times kept.
    fn copy_contents(&mut self, from: &[u8], to: &[u8]) -> Done {
        let (from, to) = ([from, b"/."].concat(), [to, b"/"].concat());
        match self.run(&[b"cp", b"-a", &from, &to]) {
            0 => Ok(()),
            _ => Err(EIO),
        }
    }

    fn sync_at(&mut self, path: &[u8]) -> Done {
        done(sync_at(path))
    }

    fn read_text(&mut self, path: &[u8]) -> Vec<u8> {
        match self.kind(path) {
            FileKind::File => atomic_file::read(path).unwrap_or_default(),
            _ => Vec::new(),
        }
    }

    fn write_text(&mut self, path: &[u8], text: &[u8]) -> Done {
        let folder = parent(path);
        let folder = if folder.is_empty() { b"/" } else { folder };
        done(make_dirs(folder, 0o755))?;
        let written = atomic_file::write(path, text, &WriteOptions::default());
        written.map_err(|e| if e.errno == 0 { EIO } else { e.errno })
    }

    fn log(&mut self, line: &str) {
        (self.say)(line);
    }
}

/// What a user may still write on the file system that a path is on.
pub fn free_bytes(path: &[u8]) -> Option<u64> {
    let room = base::partition_room(&File::open(as_path(path)).ok()?).ok()?;
    Some(room.free)
}

/// Writes out the file system that a path is on.
pub fn sync_at(path: &[u8]) -> io::Result<()> {
    sys::sync_file_system(&File::open(as_path(path))?)
}

/// The device of the topmost mount at a path; empty when nothing is mounted there.
fn device_at(at: &[u8]) -> Vec<u8> {
    let info = atomic_file::read(b"/proc/self/mountinfo").unwrap_or_default();
    let mounts = parse_mount_info(&info);
    let there = mounts.iter().rfind(|m| m.mount_point == at);
    there.map_or(Vec::new(), |m| m.source.to_vec())
}

/// The image file mounted at /storage/ports; empty for none.
pub fn mounted_image() -> Vec<u8> {
    let file = loop_file(SYS_BLOCK, &device_at(PORTS_DIR.as_bytes())).unwrap_or_default();
    // The file was deleted over USB while it was mounted.
    match file.strip_suffix(b" (deleted)") {
        Some(name) if !name.is_empty() => name.to_vec(),
        _ => file,
    }
}

/// umount2 with EBUSY tried again until `wait` has passed, then a wait (as long at most) for the loop device to be
/// free: only then can the drive that holds the file go. A folder where nothing is mounted is done.
pub fn unmount_image(at: &[u8], wait: Duration) -> Done {
    let device = device_at(at);
    let mut waited = Duration::ZERO;
    while let Err(e) = sys::unmount_no_follow(at, false) {
        match code(&e) {
            EINVAL | ENOENT => return Ok(()),
            EBUSY if waited < wait => {}
            error => return Err(error),
        }
        std::thread::sleep(POLL);
        waited += POLL;
    }
    waited = Duration::ZERO;
    while waited < wait && loop_file(SYS_BLOCK, &device).is_some() {
        std::thread::sleep(POLL);
        waited += POLL;
    }
    Ok(())
}

/// Gone at once, whoever has files open (the drive was pulled).
pub fn detach_image(at: &[u8]) -> Done {
    match sys::unmount_no_follow(at, true) {
        Err(e) if !matches!(code(&e), EINVAL | ENOENT) => Err(code(&e)),
        _ => Ok(()),
    }
}
