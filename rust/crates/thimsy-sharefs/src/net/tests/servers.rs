// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! What every server must do.

use std::fs::{self, File, FileTimes};
use std::time::{Duration, UNIX_EPOCH};

use thimsy_base::sys::{EBUSY, EEXIST, EIO, ENOENT, ENOTEMPTY};

use super::share::{Kind, Share};
use super::{Client, content, find, names_of, probed};
use crate::core::backend::Backend;
use crate::core::secret::Secret;

/// 2020-01-02 03:04:05 UTC
pub const OLD_TIME: i64 = 1_577_934_245;
/// Its midnight: LIST gives an old file's date alone.
const OLD_DAY: i64 = 1_577_923_200;

pub fn make_old(path: &std::path::Path) {
    let old = UNIX_EPOCH + Duration::from_secs(OLD_TIME as u64);
    let times = FileTimes::new().set_accessed(old).set_modified(old);
    let file = File::options().write(true).open(path).unwrap();
    file.set_times(times).unwrap();
}

fn sign_in(s: &mut Share) {
    s.put("file.txt", "x");
    assert_eq!(probed(s.options()), "");
    let mut o = s.options();
    o.password = Secret::from_bytes(b"wrong");
    assert_eq!(probed(o), "signin");
    let mut o = s.options();
    o.user.clear();
    o.password = Secret::default();
    assert_eq!(probed(o), "signin");
    let mut o = s.options();
    o.path = b"My share/none".to_vec();
    assert_eq!(probed(o), "notfound");
    if !s.dav() {
        let mut o = s.options();
        o.path = b"My share/file.txt".to_vec();
        assert_eq!(probed(o), "notfound");
    }
    s.stop();
    assert_eq!(probed(s.options()), "unreachable");
}

fn names(s: &mut Share) {
    let odd = [
        "a b (USA).iso",
        "caf\u{e9} \u{65e5}\u{672c}.zip",
        "100% #1 + more?.txt",
        "x%20y.bin",
        "Tom & Jerry <3>.bin",
        "a; b.bin",
        "it's \"it\".7z",
    ];
    const DIR: &str = "Caf\u{e9} #1 & 100%";
    const INNER: &str = "An + inner folder";
    s.make(&format!("{DIR}/{INNER}"));
    for n in odd {
        let path = format!("{DIR}/{n}");
        s.put(&path, format!("in {n}"));
        make_old(&s.root().join(path));
    }
    let mut c = Client::signed_in(s);
    let top = c.list_of("/");
    assert_eq!(names_of(&top), [DIR]);
    assert!(top[0].dir);
    let l = c.list_of(&format!("/{DIR}"));
    assert_eq!(l.len(), odd.len() + 1);
    assert!(find(&l, INNER).dir);
    assert_eq!(c.list_of(&format!("/{DIR}/{INNER}")), []);
    for n in odd {
        let path = format!("/{DIR}/{n}");
        let e = find(&l, n);
        assert!(!e.dir, "{n}");
        assert_eq!(e.size, n.len() as u64 + 3, "{n}");
        let time = if s.kind == Kind::OldFtp {
            OLD_DAY
        } else {
            OLD_TIME
        };
        assert_eq!(e.mtime, time, "{n}");
        assert_eq!(c.whole(&path), format!("in {n}").as_bytes());
        assert_eq!(c.stat(path.as_bytes()).unwrap().size, e.size, "{n}");
    }
    assert_eq!(c.stat(format!("/{DIR}/none").as_bytes()), Err(ENOENT));
}

