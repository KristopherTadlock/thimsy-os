// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! PortMaster's image itself, with this computer's e2fsprogs. What needs root and a loop device is skipped without, and
//! mounts in a namespace of its own alone.

use std::cell::RefCell;
use std::fs::{self, File, OpenOptions, Permissions};
use std::os::unix::fs::{FileExt, MetadataExt, PermissionsExt, symlink};
use std::rc::Rc;
use std::time::Duration;

use thimsy_base::path;
use thimsy_base::process::Status;
use thimsy_base::sys::{EBUSY, ELOOP, effective_ids, strerror};

use crate::core::ports_image::*;
use crate::io::loop_device::loop_file;
use crate::io::ports_image::*;
use crate::io::proc::{SpawnSpec, Waited, spawn, wait_child};
use crate::io::sys::{self, MS_PRIVATE, MS_REC};
use crate::testing::{TempDir, text};

struct Real {
    dir: TempDir,
    lines: Rc<RefCell<String>>,
    io: RealPortsIo,
}

impl Real {
    fn new() -> Self {
        let dir = TempDir::new();
        let lines = Rc::<RefCell<String>>::default();
        let said = Rc::clone(&lines);
        let say = move |line: &str| *said.borrow_mut() += &format!("{line}\n");
        let io = RealPortsIo::new(|tool| tool.into(), say, dir.at("/tools.log"));
        Self { dir, lines, io }
    }

    /// None, said, where e2fsprogs is not installed.
    fn with_tools() -> Option<Self> {
        let tools = ["/sbin/mke2fs", "/sbin/e2fsck", "/sbin/resize2fs"];
        let there = tools
            .iter()
            .all(|tool| sys::may(tool.as_bytes(), sys::X_OK));
        if !there {
            eprintln!("skipped: no e2fsprogs");
        }
        there.then(Self::new)
    }

    fn at(&self, name: &str) -> Vec<u8> {
        self.dir.at(format!("/{name}"))
    }

    fn said(&self) -> String {
        self.lines.borrow().clone() + &text(self.dir.read("/tools.log"))
    }

    #[track_caller]
    fn run(&mut self, want: i32, argv: &[&[u8]]) {
        assert_eq!(self.io.run(argv), want, "{}", self.said());
    }

    /// An ext4 image of this size, as the steps make one.
    fn make(&mut self, name: &str, size: u64) -> Vec<u8> {
        let image = self.at(name);
        assert_eq!(self.io.make_sparse(&image, size), Ok(()));
        self.run(0, &mke2fs_args(&image));
        image
    }

    fn superblock(&mut self, image: &[u8]) -> Ext4Super {
        let (head, _) = self.io.read_head(image).expect("a head");
        Ext4Super::parse(&head).expect("a superblock")
    }
}

/// The end of the last block of the file that holds something.
fn last_used(image: &[u8]) -> u64 {
    let file = File::open(path(image)).unwrap();
    let mut block = [0; 4096];
    let (mut last, mut at) = (0, 0);
    while let Ok(start) = sys::next_data(&file, at) {
        let end = sys::next_hole(&file, start).unwrap();
        for place in (start..end).step_by(block.len()) {
            let read = file.read_at(&mut block, place).unwrap();
            if block[..read].iter().any(|byte| *byte != 0) {
                last = place + 4096;
            }
        }
        at = end;
    }
    last
}

