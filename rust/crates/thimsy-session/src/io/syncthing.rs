// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The Syncthing daemon's mount namespace (modules/syncthing.rs), made in the child before its exec, as root: the pack
//! mounted in it, its views of what it syncs (io/launch_views.rs), and out of its sight or read-only what it must not
//! reach. An error is "<step>: <why>"; the child then ends without the exec.

use std::fs::{self, DirBuilder, File, OpenOptions};
use std::io;
use std::os::fd::AsRawFd;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::{DirBuilderExt, OpenOptionsExt};

use thimsy_base::sys::{EEXIST, O_PATH, code, strerror};
use thimsy_base::{path as as_path, show};

use super::launch_views::{PreparedViews, RealViewSys, apply_launch_views};
use super::loop_device::attach_loop;
use super::sys::{
    MS_BIND, MS_NODEV, MS_NOEXEC, MS_NOSUID, MS_RDONLY, MS_REC, MS_REMOUNT, MS_SLAVE, mount_at,
    own_mount_namespace,
};
use crate::core::bytes::parent;
use crate::core::launch_views::LAUNCH_TMP_ROOT;

/// The folders of the system's programs, empty in the daemon's namespace. The libraries are not here: the daemon's own
/// program uses them.
const PROGRAM_FOLDERS: [&str; 5] = ["/bin", "/sbin", "/usr/bin", "/usr/sbin", "/usr/libexec"];

const COVER: &[u8] = b"thimsy-syncthing";
const COVER_FLAGS: u64 = MS_NOSUID | MS_NODEV | MS_NOEXEC;
const COVER_OPTIONS: &str = "mode=0755,size=64k";

fn failed(what: String) -> impl Fn(io::Error) -> String {
    move |e| format!("{what}: {}", strerror(code(&e)))
}

fn there_is_fine(result: io::Result<()>) -> io::Result<()> {
    result.or_else(|e| if code(&e) == EEXIST { Ok(()) } else { Err(e) })
}

/// A folder and those it is in. Any name that is there already is left as it is, a file too: what comes next then fails
/// on it.
pub fn make_folders(path: &[u8], mode: u32) -> io::Result<()> {
    let ends = (1..=path.len()).filter(|end| path.get(*end).is_none_or(|c| *c == b'/'));
    let mut builder = DirBuilder::new();
    builder.mode(mode);
    for end in ends {
        there_is_fine(builder.create(as_path(&path[..end])))?;
    }
    Ok(())
}

/// The pack's EROFS image on a free loop device (read-only), mounted read-only. The device is freed when the mount goes
/// with the namespace.
fn mount_pack(image: &str, target: &str) -> Result<(), String> {
    let pack = attach_loop(image.as_bytes(), true)?;
    let flags = MS_RDONLY | MS_NODEV | MS_NOSUID;
    let node = &pack.node;
    mount_at(node.as_bytes(), target.as_bytes(), "erofs", flags, "")
        .map_err(failed(format!("mount {image} ({node}) at {target}")))
}

/// Binds an open file or folder at a path, over an empty one of its kind that is made there first.
fn bind_open(from: &File, folder: bool, to: &[u8]) -> io::Result<()> {
    make_folders(parent(to), 0o755)?;
    if folder {
        there_is_fine(DirBuilder::new().mode(0o755).create(as_path(to)))?;
    } else {
        let mut options = OpenOptions::new();
        options.write(true).create(true).truncate(false).mode(0o644);
        options.open(as_path(to))?;
    }
    let from = format!("/proc/self/fd/{}", from.as_raw_fd());
    mount_at(from.as_bytes(), to, "", MS_BIND | MS_REC, "")
}