fn reads(s: &mut Share) {
    const ROM: &str = "/games/rom.bin";
    let data = content(300_000);
    s.make("games");
    s.put("games/rom.bin", &data);
    s.put("games/empty.bin", "");
    let mut c = Client::signed_in(s);
    assert!(c.part(ROM, 0, 1000) == data[..1000]);
    assert!(c.part(ROM, 12345, 100_000) == data[12345..112_345]);
    assert!(c.part(ROM, 0, 300_000) == data);
    assert!(c.part(ROM, 299_000, 5000) == data[299_000..]); // over the end
    assert_eq!(c.part(ROM, 300_000, 10), b""); // at the end
    assert_eq!(c.part(ROM, 400_000, 10), b""); // past it
    assert_eq!(c.part("/games/empty.bin", 0, 10), b"");
    assert_eq!(c.read(b"/games/none.bin", 0, 10), Err(ENOENT));
    // The file system over it: a whole file in the pieces the kernel asks for.
    let mut fs = c.fs(&s.spool());
    let fh = fs.open(ROM.as_bytes(), false, false).unwrap();
    let mut buf = vec![0; 128 * 1024];
    let mut got = vec![];
    loop {
        let n = fs.read(fh, &mut buf, got.len() as u64).unwrap();
        if n == 0 {
            break;
        }
        got.extend_from_slice(&buf[..n]);
    }
    assert!(got == data);
    assert_eq!(fs.release(fh), Ok(()));
}

fn writes(s: &mut Share) {
    s.make("saves");
    s.put("saves/old.sav", "a longer save than the new one");
    let mut c = Client::signed_in(s);
    assert_eq!(c.store("/saves/new #1.sav", b"new", false), Ok(()));
    assert_eq!(s.get("saves/new #1.sav"), b"new");
    assert_eq!(c.store("/saves/old.sav", b"shorter", true), Ok(()));
    assert_eq!(s.get("saves/old.sav"), b"shorter");
    assert!(!s.there("saves/.old.sav.thimsy-part"));
    assert_eq!(c.store("/saves/empty.sav", b"", false), Ok(()));
    assert!(s.there("saves/empty.sav"));
    let big = content(3 * 1024 * 1024 + 1);
    assert_eq!(c.store("/saves/big.sav", &big, false), Ok(()));
    assert!(s.get("saves/big.sav") == big);
    assert!(c.store("/none/x.sav", b"x", false).is_err());
}

/// Changes in a folder that was just listed: an FTP connection is still in it then, and what is named from the share's
/// folder must not be looked for from there.
fn changes_in_a_listed_folder(s: &mut Share) {
    s.make("games/games");
    s.put("games/a.bin", "a");
    s.put("games/games/a.bin", "another");
    s.put("games/x.sav", "old");
    s.put("games/x.tmp", "new");
    let mut c = Client::signed_in(s);
    c.list_of("/games");
    assert_eq!(c.remove_file(b"/games/a.bin"), Ok(()));
    assert!(!s.there("games/a.bin"));
    assert_eq!(s.get("games/games/a.bin"), b"another");
    c.list_of("/games");
    assert_eq!(c.make_dir(b"/games/new #1"), Ok(()));
    assert!(s.root().join("games/new #1").is_dir());
    c.list_of("/games/new #1");
    assert_eq!(c.remove_dir(b"/games/new #1"), Ok(()));
    assert!(!s.there("games/new #1"));
    // A save written beside the old one and renamed over it.
    c.list_of("/games");
    assert_eq!(
        c.move_to("/games/x.tmp", "/games/x.sav", false, true),
        Ok(())
    );
    assert_eq!(s.get("games/x.sav"), b"new");
    assert!(!s.there("games/x.tmp"));
    // Nothing to rename: what is there stays.
    c.list_of("/games");
    assert!(
        c.move_to("/games/none.tmp", "/games/x.sav", false, true)
            .is_err()
    );
    assert_eq!(s.get("games/x.sav"), b"new");
    if s.dav() {
        assert_eq!(
            c.move_to("/games/games/a.bin", "/games/x.sav", false, false),
            Err(EEXIST)
        );
        assert_eq!(c.make_dir(b"/games/games"), Err(EEXIST));
    }
    c.list_of("/games");
    assert_eq!(
        c.move_to("/games/games", "/moved here", true, false),
        Ok(())
    );
    assert_eq!(s.get("moved here/a.bin"), b"another");
    // Where the server refuses to rename onto a file (share.rs): taken away first.
    s.make("strict");
    s.put("strict/y.sav", "old");
    s.put("strict/y.tmp", "new");
    c.list_of("/strict");
    assert_eq!(
        c.move_to("/strict/y.tmp", "/strict/y.sav", false, true),
        Ok(())
    );
    assert_eq!(s.get("strict/y.sav"), b"new");
    // Stored onto a file there, with a part left from an earlier store that broke.
    s.put("strict/.y.sav.thimsy-part", "ha");
    assert_eq!(c.store("/strict/y.sav", b"newer", true), Ok(()));
    assert_eq!(s.get("strict/y.sav"), b"newer");
    assert!(!s.there("strict/.y.sav.thimsy-part"));
    // Neither says how much room it has.
    assert_eq!(c.space(), None);
}

