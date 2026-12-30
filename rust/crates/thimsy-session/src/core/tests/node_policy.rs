// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use std::cell::{Cell, RefCell};
use std::collections::BTreeMap;
use std::fs;
use std::io;
use std::os::unix::fs::symlink;

use thimsy_base::path;
use thimsy_base::sys::{ENOENT, EPERM};

use crate::core::accounts::{Accounts, parse_ids};
use crate::core::node_policy::*;
use crate::testing::{TempDir, text};

fn accounts() -> Accounts {
    Accounts {
        users: parse_ids(b"root:x:0:0:root:/root:/bin/sh\nnano:x:1000:1000::/:/bin/false\n"),
        groups: parse_ids(
            b"root:x:0:\nvideo:x:44:nano\nrender:x:105:nano\ninput:x:104:nano\n\
              audio:x:29:nano\nuinput:x:990:\nnano:x:1000:\n",
        ),
    }
}

/// A file of the image's overlay, linux/board/common/rootfs-overlay/.
fn image_file(name: &str) -> Vec<u8> {
    let overlay = concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../../linux/board/common/rootfs-overlay/"
    );
    fs::read(format!("{overlay}{name}")).expect("a file of the image")
}

/// A fake /dev: what is there, and the calls made.
#[derive(Default)]
struct FakeDev {
    nodes: RefCell<BTreeMap<String, (Kind, Owner)>>,
    calls: RefCell<Vec<String>>,
    fail_chown: Cell<Option<i32>>,
}

impl FakeDev {
    fn add(&self, path: &str, kind: Kind, uid: u32, gid: u32, mode: u32) {
        let owner = Owner { uid, gid, mode };
        self.nodes.borrow_mut().insert(path.into(), (kind, owner));
    }
}

impl NodeOps for FakeDev {
    fn about(&self, path: &[u8]) -> io::Result<(Kind, Owner)> {
        let nodes = self.nodes.borrow();
        let node = nodes.get(&text(path)).copied();
        node.ok_or_else(|| io::Error::from_raw_os_error(ENOENT))
    }

    fn chown(&self, path: &[u8], uid: u32, gid: u32) -> io::Result<()> {
        if let Some(code) = self.fail_chown.get() {
            return Err(io::Error::from_raw_os_error(code));
        }
        let path = text(path);
        let call = format!("chown {path} {uid}:{gid}");
        self.calls.borrow_mut().push(call);
        let mut nodes = self.nodes.borrow_mut();
        let owner = &mut nodes.get_mut(&path).expect("a node").1;
        (owner.uid, owner.gid) = (uid, gid);
        Ok(())
    }

    fn chmod(&self, path: &[u8], mode: u32) -> io::Result<()> {
        let path = text(path);
        let call = format!("chmod {path} {mode:04o}");
        self.calls.borrow_mut().push(call);
        self.nodes
            .borrow_mut()
            .get_mut(&path)
            .expect("a node")
            .1
            .mode = mode;
        Ok(())
    }
}

fn to(uid: u32, gid: u32, mode: u32) -> Owner {
    Owner { uid, gid, mode }
}

fn rules(text: &str, source: &str) -> (Vec<NodeRule>, Vec<String>) {
    let mut notes = Vec::new();
    let rules = parse_node_rules(text.as_bytes(), source, &mut notes);
    (rules, notes)
}

#[test]
fn passwd_and_groups() {
    let a = accounts();
    assert_eq!(a.uid(b"nano"), Some(1000));
    assert_eq!(a.uid(b"0"), Some(0));
    assert_eq!(a.uid(b"games"), None);
    assert_eq!(a.gid(b"video"), Some(44));
    assert_eq!(a.gid(b"1000"), Some(1000));
    assert_eq!(a.gid(b"plugdev"), None);
    assert_eq!(a.gid(b""), None);
}

#[test]
fn parses_mdev_lines() {
    let (r, notes) = rules(
        "# comment\n\n\
         dri/card[0-9]+ root:video 0660\n\
         event[0-9]+\troot:input 660\n\
         @189,0 root:usb 0660\n\
         $MODALIAS=.* root:root 0660 @modprobe\n\
         -sd[a-z] root:disk 0660\n\
         null root:root 0666 >null2\n\
         foo root 0660\n\
         foo root:video 0999\n\
         foo root:video 4755\n\
         foo[ root:video 0660\n",
        "nano.conf",
    );
    assert_eq!(r.len(), 2);
    assert_eq!(text(&r[0].pattern), "dri/card[0-9]+");
    assert!(r[0].is_whole_path());
    assert_eq!(text(&r[0].user), "root");
    assert_eq!(text(&r[0].group), "video");
    assert_eq!(r[0].mode, 0o660);
    assert_eq!(r[0].at, "nano.conf:3");
    assert!(!r[1].is_whole_path());
    assert_eq!(r[1].mode, 0o660);
    assert_eq!(notes.len(), 8, "{notes:?}");
    assert!(notes[0].contains("nano.conf:5"));
}

