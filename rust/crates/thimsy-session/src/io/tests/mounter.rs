// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use std::os::unix::fs::PermissionsExt;

use thimsy_base::path;

use crate::core::volume_policy::FsType;
use crate::io::idmap::NanoAccess;
use crate::io::mounter::*;
use crate::io::sys::*;
use crate::testing::{TempDir, text};

#[test]
fn options_split_into_flags_and_data() {
    let split =
        split_mount_options("utf8,shortname=mixed,dirsync,noatime,nodev,nosuid,noexec,flush");
    let flags = MS_DIRSYNC | MS_NOATIME | MS_NODEV | MS_NOSUID | MS_NOEXEC;
    assert_eq!(split, (flags, "utf8,shortname=mixed,flush".into()));
    let split = split_mount_options("ro,rw,dirsync");
    assert_eq!(split, (MS_RDONLY | MS_DIRSYNC, String::new()));
    // A flag of mount(2) and no word for the file system, which would refuse the drive for it.
    let split = split_mount_options("noatime,nosymfollow");
    assert_eq!(split, (MS_NOATIME | 256, String::new()));
}

/// The programs of fake hardware: what they are asked for, and what a failure says.
#[test]
fn the_programs_get_the_same_options() {
    let t = TempDir::new();
    let program = |name: &str, code: i32| {
        let script = format!("#!/bin/sh\necho \"$FAKE $*\"\nexit {code}\n");
        t.write(name, script);
        let mode = std::fs::Permissions::from_mode(0o755);
        std::fs::set_permissions(path(&t.at(name)), mode).expect("a mode");
        t.at(name)
    };
    let mounter = CommandMounter {
        mount: program("/mount", 0),
        umount: program("/umount", 32),
        log_file: t.at("/log"),
        env: vec![b"FAKE=yes".into()],
    };
    let (dev, dir) = (b"/dev/sda1", b"/storage/A");
    let mounted = mounter.mount_for_nano(dev, dir, FsType::Ext4, "ro,noatime");
    assert_eq!(mounted.map(|m| m.access), Ok(NanoAccess::Owned));
    let failed = |lazy| mounter.unmount(dir, lazy).expect_err("a failure");
    assert_eq!(failed(false), "umount exited 32");
    assert_eq!(failed(true), "umount exited 32");
    let log = "yes -t ext4 -o ro,noatime /dev/sda1 /storage/A\nyes /storage/A\nyes -l /storage/A\n";
    assert_eq!(text(t.read("/log")), log);
    let not = mounter.take_ownership(dev, dir, FsType::Ext4, "");
    let not = not.expect_err("not here");
    assert!(not.still_mounted);
    assert_eq!(not.why, "not with fake hardware");
}
