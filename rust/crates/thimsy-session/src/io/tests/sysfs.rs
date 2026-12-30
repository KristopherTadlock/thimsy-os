// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The sysfs reads over a fake tree.

use std::os::unix::fs::symlink;

use thimsy_base::{atomic_file, path};

use crate::io::sysfs::{Sysfs, parse_int};
use crate::testing::{TempDir, text};

fn link(t: &TempDir, name: &str, target: impl AsRef<[u8]>) {
    let at = t.at(name);
    let folder = &at[..at.iter().rposition(|c| *c == b'/').expect("a folder")];
    atomic_file::make_dirs(folder, 0o755).expect("folders");
    symlink(path(target.as_ref()), path(&at)).expect("a link");
}

/// A disk the way sysfs shows it: /sys/devices/<parent>/block/<disk>/<parts>, class links, and the device's type file
/// when given.
fn add_disk(t: &TempDir, parent: &str, disk: &str, kind: &str, parts: &[(i32, &str)]) {
    let dir = format!("/sys/devices/{parent}/block/{disk}");
    t.write(&format!("{dir}/dev"), "179:0\n");
    t.write(&format!("{dir}/size"), "62333952\n");
    t.write(&format!("{dir}/ro"), "0\n");
    let uevent = format!("MAJOR=179\nMINOR=0\nDEVNAME={disk}\nDEVTYPE=disk\n");
    t.write(&format!("{dir}/uevent"), uevent);
    if !kind.is_empty() {
        t.write(&format!("/sys/devices/{parent}/type"), format!("{kind}\n"));
        link(t, &format!("{dir}/device"), "../..");
    }
    link(t, &format!("/sys/class/block/{disk}"), t.at(&dir));
    let p = if disk.ends_with(|c: char| c.is_ascii_digit()) {
        "p"
    } else {
        ""
    };
    for (n, part_name) in parts {
        let name = format!("{disk}{p}{n}");
        let at = format!("{dir}/{name}");
        t.write(&format!("{at}/dev"), format!("179:{n}\n"));
        t.write(&format!("{at}/partition"), format!("{n}\n"));
        t.write(&format!("{at}/start"), format!("{}\n", 2048 * n));
        t.write(&format!("{at}/size"), "2048000\n");
        t.write(&format!("{at}/ro"), "0\n");
        let uevent = format!(
            "DEVNAME={name}\nDEVTYPE=partition\nPARTN={n}\nPARTNAME={part_name}\nPARTUUID=1a2b3c4d-0{}\n",
            n % 10
        );
        t.write(&format!("{at}/uevent"), uevent);
        link(t, &format!("/sys/class/block/{name}"), t.at(&at));
    }
}

#[test]
fn block_devices_as_the_kernel_shows_them() {
    let t = TempDir::new();
    let emmc = "platform/fe2b0000.mmc/mmc_host/mmc0/mmc0:0001";
    add_disk(&t, emmc, "mmcblk0", "MMC", &[(1, "boot"), (17, "userdata")]);
    let sd = "platform/fe2c0000.mmc/mmc_host/mmc1/mmc1:aaaa";
    add_disk(&t, sd, "mmcblk1", "SD", &[(4, "data"), (5, "games")]);
    let usb = "platform/usb/1-1/1-1:1.0/host0/target0:0:0/0:0:0:0";
    add_disk(&t, usb, "sda", "", &[]);
    let s = Sysfs::new(t.path());
    assert_eq!(s.block_names().len(), 7);
    assert_eq!(text(s.disk_of(b"mmcblk1p5")), "mmcblk1");
    assert_eq!(text(s.disk_of(b"mmcblk1")), "mmcblk1");
    assert!(s.is_emmc(b"mmcblk0"));
    assert!(!s.is_emmc(b"mmcblk1"));
    assert_eq!(s.emmc_disks(), [b"mmcblk0"]);

    let dev = |name: &str| s.block_dev(name.as_bytes()).expect("a block device");
    let games = dev("mmcblk1p5");
    assert!(games.partition);
    assert_eq!(text(&games.disk), "mmcblk1");
    assert_eq!(games.partn, 5);
    assert_eq!(text(&games.part_name), "games");
    assert_eq!(text(&games.part_uuid), "1a2b3c4d-05");
    assert_eq!(games.size_bytes, 2_048_000 * 512);
    assert_eq!(games.start_sector, 2048 * 5);
    assert!(!games.emmc);
    assert_eq!(games.kind, "sd");
    assert!(dev("mmcblk0p17").emmc);
    assert!(dev("mmcblk1").disk_has_partitions);
    let stick = dev("sda");
    assert!(!stick.disk_has_partitions);
    assert_eq!(text(&stick.part_uuid), ""); // no such key
    assert_eq!(stick.kind, "usb");
    assert!(s.block_dev(b"nope").is_none());
}

/// The layout the shell tests use: no links, partitions inside the disk's class directory.
#[test]
fn partitions_nested_in_the_disk_directory() {
    let t = TempDir::new();
    t.write("/sys/class/block/mmcblk1/dev", "179:0\n");
    t.write("/sys/class/block/mmcblk1/mmcblk1p5/partition", "5\n");
    t.write("/sys/class/block/mmcblk1p5/partition", "5\n");
    let s = Sysfs::new(t.path());
    assert_eq!(text(s.disk_of(b"mmcblk1p5")), "mmcblk1");
}

#[test]
fn the_sector_size_is_one_that_disks_have() {
    let t = TempDir::new();
    let s = Sysfs::new(t.path());
    assert_eq!(s.logical_block_size(b"sda"), 512); // nothing said
    for (said, want) in [
        ("512", 512),
        ("1024", 1024),
        ("2048", 2048),
        ("4096", 4096),
        ("8192", 512),
        ("x", 512),
    ] {
        t.write("/sys/class/block/sda/queue/logical_block_size", said);
        assert_eq!(s.logical_block_size(b"sda"), want, "{said}");
    }
}

#[test]
fn files_and_backlight() {
    const FIRST: &str = "/sys/class/backlight/backlight";
    let t = TempDir::new();
    let brightness = format!("{FIRST}/brightness");
    t.write(&brightness, "120\n");
    t.write(&format!("{FIRST}/max_brightness"), "255\n");
    let s = Sysfs::new(t.path());
    assert_eq!(s.backlight().map(text).as_deref(), Some(FIRST));
    assert_eq!(s.backlights(), [FIRST.as_bytes()]);
    // A second panel's (the RG DS's "backlight1"): every one, by name.
    t.write("/sys/class/backlight/backlight1/brightness", "40\n");
    let all: Vec<_> = s.backlights().iter().map(text).collect();
    assert_eq!(all, [FIRST, "/sys/class/backlight/backlight1"]);
    assert_eq!(s.backlight().map(text).as_deref(), Some(FIRST));
    assert!(Sysfs::new(t.at("/none")).backlights().is_empty());
    assert_eq!(s.write(&brightness, "7"), Ok(()));
    assert_eq!(s.read_line(&brightness).as_deref(), Some(&b"7"[..]));
    assert!(s.write("/sys/nope/file", "1").is_err());
    assert_eq!(parse_int(b"-42"), Some(-42));
    assert_eq!(parse_int(b"4x"), None);
}
