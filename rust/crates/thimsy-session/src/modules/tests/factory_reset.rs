// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! FactoryReset: factory-reset writes the flag S00base acts on and asks for the reboot; it refuses an argument and a
//! /storage that is not the data partition; a flag still there at start is reported. (S00base's erase is tested in
//! linux/tests.)

use crate::modules::factory_reset::*;
use crate::testing::{Rig, text, with_write_hook};

const DATA: &str = "/dev/mmcblk1p4 /storage ext4 rw,noatime 0 0\n";

/// The module started, with these mounts.
fn rig(mounts: Option<&str>) -> Rig {
    let rig = Rig::of(make(), "{}");
    if let Some(mounts) = mounts {
        rig.write("/proc/mounts", mounts);
    }
    rig.write("/storage/.config/thimsy/keep", "x\n");
    rig.start();
    assert!(rig.running("FactoryReset"));
    rig
}

#[test]
fn rules_mount_type() {
    let mounts = "/dev/root / erofs ro,relatime 0 0\n\
                  tmpfs /run tmpfs rw,nosuid,nodev 0 0\n\
                  /dev/mmcblk1p4 /storage ext4 rw,noatime 0 0\n\
                  /dev/mmcblk1p6 /storage/9602-C755 exfat rw 0 0\n";
    let kind =
        |mounts: &str, point: &str| mount_type(mounts.as_bytes(), point.as_bytes()).map(text);
    assert_eq!(kind(mounts, "/storage").as_deref(), Some("ext4"));
    assert_eq!(kind(mounts, "/run").as_deref(), Some("tmpfs"));
    assert_eq!(kind(mounts, "/data"), None);
    // A later mount on the same point hides the earlier one.
    let hidden = format!("{mounts}tmpfs /storage tmpfs rw 0 0\n");
    assert_eq!(kind(&hidden, "/storage").as_deref(), Some("tmpfs"));
    assert_eq!(kind("", "/storage"), None);
}

#[test]
fn writes_the_flag_and_reboots() {
    let rig = rig(Some(DATA));
    assert!(!rig.exists(FLAG));
    assert_eq!(rig.ask("9:factory-reset"), "ok");
    assert_eq!(rig.read(FLAG), "erase-2\n"); // S00base's RESET_ORDER
    assert_eq!(*rig.requests.borrow(), ["reboot"]);
    // The session erases nothing itself: S00base does, at the next boot.
    assert_eq!(rig.read("/storage/.config/thimsy/keep"), "x\n");
    assert!(rig.logged("kmsg FactoryReset: factory reset requested"));
}

/// A full data partition: the file cannot be written (here its temporary file goes before the rename), a link still
/// can.
#[test]
fn a_full_data_partition_takes_the_order_as_a_link() {
    let rig = rig(Some(DATA));
    let gone = |temp: &[u8]| drop(std::fs::remove_file(thimsy_base::path(temp)));
    let answers = with_write_hook(rig.root(), gone, || {
        // The second over the link that is there
        ["9:factory-reset", "10:factory-reset"].map(|body| rig.ask(body))
    });
    assert_eq!(answers, ["ok", "ok"]);
    let target = std::fs::read_link(thimsy_base::path(&rig.root().at(FLAG)));
    assert_eq!(target.expect("a link").as_os_str(), "erase-2"); // S00base's RESET_ORDER
    assert_eq!(*rig.requests.borrow(), ["reboot", "reboot"]);
}

#[test]
fn refuses_without_the_data_partition() {
    let rig = rig(Some("tmpfs /storage tmpfs rw,nosuid,nodev 0 0\n"));
    let refused = "error:the data partition is not mounted";
    assert_eq!(rig.ask("1:factory-reset"), refused);
    assert!(!rig.exists(FLAG));
    assert!(rig.requests.borrow().is_empty());
    // Nothing mounted on /storage at all.
    rig.write("/proc/mounts", "/dev/root / erofs ro 0 0\n");
    assert_eq!(rig.ask("2:factory-reset"), refused);
}

#[test]
fn refuses_an_argument() {
    let rig = rig(None);
    assert_eq!(
        rig.ask("factory-reset:now"),
        "error:factory-reset takes no argument"
    );
    assert!(!rig.exists(FLAG));
    assert_eq!(
        rig.ask("factory-resets"),
        "parse:unknown request 'factory-resets'"
    );
}

#[test]
fn a_flag_left_at_start_is_reported() {
    let rig = Rig::of(make(), "{}");
    rig.write(FLAG, format!("{ORDER}\n"));
    rig.start();
    assert!(rig.logged("S00base did not erase the settings"));
    assert!(rig.exists(FLAG)); // S00base's to act on or drop
}
