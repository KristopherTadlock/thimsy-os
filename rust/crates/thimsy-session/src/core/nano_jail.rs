// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Nano's mount namespace (IMPLEMENTATION B.5, decision I40). Nano's screen-calibration code opens
//! /dev/block/by-name/baseparameter read-write on Android; on Linux neither Nano nor a game it starts may open the
//! eMMC. So Nano is started in its own mount namespace in which every node of an internal-storage disk (an mmcblk whose
//! device/type is MMC: the disk, its partitions, its boot0/boot1 hardware partitions and its rpmb) has /dev/null
//! bind-mounted read-only over it, and without CAP_MKNOD in its bounding set, so it can't make a new node for the same
//! device either. The namespace is a slave of the session's (the session makes "/" shared first), so drives the session
//! mounts later still appear in it.
//!
//! The same namespace hides whole directories from Nano ([`JAIL_DIRS`]): an empty read-only tmpfs is mounted over each,
//! since a /dev/null bind only goes over a file (over a directory it fails with ENOTDIR, which would stop Nano
//! starting). /sys/class/typec is one (OA-4 migration step 1, docs/linux/ARCHITECTURE-AUDIT.md defect 4): Android's
//! USB-C role flipper in Nano's shared code (NanoMenuMtp.cpp typecTick, NanoTypec.cpp) writes a port's port_type when a
//! PD port with DisplayPort alt mode and a non-PD partner is found, under a crash guard (ctl.restart nano-typec-guard)
//! that Linux refuses. With the directory empty it finds no port and writes nothing. It finds ports only through
//! /sys/class/typec (typec::kClass), so the class directory is enough. /sys/kernel/config is the other (mtp_plan.md
//! 4.2, W40-D8c): the USB gadget is the session's (modules/usb.rs), and a root Nano before OA-27 must not unbind or
//! rebuild it.
//!
//! [`plan_jail`] is pure; [`apply_jail`] runs in the child between fork and exec. The plan is made when Nano starts;
//! the session starts Nano again when eMMC nodes appear later, so a late eMMC is masked too.

use std::io;

use thimsy_base::show;
use thimsy_base::sys::{ENOENT, code, strerror};

use super::bytes::is_numbered;
use crate::io::sys;

/// Whether /dev/<name> belongs to the eMMC disk ("mmcblk0"): the disk itself, <disk>p<N>, <disk>boot<N> or <disk>rpmb.
pub fn is_node_of_disk(name: &[u8], disk: &[u8]) -> bool {
    let Some(rest) = name.strip_prefix(disk).filter(|_| !disk.is_empty()) else {
        return false;
    };
    rest.is_empty() || rest == b"rpmb" || is_numbered(rest, "p") || is_numbered(rest, "boot")
}

/// The /dev paths to mask, sorted. `dev_dir`: "/dev" (or a test root's), `dev_names`: the names in it, `emmc_disks`:
/// the disks whose device/type is MMC.
pub fn plan_jail(dev_dir: &[u8], dev_names: &[Vec<u8>], emmc_disks: &[Vec<u8>]) -> Vec<Vec<u8>> {
    let mut plan: Vec<_> = dev_names
        .iter()
        .filter(|name| emmc_disks.iter().any(|disk| is_node_of_disk(name, disk)))
        .map(|name| [dev_dir, b"/", name].concat())
        .collect();
    plan.sort();
    plan
}

/// The directories hidden from Nano on every start.
pub const JAIL_DIRS: [&str; 2] = ["/sys/class/typec", "/sys/kernel/config"];

/// The directories to hide in a Nano started now. Nano's namespace is a slave of the session's, so drives mounted later
/// (SD cards, USB drives) reach it only when the session made "/" shared (`root_shared`). When that failed and there is
/// no eMMC to mask (`emmc_masked` false), Nano is better off in the session's own namespace than blind to hot-plugged
/// volumes: none (the session says so in kmsg). Otherwise [`JAIL_DIRS`]: with an eMMC to mask the namespace is made
/// anyway.
pub fn jail_dirs_for(root_shared: bool, emmc_masked: bool) -> &'static [&'static str] {
    if root_shared || emmc_masked {
        &JAIL_DIRS
    } else {
        &[]
    }
}

/// The system calls that [`apply_jail`] makes, which a test can fake.
pub trait JailOps {
    /// unshare(CLONE_NEWNS)
    fn own_namespace(&self) -> io::Result<()>;
    /// mount(2); an empty source, filesystem or data is C's NULL.
    fn mount(
        &self,
        source: &str,
        target: &[u8],
        fs: &str,
        flags: u64,
        data: &str,
    ) -> io::Result<()>;
    /// Drops a capability from the bounding set.
    fn drop_capability(&self, capability: u32) -> io::Result<()>;
}

pub struct RealJailOps;

impl JailOps for RealJailOps {
    fn own_namespace(&self) -> io::Result<()> {
        sys::own_mount_namespace()
    }

    fn mount(
        &self,
        source: &str,
        target: &[u8],
        fs: &str,
        flags: u64,
        data: &str,
    ) -> io::Result<()> {
        sys::mount_at(source.as_bytes(), target, fs, flags, data)
    }

    fn drop_capability(&self, capability: u32) -> io::Result<()> {
        sys::drop_capability(capability)
    }
}

/// In the child: a new mount namespace, "/" made a recursive slave, /dev/null bound read-only over each path of `mask`,
/// an empty read-only tmpfs over each directory of `dirs`, CAP_MKNOD dropped from the bounding set. A path or directory
/// that does not exist (ENOENT) is skipped. With nothing to mask it does nothing. On an error the caller does not exec
/// Nano (fail closed).
pub fn apply_jail(ops: &dyn JailOps, mask: &[Vec<u8>], dirs: &[&str]) -> Result<(), String> {
    use sys::*;
    // An empty directory nothing can be created in: read-only, at most a few inodes and one page.
    const DIR_OPTIONS: &str = "size=4k,nr_inodes=4,mode=0555";
    const DIR_FLAGS: u64 = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC;

    if mask.is_empty() && dirs.is_empty() {
        return Ok(());
    }
    let done = |result: io::Result<()>, what: &str| {
        result.map_err(|e| format!("{what}: {}", strerror(code(&e))))
    };
    // False when there is nothing at the path.
    let over = |result: io::Result<()>, what: String| match result {
        Err(e) if code(&e) == ENOENT => Ok(false),
        result => done(result, &what).map(|()| true),
    };
    done(ops.own_namespace(), "unshare(CLONE_NEWNS)")?;
    let slave = ops.mount("", b"/", "", MS_REC | MS_SLAVE, "");
    done(slave, "making / a slave")?;
    for path in mask {
        let name = show(path);
        let bound = ops.mount("/dev/null", path, "", MS_BIND, "");
        // One that is not there is gone since the plan was made.
        if over(bound, format!("binding /dev/null over {name}"))? {
            let read_only = ops.mount("", path, "", MS_BIND | MS_REMOUNT | MS_RDONLY, "");
            done(read_only, &format!("making {name} read-only"))?;
        }
    }
    for dir in dirs {
        // One that is not there: no such class on this kernel or board.
        let hidden = ops.mount("tmpfs", dir.as_bytes(), "tmpfs", DIR_FLAGS, DIR_OPTIONS);
        over(hidden, format!("mounting an empty tmpfs over {dir}"))?;
    }
    done(ops.drop_capability(CAP_MKNOD), "dropping CAP_MKNOD")
}
