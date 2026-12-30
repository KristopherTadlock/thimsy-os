// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors

//! Over temporary folders: a folder is given its owner and mode through its own descriptor and a link in its place is
//! refused with its target untouched; a folder the group or others can write is not the session's own; a job file that
//! is a link, a FIFO or too long is refused, and the FIFO without waiting on it; a log file is made in a folder only
//! its owner can write only, never through a link or a second name.

use std::fs::{self, File, Metadata, Permissions};
use std::os::unix::fs::{MetadataExt, PermissionsExt, symlink};
use std::sync::mpsc;
use std::time::Duration;

use thimsy_base::path;
use thimsy_base::sys::effective_ids;

use crate::core::node_policy::Owner;
use crate::io::run_paths::*;
use crate::io::sys::make_fifo;
use crate::testing::{TempDir, text};

/// This user's, with a mode.
fn mine(mode: u32) -> Owner {
    let (uid, gid) = effective_ids();
    Owner { uid, gid, mode }
}

fn is_root() -> bool {
    effective_ids().0 == 0
}

impl TempDir {
    fn about(&self, name: &str) -> Option<Metadata> {
        fs::symlink_metadata(path(&self.at(name))).ok()
    }

    fn mode(&self, name: &str) -> u32 {
        self.about(name).map_or(0, |about| about.mode() & 0o7777)
    }

    fn set_mode(&self, name: &str, mode: u32) {
        let mode = Permissions::from_mode(mode);
        fs::set_permissions(path(&self.at(name)), mode).expect("a mode");
    }

    /// A folder with the mode 0755.
    fn folder(&self, name: &str) {
        fs::create_dir(path(&self.at(name))).expect("a folder");
        self.set_mode(name, 0o755);
    }

    fn link(&self, name: &str, to: &str) {
        symlink(path(&self.at(to)), path(&self.at(name))).expect("a link");
    }

    fn rename(&self, from: &str, to: &str) {
        fs::rename(path(&self.at(from)), path(&self.at(to))).expect("renamed");
    }

    /// A log of this user's in /log, given.
    fn give(&self, name: &str) -> Result<(), String> {
        give_file_in(&self.at("/log"), name.as_bytes(), mine(0o644))
    }

    /// What a log in /log holds.
    #[track_caller]
    fn log(&self, name: &str) -> String {
        let log = read_regular_in(&self.at("/log"), name.as_bytes(), 64);
        text(log.expect("a log"))
    }
}

#[test]
fn a_folder_is_made_and_given_its_mode() {
    let t = TempDir::new();
    assert_eq!(own_dir(&t.at("/nano"), mine(0o750)), Ok(()));
    assert_eq!(t.mode("/nano"), 0o750);
    // Again, with another mode: the same folder, changed in place.
    assert_eq!(own_dir(&t.at("/nano"), mine(0o700)), Ok(()));
    assert_eq!(t.mode("/nano"), 0o700);
}

#[test]
fn a_link_where_the_folder_was_is_refused_and_its_target_untouched() {
    let t = TempDir::new();
    let refused = |name: &str| own_dir(&t.at(name), mine(0o700)).expect_err("a refusal");
    t.folder("/victim");
    t.link("/nano", "/victim");
    let why = refused("/nano");
    assert!(why.contains("no link followed"), "{why}");
    assert_eq!(t.mode("/victim"), 0o755); // a path-based chmod would have made it 0700
    // A dangling link, and a file, are refused the same way.
    t.link("/dangling", "/nowhere");
    refused("/dangling");
    assert!(t.about("/nowhere").is_none()); // nothing was made through the link
    t.write("/file", "x");
    refused("/file");
    assert_eq!(t.mode("/file"), 0o644);
}

#[test]
fn only_a_folder_nobody_else_can_write_is_the_sessions_own() {
    let t = TempDir::new();
    let usb = t.at("/usb");
    assert!(trusted_dir(&usb, false).is_err()); // not there, and not made
    assert_eq!(trusted_dir(&usb, true), Ok(()));
    assert_eq!(t.mode("/usb"), 0o755);
    assert_eq!(trusted_dir(&usb, false), Ok(()));
    t.set_mode("/usb", 0o775);
    let why = trusted_dir(&usb, true).expect_err("a refusal");
    assert!(why.contains("not the session's own folder"), "{why}");
    t.set_mode("/usb", 0o757);
    assert!(trusted_dir(&usb, true).is_err());
    // A link to a folder that would pass is still not the folder.
    t.folder("/real");
    t.link("/link", "/real");
    assert!(trusted_dir(&t.at("/link"), true).is_err());
}

