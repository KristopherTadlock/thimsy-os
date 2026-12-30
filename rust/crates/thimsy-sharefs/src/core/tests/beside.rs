// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! How new content takes a file's place.

use std::collections::{BTreeMap, BTreeSet, VecDeque};
use std::fs::File;

use thimsy_base::sys::{EACCES, EBUSY, EHOSTUNREACH, EIO, ENOENT, ENOSPC};

use crate::core::backend::Upload;
use crate::core::store_beside::{Step, StoreBeside, StoreSteps, Undone};
use crate::core::types::Result;

/// A server's folder and what it allows. The part of /x.sav is /.x.sav.thimsy-part.
struct FakeSteps {
    files: BTreeMap<String, String>,
    /// in use on the server
    locked: BTreeSet<String>,
    /// the next stores of a part end after so many bytes
    breaks_part_at: VecDeque<u64>,
    /// bytes for all files
    disk: u64,
    says_full: bool,
    /// takes away what it had no room for, and says only "500"
    tidies_up: bool,
    /// a virus scanner opens each part that was stored (locked)
    scans_parts: bool,
    away: bool,
    refuses_parts: bool,
    renames_nothing: bool,
    deletes_nothing: bool,
    deletes_later: bool,
    loses_the_old_one: bool,
    answer_lost: bool,
    breaks_in_place: bool,
    look_error: Option<i32>,
    part_puts: u32,
    in_place_puts: u32,
}

fn text(path: &[u8]) -> String {
    String::from_utf8(path.to_vec()).unwrap()
}

impl StoreSteps for FakeSteps {
    fn put(&mut self, path: &[u8], u: Upload) -> Step {
        let path = text(path);
        let part = path.contains(".thimsy-part");
        *(if part {
            &mut self.part_puts
        } else {
            &mut self.in_place_puts
        }) += 1;
        if self.away {
            return Err(Undone::Failed(EHOSTUNREACH));
        }
        if part && self.refuses_parts || self.locked.contains(&path) {
            return Err(Undone::Refused(EACCES));
        }
        self.files.insert(path.clone(), String::new()); // emptied first
        let others: usize = self.files.values().map(String::len).sum();
        let room = self.disk.saturating_sub(others as u64);
        let breaks = if part {
            self.breaks_part_at.pop_front()
        } else {
            None
        };
        let mut stored = u.size.min(room).min(breaks.unwrap_or(u64::MAX)) as usize;
        let broke = !part && self.breaks_in_place;
        if broke {
            stored /= 2;
        }
        let letter = char::from(b'a' + u.content as u8).to_string();
        self.files.insert(path.clone(), letter.repeat(stored));
        if broke {
            return Err(Undone::Failed(EIO));
        }
        if stored as u64 == u.size {
            if part && self.scans_parts {
                self.locked.insert(path);
            }
            return Ok(());
        }
        if self.tidies_up {
            self.files.remove(&path);
            return Err(Undone::Refused(EIO));
        }
        if self.says_full {
            return Err(Undone::NoRoom(ENOSPC));
        }
        Err(Undone::CutShort(EIO))
    }

    fn move_over(&mut self, from: &[u8], to: &[u8]) -> Step {
        let (from, to) = (text(from), text(to));
        if self.renames_nothing || !self.files.contains_key(&from) || self.locked.contains(&from) {
            return Err(Undone::Refused(EACCES));
        }
        if self.loses_the_old_one {
            // DELE done, then no answer to what follows.
            self.files.remove(&to);
            return Err(Undone::Failed(EIO));
        }
        let content = self.files.remove(&from).unwrap();
        self.files.insert(to, content);
        if self.answer_lost {
            return Err(Undone::Failed(EIO));
        }
        Ok(())
    }

    fn drop_file(&mut self, path: &[u8]) -> Step {
        let path = text(path);
        if self.deletes_later {
            return Err(Undone::Failed(EBUSY));
        }
        if self.deletes_nothing || self.locked.contains(&path) {
            return Err(Undone::Refused(EACCES));
        }
        match self.files.remove(&path) {
            Some(_) => Ok(()),
            None => Err(Undone::Refused(EACCES)),
        }
    }