/// exFAT writes zeros up to the last place a file is written at (core/ports_image.rs): the new image must have nothing
/// far from its front, and growing it must not add anything there.
#[test]
fn nothing_is_written_far_into_the_file() {
    let Some(mut r) = Real::with_tools() else {
        return;
    };
    let skeleton = r.make("skeleton", 4 * GIB);
    let image = r.at("image");
    assert_eq!(r.io.make_sparse(&image, 4 * GIB), Ok(()));
    assert_eq!(r.io.write_blocks(&skeleton, &image), Ok(()));
    let s = r.superblock(&image);
    assert_eq!(s.bytes, 4 * GIB);
    assert!(s.free_bytes > 3900 * MIB);
    assert!(s.known_features(), "{s:x?}");
    assert!(last_used(&image) < 80 * MIB);
    r.run(0, &[b"e2fsck", b"-f", b"-n", &image]);
    // Grown, as before a start of PortMaster.
    let file = OpenOptions::new().write(true).open(path(&image)).unwrap();
    file.set_len(9 * GIB).unwrap();
    drop(file);
    r.run(0, &[b"e2fsck", b"-f", b"-p", &image]);
    r.run(0, &[b"resize2fs", &image]);
    let s = r.superblock(&image);
    assert_eq!(s.bytes, 9 * GIB);
    assert!(s.known_features(), "{s:x?}");
    assert!(last_used(&image) < 80 * MIB);
    r.run(0, &[b"e2fsck", b"-f", b"-n", &image]);
}

#[test]
fn the_superblock_goes_back() {
    let Some(mut r) = Real::with_tools() else {
        return;
    };
    let image = r.make("image", GIB);
    let (head, _) = r.io.read_head(&image).expect("a head");
    let mut half = head.clone();
    half[1024 + 0x3a] = 2; // s_state, without its checksum
    assert_eq!(r.io.write_super(&image, &half), Ok(()));
    let status = r.io.run(&[b"e2fsck", b"-f", b"-y", &image]);
    assert_ne!(status & 8, 0, "{}", r.said());
    assert_eq!(r.io.write_super(&image, &head), Ok(()));
    r.run(0, &[b"e2fsck", b"-f", b"-n", &image]);
}

#[test]
fn files_and_folders() {
    let mut r = Real::new();
    let a = r.at("a");
    assert_eq!(r.io.allocate(&a, 8 * MIB), Ok(()));
    assert_eq!(r.io.allocate(&a, 16 * MIB), Ok(()));
    let about = fs::metadata(path(&a)).unwrap();
    assert_eq!(about.len(), 16 * MIB);
    assert!(about.blocks() * 512 >= 16 * MIB);
    let link = r.at("link");
    symlink("/etc/passwd", path(&link)).unwrap();
    assert_eq!(r.io.allocate(&link, MIB), Err(ELOOP));
    assert_eq!(r.io.kind(&link), FileKind::Other);
    assert_eq!(r.io.kind(&a), FileKind::File);
    let none = r.at("none");
    assert_eq!(r.io.kind(&none), FileKind::None);
    assert!(r.io.read_head(&link).is_none());

    // The move: links as links, execute bits kept; then the removal, which follows none.
    let (from, to) = (r.at("from"), r.at("to"));
    for folder in ["from", "from/game", "to", "outside"] {
        fs::create_dir(path(&r.at(folder))).unwrap();
    }
    let (keep, run) = (r.at("outside/keep"), r.at("from/game/run"));
    assert_eq!(r.io.write_text(&keep, b"x"), Ok(()));
    assert_eq!(r.io.write_text(&run, b"#!/bin/sh\n"), Ok(()));
    fs::set_permissions(path(&run), Permissions::from_mode(0o755)).unwrap();
    symlink("../outside", path(&r.at("from/dir"))).unwrap();
    assert!(r.io.has_contents(&from));
    assert_eq!(r.io.copy_contents(&from, &to), Ok(()), "{}", r.said());
    let moved = fs::metadata(path(&r.at("to/game/run"))).unwrap();
    assert_eq!(moved.mode() & 0o777, 0o755);
    assert!(path(&r.at("to/dir")).is_symlink());
    assert_eq!(r.io.remove_folder(&from), Ok(()));
    assert_eq!(r.io.kind(&from), FileKind::None);
    assert!(!r.io.in_use(&a));
    assert_eq!(r.io.read_text(&keep), b"x");
}

