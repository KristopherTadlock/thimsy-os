// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

use std::cell::RefCell;
use std::io;

use thimsy_base::sys::{ENOENT, ENOTDIR, EPERM};

use crate::core::nano_jail::*;
use crate::io::sys::*;
use crate::testing::text;

fn names(names: &[&str]) -> Vec<Vec<u8>> {
    names.iter().map(|n| Vec::from(*n)).collect()
}

#[test]
fn nodes_of_a_disk() {
    let of = |name: &str, disk: &str| is_node_of_disk(name.as_bytes(), disk.as_bytes());
    for name in [
        "mmcblk0",
        "mmcblk0p1",
        "mmcblk0p12",
        "mmcblk0boot0",
        "mmcblk0boot1",
        "mmcblk0rpmb",
    ] {
        assert!(of(name, "mmcblk0"), "{name}");
    }
    for name in [
        "mmcblk1",
        "mmcblk1p1",
        "mmcblk01",
        "mmcblk0p",
        "mmcblk0bootx",
    ] {
        assert!(!of(name, "mmcblk0"), "{name}");
    }
    assert!(!of("mmcblk0", ""));
}

/// The ARC-D: eMMC mmcblk0 with Android's partitions, the boot card mmcblk1, a second card mmcblk2.
#[test]
fn masks_every_emmc_node_and_nothing_else() {
    let dev = names(&[
        "console",
        "null",
        "kmsg",
        "input",
        "mmcblk0",
        "mmcblk0boot0",
        "mmcblk0boot1",
        "mmcblk0p1",
        "mmcblk0p2",
        "mmcblk0p17",
        "mmcblk0rpmb",
        "mmcblk1",
        "mmcblk1p1",
        "mmcblk1p5",
        "mmcblk2",
        "mmcblk2p1",
        "sda",
        "sda1",
    ]);
    let plan = plan_jail(b"/dev", &dev, &names(&["mmcblk0"]));
    let want = [
        "/dev/mmcblk0",
        "/dev/mmcblk0boot0",
        "/dev/mmcblk0boot1",
        "/dev/mmcblk0p1",
        "/dev/mmcblk0p17",
        "/dev/mmcblk0p2",
        "/dev/mmcblk0rpmb",
    ];
    assert_eq!(plan, names(&want));
}

#[test]
fn no_emmc_no_masks() {
    let dev = names(&["mmcblk0", "mmcblk0p1", "vda", "vda1"]);
    assert!(plan_jail(b"/dev", &dev, &[]).is_empty());
    assert_eq!(apply_jail(&RealJailOps, &[], &[]), Ok(())); // nothing to mask: no namespace needed
}

#[test]
fn the_type_c_class_and_configfs_are_always_hidden() {
    assert_eq!(JAIL_DIRS, ["/sys/class/typec", "/sys/kernel/config"]);
}

/// What was asked of the kernel.
#[derive(Clone, Debug, PartialEq)]
enum Call {
    Namespace,
    Mount {
        source: String,
        target: String,
        fs: String,
        flags: u64,
        data: String,
    },
    DropCapability(u32),
}

/// Fake system calls: [`apply_jail`] mounts in order, and fails where it is told to.
#[derive(Default)]
struct Fake {
    calls: RefCell<Vec<Call>>,
    /// The error of the first mount over a target
    fail_mount: Option<(&'static str, i32)>,
    fail_namespace: Option<i32>,
}

impl Fake {
    fn failing_at(target: &'static str, code: i32) -> Self {
        Self {
            fail_mount: Some((target, code)),
            ..Self::default()
        }
    }

    fn ends_with_the_capability(&self) -> bool {
        self.calls.borrow().last() == Some(&Call::DropCapability(CAP_MKNOD))
    }
}

fn error(code: i32) -> io::Result<()> {
    Err(io::Error::from_raw_os_error(code))
}

impl JailOps for Fake {
    fn own_namespace(&self) -> io::Result<()> {
        self.calls.borrow_mut().push(Call::Namespace);
        self.fail_namespace.map_or(Ok(()), error)
    }

    fn mount(
        &self,
        source: &str,
        target: &[u8],
        fs: &str,
        flags: u64,
        data: &str,
    ) -> io::Result<()> {
        let target = text(target);
        let fails = self
            .fail_mount
            .filter(|(at, _)| *at == target && flags & MS_REMOUNT == 0);
        self.calls.borrow_mut().push(Call::Mount {
            source: source.into(),
            target,
            fs: fs.into(),
            flags,
            data: data.into(),
        });
        fails.map_or(Ok(()), |(_, code)| error(code))
    }

