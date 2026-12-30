// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use std::os::unix::fs::symlink;
use std::path::Path;
use std::process::Command;

use super::World;
use crate::disk::partition_name;
use crate::root::{is_own_file, is_own_folder};

const PERSIST: &str = "/storage/.config/thimsy/persist.props";
const BOOT_LOG: &str = "/run/thimsy/log/boot.log";

#[test]
fn a_device_has_no_prefix_and_its_own_tools() {
    let root = crate::Root::default();
    assert_eq!(root.path("/proc/uptime"), Path::new("/proc/uptime"));
    assert_eq!(
        root.config("/ssh"),
        Path::new("/storage/.config/thimsy/ssh")
    );
    assert_eq!(root.tool("sfdisk"), Path::new("sfdisk"));
}

#[test]
fn a_tool_is_the_tests_only_where_it_can_run() {
    let world = World::new("tools");
    world.tool("sync", "exit 0");
    std::fs::write(world.tools().join("mount"), "no program").unwrap();
    std::fs::create_dir(world.tools().join("dd")).unwrap();
    let root = world.root();
    assert_eq!(root.tool("sync"), world.tools().join("sync"));
    for name in ["mount", "dd", "partx"] {
        assert_eq!(root.tool(name), Path::new(name));
    }
}

#[test]
fn log_lines_have_the_time_and_the_tag() {
    let world = World::new("log");
    let root = world.root();
    root.log("D50ssh", "before the folder is there");
    root.mark("early");
    assert!(!world.path("/run/thimsy").exists());
    world.folder("/run/thimsy/log");
    world.folder("/run/thimsy/boot");
    world.folder("/dev");
    root.log("D50ssh", "no clock yet");
    world.write("/proc/uptime", "12.34 99.00\n");
    root.warn("D50ssh", "SSH is off");
    root.mark("ssh");
    assert_eq!(
        world.read(BOOT_LOG),
        "0 D50ssh: no clock yet\n12.34 D50ssh: SSH is off\n"
    );
    assert_eq!(world.read("/dev/kmsg"), "thimsy: D50ssh: SSH is off\n");
    assert_eq!(world.read("/run/thimsy/boot/ssh"), "12.34\n");
}

#[test]
fn a_log_that_is_a_link_or_a_fifo_is_left_alone() {
    let world = World::new("planted-log");
    world.folder("/run/thimsy/log");
    world.write("/victim", "keep");
    symlink(world.path("/victim"), world.path(BOOT_LOG)).unwrap();
    world.folder("/dev");
    let made = Command::new("mkfifo").arg(world.path("/dev/kmsg")).status();
    assert!(made.unwrap().success());
    world.root().warn("TAG", "text"); // and does not wait for a reader
    assert_eq!(world.read("/victim"), "keep");
}

#[test]
fn a_persist_value_is_read_as_it_stands() {
    let world = World::new("persist");
    let read = |text: &[u8], key: &str| {
        world.write(PERSIST, text);
        world.root().persist(key)
    };
    assert_eq!(world.root().persist("a"), None);
    let text = b"a=1\nab=2\na=3\n =4\nb\nc=x=y=\nd= 5 \ne=\\n\nf=\nlast=6";
    for (key, want) in [
        ("a", Some(&b"3"[..])),
        ("ab", Some(b"2")),
        ("b", Some(b"")),
        ("c", Some(b"x=y=")),
        ("d", Some(b" 5 ")),
        ("e", Some(b"\\n")),
        ("f", Some(b"")),
        ("last", Some(b"6")),
        ("g", None),
    ] {
        assert_eq!(read(text, key).as_deref(), want, "{key}");
    }
    // What is no "1" for one reader must not be one for another.
    assert_eq!(read(b"a=\x001\n", "a").as_deref(), Some(&b"\x001"[..]));
    let mut large = b"a=1\n".to_vec();
    large.resize(1 << 20, b'\n');
    assert_eq!(read(&large, "a").as_deref(), Some(&b"1"[..]));
    large.push(b'\n');
    assert_eq!(read(&large, "a"), None);
}