    fn look(&mut self, path: &[u8]) -> Result<u64> {
        if let Some(e) = self.look_error {
            return Err(e);
        }
        let file = self.files.get(&text(path)).ok_or(ENOENT)?;
        Ok(file.len() as u64)
    }
}

const X: &str = "/x.sav";
const PART: &str = "/.x.sav.thimsy-part";

struct Rig {
    server: FakeSteps,
    beside: StoreBeside,
    /// never read: only its number of bytes counts here
    file: File,
}

impl Rig {
    fn new() -> Self {
        Self {
            server: FakeSteps {
                files: BTreeMap::from([(X.to_owned(), "old save".to_owned())]),
                locked: BTreeSet::new(),
                breaks_part_at: VecDeque::new(),
                disk: 1 << 20,
                says_full: false,
                tidies_up: false,
                scans_parts: false,
                away: false,
                refuses_parts: false,
                renames_nothing: false,
                deletes_nothing: false,
                deletes_later: false,
                loses_the_old_one: false,
                answer_lost: false,
                breaks_in_place: false,
                look_error: None,
                part_puts: 0,
                in_place_puts: 0,
            },
            beside: StoreBeside::default(),
            file: File::open("/dev/null").unwrap(),
        }
    }

    /// Content number c is so many of the letter c after 'a'.
    fn store_as(&mut self, path: &str, content: u64, size: u64) -> Result<()> {
        let u = Upload {
            file: &self.file,
            size,
            keep_old: true,
            content,
        };
        self.beside.store(&mut self.server, path.as_bytes(), u)
    }

    fn store(&mut self, content: u64, size: u64) -> Result<()> {
        self.store_as(X, content, size)
    }

    fn file(&self, path: &str) -> Option<&str> {
        self.server.files.get(path).map(String::as_str)
    }

    fn files(&self) -> usize {
        self.server.files.len()
    }
}

const TWELVE_B: Option<&str> = Some("bbbbbbbbbbbb");

#[test]
fn the_new_content_takes_the_name_when_it_is_whole() {
    let mut r = Rig::new();
    assert_eq!(r.store(1, 12), Ok(()));
    assert_eq!(r.file(X), TWELVE_B);
    assert_eq!(r.files(), 1);
    assert_eq!(r.server.in_place_puts, 0);
    r.server.away = true;
    assert_eq!(r.store(2, 5), Err(EHOSTUNREACH));
    assert_eq!(r.file(X), TWELVE_B);
}

/// Windows' FTP and WebDAV servers, while the connection that broke is still open to them.
#[test]
fn a_part_in_use_is_busy_and_the_old_file_stays() {
    let mut r = Rig::new();
    r.server.files.insert(PART.to_owned(), "ha".to_owned());
    r.server.locked.insert(PART.to_owned());
    assert_eq!(r.store(1, 5), Err(EBUSY));
    assert_eq!(r.server.in_place_puts, 0);
    r.server.look_error = Some(EIO); // not known what is there
    assert_eq!(r.store(1, 5), Err(EIO));
    assert_eq!(r.server.in_place_puts, 0);
    assert_eq!(r.file(X), Some("old save"));
    r.server.look_error = None;
    r.server.locked.clear();
    assert_eq!(r.store(1, 5), Ok(()));
    assert_eq!(r.file(X), Some("bbbbb"));
}

#[test]
fn a_server_that_takes_no_other_name_is_written_to_in_place() {
    let mut r = Rig::new();
    r.server.refuses_parts = true;
    assert_eq!(r.store(1, 12), Ok(()));
    assert_eq!(r.file(X), TWELVE_B);
    // One left from another day is taken away first.
    r.server.files.insert(PART.to_owned(), "ha".to_owned());
    assert_eq!(r.store(2, 5), Ok(()));
    assert_eq!(r.file(X), Some("ccccc"));
    assert_eq!(r.file(PART), None);
}

