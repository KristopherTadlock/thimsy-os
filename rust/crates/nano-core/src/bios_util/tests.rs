// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use std::cell::RefCell;
use std::os::unix::fs::{PermissionsExt, symlink};
use std::sync::atomic::AtomicBool;

use super::app_file::{AppFolder, Calls, How};
use super::owner::{Maker, Owner, owner_for};
use super::*;
use crate::testing::Folder;

const APP: &str = "data/data/com.a";
static NEVER: AtomicBool = AtomicBool::new(false);

fn number(result: io::Result<impl Sized>) -> i32 {
    result.map_or_else(|e| errno::number(&e), |_| 0)
}

fn mode(folder: &Folder, name: &str) -> u32 {
    let metadata = std::fs::symlink_metadata(folder.path(name)).unwrap();
    metadata.permissions().mode() & 0o7777
}

#[test]
fn a_path_has_a_raw_spelling_and_one_for_apps() {
    for (written, raw) in [
        ("/storage/emulated/0/a", "/data/media/0/a"),
        ("/sdcard", "/data/media/0"),
        ("/sdcardx", "/sdcardx"),
        ("/storage/emulated/10/a", "/data/media/10/a"),
        ("/storage/1234-ABCD/a", "/mnt/media_rw/1234-ABCD/a"),
        ("/storage/self/x", "/storage/self/x"),
        ("/storage/", "/storage/"),
        ("/data/user/0/com.a", "/data/data/com.a"),
        ("a", "a"),
    ] {
        assert_eq!(raw_view(written.as_bytes()), raw.as_bytes(), "{written}");
    }
    assert_eq!(app_view(b"/data/media/0/a"), b"/storage/emulated/0/a");
    assert_eq!(app_view(b"/mnt/media_rw/c/a"), b"/storage/c/a");
    assert_eq!(app_view(b"/data/media/01"), b"/data/media/01");
}

#[test]
fn a_path_that_climbs_or_has_a_control_character_is_not_safe() {
    for path in ["/", "/a//b/", "/a b&'/..x"] {
        assert!(is_safe(path.as_bytes()), "{path}");
    }
    for path in ["", "a", "/a/..", "/./a", "/a\nb", "/a\0"] {
        assert!(!is_safe(path.as_bytes()), "{path}");
        assert_eq!(number(open_dir(path.as_bytes())), errno::EINVAL);
    }
}

#[test]
fn a_drive_is_never_counted_past_its_end() {
    assert_eq!(admit(10, 5, 1, 16), Some(15));
    assert_eq!(admit(10, 5, 2, 16), None);
    assert_eq!(admit(0, u64::MAX, 1, 5), None);
    assert_eq!(admit(u64::MAX, 1, 1, u64::MAX), None);
    assert_eq!((round_up(5, 4), round_up(8, 4), round_up(5, 0)), (8, 8, 5));
}

#[test]
fn whose_a_file_is_by_its_place() {
    let owner = |path: &str, package: &str| owner_for(path.as_bytes(), package.as_bytes(), b"/r");
    assert_eq!(owner("/r/data/data/com.a/x", "com.a"), Owner::AppData);
    assert_eq!(owner("/r/data/data/com.a/x", "com"), Owner::Refused);
    assert_eq!(owner("/r/data/data/com.a/x", ""), Owner::Refused);
    let external = "/r/data/media/0/Android/data/com.a/f";
    assert_eq!(owner(external, "com.a"), Owner::AppExternal);
    assert_eq!(owner(external, "com.b"), Owner::Refused);
    assert_eq!(
        owner("/r/data/media/0/Android/obb/com.a", "com.a"),
        Owner::Refused
    );
    assert_eq!(owner("/r/data/media/0/Games", ""), Owner::Shared);
    assert_eq!(owner("/r/data/media/0", ""), Owner::Refused);
    assert_eq!(owner("/r/mnt/media_rw/card", ""), Owner::None);
    assert_eq!(owner("/mnt/media_rw/card", ""), Owner::Refused);
}