#[test]
fn the_loop_file_of_a_device() {
    const IMAGE: &str = "/storage/A/Thimsy/PortMaster.img";
    let r = Real::new();
    let backing = "/block/loop3/loop/backing_file";
    r.dir.write(backing, format!("{IMAGE}\n"));
    let file_of = |device: &str| loop_file(&r.at("block"), device.as_bytes()).map(text);
    assert_eq!(file_of("/dev/loop3").as_deref(), Some(IMAGE));
    assert_eq!(file_of("/dev/loop4"), None);
    assert_eq!(file_of("/dev/mmcblk1p5"), None);
    assert_eq!(file_of("/dev/loop3/../loop3"), None);
}

/// What came of [`use_a_mounted_image`] in its child.
const NO_MOUNT_HERE: i32 = 77;

/// Mounted with its flags, filled from the front, in use, let go: 0 when all of it holds.
fn use_a_mounted_image(r: &mut Real) -> i32 {
    let image = r.make("image", 4 * GIB);
    let at = r.at("at");
    fs::create_dir(path(&at)).unwrap();
    if let Err(e) = r.io.mount_image(&image, &at) {
        eprintln!("{}{}", r.said(), strerror(e));
        return NO_MOUNT_HERE;
    }
    let info = fs::read_to_string("/proc/self/mountinfo").unwrap();
    let mount = info.lines().find(|line| line.contains(&text(&at)));
    let options = mount.expect("the mount").split(' ').nth(5).unwrap();
    let options: Vec<_> = options.split(',').collect();
    assert!(options.contains(&"nosuid") && options.contains(&"nodev"));
    assert!(!options.contains(&"noexec"));
    assert_eq!(r.io.give_to_nano(&at), Ok(()));
    let data = vec![b'x'; 100_000];
    for i in 0..60 {
        for j in 0..20 {
            let file = r.at(&format!("at/port{i}/data/{j}"));
            assert_eq!(r.io.write_text(&file, &data), Ok(()));
        }
    }
    symlink("port1", path(&r.at("at/link"))).unwrap();
    assert_eq!(r.io.sync_at(&at), Ok(()));
    let busy = File::open(path(&r.at("at/port1"))).unwrap();
    let wait = Duration::from_millis;
    assert_eq!(unmount_image(&at, wait(100)), Err(EBUSY));
    drop(busy);
    assert_eq!(unmount_image(&at, wait(1000)), Ok(()));
    assert_eq!(unmount_image(&at, wait(100)), Ok(())); // nothing is mounted any more
    // About 115 MB of files, which start at the second block group.
    assert!(last_used(&image) < 400 * MIB);
    r.run(0, &[b"e2fsck", b"-p", &image]);
    0
}

/// With root and a loop device, in a child with a mount namespace of its own.
#[test]
fn mounted_and_used() {
    if effective_ids().0 != 0 || !sys::may(b"/dev/loop-control", sys::W_OK) {
        eprintln!("skipped: needs root and a loop device");
        return;
    }
    if Real::with_tools().is_none() {
        return;
    }
    let work = || {
        let own = sys::own_mount_namespace()
            .and_then(|()| sys::mount_at(b"", b"/", "", MS_REC | MS_PRIVATE, ""));
        if own.is_err() {
            return NO_MOUNT_HERE;
        }
        let checked = std::panic::catch_unwind(|| use_a_mounted_image(&mut Real::new()));
        checked.unwrap_or(1)
    };
    let log = TempDir::new();
    let spec = SpawnSpec {
        log_file: log.at("/log"),
        ..SpawnSpec::of_work(["the check"], work)
    };
    let end = wait_child(spawn(&spec).expect("a child"), 120_000);
    let said = text(log.read("/log"));
    match end {
        Waited::Ended(Status::Exited(0)) => {}
        Waited::Ended(Status::Exited(NO_MOUNT_HERE)) => {
            eprintln!("skipped: no mount here: {said}");
        }
        end => panic!("{end:?}: {said}"),
    }
}
