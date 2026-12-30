// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! USB file transfer's system side: what a write-out refuses, and a slot's bind. modules/tests/usb.rs has the module
//! over a fake one.

use crate::core::volume_policy::{FsType, mount_options};
use crate::io::mounter::split_mount_options;
use crate::io::sys::{MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_NOSYMFOLLOW, MS_RDONLY};
use crate::io::usb::*;

/// Only a block device is written out: anything else at the name is refused, not waited on.
#[test]
fn refuses_what_is_no_drive() {
    let why = write_out_drive(b"/dev/no-such-drive").unwrap_err();
    assert!(why.starts_with("/dev/no-such-drive: "), "{why}");
    let why = write_out_drive(b"/dev/null").unwrap_err();
    assert_eq!(why, "/dev/null is not a block device");
}

#[test]
fn another_filesystem_is_told_by_its_device() {
    assert!(bind_is_of(b"/proc", b"/proc"));
    assert!(!bind_is_of(b"/proc", b"/"));
    assert!(!bind_is_of(b"/no-such-folder", b"/")); // a slot that cannot be read is bound again
    assert!(bind_is_of(b"/proc", b"/no-such-folder")); // nothing to bind it from
}

/// The slot's bind is as strict as the drive's own mount: its remount drops what it does not name, and a link on an
/// ext4 card was followed off the card through File Transfer.
#[test]
fn is_as_strict_as_the_drives_own_mount() {
    const STRICT: u64 = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_NOSYMFOLLOW;
    for fs in [FsType::Vfat, FsType::Exfat, FsType::Ext4] {
        for read_only in [false, true] {
            let (flags, _) = split_mount_options(&mount_options(fs, read_only));
            let missing = flags & STRICT & !slot_mount_flags(read_only);
            assert_eq!(missing, 0, "{fs:?}");
        }
    }
    assert_eq!(slot_mount_flags(false) & MS_RDONLY, 0);
}