#[test]
fn a_job_file_is_read_only_when_it_is_a_regular_file_of_the_folder() {
    let t = TempDir::new();
    let folder = t.at("/shaderc");
    let job = "id 7\npreset /a.slangp\n";
    t.write("/shaderc/job", job);
    let read = read_regular_in(&folder, b"job", 64 * 1024);
    assert_eq!(read.map(text).as_deref(), Ok(job));
    // As long as it may be, and too long.
    assert!(read_regular_in(&folder, b"job", job.len()).is_ok());
    let why = read_regular_in(&folder, b"job", 8).expect_err("a refusal");
    assert!(why.contains("longer than 8"), "{why}");
    // Not there, or a name with a folder in it.
    assert!(read_regular_in(&folder, b"none", 64).is_err());
    assert!(read_regular_in(t.path(), b"shaderc/job", 64 * 1024).is_err());
}

/// A plain open of a FIFO nobody writes would never return.
#[test]
fn a_fifo_for_the_job_is_refused_without_waiting_on_it() {
    let t = TempDir::new();
    t.folder("/shaderc");
    make_fifo(&t.at("/shaderc/job"), 0o600).expect("a FIFO");
    let (done, read) = mpsc::channel();
    let folder = t.at("/shaderc");
    std::thread::spawn(move || done.send(read_regular_in(&folder, b"job", 64 * 1024)));
    let read = read.recv_timeout(Duration::from_secs(20));
    let why = read.expect("no wait").expect_err("a refusal");
    assert!(why.contains("not a regular file"), "{why}");
}

#[test]
fn a_link_for_the_job_or_for_its_folder_is_not_followed() {
    let t = TempDir::new();
    t.folder("/shaderc");
    t.write("/secret/job", "id 1\npreset /root-only\n");
    t.link("/shaderc/job", "/secret/job");
    let read = |folder: &str| read_regular_in(&t.at(folder), b"job", 64 * 1024);
    assert!(read("/shaderc").is_err());
    // The folder swapped for a link to another folder that holds a file named job.
    t.link("/swapped", "/secret");
    let why = read("/swapped").expect_err("a refusal");
    assert!(why.contains("no link followed"), "{why}");
}