/// How an old save is kept until the new one is whole, on WebDAV servers that allow less than all.
fn an_old_save_is_kept_until_the_new_one_is_whole(s: &mut Share) {
    let part = |dir: &str| format!("{dir}/.x.sav.thimsy-part");
    let save = |dir: &str| format!("{dir}/x.sav");
    for dir in [
        "no moves",
        "no parts",
        "no puts",
        "stuck",
        "slow moves",
        "remote.php/dav",
    ] {
        s.make(dir);
        s.put(&save(dir), "old");
    }
    let mut c = Client::signed_in(s);
    // Written beside and renamed: nothing else can replace a file that must not be stored over.
    assert!(c.store("/no puts/x.sav", b"new", false).is_err());
    assert_eq!(s.get(&save("no puts")), b"old");
    assert_eq!(c.store("/no puts/x.sav", b"new", true), Ok(()));
    assert_eq!(s.get(&save("no puts")), b"new");
    assert!(!s.there(&part("no puts")));
    // Not renamed: stored in place, and nothing stays beside.
    assert_eq!(c.store("/no moves/x.sav", b"new", true), Ok(()));
    assert_eq!(s.get(&save("no moves")), b"new");
    assert!(!s.there(&part("no moves")));
    // The name beside is refused: in place, once nothing is there under it.
    s.put(&part("no parts"), "ha");
    assert_eq!(c.store("/no parts/x.sav", b"new", true), Ok(()));
    assert_eq!(s.get(&save("no parts")), b"new");
    assert!(!s.there(&part("no parts")));
    // What is there cannot be taken away, as while the server has it open: the old file stays.
    s.put(&part("stuck"), "ha");
    assert_eq!(c.store("/stuck/x.sav", b"new", true), Err(EBUSY));
    assert_eq!(s.get(&save("stuck")), b"old");
    // The MOVE may still be done: not stored over the name it gives.
    assert_eq!(c.store("/slow moves/x.sav", b"new", true), Err(EIO));
    assert_eq!(s.get(&save("slow moves")), b"old");
    assert_eq!(s.get(&part("slow moves")), b"new");
    // Nextcloud's address: stored in place, so what lies beside is not touched.
    let mut o = s.options();
    o.path = b"My share/remote.php/dav".to_vec();
    let mut cloud = Client::new(o);
    assert_eq!(cloud.probed(), "");
    s.put(&part("remote.php/dav"), "ha");
    assert_eq!(cloud.store("/x.sav", b"new", true), Ok(()));
    assert_eq!(s.get(&save("remote.php/dav")), b"new");
    assert!(s.there(&part("remote.php/dav")));
}

/// An FTP server on which nothing is renamed or deleted: in place, from the third save on without a part.
fn where_nothing_is_deleted_one_part_stays(s: &mut Share) {
    s.make("keep");
    s.put("keep/x.sav", "old");
    let mut c = Client::signed_in(s);
    for save in ["new", "newer", "the newest"] {
        assert_eq!(c.store("/keep/x.sav", save.as_bytes(), true), Ok(()));
        assert_eq!(s.get("keep/x.sav"), save.as_bytes());
    }
    assert_eq!(s.get("keep/.x.sav.thimsy-part"), b"newer");
}