/// The old file taken away for the rename, and the Wi-Fi gone before the rename.
#[test]
fn a_try_again_keeps_the_only_whole_copy() {
    let mut r = Rig::new();
    r.server.loses_the_old_one = true;
    assert_eq!(r.store(1, 12), Err(EIO));
    assert_eq!(r.file(X), None);
    r.server.look_error = Some(EHOSTUNREACH);
    assert_eq!(r.store(1, 12), Err(EHOSTUNREACH));
    r.server.look_error = None;
    r.server.loses_the_old_one = false;
    assert_eq!(r.store(1, 12), Ok(()));
    assert_eq!(r.server.part_puts, 1);
    assert_eq!(r.file(X), TWELVE_B);
    assert_eq!(r.files(), 1);
}

/// The same, and by the next try the program has saved something else, and that breaks too.
#[test]
fn the_only_whole_copy_gets_its_name_before_newer_content_is_stored() {
    let mut r = Rig::new();
    r.server.loses_the_old_one = true;
    assert_eq!(r.store(1, 12), Err(EIO));
    assert_eq!(r.file(X), None);
    r.server.loses_the_old_one = false;
    r.server.breaks_part_at = [2].into();
    assert_eq!(r.store(2, 5), Err(EIO));
    assert_eq!(r.file(X), TWELVE_B);
    assert_eq!(r.store(2, 5), Ok(()));
    assert_eq!(r.file(X), Some("ccccc"));
    assert_eq!(r.files(), 1);
    assert_eq!(r.server.in_place_puts, 0);
}

#[test]
fn another_files_store_does_not_make_it_forget_the_only_whole_copy() {
    let mut r = Rig::new();
    r.server.loses_the_old_one = true;
    assert_eq!(r.store(1, 12), Err(EIO));
    r.server.loses_the_old_one = false;
    assert_eq!(r.store_as("/y.sav", 2, 5), Ok(()));
    assert_eq!(r.server.part_puts, 2);
    assert_eq!(r.store(1, 12), Ok(()));
    assert_eq!(r.server.part_puts, 2);
    assert_eq!(r.file(X), TWELVE_B);
    assert_eq!(r.file("/y.sav"), Some("ccccc"));
}

/// Renames nothing, and the store in place breaks.
#[test]
fn a_try_again_in_place_leaves_the_whole_part_alone() {
    let mut r = Rig::new();
    r.server.renames_nothing = true;
    r.server.breaks_in_place = true;
    for _ in 0..2 {
        assert_eq!(r.store(1, 12), Err(EIO));
        assert_eq!(r.file(PART), TWELVE_B);
    }
    assert_eq!(r.server.part_puts, 1);
    // Something else to save by now.
    r.server.breaks_in_place = false;
    assert_eq!(r.store(2, 12), Ok(()));
    assert_eq!(r.server.part_puts, 2);
    assert_eq!(r.file(X), Some("cccccccccccc"));
    assert_eq!(r.files(), 1);
}

#[test]
fn a_rename_whose_answer_was_lost_is_done_again_from_the_content() {
    let mut r = Rig::new();
    r.server.answer_lost = true;
    assert_eq!(r.store(1, 12), Err(EIO));
    r.server.answer_lost = false;
    assert_eq!(r.store(1, 12), Ok(()));
    assert_eq!(r.server.part_puts, 2);
    assert_eq!(r.server.in_place_puts, 0);
    assert_eq!(r.file(X), TWELVE_B);
    assert_eq!(r.files(), 1);
}

/// 3 bytes free beside an old file of 8. Also where the new content is no longer than the old: on a server with
/// snapshots the emptied file would give no room back.
#[test]
fn a_full_server_keeps_the_old_file() {
    let mut r = Rig::new();
    r.server.disk = 11;
    for says in [true, false] {
        r.server.says_full = says;
        for size in [9, 8] {
            assert_eq!(r.store(size, size), Err(if says { ENOSPC } else { EIO }));
            assert_eq!(r.file(X), Some("old save"));
            assert_eq!(r.file(PART), None); // it would take the last room
        }
    }
    assert_eq!(r.server.in_place_puts, 0);
}

