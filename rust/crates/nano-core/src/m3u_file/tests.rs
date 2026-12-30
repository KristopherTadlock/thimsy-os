// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;
use crate::testing::Folder;

struct Card(bool);

impl Ask for Card {
    fn is_mounted(&mut self, _: &[u8]) -> bool {
        self.0
    }
    fn before_check(&mut self) {}
}

fn add(file: Vec<u8>) -> Edit {
    Edit {
        change: Change::Add,
        file,
        other: Vec::new(),
        direction: 0,
        number: 1,
    }
}

fn write(path: &[u8], edits: &[Edit], card: bool) -> i32 {
    let mut left = None;
    let names = StorageNames {
        volumes: b"/tmp/".to_vec(),
        volumes_raw: b"/raw/".to_vec(),
        ..Default::default()
    };
    let places = Places::default();
    let result = write_edits(&places, &names, path, edits, &mut left, &mut Card(card));
    result.map_or_else(|e| errno::number(&e), |()| 0)
}

#[test]
fn a_change_keeps_the_mode_and_a_link() {
    let folder = Folder::new();
    folder.write("real.m3u", b"a.mp3\n");
    std::fs::set_permissions(folder.path("real.m3u"), Permissions::from_mode(0o640)).unwrap();
    std::os::unix::fs::symlink("real.m3u", folder.path("mix.m3u")).unwrap();
    assert_eq!(
        write(&folder.at("mix.m3u"), &[add(folder.at("b.mp3"))], true),
        0
    );
    assert_eq!(folder.read("real.m3u"), b"a.mp3\nb.mp3\n");
    assert!(folder.path("mix.m3u").is_symlink());
    assert_eq!(
        std::fs::metadata(folder.path("real.m3u")).unwrap().mode() & 0o777,
        0o640
    );
    assert_eq!(folder.names(), ["mix.m3u", "real.m3u"]);
}

#[test]
fn a_file_that_is_too_large_or_none_is_not_changed() {
    let folder = Folder::new();
    folder.write("big.m3u", &vec![b'\n'; LARGEST + 1]);
    assert_eq!(
        write(&folder.at("big.m3u"), &[add(b"/a".to_vec())], true),
        errno::EFBIG
    );
    folder.make("dir.m3u");
    assert_eq!(
        write(&folder.at("dir.m3u"), &[add(b"/a".to_vec())], true),
        errno::EINVAL
    );
    assert_eq!(
        write(&folder.at("none.m3u"), &[add(b"/a".to_vec())], true),
        errno::ENOENT
    );
    assert_eq!(folder.names(), ["big.m3u", "dir.m3u"]);
}

#[test]
fn a_new_list_makes_its_folders_and_no_card() {
    let folder = Folder::new();
    let path = folder.at("Thimsy/playlists/a.m3u8");
    let make = Edit {
        change: Change::Make,
        ..add(Vec::new())
    };
    assert_eq!(
        write(&path, std::slice::from_ref(&make), false),
        errno::ENXIO
    );
    assert_eq!(folder.names(), [""; 0]);
    std::os::unix::fs::symlink("/tmp", folder.path("Thimsy")).unwrap();
    assert_eq!(
        write(&path, std::slice::from_ref(&make), true),
        errno::ENOTDIR
    );
    std::fs::remove_file(folder.path("Thimsy")).unwrap();
    assert_eq!(write(&path, &[make, add(folder.at("s.mp3"))], true), 0);
    assert_eq!(
        folder.read("Thimsy/playlists/a.m3u8"),
        b"#EXTM3U\n../../s.mp3\n"
    );
}

#[test]
fn a_file_is_removed_and_a_folder_is_not() {
    let folder = Folder::new();
    folder.write("a", b"");
    assert!(remove(&folder.at("a")).is_ok());
    assert!(remove(&folder.at("a")).is_ok());
    let e = remove(&folder.at("")).unwrap_err();
    assert_eq!(errno::number(&e), errno::EISDIR);
}
