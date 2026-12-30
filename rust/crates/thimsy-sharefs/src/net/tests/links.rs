// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Links on an FTP server.

use std::fs;
use std::os::unix::fs::symlink;
use std::path::Path;

use thimsy_base::sys::ENOENT;

use super::servers::{OLD_TIME, make_old, on_each};
use super::share::Share;
use super::{Client, content, find, names_of};
use crate::core::backend::Backend;

fn link(s: &Share, to: impl AsRef<Path>, name: &str) {
    symlink(to, s.root().join(name)).unwrap();
}

/// other disk/one.sav and other disk/roms, and links to them in the share.
fn make_links(s: &Share) {
    fs::create_dir_all(s.outside().join("roms")).unwrap();
    fs::write(s.outside().join("one.sav"), "a save").unwrap();
    fs::write(s.outside().join("roms/game.bin"), content(5000)).unwrap();
    make_old(&s.outside().join("one.sav"));
    link(s, s.outside().join("one.sav"), "my #1.sav");
    link(s, s.outside().join("roms"), "roms");
}

fn links_show_what_they_point_to(s: &mut Share) {
    make_links(s);
    s.put("plain.txt", "plain");
    s.make("a");
    s.make("b");
    link(s, "roms", "a link to a link");
    link(s, "gone", "to nothing");
    link(s, "to itself", "to itself");
    link(s, ".", "to its folder");
    link(s, "..", "up");
    link(s, "../b", "a/to b");
    link(s, "../a", "b/to a");
    symlink(s.root(), s.outside().join("roms/back")).unwrap();
    let mut c = Client::signed_in(s);
    let top = c.list_of("/");
    assert_eq!(
        names_of(&top),
        [
            "a",
            "a link to a link",
            "b",
            "my #1.sav",
            "plain.txt",
            "roms"
        ]
    );
    let save = find(&top, "my #1.sav");
    assert!(!save.dir);
    assert_eq!(save.size, 6);
    assert_eq!(save.mtime, OLD_TIME);
    assert_eq!(c.whole("/my #1.sav"), b"a save");
    assert!(find(&top, "roms").dir);
    assert_eq!(names_of(&c.list_of("/roms")), ["game.bin"]);
    assert!(c.whole("/roms/game.bin") == content(5000));
    assert_eq!(names_of(&c.list_of("/a link to a link")), ["game.bin"]);
    assert_eq!(names_of(&c.list_of("/a")), ["to b"]);
    assert_eq!(c.list_of("/a/to b"), []);
    assert!(c.stat(b"/roms").unwrap().dir);
    assert_eq!(c.stat(b"/my #1.sav").unwrap().size, 6);
    assert_eq!(c.stat(b"/to nothing"), Err(ENOENT));
}

fn changes_to_a_link_leave_its_target(s: &mut Share) {
    make_links(s);
    link(s, "roms", "roms too");
    let target = s.outside().join("one.sav");
    let written = || fs::read(&target).unwrap() == b"written";
    let mut c = Client::signed_in(s);
    // Written in place: into the file it points to, and the link stays.
    assert_eq!(c.store("/my #1.sav", b"written", false), Ok(()));
    assert!(s.is_link("my #1.sav"));
    assert!(written());
    // Renamed, then deleted: the link alone.
    c.list_of("/");
    assert_eq!(c.move_to("/my #1.sav", "/two.sav", false, true), Ok(()));
    assert!(s.is_link("two.sav"));
    assert_eq!(c.remove_file(b"/two.sav"), Ok(()));
    assert!(!s.there("two.sav"));
    assert!(written());
    // A new file renamed over a link takes the link's place; what it pointed to stays.
    link(s, &target, "my #1.sav");
    s.put("new.tmp", "new");
    c.list_of("/");
    assert_eq!(c.move_to("/new.tmp", "/my #1.sav", false, true), Ok(()));
    assert!(!s.is_link("my #1.sav"));
    assert_eq!(s.get("my #1.sav"), b"new");
    assert!(written());
    // A linked folder, through the file system: not empty, and still only the link goes.
    let mut fs = c.fs(&s.spool());
    assert_eq!(fs.rmdir(b"/roms too"), Ok(()));
    assert!(!s.there("roms too"));
    assert!(s.is_link("roms"));
    assert_eq!(s.get("roms/game.bin").len(), 5000);
}

/// A share without links is listed as before: no request more.
fn no_links_no_questions(s: &mut Share) {
    s.make("roms");
    for i in 0..20 {
        s.put(&format!("roms/{i}.bin"), "x");
    }
    let mut c = Client::signed_in(s);
    assert_eq!(c.list_of("/").len(), 1);
    assert_eq!(c.list_of("/roms").len(), 20);
    assert_eq!(c.list_of("/").len(), 1);
    let sent = s.commands();
    let times = |what: &str| sent.matches(what).count();
    assert_ne!(times("\"CWD"), 0, "{sent}");
    assert_eq!(times("\"SIZE"), 0, "{sent}");
    assert!(times("\"PWD") <= times("\"USER"), "{sent}"); // curl's own, one a sign-in
}

on_each! {
    ftp Ftp {
        links_show_what_they_point_to,
        changes_to_a_link_leave_its_target,
        no_links_no_questions,
    }
    old_ftp OldFtp {
        links_show_what_they_point_to,
        changes_to_a_link_leave_its_target,
        no_links_no_questions,
    }
}