/// A WebDAV server's 500 is for a name it does not take, or for what it could not finish.
#[test]
fn a_full_server_that_tidies_up_is_not_one_that_refuses_the_name() {
    let mut r = Rig::new();
    r.server.tidies_up = true;
    r.server.disk = 11;
    assert_eq!(r.store(1, 10), Err(EIO));
    assert_eq!(r.server.in_place_puts, 0);
    assert_eq!(r.file(X), Some("old save"));
    assert_eq!(r.files(), 1);
}

/// 11 bytes free beside an old file of 8: enough for the part, not for the content twice.
#[test]
fn where_nothing_is_renamed_the_part_makes_room_for_the_content() {
    let mut r = Rig::new();
    r.server.renames_nothing = true;
    r.server.says_full = true;
    r.server.disk = 19;
    assert_eq!(r.store(1, 10), Ok(()));
    assert_eq!(r.file(X), Some("bbbbbbbbbb"));
    assert_eq!(r.files(), 1);
}

#[test]
fn a_store_that_breaks_leaves_no_part() {
    let mut r = Rig::new();
    r.server.breaks_part_at = [4].into();
    assert_eq!(r.store(1, 8), Err(EIO));
    assert_eq!(r.file(X), Some("old save"));
    assert_eq!(r.files(), 1);
    assert_eq!(r.store(1, 8), Ok(()));
    assert_eq!(r.server.in_place_puts, 0);
    assert_eq!(r.file(X), Some("bbbbbbbb"));
}

/// Files may be written there, but neither renamed nor deleted.
#[test]
fn no_more_parts_are_left_where_nothing_can_be_deleted() {
    let mut r = Rig::new();
    r.server.renames_nothing = true;
    r.server.deletes_nothing = true;
    assert_eq!(r.store(1, 12), Ok(()));
    assert_eq!(r.store(2, 5), Ok(()));
    assert_eq!(r.server.part_puts, 2);
    assert_eq!(r.store(3, 6), Ok(()));
    assert_eq!(r.store_as("/y.sav", 4, 7), Ok(()));
    assert_eq!(r.server.part_puts, 2);
    assert_eq!(r.file(X), Some("dddddd"));
    assert_eq!(r.file("/y.sav"), Some("eeeeeee"));
    assert_eq!(r.files(), 3);
}

/// Two saves at once, each part opened by a virus scanner that lets go a moment later.
#[test]
fn a_part_that_was_in_use_for_a_moment_does_not_end_the_safe_way() {
    let mut r = Rig::new();
    r.server.scans_parts = true;
    assert_eq!(r.store(1, 12), Ok(()));
    assert_eq!(r.store_as("/y.sav", 2, 5), Ok(()));
    assert_eq!(r.server.in_place_puts, 2);
    r.server.scans_parts = false;
    r.server.locked.clear();
    assert_eq!(r.store(3, 6), Ok(()));
    assert_eq!(r.server.in_place_puts, 2);
    assert_eq!(r.file(X), Some("dddddd"));
    assert_eq!(r.file("/y.sav"), Some("ccccc"));
    assert_eq!(r.files(), 2);
}

/// The same on a server that renames but deletes nothing: a rename in between shows that it does.
#[test]
fn a_rename_that_works_clears_what_was_in_use_before() {
    let mut r = Rig::new();
    r.server.deletes_nothing = true;
    for content in [1, 3] {
        r.server.scans_parts = true;
        assert_eq!(r.store(content, 12), Ok(()));
        r.server.scans_parts = false;
        r.server.locked.clear();
        assert_eq!(r.store(content + 1, 5), Ok(()));
        assert_eq!(r.files(), 1);
    }
    assert_eq!(r.server.in_place_puts, 2);
    assert_eq!(r.server.part_puts, 4);
}

/// "Not now" to every DELETE says nothing about the folder, however often.
#[test]
fn a_delete_for_later_does_not_end_the_safe_way() {
    let mut r = Rig::new();
    r.server.renames_nothing = true;
    r.server.deletes_later = true;
    for content in 1..=4 {
        assert_eq!(r.store(content, 5), Ok(()));
    }
    assert_eq!(r.server.part_puts, 4);
    assert_eq!(r.file(X), Some("eeeee"));
}
