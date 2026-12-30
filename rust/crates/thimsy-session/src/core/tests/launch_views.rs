// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! What a launch sees of the files (ROOT-ORDERS-2): the plan of each kind, the id maps and the drives.
//! io/tests/launch_views.rs has how it is carried out.

use crate::core::launch_views::*;
use crate::core::volume_policy::MountInfo;
use crate::testing::text;

fn plan(kind: &str) -> LaunchViewPlan {
    plan_launch_views(kind.as_bytes(), b"x", false).expect("a plan")
}

fn access(p: &LaunchViewPlan, path: &str) -> Option<ViewAccess> {
    let view = p.views.iter().find(|v| v.path == path);
    view.map(|v| v.access)
}

const READ_WRITE: Option<ViewAccess> = Some(ViewAccess::ReadWrite);
const READ_ONLY: Option<ViewAccess> = Some(ViewAccess::ReadOnly);
const HIDDEN: Option<ViewAccess> = Some(ViewAccess::Hidden);

#[test]
fn every_kind_of_game_is_the_game_users_and_has_the_same_folders() {
    for kind in ["retroarch", "standalone", "port"] {
        let p = plan(kind);
        assert_eq!((p.uid, p.gid), (1001, 1001), "{kind}");
        for dir in EMULATOR_CONFIG_FOLDERS {
            assert_eq!(access(&p, dir), READ_WRITE, "{dir}");
        }
        assert_eq!(access(&p, "/storage/ports"), READ_WRITE);
        assert_eq!(access(&p, "/storage/emulated/0"), READ_WRITE);
        assert_eq!(access(&p, "/storage/.cache/thimsy"), READ_ONLY);
        // The browser's
        assert_eq!(access(&p, "/storage/.local/share/cog"), HIDDEN);
        assert_eq!(access(&p, "/storage/.cache/cog"), HIDDEN);
        assert_eq!(p.emulator_id, None);
    }
}

#[test]
fn an_app_is_the_app_users_and_keeps_the_browsers_folders() {
    let p = plan("app");
    assert_eq!((p.uid, p.gid), (1002, 1002));
    assert_eq!(access(&p, "/storage/.local/share/cog"), None);
    assert_eq!(access(&p, "/storage/.cache/cog"), None);
    assert_eq!(access(&p, "/storage/.local/share"), READ_WRITE);
    assert_eq!(access(&p, "/storage/.cache/thimsy-sharefs"), HIDDEN);
}

#[test]
fn an_unknown_kind_has_none() {
    for kind in ["", "nano", "root", "Port"] {
        let p = plan_launch_views(kind.as_bytes(), b"x", false);
        assert_eq!(p, None, "{kind}");
    }
}

#[test]
fn a_parent_comes_before_its_children_and_the_config_folder_is_no_view() {
    for kind in ["port", "app"] {
        let paths: Vec<_> = plan(kind).views.iter().map(|v| v.path).collect();
        for (i, path) in paths.iter().enumerate() {
            assert!(!path.starts_with(CONFIG_FOLDER), "{path}");
            for earlier in &paths[..i] {
                let child = earlier.starts_with(&format!("{path}/"));
                assert!(!child, "{earlier} before {path}");
            }
        }
    }
}

/// Nano loads what is in its caches, so a game may read them and never write one.
#[test]
fn nanos_home_is_storage_and_its_cache_is_read_only_to_a_game() {
    let home = |root: &str| nano_home_environment(root.as_bytes()).map(text);
    let want = ["HOME=/storage", "XDG_CACHE_HOME=/storage/.cache/thimsy"];
    assert_eq!(home(""), want);
    assert_eq!(home("/r")[0], "HOME=/r/storage");
    assert_eq!(access(&plan("retroarch"), NANO_CACHE_FOLDER), READ_ONLY);
}

#[test]
fn only_the_users_own_definition_opens_its_folder() {
    let id = |users| {
        let p = plan_launch_views(b"standalone", b"mine", users);
        p.expect("a plan").emulator_id.map(text)
    };
    assert_eq!(id(true).as_deref(), Some("mine"));
    assert_eq!(id(false), None);
}

#[test]
fn the_settings_folder_a_users_definition_names() {
    let home = |dir: &str| user_emulator_home(dir.as_bytes()).map(text);
    let example = home("/storage/.config/exampleds"); // the README's
    assert_eq!(example.as_deref(), Some("/storage/.config/exampleds"));
    let spaced = home("/storage/.config/Example DS/");
    assert_eq!(spaced.as_deref(), Some("/storage/.config/Example DS"));
    for other in [
        "",
        "/storage/.config",
        "/storage/.config/",
        "/storage/.config/thimsy",
        "/storage/.config/thimsy/",
        "/storage/.config/thimsy/ssh",
        "/storage/.config/a/b",
        "/storage/.config/.a",
        "/storage/.config/..",
        "/storage/.configs",
        "/storage/.config/ppsspp", // every launch has it
        "/storage/.local/share/exampleds",
        "/storage/exampleds",
        "/etc",
    ] {
        assert_eq!(home(other), None, "{other}");
    }
}

