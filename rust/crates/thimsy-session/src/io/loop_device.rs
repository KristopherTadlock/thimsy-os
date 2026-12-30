// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! A file on a free loop device, for a mount of it: Syncthing's pack (read-only), the ports' image
//! (core/ports_image.rs) and the programs on the games drive (program_mounts.rs).

use std::fs::{File, OpenOptions};
use std::io;
use std::os::fd::{AsFd, BorrowedFd};
use std::os::unix::fs::OpenOptionsExt;

use thimsy_base::sys::{EINVAL, O_NOFOLLOW, code, strerror};
use thimsy_base::{atomic_file, path, show};

use super::sys::{self, ENOTTY};

/// An attached loop device. The kernel frees it once nothing uses it (LO_FLAGS_AUTOCLEAR): mount the node, then drop
/// this; dropped without a mount, the device is free at once.
#[derive(Debug)]
pub struct LoopDevice {
    pub device: File,
    /// "/dev/loop0"
    pub node: String,
}

fn both_ways(device: &str) -> io::Result<File> {
    OpenOptions::new().read(true).write(true).open(device)
}

fn control() -> io::Result<File> {
    both_ways("/dev/loop-control")
}

/// Puts the file on an open device of the node.
fn configure(
    node: &str,
    file: BorrowedFd,
    name: &[u8],
    read_only: bool,
    direct: bool,
) -> io::Result<File> {
    let device = both_ways(node)?;
    let flag = |on, flag| if on { flag } else { 0 };
    let flags = sys::LO_FLAGS_AUTOCLEAR
        | flag(read_only, sys::LO_FLAGS_READ_ONLY)
        | flag(direct, sys::LO_FLAGS_DIRECT_IO);
    match sys::configure_loop(&device, file, name, flags) {
        // A kernel before 5.8: the older calls.
        Err(e) if matches!(code(&e), EINVAL | ENOTTY) => {
            sys::configure_loop_in_steps(&device, file, name, direct)?;
        }
        result => result?, // EBUSY: taken meanwhile
    }
    Ok(device)
}

fn attach(
    control: &File,
    file: BorrowedFd,
    name: &[u8],
    read_only: bool,
    direct: bool,
) -> io::Result<LoopDevice> {
    // Another process may take the free device between the two calls: try a few times.
    let mut tries = 4;
    loop {
        let node = format!("/dev/loop{}", sys::free_loop(control)?);
        match configure(&node, file, name, read_only, direct) {
            Ok(device) => return Ok(LoopDevice { device, node }),
            Err(e) if tries == 1 => return Err(e),
            Err(_) => tries -= 1,
        }
    }
}

/// Attaches a file to a free device. A writable file is read and written with direct I/O, so nothing of it is held in
/// memory twice; the kernel goes through the page cache by itself where the file cannot do that. A link in its place is
/// refused.
pub fn attach_loop(file: &[u8], read_only: bool) -> Result<LoopDevice, String> {
    let why = |what: &str| {
        let what = what.to_owned();
        move |e: io::Error| format!("{what}: {}", strerror(code(&e)))
    };
    let mut options = OpenOptions::new();
    options.read(true);
    if !read_only {
        options.write(true).custom_flags(O_NOFOLLOW);
    }
    let name = show(file);
    // Both are closed at the end: the loop device holds the file then.
    let backing = options
        .open(path(file))
        .map_err(why(&format!("open {name}")))?;
    let control = control().map_err(why("open /dev/loop-control"))?;
    attach(&control, backing.as_fd(), file, read_only, !read_only)
        .map_err(why(&format!("no loop device for {name}")))
}

/// The same for a file that is open already, only to be read, but with direct I/O too. `name` is for losetup -l.
pub fn attach_loop_to_read(file: BorrowedFd, name: &[u8]) -> io::Result<LoopDevice> {
    attach(&control()?, file, name, true, true)
}

/// The file behind a loop device ("/dev/loop0"), from sysfs; None when it is free or no loop device.
pub fn loop_file(sysfs_block: &[u8], dev: &[u8]) -> Option<Vec<u8>> {
    let name = dev.strip_prefix(b"/dev/")?;
    if !name.starts_with(b"loop") || name.contains(&b'/') {
        return None;
    }
    let mut file =
        atomic_file::read(&[sysfs_block, b"/", name, b"/loop/backing_file"].concat()).ok()?;
    while file.last() == Some(&b'\n') {
        file.pop();
    }
    Some(file).filter(|file| !file.is_empty())
}
