// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! The programs' files on the games drive: what is there, a group taken away, the folder tree.

use std::fs;
use std::os::unix::fs::symlink;

use thimsy_base::path;

use crate::core::programs::{DriveState, FileState, Program, parse_list};
use crate::io::program_files::*;
use crate::io::sys::make_fifo;
use crate::testing::TempDir;
use crate::testing::programs::{
    CORE_FILE, CORE2_FILE, PPSSPP_FILE, RETROARCH_FILE, change_time, fill_drive, list_text,
};

fn list() -> Vec<Program> {
    parse_list(list_text().as_bytes()).expect("the list")
}

fn there(folder: &TempDir, name: &str) -> bool {
    fs::symlink_metadata(path(&folder.at(format!("/{name}")))).is_ok()
}

fn remove(folder: &TempDir, name: &str) {
    fs::remove_file(path(&folder.at(format!("/{name}")))).expect(name);
}

fn put(folder: &TempDir, name: &str, text: &str) {
    folder.write(&format!("/{name}"), text);
}

fn link(to: &[u8], folder: &TempDir, name: &str) {
    symlink(path(to), path(&folder.at(format!("/{name}")))).expect(name);
}

#[test]
fn program_files_each_state() {
    let f = TempDir::new();
    let l = list();
    let mut marks = Marks::new();
    let none = look_at(f.path(), &l, &mut marks);
    assert!(none.len() == 5 && none.values().all(|s| *s == FileState::Missing));
    assert_eq!(DriveState::of(&none), DriveState::None);

    fill_drive(f.path());
    put(&f, PPSSPP_FILE, "short");
    remove(&f, CORE_FILE);
    put(
        &f,
        "Linux/opt/retroarch/cores/core-fceumm-aaaaaaaaaaaa.img",
        "an older one",
    );
    remove(&f, CORE2_FILE);
    link(b"/etc/passwd", &f, CORE2_FILE);
    let now = look_at(f.path(), &l, &mut marks);
    assert_eq!(now["ppsspp"], FileState::Damaged);
    assert_eq!(now["core-fceumm"], FileState::Other);
    assert_ne!(now["core-gambatte"], FileState::Ok); // a link is no program
    assert_eq!(now["retroarch"], FileState::Ok);
    assert_eq!(DriveState::of(&now), DriveState::Ready);
}

#[test]
fn program_files_a_folder_that_is_a_link_is_not_followed() {
    let (f, other) = (TempDir::new(), TempDir::new());
    fill_drive(other.path());
    link(&other.at("/Linux"), &f, "Linux");
    let l = list();
    let states = look_at(f.path(), &l, &mut Marks::new());
    assert!(states.values().all(|s| *s == FileState::Missing));
    assert!(remove_group(f.path(), &l, "ppsspp").is_err());
    assert!(there(&other, PPSSPP_FILE));
}

#[test]
fn program_files_damaged_until_the_file_is_another() {
    let f = TempDir::new();
    fill_drive(f.path());
    let l = list();
    let mark = FileMark::of(f.path(), &l[0]).expect("a mark");
    let mut marks = Marks::from([(l[0].file.clone(), mark)]);
    assert_eq!(
        look_at(f.path(), &l, &mut marks)["ppsspp"],
        FileState::Damaged
    );
    assert_eq!(marks.len(), 1);
    // Copied back: another time.
    change_time(&f.at(format!("/{PPSSPP_FILE}")));
    assert_eq!(look_at(f.path(), &l, &mut marks)["ppsspp"], FileState::Ok);
    assert!(marks.is_empty());
}

#[test]
fn program_files_removes_a_group_and_nothing_else() {
    let f = TempDir::new();
    fill_drive(f.path());
    let cores = "Linux/opt/retroarch/cores";
    let older = format!("{cores}/core-fceumm-aaaaaaaaaaaa.img");
    let half = format!("{cores}/core-fceumm-bbbbbbbbbbbb.img.part");
    let own = format!("{cores}/my-core.img");
    put(&f, &older, "older");
    put(&f, &half, "half");
    put(&f, &own, "the user's");
    assert!(remove_group(f.path(), &list(), "retroarch-cores").is_ok());
    for gone in [CORE_FILE, CORE2_FILE, &older, &half] {
        assert!(!there(&f, gone), "{gone}");
    }
    for kept in [&own, RETROARCH_FILE, PPSSPP_FILE] {
        assert!(there(&f, kept), "{kept}");
    }
}