#[test]
fn first_match_wins_and_paths_as_mdev_does() {
    let (r, _) = rules(
        "dri/card[0-9]+ root:video 0660\n\
         renderD[0-9]+ root:render 0660\n\
         event[0-9]+ root:input 0660\n\
         snd/.* root:audio 0660\n\
         uinput root:uinput 0660\n\
         .* root:nobody 0600\n",
        "t.conf",
    );
    let a = accounts();
    let gid = |name: &str| {
        let owner = plan_node(&r, name.as_bytes(), &a).expect("known names");
        owner.expect("a rule").gid
    };
    assert_eq!(plan_node(&r, b"dri/card0", &a), Ok(Some(to(0, 44, 0o660))));
    assert_eq!(gid("dri/renderD128"), 105); // no '/' in the pattern: the last part is matched
    assert_eq!(gid("input/event3"), 104);
    assert_eq!(gid("snd/pcmC0D0p"), 29);
    // A whole-path pattern does not match a node elsewhere, and the whole name must match.
    assert!(plan_node(&r, b"card0", &a).is_err());
    // Falls to ".*", whose group is unknown.
    let why = plan_node(&r, b"input/event3x", &a).expect_err("no such group");
    assert!(why.contains("t.conf:6: no group nobody"), "{why}");
}

/// /etc/mdev.d as the image ships it: Nano's groups (OA-27) and uinput for ports (OA-45).
#[test]
fn the_shipped_rules() {
    let mut notes = Vec::new();
    let mut r = Vec::new();
    for name in ["nano.conf", "video.conf"] {
        let text = image_file(&format!("etc/mdev.d/{name}"));
        r.extend(parse_node_rules(&text, name, &mut notes));
    }
    assert!(notes.is_empty(), "{notes:?}");
    let a = accounts();
    for (name, gid) in [
        ("dri/card0", 44),
        ("dri/card1", 44),
        ("dri/renderD128", 105),
        ("input/event0", 104),
        ("input/event12", 104),
        ("snd/controlC0", 29),
        ("snd/pcmC0D0p", 29),
        ("snd/timer", 29),
        ("uinput", 990),
        ("video0", 44),
        ("media0", 44),
        ("dma_heap/system", 44), // hakuX's guest memory (CU-HAKUX-LINUX-7)
    ] {
        // An event node is only read: a write to one is a press for every reader (ROOT-ORDERS-5).
        let mode = if name.starts_with("input/") {
            0o640
        } else {
            0o660
        };
        let want = Ok(Some(to(0, gid, mode)));
        assert_eq!(plan_node(&r, name.as_bytes(), &a), want, "{name}");
    }
    // Never a block device's name, and nothing else in /dev.
    for name in [
        "mmcblk0",
        "mmcblk0p1",
        "mmcblk1",
        "sda1",
        "loop0",
        "input/mice",
        "input/js0",
        "tty0",
        "fb0",
        "mem",
        "kmsg",
        "rtc0",
        "watchdog",
        "i2c-0",
        "dri/by-path",
        "dma_heap/reserved",
    ] {
        assert_eq!(plan_node(&r, name.as_bytes(), &a), Ok(None), "{name}");
    }
}

#[test]
fn apply_only_to_char_devices() {
    let dev = FakeDev::default();
    dev.add("/dev/dri/card0", Kind::CharDevice, 0, 0, 0o600);
    dev.add("/dev/mmcblk0", Kind::Other, 0, 0, 0o600); // a block device
    dev.add("/dev/input/event0", Kind::Other, 0, 0, 0o777); // a link
    dev.add("/dev/snd/timer", Kind::CharDevice, 0, 29, 0o660);
    let set = |name: &str, gid| {
        let path = format!("/dev/{name}");
        set_owner(&dev, path.as_bytes(), Kind::CharDevice, to(0, gid, 0o660))
    };
    assert_eq!(set("dri/card0", 44), Ok(NodeResult::Set));
    assert_eq!(set("mmcblk0", 44), Ok(NodeResult::WrongKind));
    assert_eq!(set("input/event0", 104), Ok(NodeResult::WrongKind));
    assert_eq!(set("snd/timer", 29), Ok(NodeResult::Unchanged));
    assert_eq!(set("dri/card9", 44), Ok(NodeResult::NotThere));
    let want = ["chown /dev/dri/card0 0:44", "chmod /dev/dri/card0 0660"];
    assert_eq!(*dev.calls.borrow(), want);
    // Applied again: nothing to do.
    assert_eq!(set("dri/card0", 44), Ok(NodeResult::Unchanged));
    dev.fail_chown.set(Some(EPERM));
    dev.add("/dev/dri/card1", Kind::CharDevice, 0, 0, 0o600);
    let why = set("dri/card1", 44).expect_err("a refusal");
    assert!(why.contains("chown /dev/dri/card1"), "{why}");
}