#[test]
fn a_new_file_never_takes_the_place_of_one() {
    let folder = Folder::new();
    folder.make("mnt/media_rw/card");
    folder.write("from", b"text");
    let root = folder.at("");
    let maker = Maker {
        package: b"",
        user: None,
        root: root.strip_suffix(b"/").unwrap(),
        warn: &|line| panic!("{line}"),
    };
    let to = folder.at("mnt/media_rw/card/a/b/f");
    let mut top = Vec::new();
    maker
        .copy(&folder.at("from"), &to, &NEVER, &mut top)
        .unwrap();
    assert_eq!(top, folder.at("mnt/media_rw/card/a"));
    assert_eq!(folder.read("mnt/media_rw/card/a/b/f"), b"text");
    let again = maker.write(b"other", &to, &NEVER, &mut top);
    assert_eq!(number(again), errno::EEXIST);
    let stopped = maker.write(
        b"x",
        &folder.at("mnt/media_rw/card/g"),
        &AtomicBool::new(true),
        &mut top,
    );
    assert_eq!(number(stopped), errno::ECANCELED);
    // A card that is not in is not made, nor is a file elsewhere.
    let no_card = maker.write(b"x", &folder.at("mnt/media_rw/other/g"), &NEVER, &mut top);
    assert_eq!(number(no_card), errno::ENOENT);
    let elsewhere = maker.write(b"x", &folder.at("etc/g"), &NEVER, &mut top);
    assert_eq!(number(elsewhere), errno::EPERM);
    let names = std::fs::read_dir(folder.path("mnt/media_rw/card")).unwrap();
    assert_eq!(names.count(), 1);
}

#[test]
fn a_link_on_the_way_is_not_followed() {
    let folder = Folder::new();
    folder.make(APP);
    folder.make("else");
    symlink(folder.path("else"), folder.path("data/data/com.a/files")).unwrap();
    symlink(folder.path("else"), folder.path("data/data/com.b")).unwrap();
    folder.write("else/x", b"secret");
    let root = folder.at("");
    let root = root.strip_suffix(b"/").unwrap();
    assert_eq!(
        app_file::read(&folder.at("data/data/com.a/files/x"), root),
        None
    );
    assert_eq!(app_file::read(&folder.at("data/data/com.b/x"), root), None);
    let app = app_file::app_folder(&folder.at("data/data/com.b/x"), root);
    assert_eq!(app, AppFolder::Untrusted);
    assert_eq!(app_file::app_folder(b"/etc/x", root), AppFolder::None);
    remove(&folder.at("data/data/com.a/files/x"), false);
    assert_eq!(folder.read("else/x"), b"secret");
}

#[test]
fn a_link_of_the_move_leads_to_the_card() {
    let folder = Folder::new();
    folder.make(APP);
    folder.make("mnt/media_rw/card/emulator_config/a/GC");
    let link = |to: &str, name: &str| symlink(to, folder.path(name)).unwrap();
    link("/storage/card/emulator_config/a/GC/", "data/data/com.a/GC");
    link("/etc", "data/data/com.a/other");
    let root = folder.at("");
    let root = root.strip_suffix(b"/").unwrap();
    let through = |name: &str| through_move_links(&folder.at(name), root);
    let card = folder.at("mnt/media_rw/card/emulator_config/a/GC/x");
    assert_eq!(through("data/data/com.a/GC/x"), card);
    assert_eq!(
        through("data/data/com.a/other/x"),
        folder.at("data/data/com.a/other/x")
    );
    assert_eq!(through_move_links(b"/etc", root), b"/etc");
    assert!(is_card_move_folder(b"/mnt/media_rw/c/emulator_config/a"));
    assert!(!is_card_move_folder(b"/storage/emulated/emulator_config/a"));
    assert!(!is_card_move_folder(b"/storage/c/emulator_config//a"));
}

