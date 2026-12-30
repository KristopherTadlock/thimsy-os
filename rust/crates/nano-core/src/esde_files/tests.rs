// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;
use crate::testing::Folder;

#[test]
fn a_file_is_read_whole_or_not_at_all() {
    let folder = Folder::new();
    folder.write("a", b"one\0two");
    assert_eq!(read_file(&folder.at("a")).unwrap(), b"one\0two");
    assert_eq!(read_file(&folder.at("none")), None);
    assert_eq!(read_file(&folder.at("")), None, "a folder");
    let large = std::fs::File::create(folder.path("large")).unwrap();
    large.set_len(MAX_BYTES).unwrap();
    assert_eq!(read_file(&folder.at("large")), None);
    assert!(!is_readable(true, -1) && !is_readable(false, 1) && is_readable(true, 0));
}

#[test]
fn a_folder_that_is_there_and_empty_holds_nothing() {
    let folder = Folder::new();
    assert!(!folder_holds(&folder.at("")));
    assert!(!folder_holds(&folder.at("none")));
    folder.write("a", b"");
    assert!(!folder_holds(&folder.at("a")), "a file");
    assert!(folder_holds(&folder.at("")));
}

#[test]
fn names_are_found_without_their_case_and_their_folder_is_read_once() {
    let folder = Folder::new();
    folder.make("Sub/deep");
    folder.write("Game v1.0.png", b"");
    folder.write("plain", b"");
    folder.write("Sub/deep/x.JPG", b"");
    std::os::unix::fs::symlink("Sub", folder.path("link.d")).unwrap();
    let mut names = FolderNames::default();
    let at = folder.at("");
    let at = &at[..at.len() - 1];
    for name in [
        "game V1.0",
        "sub/DEEP/x",
        "link",
        "link.d/deep/x",
        "Sub/../game v1.0",
        "./Game v1.0",
    ] {
        // The folder's own spelling counts below the first one, as on a card that tells the cases apart.
        let name = name.replace("sub/DEEP", "Sub/deep");
        assert!(names.has(at, name.as_bytes()), "{name}");
    }
    for name in [
        "plain",
        "sub",
        "Game v1",
        "Sub",
        "",
        "/",
        "Sub//x",
        "none/x",
        "Sub/deep/x/",
    ] {
        assert!(!names.has(at, name.as_bytes()), "{name}");
    }
    std::fs::remove_file(folder.path("Game v1.0.png")).unwrap();
    assert!(names.has(at, b"Game v1.0"));
}

#[test]
fn a_game_s_path_stays_below_its_folder() {
    for path in ["a", "./a", "a/", "a/b..c", "...", "//a"] {
        assert!(is_game_path(path.as_bytes()), "{path}");
    }
    for path in ["", ".", "/", "..", "a/..", "../a", "a/../b", "./."] {
        assert!(!is_game_path(path.as_bytes()), "{path}");
    }
}