#[test]
fn apply_file_only_to_regular_files() {
    const BRIGHTNESS: &str = "/sys/class/backlight/bl/brightness";
    let dev = FakeDev::default();
    dev.add(BRIGHTNESS, Kind::File, 0, 0, 0o644);
    dev.add("/sys/class/backlight/bl", Kind::Other, 0, 0, 0o777); // a link
    let set = |path: &str| set_owner(&dev, path.as_bytes(), Kind::File, to(0, 1000, 0o664));
    assert_eq!(set(BRIGHTNESS), Ok(NodeResult::Set));
    assert_eq!(set("/sys/class/backlight/bl"), Ok(NodeResult::WrongKind));
    let want = [
        "chown /sys/class/backlight/bl/brightness 0:1000",
        "chmod /sys/class/backlight/bl/brightness 0664",
    ];
    assert_eq!(*dev.calls.borrow(), want);
}

#[test]
fn apply_dir_only_to_directories() {
    let dev = FakeDev::default();
    dev.add("/run/thimsy", Kind::Folder, 0, 0, 0o755);
    dev.add("/run/thimsy/props", Kind::Folder, 0, 1000, 0o2770);
    dev.add("/run/x", Kind::Other, 0, 0, 0o777); // a link
    let set = |path: &str, mode| {
        let want = to(0, 1000, mode);
        set_owner(&dev, path.as_bytes(), Kind::Folder, want)
    };
    assert_eq!(set("/run/thimsy", 0o1775), Ok(NodeResult::Set));
    assert_eq!(set("/run/thimsy/props", 0o2770), Ok(NodeResult::Unchanged));
    assert_eq!(set("/run/x", 0o1775), Ok(NodeResult::WrongKind));
    let want = ["chown /run/thimsy 0:1000", "chmod /run/thimsy 1775"];
    assert_eq!(*dev.calls.borrow(), want);
}

/// What the real calls say of a file, a folder, a link, a device and a FIFO, and that a mode is set in place.
#[test]
fn the_real_calls_tell_the_kinds_apart() {
    let d = TempDir::new();
    d.write("/file", "");
    symlink("file", path(&d.at("/link"))).expect("a link");
    let kind = |name: &[u8]| RealNodeOps.about(name).map(|(kind, _)| kind).ok();
    assert_eq!(kind(&d.at("/file")), Some(Kind::File));
    assert_eq!(kind(d.path()), Some(Kind::Folder));
    assert_eq!(kind(&d.at("/link")), Some(Kind::Other));
    assert_eq!(kind(b"/dev/null"), Some(Kind::CharDevice));
    assert_eq!(kind(&d.at("/none")), None);
    let (_, now) = RealNodeOps.about(&d.at("/file")).expect("a file");
    let want = Owner { mode: 0o640, ..now };
    let set = || set_owner(&RealNodeOps, &d.at("/file"), Kind::File, want);
    assert_eq!(set(), Ok(NodeResult::Set));
    assert_eq!(set(), Ok(NodeResult::Unchanged));
}

#[test]
fn walks_dev_one_level_down() {
    let d = TempDir::new();
    for file in [
        "/null",
        "/dri/card0",
        "/dri/renderD128",
        "/input/event0",
        "/dri/by-path/x",
    ] {
        d.write(file, "");
    }
    symlink("dri", path(&d.at("/link"))).expect("a link");
    symlink("card0", path(&d.at("/dri/card-link"))).expect("a link");
    let nodes: Vec<_> = list_dev_nodes(d.path()).iter().map(text).collect();
    assert_eq!(
        nodes,
        ["dri/card0", "dri/renderD128", "input/event0", "null"]
    );
    assert!(list_dev_nodes(&d.at("/none")).is_empty());
}

#[test]
fn loads_conf_files_in_order() {
    let d = TempDir::new();
    d.write("/b.conf", "card[0-9]+ root:render 0660\n");
    d.write("/a.conf", "card[0-9]+ root:video 0660\n");
    d.write("/c.txt", "card[0-9]+ root:input 0660\n");
    let mut notes = Vec::new();
    let r = load_node_rules(d.path(), &mut notes);
    assert_eq!(r.len(), 2);
    assert_eq!(text(&r[0].group), "video");
    assert_eq!(r[0].at, "a.conf:1");
    assert!(load_node_rules(&d.at("/none"), &mut notes).is_empty());
    assert!(notes.is_empty(), "{notes:?}");
}

#[test]
fn subsystems_cover_the_rules() {
    for want in ["drm", "input", "sound", "video4linux", "media", "misc"] {
        assert!(NODE_SUBSYSTEMS.contains(&want), "{want}");
    }
    assert!(!NODE_SUBSYSTEMS.contains(&"block"));
}