#[test]
fn a_persist_file_that_nano_replaced_is_none() {
    let world = World::new("planted-persist");
    world.write("/elsewhere", "a=1\n");
    world.folder("/storage/.config/thimsy");
    let file = world.path(PERSIST);
    symlink(world.path("/elsewhere"), &file).unwrap();
    assert_eq!(world.root().persist("a"), None);
    std::fs::remove_file(&file).unwrap();
    assert!(
        Command::new("mkfifo")
            .arg(&file)
            .status()
            .unwrap()
            .success()
    );
    assert_eq!(world.root().persist("a"), None);
    std::fs::remove_file(&file).unwrap();
    std::fs::create_dir(&file).unwrap();
    assert_eq!(world.root().persist("a"), None);
}

#[test]
fn a_cut_build_props_is_no_development_image() {
    let world = World::new("build");
    for (text, dev) in [
        ("ro.thimsy.build.type=dev\n", true),
        ("ro.thimsy.build.type=dev", false), // no end: the line may go on
        ("ro.thimsy.build.type=developer\n", false),
        ("ro.thimsy.build.type=dev\r\n", false),
        (
            "ro.thimsy.build.type=dev\nro.thimsy.build.type=release\n",
            false,
        ),
        ("xro.thimsy.build.type=dev\n", false),
        ("", false),
    ] {
        world.write("/usr/share/thimsy/build.props", text);
        assert_eq!(world.root().is_dev(), dev, "{text:?}");
    }
    std::fs::remove_file(world.path("/usr/share/thimsy/build.props")).unwrap();
    assert!(!world.root().is_dev());
}

#[test]
fn a_read_only_key_is_its_files_first_line() {
    let world = World::new("ro");
    let folder = "/run/thimsy/props/ro";
    for (text, want) in [
        ("rk3566\n", Some("rk3566")),
        ("rk3566", Some("rk3566")),
        ("", None),
        ("\nx\n", None),
    ] {
        world.write(&format!("{folder}/ro.thimsy.family"), text);
        let read = world.root().read_only("ro.thimsy.family");
        assert_eq!(read.as_deref(), want.map(str::as_bytes), "{text:?}");
    }
    assert_eq!(world.root().read_only("ro.none"), None);
}

#[test]
fn own_names_are_no_links() {
    let world = World::new("own");
    world.write("/file", "");
    world.folder("/folder");
    symlink(world.path("/file"), world.path("/file-link")).unwrap();
    symlink(world.path("/folder"), world.path("/folder-link")).unwrap();
    assert!(is_own_file(&world.path("/file")));
    assert!(is_own_folder(&world.path("/folder")));
    for name in ["/folder", "/file-link", "/none"] {
        assert!(!is_own_file(&world.path(name)), "{name}");
    }
    for name in ["/file", "/folder-link", "/none"] {
        assert!(!is_own_folder(&world.path(name)), "{name}");
    }
    if thimsy_base::sys::effective_ids().0 == 0 {
        std::os::unix::fs::chown(world.path("/file"), Some(1000), Some(1000)).unwrap();
        assert!(!is_own_file(&world.path("/file")));
    }
}

/// A card with a root and a data partition, and what the kernel says of them.
fn card(world: &World, disk: &str, major: u32, guid: &str) {
    let folder = format!("/sys/class/block/{disk}");
    world.write(&format!("{folder}/dev"), format!("{major}:0\n"));
    for number in [3, 4] {
        let name = partition_name(disk, number);
        world.folder(&format!("{folder}/{name}"));
        let part = format!("/sys/class/block/{name}");
        world.write(&format!("{part}/dev"), format!("{major}:{number}\n"));
        world.write(&format!("{part}/partition"), format!("{number}\n"));
        world.write(
            &format!("{part}/uevent"),
            format!("DEVNAME={name}\nPARTUUID={guid}-{number}\n"),
        );
    }
}