#[test]
fn a_log_file_is_made_for_its_user_in_an_owner_only_folder_only() {
    let t = TempDir::new();
    t.folder("/log");
    assert_eq!(t.give("overlay.log"), Ok(()));
    assert_eq!(t.mode("/log/overlay.log"), 0o644);
    // One that is there keeps what it holds and takes the mode.
    t.write("/log/nano.log", "kept\n");
    t.set_mode("/log/nano.log", 0o600);
    assert_eq!(t.give("nano.log"), Ok(()));
    assert_eq!(t.mode("/log/nano.log"), 0o644);
    assert_eq!(t.log("nano.log"), "kept\n");
    // A link in the folder is not followed: the name is dropped and the log remade, the link's target untouched, and
    // nothing made through a dangling one.
    t.write("/victim", "root's\n");
    t.set_mode("/victim", 0o600);
    t.link("/log/rescue.log", "/victim");
    assert_eq!(t.give("rescue.log"), Ok(()));
    assert_eq!(t.mode("/victim"), 0o600);
    assert_eq!(t.mode("/log/rescue.log"), 0o644);
    assert!(t.about("/log/rescue.log").expect("a log").is_file());
    t.link("/log/game.log", "/made");
    assert_eq!(t.give("game.log"), Ok(()));
    assert!(t.about("/made").is_none());
    // A second name of another file (a hard link): only this name goes, the other file keeps its mode and contents, and
    // the log is a fresh file.
    let (victim, stage) = (t.at("/victim"), t.at("/log/stage.log"));
    fs::hard_link(path(&victim), path(&stage)).expect("a hard link");
    assert_eq!(t.give("stage.log"), Ok(()));
    assert_eq!(t.mode("/victim"), 0o600);
    assert_eq!(t.about("/victim").expect("the victim").nlink(), 1);
    assert_eq!(t.log("stage.log"), "");
    // A FIFO and an empty folder under a log's name are dropped the same way, without waiting on the FIFO.
    make_fifo(&t.at("/log/fifo.log"), 0o600).expect("a FIFO");
    assert_eq!(t.give("fifo.log"), Ok(()));
    t.folder("/log/dir.log");
    assert_eq!(t.give("dir.log"), Ok(()));
    // Another owner's regular file renamed in (one name, no link): never handed over. It is dropped and the log remade
    // as uid's, empty; the renamed inode is not the log. (Root only: the test must chown.)
    if is_root() {
        t.write("/props-secret", "root's\n");
        // Kept open, so that the new file cannot get its number.
        let before = File::open(path(&t.at("/props-secret"))).expect("a file");
        t.rename("/props-secret", "/log/renamed.log");
        let nanos = Owner {
            uid: 1000,
            gid: 1000,
            mode: 0o644,
        };
        let given = give_file_in(&t.at("/log"), b"renamed.log", nanos);
        assert_eq!(given, Ok(()));
        let log = t.about("/log/renamed.log").expect("a log");
        assert_eq!(log.uid(), 1000);
        assert_ne!(log.ino(), before.metadata().expect("still open").ino());
        assert_eq!(t.log("renamed.log"), "");
        // And a file already uid's keeps its contents (nano.log above, as the test's own user): only its mode is set.
    }
    // A folder others can write is nobody's own: a file there could be swapped under root. (The folder Nano's logs live
    // in is nano's own 0700, which is taken; a test running as one user cannot make a folder another user's to show
    // it.)
    t.set_mode("/log", 0o777);
    let why = t.give("new.log").expect_err("a refusal");
    assert!(why.contains("only its owner can write"), "{why}");
    assert!(t.about("/log/new.log").is_none());
}

/// Another owner's regular file renamed into the log folder, as any user can run it (host tests run as the runner user,
/// not root, so the root-only case in the test above never runs in CI): the test's own file is another owner's for the
/// next uid. It is dropped, never handed over: the remade log's chown to that uid then fails (EPERM, not root; as root
/// it is made that uid's), but the renamed inode lost its name in the folder and kept its owner and contents. An open
/// descriptor keeps that inode alive, so the remade file cannot reuse its number.
#[test]
fn another_owners_file_renamed_in_is_dropped_not_handed_over() {
    let t = TempDir::new();
    t.folder("/log");
    t.write("/props-secret", "secret\n");
    let kept = File::open(path(&t.at("/props-secret"))).expect("a file");
    let before = kept.metadata().expect("a file");
    t.rename("/props-secret", "/log/renamed.log");
    let mut want = mine(0o644);
    want.uid += 1;
    let given = give_file_in(&t.at("/log"), b"renamed.log", want);
    assert_eq!(given.is_ok(), is_root(), "{given:?}");
    let log = t.about("/log/renamed.log").expect("a log");
    assert!(log.is_file());
    assert_ne!(log.ino(), before.ino());
    assert_eq!(t.log("renamed.log"), "");
    let after = kept.metadata().expect("still open");
    assert_eq!(after.nlink(), 0);
    assert_eq!(after.uid(), before.uid());
    assert_eq!(after.mode(), before.mode());
    assert_eq!(io_read(kept), "secret\n");
}

fn io_read(file: File) -> String {
    std::io::read_to_string(file).expect("its text")
}

/// The same by its folder: the log folder of the user the file is for is taken, as Nano's is.
#[test]
fn a_folder_of_the_files_user_is_taken_and_another_users_is_not() {
    if !is_root() {
        return;
    }
    let t = TempDir::new();
    t.folder("/log");
    let nanos = |mode| Owner {
        uid: 1000,
        gid: 1000,
        mode,
    };
    assert_eq!(own_dir(&t.at("/log"), nanos(0o700)), Ok(()));
    let give = |want| give_file_in(&t.at("/log"), b"nano.log", want);
    assert_eq!(give(nanos(0o644)), Ok(()));
    let games = Owner {
        uid: 1001,
        ..nanos(0o644)
    };
    let why = give(games).expect_err("a refusal");
    assert!(why.contains("(owner 1000, mode 0700)"), "{why}");
}