/// Covers a folder with an empty tmpfs that shows only `keep` (paths in the folder; those that do not exist are
/// skipped), then makes the tmpfs read-only. The kept paths keep their own mounts' flags (a bound folder stays
/// writable).
fn cover_keeping(dir: &str, keep: &[&[u8]]) -> Result<(), String> {
    // Opened, following links, before the cover, and bound back after it.
    let open = |path: &&'_ [u8]| {
        let mut options = OpenOptions::new();
        let file = options.read(true).custom_flags(O_PATH).open(as_path(path));
        let file = file.ok()?;
        let folder = file.metadata().ok()?.is_dir();
        Some((path.to_vec(), file, folder))
    };
    let kept: Vec<_> = keep.iter().filter_map(open).collect();
    let cover = |flags| {
        mount_at(
            COVER,
            dir.as_bytes(),
            "tmpfs",
            COVER_FLAGS | flags,
            COVER_OPTIONS,
        )
    };
    cover(0).map_err(failed(format!("tmpfs over {dir}")))?;
    for (path, file, folder) in &kept {
        bind_open(file, *folder, path)
            .map_err(failed(format!("keep {} under {dir}", show(path))))?;
    }
    drop(kept);
    cover(MS_REMOUNT | MS_RDONLY).map_err(failed(format!("read-only {dir}")))
}

/// The folder's (or file's) own mount, bound over itself read-only. The bind is not recursive, so what is mounted below
/// it is hidden (for /sys: configfs, the cgroup tree, debugfs). The remount sets the bind's flags outright, so it
/// states nosuid, nodev and noexec too (none of these places holds a program the daemon runs).
fn read_only_bind(dir: &str) -> Result<(), String> {
    if fs::metadata(dir).is_err() {
        return Ok(()); // not there: nothing to protect
    }
    let at = dir.as_bytes();
    mount_at(at, at, "", MS_BIND, "").map_err(failed(format!("bind {dir}")))?;
    let flags = MS_REMOUNT | MS_BIND | MS_RDONLY | COVER_FLAGS;
    mount_at(b"", at, "", flags, "").map_err(failed(format!("read-only {dir}")))
}

/// What of the daemon's stays in sight.
pub struct Sandbox<'a> {
    /// The pack's file, and where it is mounted in /run/thimsy
    pub pack: &'a str,
    pub pack_mount: &'a str,
    /// Its home in /storage/.config
    pub home: &'a str,
}

impl Sandbox<'_> {
    /// A mount namespace that is a slave of the session's: the pack mounted, the views in place, /storage/.config
    /// showing only the home (and the time zone link's file), /run/thimsy only the pack (and resolv.conf if it lives
    /// there), /storage/thimsy read-only, no program of the system's. /dev shows only the few nodes a Go program needs,
    /// /sys is read-only without what is mounted under it, and /proc's kernel controls are read-only (the paths a
    /// container runtime makes read-only).
    pub fn enter(&self, views: &PreparedViews) -> Result<(), String> {
        own_mount_namespace().map_err(failed("unshare".into()))?;
        mount_at(b"", b"/", "", MS_REC | MS_SLAVE, "").map_err(failed("make / a slave".into()))?;
        mount_pack(self.pack, self.pack_mount)?;
        apply_launch_views(&RealViewSys, views, true)?;
        let zone = b"/storage/.config/thimsy/localtime";
        cover_keeping("/storage/.config", &[self.home.as_bytes(), zone])?;
        // So that a cover of /run/thimsy keeps name lookups working
        let lookups = fs::canonicalize("/etc/resolv.conf")
            .ok()
            .filter(|file| file.starts_with("/run/thimsy/"));
        let lookups = lookups.as_ref().map(|file| file.as_os_str().as_bytes());
        let in_run: Vec<_> = [self.pack_mount.as_bytes()]
            .into_iter()
            .chain(lookups)
            .collect();
        cover_keeping("/run/thimsy", &in_run)?;
        read_only_bind("/storage/thimsy")?;
        // The launches' /tmp folders: nothing the daemon may write is left that a program could run from.
        read_only_bind(LAUNCH_TMP_ROOT)?;
        for dir in PROGRAM_FOLDERS {
            if fs::metadata(dir).is_ok() {
                cover_keeping(dir, &[])?;
            }
        }
        // The pack is mounted by now, so the loop device is no longer needed. The kept nodes are binds of /dev's own,
        // with its mount's flags, so they work under the nodev tmpfs; the disks, /dev/loop-control and the rest are
        // gone.
        let nodes = ["null", "zero", "full", "random", "urandom"].map(|n| format!("/dev/{n}"));
        cover_keeping("/dev", &nodes.each_ref().map(|node| node.as_bytes()))?;
        read_only_bind("/sys")?;
        for controls in ["/proc/sys", "/proc/sysrq-trigger", "/proc/irq", "/proc/bus"] {
            read_only_bind(controls)?;
        }
        Ok(())
    }
}