    fn drop_capability(&self, capability: u32) -> io::Result<()> {
        let call = Call::DropCapability(capability);
        self.calls.borrow_mut().push(call);
        Ok(())
    }
}

/// Even with no eMMC: a namespace of its own, / a slave, the two tmpfs, CAP_MKNOD dropped.
#[test]
fn directories_get_an_empty_read_only_tmpfs() {
    let fake = Fake::default();
    assert_eq!(apply_jail(&fake, &[], &JAIL_DIRS), Ok(()));
    let mount = |source: &str, target: &str, flags, data: &str| Call::Mount {
        source: source.into(),
        target: target.into(),
        fs: source.into(),
        flags,
        data: data.into(),
    };
    // No /dev/null bind, which would fail with ENOTDIR.
    let hidden = MS_RDONLY | MS_NOEXEC | MS_NOSUID | MS_NODEV;
    let options = "size=4k,nr_inodes=4,mode=0555";
    let want = [
        Call::Namespace,
        mount("", "/", MS_REC | MS_SLAVE, ""),
        mount("tmpfs", "/sys/class/typec", hidden, options),
        mount("tmpfs", "/sys/kernel/config", hidden, options), // the USB gadget is the session's
        Call::DropCapability(CAP_MKNOD),
    ];
    assert_eq!(*fake.calls.borrow(), want);
}

#[test]
fn files_are_bound_then_directories() {
    let fake = Fake::default();
    let mask = names(&["/dev/mmcblk0", "/dev/mmcblk0p1"]);
    assert_eq!(apply_jail(&fake, &mask, &["/sys/class/typec"]), Ok(()));
    let sequence: Vec<_> = fake
        .calls
        .borrow()
        .iter()
        .map(|call| match call {
            Call::Namespace => "unshare".into(),
            Call::Mount { source, target, .. } => format!("mount {source} {target}"),
            Call::DropCapability(_) => "dropcap".into(),
        })
        .collect();
    let want = [
        "unshare",
        "mount  /",
        "mount /dev/null /dev/mmcblk0",
        "mount  /dev/mmcblk0",
        "mount /dev/null /dev/mmcblk0p1",
        "mount  /dev/mmcblk0p1",
        "mount tmpfs /sys/class/typec",
        "dropcap",
    ];
    assert_eq!(sequence, want);
}

/// A kernel or board without a Type-C class: Nano still starts.
#[test]
fn a_missing_directory_is_skipped() {
    let fake = Fake::failing_at("/sys/class/typec", ENOENT);
    assert_eq!(apply_jail(&fake, &[], &JAIL_DIRS), Ok(()));
    assert!(fake.ends_with_the_capability());
}

#[test]
fn other_failures_fail_closed() {
    let fake = Fake::failing_at("/sys/class/typec", EPERM);
    let why = apply_jail(&fake, &[], &JAIL_DIRS).expect_err("a failure");
    assert!(why.contains("/sys/class/typec"), "{why}");
    assert!(!fake.ends_with_the_capability());

    let fake = Fake::failing_at("/dev/mmcblk0", ENOTDIR);
    let mask = names(&["/dev/mmcblk0"]);
    let why = apply_jail(&fake, &mask, &JAIL_DIRS).expect_err("a failure");
    assert!(why.contains("/dev/mmcblk0"), "{why}");

    let fake = Fake {
        fail_namespace: Some(EPERM),
        ..Fake::default()
    };
    let why = apply_jail(&fake, &[], &JAIL_DIRS).expect_err("a failure");
    assert!(why.contains("unshare"), "{why}");
}

#[test]
fn a_file_gone_since_the_plan_is_skipped() {
    let fake = Fake::failing_at("/dev/mmcblk0p1", ENOENT);
    assert_eq!(apply_jail(&fake, &names(&["/dev/mmcblk0p1"]), &[]), Ok(()));
    assert!(fake.ends_with_the_capability());
}

/// "/" not shared: a namespace of Nano's own would miss drives mounted later, so with no eMMC Nano keeps the session's
/// namespace (nothing hidden, no unshare); with an eMMC the namespace is made anyway.
#[test]
fn directories_are_hidden_only_when_later_mounts_still_reach_nano() {
    assert_eq!(jail_dirs_for(true, false), JAIL_DIRS);
    assert_eq!(jail_dirs_for(true, true), JAIL_DIRS);
    assert_eq!(jail_dirs_for(false, true), JAIL_DIRS);
    assert!(jail_dirs_for(false, false).is_empty());
    let fake = Fake::default();
    assert_eq!(apply_jail(&fake, &[], jail_dirs_for(false, false)), Ok(()));
    assert!(fake.calls.borrow().is_empty());
}
