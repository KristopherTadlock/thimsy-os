// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use std::os::unix::fs::{MetadataExt, symlink};

use super::*;
use crate::testing::Folder;

fn number(result: io::Result<()>) -> i32 {
    result.map_or_else(|e| errno::number(&e), |()| 0)
}

fn places(folder: &Folder) -> Places {
    Places {
        private: vec![folder.at("private")],
        own_tree: folder.at("tree"),
        shared_in_own_tree: folder.at("tree/media"),
    }
}

#[test]
fn a_file_is_replaced_whole_with_its_mode() {
    let folder = Folder::new();
    let path = folder.at("a.txt");
    for sync in [Sync::None, Sync::File, Sync::Folder] {
        write_file(&path, b"new", 0o666, sync).unwrap();
        assert_eq!(folder.read("a.txt"), b"new");
        let mode = std::fs::metadata(crate::path(&path)).unwrap().mode();
        assert_eq!(mode & 0o7777, 0o666);
    }
    assert_eq!(folder.names(), ["a.txt"]);
}

#[test]
fn what_cannot_be_written_leaves_the_old_file_and_nothing_else() {
    let folder = Folder::new();
    folder.make("a/kept");
    let is_a_folder = write_file(&folder.at("a"), b"new", 0o644, Sync::File);
    assert_eq!(number(is_a_folder), errno::EISDIR);
    assert_eq!(folder.names(), ["a"]);
    let gone = write_file(&folder.at("b/c"), b"new", 0o644, Sync::File);
    assert_eq!(number(gone), errno::ENOENT);
}

#[test]
fn only_a_regular_file_is_copied() {
    let folder = Folder::new();
    folder.write("from", &vec![7; PIECE + 5]);
    copy_file(&folder.at("from"), &folder.at("to"), 0o600).unwrap();
    assert_eq!(folder.read("to").len(), PIECE + 5);
    let not_a_file = copy_file(&folder.at(""), &folder.at("to"), 0o600);
    assert_eq!(number(not_a_file), errno::EINVAL);
    assert_eq!(folder.names(), ["from", "to"]);
}

#[test]
fn a_link_leads_out_of_private_places_and_never_into_them() {
    let folder = Folder::new();
    folder.make("private/orders");
    folder.make("card");
    folder.write("private/secret", b"s");
    symlink(folder.path("private"), folder.path("card/in")).unwrap();
    symlink(folder.path("private/secret"), folder.path("card/file")).unwrap();
    symlink(folder.path("card"), folder.path("elsewhere")).unwrap();
    let p = places(&folder);

    let into = p.replace(&folder.at("card/in/new"), b"x", 0o600, false, false);
    assert_eq!(number(into), errno::ELOOP);
    assert_eq!(
        errno::number(&p.open_read(&folder.at("card/file")).unwrap_err()),
        errno::ELOOP
    );
    assert_eq!(number(p.may_write_in(&folder.at("card/in"))), errno::ELOOP);
    // A path that names the place itself may.
    p.replace(&folder.at("private/new"), b"x", 0o600, true, false)
        .unwrap();
    p.replace(&folder.at("elsewhere/new"), b"x", 0o600, true, true)
        .unwrap();
    assert_eq!(folder.read("card/new"), b"x");
    // A link that has the name is replaced, not followed.
    p.replace(&folder.at("card/file"), b"mine", 0o600, false, false)
        .unwrap();
    assert_eq!(folder.read("private/secret"), b"s");
    assert_eq!(folder.read("card/file"), b"mine");
}

#[test]
fn a_path_may_lead_to_a_private_place_only_by_its_own_name() {
    let p = Places {
        private: vec![b"/run".to_vec(), b"/storage/.config/thimsy".to_vec()],
        own_tree: b"/data".to_vec(),
        shared_in_own_tree: b"/data/media".to_vec(),
    };
    let store = b"/storage/.config/thimsy/x";
    assert!(p.may_lead_to(b"/anything", b"/runner"));
    assert!(p.may_lead_to(b"/data/system/x", store));
    assert!(!p.may_lead_to(b"/data/media/0/x", store));
    assert!(p.may_lead_to(b"/data/mediax", store));
    assert!(!p.may_lead_to(b"/data/../data/x", store));
    assert!(p.may_lead_to(b"/run/y", store));
    assert!(!p.may_lead_to(b"/games/x", b"/run"));
}

#[test]
fn a_new_file_is_left_behind_only_when_committed() {
    let folder = Folder::new();
    let p = places(&folder);
    folder.write("a.part", b"an earlier try");
    let mut new = p.new_file(&folder.at("a"), 0o640, b".part").unwrap();
    new.write(b"12").unwrap();
    assert_eq!(folder.names(), ["a.part"]);
    drop(new);
    assert!(folder.names().is_empty());

    let mut new = p.new_file(&folder.at("a"), 0o640, b"").unwrap();
    new.write(b"12").unwrap();
    new.commit(false, true).unwrap();
    assert!(new.write(b"3").is_err() && new.commit(true, true).is_err());
    drop(new);
    assert_eq!(folder.read("a"), b"12");
    assert_eq!(
        errno::number(&p.new_file(b"/tmp/", 0o600, b"").err().unwrap()),
        errno::EISDIR
    );
}

#[test]
fn a_file_moves_by_its_name() {
    let folder = Folder::new();
    folder.make("b");
    folder.write("a", b"1");
    let p = places(&folder);
    p.move_file(&folder.at("a"), &folder.at("b/c")).unwrap();
    assert_eq!(folder.read("b/c"), b"1");
    assert_eq!(folder.names(), ["b"]);
    let gone = p.move_file(&folder.at("a"), &folder.at("b/c"));
    assert_eq!(number(gone), errno::ENOENT);
    assert_eq!(folder.read("b/c"), b"1");
}

#[test]
fn the_parts_of_a_path() {
    for (path, folder, name) in [
        ("/a/b", "/a", "b"),
        ("/a", "/", "a"),
        ("a", ".", "a"),
        ("a/", "a", ""),
        ("", ".", ""),
    ] {
        assert_eq!(folder_of(path.as_bytes()), folder.as_bytes(), "{path}");
        assert_eq!(name_of(path.as_bytes()), name.as_bytes(), "{path}");
    }
}