#[test]
fn syncthing_has_its_home_and_runs_nothing() {
    let p = plan_syncthing_views();
    assert_eq!((p.uid, p.gid), (1004, 1004));
    assert!(p.noexec);
    assert_eq!(p.home, Some("/storage/.config/thimsy/syncthing"));
    assert_eq!(access(&p, "/storage/emulated/0"), READ_WRITE);
    assert_eq!(access(&p, "/storage/ports"), READ_WRITE);
    assert_eq!(access(&p, "/storage/.local/share/cog"), HIDDEN);
    assert_eq!(access(&p, "/storage/.cache"), HIDDEN);
    assert_eq!(id_map_text(&p.uid_map(1000)), "1000 1004 1\n");
    let gids = "1000 1004 1\n1003 1003 1\n";
    assert_eq!(id_map_text(&p.gid_map(1000)), gids);
}

#[test]
fn nanos_files_are_the_launchs_and_roots_are_nobodys() {
    let uids = |kind| id_map_text(&plan(kind).uid_map(1000));
    let gids = |kind, owner| id_map_text(&plan(kind).gid_map(owner));
    assert_eq!(uids("port"), "1000 1001 1\n");
    assert_eq!(gids("port", 1000), "1000 1001 1\n1003 1003 1\n");
    assert_eq!(uids("app"), "1000 1002 1\n");
    assert_eq!(gids("app", 1000), "1000 1002 1\n1003 1003 1\n");
    // A drive whose group is library's number already: one line for it, as the kernel refuses two.
    assert_eq!(gids("app", 1003), "1003 1002 1\n1000 1000 1\n");
}

fn mount(
    at: &'static str,
    options: &'static str,
    fs: &'static str,
    dev: &'static str,
) -> MountInfo<'static> {
    MountInfo {
        mount_point: at.as_bytes(),
        mount_options: options.as_bytes(),
        fs_type: fs.as_bytes(),
        source: dev.as_bytes(),
        super_options: b"rw",
    }
}

#[test]
fn the_mounts_directly_under_storage() {
    let mounts = [
        mount("/storage", "rw", "ext4", "/dev/mmcblk1p4"),
        mount("/storage/emulated/0", "rw", "ext4", "/dev/mmcblk1p4"),
        mount("/storage/.config", "rw", "ext4", "/dev/mmcblk1p4"),
        mount("/storage/a", "rw,nosuid", "vfat", "/dev/sda1"),
        mount("/storage/b", "ro,nosuid", "exfat", "/dev/sdb1"),
        mount("/storage/c", "rw,idmapped", "ext4", "/dev/sdc1"),
        mount("/storage/d", "rw", "tmpfs", "tmpfs"),
        mount("/storage/e", "rw", "vfat", "/dev/sdd1"),
        mount("/storage/e", "rw", "ext2", "/dev/sde1"), // the topmost counts
        mount("/mnt/shares/nas", "rw", "cifs", "//nas/roms"),
    ];
    let d = launch_drives(&mounts, &plan("port"));
    assert_eq!(d.len(), 4);
    assert_eq!(d[0].fs, b"vfat");
    assert!(!d[0].read_only && !d[0].mapped);
    assert!(d[1].read_only);
    assert!(d[2].mapped);
    assert_eq!(d[3].device, b"/dev/sde1");
}

/// OA-55 Q22's image file, mounted over the ports folder: its programs must run, so it has the folder's view and not a
/// drive's, which is noexec.
#[test]
fn a_ports_image_is_the_shared_folder_not_a_drive() {
    let mounts = [
        mount("/storage/ports", "rw,nosuid,nodev", "ext4", "/dev/loop0"),
        mount("/storage/a", "rw,nosuid", "vfat", "/dev/sda1"),
    ];
    for kind in ["port", "app"] {
        let d = launch_drives(&mounts, &plan(kind));
        assert_eq!(d.len(), 1, "{kind}");
        assert_eq!(d[0].path, b"/storage/a");
    }
}

#[test]
fn only_a_clean_zone_path_else_utc() {
    let zone = |target: &str| text(launch_zone_target(target.as_bytes()));
    for good in [
        "/usr/share/zoneinfo/America/Port-au-Prince",
        "/usr/share/zoneinfo/Etc/GMT+8",
    ] {
        assert_eq!(zone(good), good);
    }
    for bad in [
        "",
        "/usr/share/zoneinfo/",
        "/etc/shadow",
        "/usr/share/zoneinfo/../../etc/shadow",
        "/usr/share/zoneinfo/a//b",
        "/usr/share/zoneinfo/a/",
        "Europe/Oslo",
    ] {
        assert_eq!(zone(bad), ZONE_UTC, "{bad}");
    }
}