/// A folder goes only when the server says that nothing is in it.
fn folders_go_only_when_empty(s: &mut Share) {
    s.make("full #1/inner");
    s.put("full #1/inner/a.sav", "a save");
    s.make("empty #1");
    let mut c = Client::signed_in(s);
    let mut fs = c.fs(&s.spool());
    assert_eq!(fs.rmdir(b"/full #1"), Err(ENOTEMPTY));
    assert_eq!(fs.rmdir(b"/full #1/inner"), Err(ENOTEMPTY));
    assert_eq!(s.get("full #1/inner/a.sav"), b"a save");
    assert_eq!(fs.rmdir(b"/empty #1"), Ok(()));
    assert!(!s.there("empty #1"));
    assert_eq!(fs.rmdir(b"/none"), Err(ENOENT));
    if s.dav() {
        assert_eq!(c.stat(b"/none/a.sav"), Err(ENOENT));
    }
}

fn a_big_folder(s: &mut Share) {
    const FILES: usize = 3000;
    s.make("roms");
    for i in 0..FILES {
        fs::write(s.root().join(format!("roms/Game {i} (USA).zip")), "").unwrap();
    }
    let mut c = Client::signed_in(s);
    let l = c.list_of("/roms");
    assert_eq!(l.len(), FILES);
    find(&l, "Game 0 (USA).zip");
    find(&l, "Game 2999 (USA).zip");
}

pub fn on(kind: Kind, check: fn(&mut Share)) {
    if let Some(mut share) = Share::start(kind) {
        check(&mut share);
    }
}

/// Each check on servers of these kinds, as a test of its own.
macro_rules! on_each {
    ($($module:ident $kind:ident { $($check:ident,)* })*) => {
        $(mod $module {
            use crate::net::tests::servers::on;
            use crate::net::tests::share::Kind;
            $(#[test]
            fn $check() {
                on(Kind::$kind, super::$check);
            })*
        })*
    };
}
pub(super) use on_each;

fn lists_with_list(s: &mut Share) {
    s.put("a.txt", "a");
    let mut c = Client::of(s);
    assert_eq!(c.list_of("/").len(), 1);
    assert_eq!(c.list_of("/").len(), 1);
    let sent = s.commands();
    assert!(sent.contains("\"LIST"), "{sent}");
    // Asked for MLSD once, then never again.
    assert!(sent.matches("\"MLSD").count() <= 1, "{sent}");
}

/// The folder's listing alone could be a padded one; the share's own, read first, shows that it is not.
fn a_name_that_starts_with_a_space_is_the_files(s: &mut Share) {
    s.make("snes");
    s.put("snes/ Aladdin.zip", "game");
    let mut c = Client::signed_in(s);
    let l = c.list_of("/snes");
    assert_eq!(names_of(&l), [" Aladdin.zip"]);
    assert_eq!(c.remove_file(b"/snes/ Aladdin.zip"), Ok(()));
    assert!(!s.there("snes/ Aladdin.zip"));
}

on_each! {
    dav Dav {
        sign_in,
        names,
        reads,
        writes,
        changes_in_a_listed_folder,
        folders_go_only_when_empty,
        a_big_folder,
        an_old_save_is_kept_until_the_new_one_is_whole,
    }
    ftp Ftp {
        sign_in,
        names,
        reads,
        writes,
        changes_in_a_listed_folder,
        folders_go_only_when_empty,
        a_big_folder,
        where_nothing_is_deleted_one_part_stays,
    }
    old_ftp OldFtp {
        sign_in,
        names,
        reads,
        writes,
        changes_in_a_listed_folder,
        folders_go_only_when_empty,
        a_big_folder,
        where_nothing_is_deleted_one_part_stays,
        lists_with_list,
        a_name_that_starts_with_a_space_is_the_files,
    }
}