#[test]
fn an_app_s_file_is_replaced_and_its_backup_goes() {
    let folder = Folder::new();
    folder.make(APP);
    let root = folder.at("");
    let root = root.strip_suffix(b"/").unwrap();
    let asked = RefCell::new(Vec::new());
    let calls = Calls {
        warn: &|line| asked.borrow_mut().push(line.escape_ascii().to_string()),
        restore_label: &|path| {
            let name = base_name(path).escape_ascii().to_string();
            asked.borrow_mut().push(name);
            true
        },
    };
    let write =
        |name: &str, text: &[u8], how| app_file::write(&folder.at(name), text, root, how, calls);
    let file = "data/data/com.a/shared_prefs/p.xml";
    let backup = "data/data/com.a/shared_prefs/p.xml.bak";
    // The app never started, so its folder is made for it.
    write(file, b"one", How::Create).unwrap();
    assert_eq!(asked.take(), ["shared_prefs", "p.xml"]);
    assert_eq!(mode(&folder, file), 0o600);
    assert_eq!(write(file, b"two", How::Create), None);

    std::fs::set_permissions(folder.path(file), PermissionsExt::from_mode(0o640)).unwrap();
    folder.write(backup, b"saved");
    assert!(app_file::is_backup_there(&folder.at(file)));
    assert_eq!(
        app_file::read_prefs(&folder.at(file), root).unwrap(),
        b"saved"
    );
    write(file, b"three", How::Replace).unwrap();
    assert_eq!(
        app_file::read_prefs(&folder.at(file), root).unwrap(),
        b"three"
    );
    assert_eq!(
        (mode(&folder, file), exists(&folder.at(backup))),
        (0o640, false)
    );
    asked.take();

    // Elsewhere a .bak is somebody's copy, but nothing new is made beside it.
    folder.write("data/data/com.a/x.ini.bak", b"copy");
    assert_eq!(write("data/data/com.a/x.ini", b"", How::Create), None);
    write("data/data/com.a/x.ini", b"1", How::Replace).unwrap();
    assert_eq!(folder.read("data/data/com.a/x.ini.bak"), b"copy");
    // Nothing is written through a link.
    symlink(folder.path(file), folder.path("data/data/com.a/link")).unwrap();
    asked.take();
    assert_eq!(write("data/data/com.a/link", b"", How::Replace), None);
    assert!(asked.take()[0].ends_with("/link is not a file"));
    assert_eq!(folder.read(file), b"three");
    assert_eq!(write("data/data/com.none/x", b"", How::Replace), None);
}

#[test]
fn packages_and_their_users() {
    let folder = Folder::new();
    folder.write(
        "list",
        b"com.a 10057 0 /data\nno\ncom.b x\n\xff -1\ncom.c 7",
    );
    let list = packages(&folder.at("list")).unwrap();
    let list: Vec<_> = list.iter().map(|(name, user)| (&name[..], *user)).collect();
    let expected = [
        (&b"com.a"[..], 10057),
        (b"com.b", 0),
        (b"\xff", u32::MAX),
        (b"com.c", 7),
    ];
    assert_eq!(list, expected);
    assert_eq!(packages(&folder.at("")), None);
}

#[test]
fn a_key_of_an_ini_file_is_read_and_set() {
    let main = b"x=0\n[monkey]\nx=1\n[ScummVM]\r\n X = \"/a/\" \r\n[z]\n";
    assert_eq!(ini::main_get(main, b"x"), b"/a");
    assert_eq!(ini::main_get(main, b"y"), b"");
    assert_eq!(ini::main_get(&ini::main_set(main, b"y", b"2"), b"y"), b"2");
    assert_eq!(
        ini::main_set(b"[scummvm]\nz=1", b"y", b"2"),
        b"[scummvm]\nz=1\ny=2\n"
    );
    assert_eq!(ini::main_set(b"[a]", b"y", b"2"), b"[scummvm]\ny=2\n[a]");

    let plain = b"# k=0\n k = 1\r\n[k=3\nk=2 \r\nkk=5";
    assert_eq!(ini::plain_get(plain, b"k"), b"2");
    assert_eq!(
        ini::plain_set(plain, b"k", b"9"),
        b"# k=0\n k = 1\r\n[k=3\nk=9\r\nkk=5"
    );
    assert_eq!(
        ini::plain_set(plain, b"n", b"9"),
        [&plain[..], b"\nn=9\n"].concat()
    );
    assert_eq!(ini::plain_set(b"", b"n", b"9"), b"n=9\n");
}
