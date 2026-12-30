// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What of the system's is on a drive, hidden from the programs that run on this device (linux/docs/programs.md 4.2):
//! the folder Linux/, and PortMaster's image file, which a port could otherwise write under its own mount. A launch and
//! Syncthing's daemon have a cover over each in their own mount namespace, so nobody else's view of the drive changes,
//! and a folder in use by the session has none.
//!
//! A drive with a cover on it does not leave such a namespace when the session unmounts it, and the kernel does not say
//! so: the unmount succeeds although a program still has a file open there. So the session takes the covers off before
//! each unmount (Module::cover_drive), and puts them back when the drive stays. A drive that is mounted while programs
//! run comes to them without covers, and gets them then.

use std::collections::BTreeSet;
use std::fs::{File, OpenOptions};
use std::io;
use std::os::fd::{AsFd, AsRawFd};
use std::os::unix::fs::{MetadataExt, OpenOptionsExt};

use thimsy_base::path as as_path;
use thimsy_base::process::{SIGKILL, send_signal};
use thimsy_base::sys::{O_DIRECTORY, O_NOFOLLOW, O_PATH, c_string, open_at};

use super::proc::{Waited, in_child, wait_child};
use super::sys::{self, MS_BIND, MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_RDONLY, MS_REMOUNT};
use crate::core::Ms;
use crate::core::ports_image::{IMAGE_DIR, IMAGE_NAME};

const SYSTEM_FOLDER: &str = "Linux";
const COVER_FLAGS: u64 = MS_NOSUID | MS_NODEV | MS_NOEXEC;
const COVER_OPTIONS: &str = "size=4k,nr_inodes=4,mode=0555";
/// Where the empty file is made. In a launch /opt may have its programs: their overlay has them already, and this mount
/// is over them for the moment only.
const SCRATCH: &[u8] = b"/opt";
const SCRATCH_FILE: &str = "/opt/empty";
const WAIT: Ms = 1000;

/// A path to what a descriptor has open, for mount(2).
fn fd_path(file: &File) -> Vec<u8> {
    format!("/proc/self/fd/{}", file.as_raw_fd()).into_bytes()
}

fn cover_folder(at: &File) -> io::Result<()> {
    let flags = COVER_FLAGS | MS_RDONLY;
    sys::mount_at(b"tmpfs", &fd_path(at), "tmpfs", flags, COVER_OPTIONS)
}

/// An empty file over the open one. Both are read-only: the bind (`cover_read_only`) for who opens it, and the file has
/// no name any more once /opt is itself again.
fn cover_file(at: &File) -> io::Result<()> {
    sys::mount_at(b"tmpfs", SCRATCH, "tmpfs", COVER_FLAGS, COVER_OPTIONS)?;
    let mut options = OpenOptions::new();
    options
        .write(true)
        .create_new(true)
        .mode(0o444)
        .custom_flags(O_NOFOLLOW);
    let made = options.open(SCRATCH_FILE).map(drop);
    let covered =
        made.and_then(|()| sys::mount_at(SCRATCH_FILE.as_bytes(), &fd_path(at), "", MS_BIND, ""));
    let _ = sys::unmount_no_follow(SCRATCH, true);
    covered
}

/// The image file's cover read-only. By its path: the descriptor names the file below it.
fn cover_read_only(path: &[u8]) -> io::Result<()> {
    let flags = MS_REMOUNT | MS_BIND | MS_RDONLY | COVER_FLAGS;
    sys::mount_at(b"", path, "", flags, "")
}

fn cover_image(drive: &[u8], top: &File) -> io::Result<()> {
    let open = |folder: &File, name: &str, flags| {
        let name = c_string(name.as_bytes()).ok()?;
        open_at(folder.as_raw_fd(), &name, O_PATH | O_NOFOLLOW | flags)
            .map(File::from)
            .ok()
    };
    let name = IMAGE_NAME.rsplit('/').next().unwrap_or_default();
    let folder = open(top, IMAGE_DIR, O_DIRECTORY);
    let file = folder.and_then(|folder| open(&folder, name, 0));
    match file {
        Some(file) if file.metadata().is_ok_and(|about| about.is_file()) => {
            cover_file(&file)?;
            cover_read_only(&at_drive(drive, IMAGE_NAME))
        }
        _ => Ok(()),
    }
}

fn at_drive(drive: &[u8], name: &str) -> Vec<u8> {
    [drive, b"/", name.as_bytes()].concat()
}

/// In the caller's own mount namespace, as root. What is not there gets no cover.
pub fn cover_drive(drive: &[u8]) -> io::Result<()> {
    let folder = |path: &[u8]| {
        let mut options = OpenOptions::new();
        let flags = O_PATH | O_DIRECTORY | O_NOFOLLOW;
        options.read(true).custom_flags(flags).open(as_path(path))
    };
    let Ok(top) = folder(drive) else {
        return Ok(()); // it has gone
    };
    let system = c_string(SYSTEM_FOLDER.as_bytes())
        .and_then(|name| open_at(top.as_raw_fd(), &name, O_PATH | O_DIRECTORY | O_NOFOLLOW));
    let first = system.map_or(Ok(()), |system| cover_folder(&system.into()));
    // The image gets its cover also when the folder has none.
    let second = cover_image(drive, &top);
    first.and(second)
}

pub fn uncover_drive(drive: &[u8]) {
    for name in [SYSTEM_FOLDER, IMAGE_NAME] {
        // EINVAL: nothing is mounted there.
        let _ = sys::unmount_no_follow(&at_drive(drive, name), true);
    }
}

/// The same in the mount namespaces that these processes have, but never in the caller's own. It waits a second at
/// most.
pub fn cover_drive_of(pids: &[i32], drive: &[u8], on: bool) {
    if pids.is_empty() {
        return;
    }
    let work = || {
        let mut seen = BTreeSet::new();
        let own = std::fs::metadata("/proc/self/ns/mnt");
        seen.extend(own.ok().map(|about| (about.dev(), about.ino())));
        let mut namespaces = Vec::new();
        for pid in pids {
            // Opened before the first is entered, where /proc may be another one.
            if let Ok(namespace) = File::open(format!("/proc/{pid}/ns/mnt"))
                && let Ok(about) = namespace.metadata()
                && seen.insert((about.dev(), about.ino()))
            {
                namespaces.push(namespace);
            }
        }
        for namespace in namespaces {
            if sys::enter_mount_namespace(namespace.as_fd()).is_ok() {
                uncover_drive(drive);
                if on {
                    let _ = cover_drive(drive);
                }
            }
        }
        true
    };
    if let Ok(child) = in_child(work)
        && wait_child(child, WAIT) == Waited::TimedOut
    {
        // A drive that answers nothing: reaped later.
        let _ = send_signal(child, SIGKILL);
    }
}
