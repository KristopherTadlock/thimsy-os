// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What a launched game or app sees of the files (ROOT-ORDERS-2; linux/docs/session.md, "Launches").
//!
//! Games run as `game` and apps as `app` (core/accounts.rs), while everything Nano, the scraper, MTP and Syncthing
//! write is nano's. Neither side should have to care: a save the game writes must be Nano's to back up, and a ROM the
//! user copied over USB must be the game's to rename. So the owners on the disk do not change, and each launch gets, in
//! its own mount namespace, a view of the shared folders in which nano's files are its own (an idmapped mount: uid 1000
//! on the disk is the launch's uid in the view, and what the launch makes is stored as 1000).
//!
//! Only the folders listed here are writable. Everything else of /storage keeps its owner and its mode for the launch:
//! read where others may read. The config folder, which holds the settings, the passwords and the emulator definitions
//! root acts on, is covered.
//!
//! This file is the plan; io/launch_views.rs carries it out.

use std::collections::BTreeMap;

use thimsy_base::users::{GID_LIBRARY, GID_NANO, GID_SYNCTHING, UID_APP, UID_SYNCTHING};

use super::accounts::launch_identity;
use super::bytes::contains;
use super::volume_policy::{MountInfo, has_mount_option};

pub const STORAGE_DIR: &str = "/storage";
/// Nano's config folder (S00base's THIMSY_CONFIG), covered in every launch
pub const CONFIG_FOLDER: &str = "/storage/.config/thimsy";
pub const USER_EMULATOR_FOLDER: &str = "/storage/.config/thimsy/emulators";
/// The caches of Nano and its helpers, which every launch sees read-only
pub const NANO_CACHE_FOLDER: &str = "/storage/.cache/thimsy";
pub const SYNCTHING_HOME: &str = "/storage/.config/thimsy/syncthing";
pub const INTERNAL_STORAGE: &str = "/storage/emulated/0";
/// The launch users' own /tmp folders: this and the uid, bound over /tmp. One for each user, not for each launch: a
/// kept game and a switch go on sharing it.
pub const LAUNCH_TMP_ROOT: &str = "/run/thimsy-tmp";
/// The bus's machine id, which dbus-run-session (the browser's start) reads
pub const BUS_ID_FOLDER: &str = "/tmp/dbus";
pub const ZONE_INFO: &str = "/usr/share/zoneinfo/";
pub const ZONE_UTC: &str = "/usr/share/zoneinfo/Etc/UTC";

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum ViewAccess {
    /// nano's files are the launch's own.
    #[default]
    ReadWrite,
    /// The same, and nothing can be changed.
    ReadOnly,
    /// An empty read-only folder in its place
    Hidden,
}