/// What cannot be deleted is an error, and the rest goes all the same.
#[test]
fn program_files_a_folder_with_a_programs_name_stays() {
    let f = TempDir::new();
    fill_drive(f.path());
    remove(&f, CORE_FILE);
    put(&f, &format!("{CORE_FILE}/inside"), "x");
    assert!(remove_group(f.path(), &list(), "retroarch-cores").is_err());
    assert!(there(&f, CORE_FILE) && !there(&f, CORE2_FILE));
    let states = look_at(f.path(), &list(), &mut Marks::new());
    assert_eq!(states["core-fceumm"], FileState::Other);
}

#[test]
fn program_files_the_folder_tree() {
    let (f, sys) = (TempDir::new(), TempDir::new());
    let readme = sys.at("/README.txt");
    put(&sys, "README.txt", "What this is\n");
    assert!(!tree_is_there(f.path()));
    // Without the text nothing is made that would count as done.
    assert!(make_tree(f.path(), &sys.at("/none")).is_err());
    assert!(!tree_is_there(f.path()));
    put(&f, "Linux/etc/mine.conf", "keep");
    assert!(make_tree(f.path(), &readme).is_ok());
    assert!(tree_is_there(f.path()));
    assert_eq!(f.read("/Linux/README.txt"), b"What this is\n");
    for folder in ["opt", "usr/local", "home/player", "etc", "var/update"] {
        assert!(there(&f, &format!("Linux/{folder}")), "{folder}");
    }
    for folder in ["opt", "usr", "etc", "var"] {
        assert!(there(&f, &format!("Linux/{folder}/.nomedia")), "{folder}");
    }
    assert!(!there(&f, "Linux/home/.nomedia")); // a user's pictures there are theirs
    assert_eq!(f.read("/Linux/etc/mine.conf"), b"keep");
    assert!(!there(&f, "Linux/README.txt.part"));
    // Again: nothing is an error.
    assert!(make_tree(f.path(), &readme).is_ok());
}

#[test]
fn program_files_a_tree_behind_a_link_is_not_made() {
    let (f, other, sys) = (TempDir::new(), TempDir::new(), TempDir::new());
    put(&sys, "README.txt", "x");
    link(other.path(), &f, "Linux");
    assert!(make_tree(f.path(), &sys.at("/README.txt")).is_err());
    assert!(!there(&other, "opt"));
}

/// Nor is a file made or written through one: what a computer put on the drive may name any file here.
#[test]
fn program_files_links_in_the_tree_are_not_written_through() {
    for (name, whole) in [("README.txt.part", false), ("opt/.nomedia", true)] {
        let (f, other, sys) = (TempDir::new(), TempDir::new(), TempDir::new());
        put(&sys, "README.txt", "x");
        put(&other, "mine", "keep");
        fs::create_dir_all(path(&f.at("/Linux/opt"))).expect("folders");
        link(&other.at("/mine"), &f, &format!("Linux/{name}"));
        assert_eq!(
            make_tree(f.path(), &sys.at("/README.txt")).is_ok(),
            whole,
            "{name}"
        );
        assert_eq!(tree_is_there(f.path()), whole, "{name}");
        assert_eq!(other.read("/mine"), b"keep");
    }
}

/// Opening a FIFO to write waits for who reads it, which would be for ever.
#[test]
fn program_files_a_fifo_in_the_tree_is_not_waited_for() {
    let (f, sys) = (TempDir::new(), TempDir::new());
    put(&sys, "README.txt", "x");
    fs::create_dir_all(path(&f.at("/Linux"))).expect("folders");
    let fifo = f.at("/Linux/README.txt.part");
    make_fifo(&fifo, 0o600).expect("a FIFO");
    assert!(make_tree(f.path(), &sys.at("/README.txt")).is_err());
    assert!(!tree_is_there(f.path()));
}