#[test]
fn the_boot_disk_is_the_mounted_roots() {
    let world = World::new("boot-disk");
    card(&world, "mmcblk1", 179, "aa");
    card(&world, "sda", 8, "bb");
    let disk = || world.root().boot_disk();
    assert_eq!(disk(), None);
    for (line, want) in [
        ("quiet root=PARTUUID=BB-3 ro", Some("sda")),
        (
            "root=/dev/sda3 root=PARTUUID=aa-4/PARTNROFF=1",
            Some("mmcblk1"),
        ),
        ("root=/dev/mmcblk1p3", Some("mmcblk1")),
        ("root=/dev/sda", Some("sda")),
        ("root=/dev/sdb3", None),
        ("root=/dev/sda/sda3", None),
        ("root=/dev/..", None),
        ("root=/dev/", None),
        ("root=PARTUUID=", None),
        ("root=LABEL=root", None),
        ("noroot=/dev/sda3", None),
    ] {
        world.write("/proc/cmdline", format!("{line}\n"));
        assert_eq!(disk().as_deref(), want, "{line}");
    }
    // The mounted root wins over the command line, the last one on / over those before it.
    let mounts = "20 1 179:3 / / ro - erofs /dev/root ro\n21 20 0:5 / /dev rw - devtmpfs dev rw\n";
    world.write("/proc/cmdline", "root=/dev/sda3\n");
    world.write("/proc/self/mountinfo", mounts);
    assert_eq!(disk().as_deref(), Some("mmcblk1"));
    world.write(
        "/proc/self/mountinfo",
        format!("{mounts}22 1 0:40 / / rw - overlay o rw\n"),
    );
    assert_eq!(disk().as_deref(), Some("sda"));
}

#[test]
fn two_cards_with_one_guid_are_not_guessed_between() {
    let world = World::new("clones");
    card(&world, "mmcblk1", 179, "aa");
    card(&world, "mmcblk2", 180, "aa");
    world.folder("/run/thimsy/log");
    world.write("/proc/cmdline", "root=PARTUUID=AA-3\n");
    assert_eq!(world.root().boot_disk(), None);
    assert_eq!(
        world.read(BOOT_LOG),
        "0 boot-disk: root=PARTUUID=aa-3 is on 2 partitions; not guessing\n"
    );
}

#[test]
fn the_saved_boot_disk_must_be_roots_own_file() {
    let world = World::new("saved");
    card(&world, "mmcblk1", 179, "aa");
    world.write("/proc/cmdline", "root=/dev/mmcblk1p3\n");
    let saved = "/run/thimsy/bootdisk";
    let disk = || world.root().boot_disk();
    for (text, want) in [
        ("BOOT_DISK=sdb\nROOT_PART=sdb3\n", "sdb"),
        ("BOOT_DISK=\n", "mmcblk1"),
        ("BOOT_DISK=../sdb\n", "mmcblk1"),
        ("BOOT_DISK=sdb", "mmcblk1"),
    ] {
        world.write(saved, text);
        assert_eq!(disk().as_deref(), Some(want), "{text:?}");
    }
    std::fs::rename(world.path(saved), world.path("/elsewhere")).unwrap();
    world.write("/elsewhere", "BOOT_DISK=sdb\n");
    symlink(world.path("/elsewhere"), world.path(saved)).unwrap();
    assert_eq!(disk().as_deref(), Some("mmcblk1"));
}

#[test]
fn internal_storage_says_mmc() {
    let world = World::new("emmc");
    for (kind, want) in [("MMC\n", true), ("SD\n", false), ("MMCX\n", false)] {
        world.write("/sys/class/block/mmcblk0/device/type", kind);
        assert_eq!(world.root().is_emmc("mmcblk0"), want);
    }
    assert!(!world.root().is_emmc("sda"));
}