impl ViewAccess {
    pub fn name(self) -> &'static str {
        match self {
            Self::ReadWrite => "read-write",
            Self::ReadOnly => "read-only",
            Self::Hidden => "hidden",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct LaunchView {
    pub path: &'static str,
    pub access: ViewAccess,
    /// When the folder is missing it is made, nano's, with this mode.
    pub make_mode: u32,
}

impl LaunchView {
    const fn shared(path: &'static str) -> Self {
        Self::new(path, ViewAccess::ReadWrite, 0o755)
    }

    const fn new(path: &'static str, access: ViewAccess, make_mode: u32) -> Self {
        Self {
            path,
            access,
            make_mode,
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct LaunchViewPlan {
    pub uid: u32,
    pub gid: u32,
    /// In the order they are mounted: a parent before its children
    pub views: Vec<LaunchView>,
    /// The launch's own user definition, whose folder it may use
    pub emulator_id: Option<Vec<u8>>,
    /// That definition's own settings folder ([`user_emulator_home`])
    pub emulator_home: Option<Vec<u8>>,
    /// A folder directly in [`CONFIG_FOLDER`] that the cover shows
    pub home: Option<&'static str>,
    /// No program runs from any view.
    pub noexec: bool,
    /// What of the system's is on the drives is hidden (io/drive_covers.rs).
    pub cover_system: bool,
}

/// The standalone emulators' and RetroArch's config folders (S00base's first_boot_tree makes the same ones;
/// linux/tests/test_launch_views.py compares the two).
pub const EMULATOR_CONFIG_FOLDERS: [&str; 7] = [
    "/storage/.config/retroarch",
    "/storage/.config/ppsspp",
    "/storage/.config/scummvm",
    "/storage/.config/flycast",
    "/storage/.config/mupen64plus",
    "/storage/.config/yabasanshiro2",
    "/storage/.config/seedlessds",
];

/// HOME and the cache folder of Nano and what runs as Nano: the overlay, the rescue, the scraper, the shader compiler.
/// Init gives the session HOME=/, which is read-only: Mesa kept no shader cache and Nano looked for RetroArch's files
/// in //.config. The caches are not in ~/.cache itself, which a game can write: Mesa loads what it finds there, and a
/// game must not choose what Nano loads. `root`: the test root, empty on a device.
pub fn nano_home_environment(root: &[u8]) -> [Vec<u8>; 2] {
    [
        [b"HOME=", root, STORAGE_DIR.as_bytes()].concat(),
        [b"XDG_CACHE_HOME=", root, NANO_CACHE_FOLDER.as_bytes()].concat(),
    ]
}

/// The plan for a launch of this kind. `user_definition`: the definition is the user's own (from
/// [`USER_EMULATOR_FOLDER`]), so its program folder there is opened to it. None for an unknown kind.
pub fn plan_launch_views(
    kind: &[u8],
    definition: &[u8],
    user_definition: bool,
) -> Option<LaunchViewPlan> {
    use ViewAccess::{Hidden, ReadOnly};
    let (uid, gid) = launch_identity(kind)?;
    let mut views = EMULATOR_CONFIG_FOLDERS.map(LaunchView::shared).to_vec();
    views.extend([
        LaunchView::shared("/storage/.local"),
        // Its own mount as well, so nobody can rename it: a folder that is a mount point stays where it is. Renamed, it
        // would take the browser's folder out from under the cover the next launch puts there.
        LaunchView::shared("/storage/.local/share"),
        // The browser's sign-ins
        LaunchView::new("/storage/.local/share/cog", Hidden, 0o700),
        LaunchView::shared("/storage/.cache"),
        LaunchView::new("/storage/.cache/cog", Hidden, 0o700),
        // The compiled shaders and Mesa's cache of Nano's own, which Nano loads, and the shares' spool, which its
        // helpers write
        LaunchView::new(NANO_CACHE_FOLDER, ReadOnly, 0o755),
        LaunchView::new("/storage/.cache/thimsy-sharefs", Hidden, 0o700),
        LaunchView::shared("/storage/ports"),
        LaunchView::shared(INTERNAL_STORAGE),
    ]);
    if uid == UID_APP {
        // An app may be the browser.
        views.retain(|view| !view.path.ends_with("/cog"));
    }
    Some(LaunchViewPlan {
        uid,
        gid,
        views,
        emulator_id: Some(definition.to_vec()).filter(|id| user_definition && !id.is_empty()),
        ..LaunchViewPlan::default()
    })
}

/// A name directly in a folder (which is given with its last '/'), not hidden.
fn plain_child<'a>(path: &'a [u8], folder: &str) -> Option<&'a [u8]> {
    let name = path.strip_prefix(folder.as_bytes())?;
    (!name.is_empty() && !name.starts_with(b".") && !name.contains(&b'/')).then_some(name)
}

/// The settings folder a launch of the user's own definition may write, from the definition's config.home: a folder
/// directly in /storage/.config that is not Nano's, not hidden and not in [`EMULATOR_CONFIG_FOLDERS`]. /storage/.config
/// is root's, so without it such a program could keep neither settings nor saves there. One that is there and is not
/// nano's is given to nano first (io/launch_views.rs). None for any other path: those in .local, in ports or on a drive
/// are a launch's already.
pub fn user_emulator_home(config_home: &[u8]) -> Option<&[u8]> {
    let dir = config_home.strip_suffix(b"/").unwrap_or(config_home);
    plain_child(dir, "/storage/.config/")?;
    let mut have = EMULATOR_CONFIG_FOLDERS.into_iter().chain([CONFIG_FOLDER]);
    (!have.any(|folder| folder.as_bytes() == dir)).then_some(dir)
}

/// The Syncthing daemon's (ROOT-ORDERS-9): what it syncs (internal storage, the ports, the emulators' saves in .local,
/// the drives) and its own home, as its own user. No program runs from any of it. As a game has them: the browser's
/// sign-ins and every cache out of sight.
pub fn plan_syncthing_views() -> LaunchViewPlan {
    LaunchViewPlan {
        uid: UID_SYNCTHING,
        gid: GID_SYNCTHING,
        views: vec![
            LaunchView::shared("/storage/.local"),
            LaunchView::shared("/storage/.local/share"),
            LaunchView::new("/storage/.local/share/cog", ViewAccess::Hidden, 0o700),
            LaunchView::new("/storage/.cache", ViewAccess::Hidden, 0o755),
            LaunchView::shared("/storage/ports"),
            LaunchView::shared(INTERNAL_STORAGE),
        ],
        home: Some(SYNCTHING_HOME),
        noexec: true,
        ..LaunchViewPlan::default()
    }
}

/// One line of an id map: the id on the disk, and the id the launch sees it as.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct IdLine {
    pub on_disk: u32,
    pub in_view: u32,
}

impl LaunchViewPlan {
    /// The maps for files whose owner on the disk is this user and group (nano's 1000:1000 but for an ext drive made
    /// elsewhere): that owner is the launch. Nothing else is mapped, so root's files belong to nobody in the view and
    /// cannot be changed.
    pub fn uid_map(&self, owner: u32) -> Vec<IdLine> {
        vec![IdLine {
            on_disk: owner,
            in_view: self.uid,
        }]
    }

    /// Group library stays itself, as a FAT drive's files carry it and the kernel lets nobody write a file whose group
    /// has no line in the map. For the same reason nano's group stays itself on a drive of another group (a PC user's
    /// 1000:100, or 1000:0 after `chown 1000`): what Nano and File Transfer make there is 1000:1000.
    pub fn gid_map(&self, owner: u32) -> Vec<IdLine> {
        let kept = [GID_LIBRARY, GID_NANO].into_iter();
        let kept = kept.filter(|gid| *gid != owner).map(|gid| (gid, gid));
        let lines = [(owner, self.gid)].into_iter().chain(kept);
        lines
            .map(|(on_disk, in_view)| IdLine { on_disk, in_view })
            .collect()
    }
}

/// The map file's text.
pub fn id_map_text(lines: &[IdLine]) -> String {
    let line = |l: &IdLine| format!("{} {} 1\n", l.on_disk, l.in_view);
    lines.iter().map(line).collect()
}

/// A drive a launch gets a view of
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct LaunchDrive<'a> {
    /// /storage/<id>
    pub path: &'a [u8],
    /// /dev/sda1
    pub device: &'a [u8],
    pub fs: &'a [u8],
    pub read_only: bool,
    /// The session mounted it idmapped already (an ext drive made elsewhere, io/idmap.rs): a mount cannot be mapped
    /// twice, so the view is made from a second mount of the device.
    pub mapped: bool,
}

/// The drives mounted directly under /storage, from mountinfo: ext2/3/4, vfat, exfat and ntfs. The topmost mount at a
/// path counts. A folder the plan has a view of is not a drive, whatever is mounted there: the ports folder may be an
/// image file's (OA-55 Q22), and a drive's view lets no program run. Network shares are not here: they are open to
/// group library as they are.
pub fn launch_drives<'a>(mounts: &[MountInfo<'a>], plan: &LaunchViewPlan) -> Vec<LaunchDrive<'a>> {
    let mounts = mounts.iter();
    let at = |m: &MountInfo<'a>| m.mount_point;
    // By mount point; mountinfo lists the topmost last.
    let top: BTreeMap<_, _> = mounts
        .filter(|m| plain_child(m.mount_point, "/storage/").is_some())
        .map(|m| (at(m), m))
        .collect();
    let drive = |m: &MountInfo<'a>| {
        let is_drive = matches!(
            m.fs_type,
            b"ext4" | b"ext3" | b"ext2" | b"vfat" | b"exfat" | b"ntfs"
        );
        let shared = plan
            .views
            .iter()
            .any(|v| v.path.as_bytes() == m.mount_point);
        (is_drive && !shared).then(|| LaunchDrive {
            path: m.mount_point,
            device: m.source,
            fs: m.fs_type,
            read_only: has_mount_option(m.mount_options, "ro"),
            mapped: has_mount_option(m.mount_options, "idmapped"),
        })
    };
    top.into_values().filter_map(drive).collect()
}

/// The time zone link of the covered config folder, from the original link's target: the target when it is a clean path
/// to a zone file, else UTC (also for "": missing, or no link).
pub fn launch_zone_target(target: &[u8]) -> &[u8] {
    // No '.' either, so no way up and out.
    let clean = |c: &u8| c.is_ascii_alphanumeric() || b"/_-+".contains(c);
    let zone = target.strip_prefix(ZONE_INFO.as_bytes()).unwrap_or(b"");
    let good = target.len() <= 255
        && target.iter().all(clean)
        && !contains(target, "//")
        && !target.ends_with(b"/");
    if good && !zone.is_empty() {
        target
    } else {
        ZONE_UTC.as_bytes()
    }
}
