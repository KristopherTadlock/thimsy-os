// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The cover's rules (cover.rs; CU-MEMORY).

use crate::cover::{swap_drive_of, uncovered_mount};

const DRIVE: &str = "50 20 179:5 / /storage/GAMES rw - exfat /dev/mmcblk1p5 rw\n";
const COVER: &str = "60 50 0:44 / /storage/GAMES/.thimsy-swap ro - tmpfs tmpfs ro\n";

fn uncovered(mountinfo: &[&str], device: &str) -> Option<String> {
    let text = mountinfo.concat();
    uncovered_mount(text.as_bytes(), device).map(|at| String::from_utf8_lossy(at).into_owned())
}

#[test]
fn the_drive_is_the_boot_cards_writable_exfat_one() {
    let volume = |path, fs, state, boot, ro| {
        format!(
            r#"{{"path":"{path}","fs":"{fs}","state":"{state}","boot_disk":{boot},"read_only":{ro}}}"#
        )
    };
    let drive = |list: &[String]| {
        let doc = format!(r#"{{"version":1,"volumes":[{}]}}"#, list.join(","));
        swap_drive_of(doc.as_bytes()).map(|path| String::from_utf8_lossy(&path).into_owned())
    };
    let games = "/storage/GAMES";
    assert_eq!(
        drive(&[
            volume("/storage/SD2", "exfat", "mounted", false, false),
            volume(games, "exfat", "mounted", true, false),
        ])
        .as_deref(),
        Some(games)
    );
    assert_eq!(
        drive(&[volume(games, "ext4", "mounted", true, false)]),
        None
    );
    assert_eq!(
        drive(&[volume(games, "exfat", "mounted", true, true)]),
        None
    );
    assert_eq!(
        drive(&[volume(games, "exfat", "unmounted", true, false)]),
        None
    );
    assert_eq!(swap_drive_of(b"not json"), None);
}

#[test]
fn every_mount_of_the_drive_needs_its_own() {
    let slot = "70 20 179:5 / /run/thimsy/usb/slot0 rw - exfat /dev/mmcblk1p5 rw\n";
    let slot_cover = "71 70 0:45 / /run/thimsy/usb/slot0/.thimsy-swap ro - tmpfs tmpfs ro\n";
    assert_eq!(uncovered(&[DRIVE, COVER], "179:5"), None);
    assert_eq!(
        uncovered(&[DRIVE], "179:5").as_deref(),
        Some("/storage/GAMES")
    );
    assert_eq!(
        uncovered(&[DRIVE, COVER, slot], "179:5").as_deref(),
        Some("/run/thimsy/usb/slot0")
    );
    assert_eq!(uncovered(&[DRIVE, COVER, slot, slot_cover], "179:5"), None);
    assert_eq!(uncovered(&[DRIVE], "179:9"), None); // another drive
}

/// The drive mounted again at the same place: the cover hangs on the lower one.
#[test]
fn a_cover_on_the_mount_below_does_not_count() {
    let text = [
        "50 20 179:5 / /storage/G rw - exfat d rw\n",
        "60 50 0:44 / /storage/G/.thimsy-swap ro - tmpfs t ro\n",
        "61 50 179:5 / /storage/G rw - exfat d rw\n",
    ];
    assert_eq!(uncovered(&text, "179:5").as_deref(), Some("/storage/G"));
}

#[test]
fn a_folder_beside_it_is_fine_and_the_folder_itself_is_not() {
    assert_eq!(
        uncovered(&["50 20 179:5 /roms /roms rw - exfat d rw\n"], "179:5"),
        None
    );
    assert_eq!(
        uncovered(&["50 20 179:5 /.thimsy-swap /x rw - exfat d rw\n"], "179:5").as_deref(),
        Some("/x")
    );
    assert_eq!(
        uncovered(
            &["50 20 179:5 /.thimsy-swapped /x rw - exfat d rw\n"],
            "179:5"
        ),
        None
    );
}
