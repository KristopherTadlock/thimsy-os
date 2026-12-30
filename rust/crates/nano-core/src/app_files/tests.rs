// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::settings::*;
use super::*;
use crate::testing::Folder;

#[test]
fn a_share_is_told_by_its_spelling() {
    let shares: &[&[u8]] = &[b"nas", b""];
    assert!(on_share(b"/mnt/shares/any/x", shares));
    assert!(on_share(b"/storage/nas/x", shares));
    assert!(!on_share(b"/storage/nas2/x", shares) && !on_share(b"/storage/", shares));
    assert_eq!(lexical(b"/storage/nas/x//", shares), b"/mnt/shares/nas/x");
    assert_eq!(lexical(b"/storage/card/x", shares), b"/mnt/media_rw/card/x");
}

#[test]
fn a_folder_of_many_programs_is_too_broad() {
    for path in [
        "/",
        "/data",
        "/sdcard",
        "/sdcard/ROMs",
        "/sdcard/Android/data",
        "/storage/none-1234",
        "/sdcard/ES-DE",
        "",
    ] {
        assert!(too_broad(path.as_bytes(), false), "{path}");
    }
    assert!(!too_broad(b"/sdcard/ES-DE", true));
    assert!(!too_broad(b"/sdcard/Android/data/com.a", false));
}

#[test]
fn a_move_takes_from_the_emulator_s_own_places() {
    let root = |path: &str| {
        let found = source_root(path.as_bytes(), b"com.a", b"");
        found
            .map(|p| String::from_utf8(p).unwrap())
            .unwrap_or_default()
    };
    assert_eq!(root("/sdcard/Games/x"), "/data/media/0");
    assert_eq!(
        root("/sdcard/android/Data/com.a/files"),
        "/data/media/0/android/Data/com.a"
    );
    assert_eq!(root("/sdcard/Android/data/com.a"), "");
    assert_eq!(root("/sdcard/Android/data/com.b/files"), "");
    assert_eq!(root("/sdcard/Android/OBB/x/y"), "");
    assert_eq!(root("/sdcard/Android/media/x"), "/data/media/0");
    assert_eq!(root("/storage/card-1/x"), "/mnt/media_rw/card-1");
    assert_eq!(root("/storage/card-1"), "");
    assert_eq!(root("/data/user/0/com.a/files"), "/data/data/com.a");
    assert_eq!(root("/data/data/com.b/files"), "");
    assert_eq!(root("/sdcard/x/../y"), "");
}

#[test]
fn the_volume_of_a_folder() {
    let card = |path: &str| card_place(path.as_bytes(), b"/storage/card-1", b"");
    assert_eq!(volume_of(b"/sdcard/x", b""), b"primary");
    assert_eq!(volume_of(b"/storage/card-1/x", b""), b"card-1");
    assert_eq!(volume_of(&tree_uri(b"card-1", b"a b"), b""), b"card-1");
    assert_eq!(volume_of(b"/etc", b""), b"");
    assert_eq!(volume_of(b"card-1", b""), b"");
    assert_eq!(card("/sdcard/x"), CardPlace::Elsewhere);
    assert_eq!(
        card("/storage/CARD-1/Emulator_Config/a"),
        CardPlace::MovedBefore
    );
    assert_eq!(card("/storage/card-1/games"), CardPlace::LeftOnCard);
    assert!(is_app_private_folder(
        b"/storage/card-1/android/data/com.a/f",
        b"/storage/card-1",
        b"com.a",
        b""
    ));
    assert!(!is_app_private_folder(
        b"/storage/card-1/x",
        b"/storage/card-1",
        b"com.a",
        b""
    ));
}

#[test]
fn a_folder_of_saves_holds_nothing_else() {
    let folder = Folder::new();
    folder.make("p-12");
    for name in ["a.dsv", "B.SAV", "p-12/c.ra"] {
        folder.write(name, b"");
    }
    let only = || seedless_saves_only(&folder.at(""));
    assert!(only());
    folder.write("sav", b"");
    assert!(!only());
    std::fs::remove_file(folder.path("sav")).unwrap();
    folder.make("p-12/p1");
    assert!(!only() && !seedless_saves_only(&folder.at("none")));
}

#[test]
fn a_folder_as_a_settings_file_has_it() {
    for (text, folder) in [
        (" \"/sdcard/a/\" \r", "/storage/emulated/0/a"),
        ("'/data/user/0/x'", "/data/data/x"),
        ("\"/a'", "\"/a'"),
        ("\"", "\""),
        ("//", "/"),
        ("  ", ""),
    ] {
        assert_eq!(trim_dir(text.as_bytes()), folder.as_bytes(), "{text}");
    }
    assert_eq!(uri_decode(b"%2F%zz%4"), b"/%zz%4");
    assert_eq!(file_uri("/a é".as_bytes()), b"file:///a%20%C3%A9");
}

#[test]
fn a_picked_folder_stays_in_its_volume() {
    let folder = |id: &str| storage_tree_dir(&[STORAGE_TREE, id.as_bytes()].concat());
    assert_eq!(
        folder("primary%3Aa%2Fb/document/x"),
        b"/storage/emulated/0/a/b"
    );
    assert_eq!(folder("1234-ABCD%3A"), b"/storage/1234-ABCD");
    for bad in [
        "",
        "x",
        "%3Aa",
        "a%2Fb%3Ac",
        "primary%3A..",
        "p%3Aa%2F.%20%2Fb",
        "p%3Aa%0A",
    ] {
        assert!(folder(bad).is_empty(), "{bad}");
    }
    assert_eq!(storage_tree_dir(b"content://other/tree/primary%3Aa"), b"");
}

#[test]
fn paths_in_settings_follow_a_move() {
    let config =
        b"Dreamcast.ContentPath = /old/a/;/older;/old\r\nDreamcast.VMUPath=\"/old\"\nother=/old\n";
    let moved =
        b"Dreamcast.ContentPath = /new/a/;/older;/new\r\nDreamcast.VMUPath=\"/old\"\nother=/old\n";
    assert_eq!(
        flycast_rewrite(config, &[(b"", b"/x"), (b"/old", b"/new")]),
        moved
    );

    let json = br#"{"a":"/old","b":"\/old\/x","c":"/older","d":"x/old/y","e":"/old/x"#;
    let moved = br#"{"a":"/n","b":"\/n\/x","c":"/older","d":"x/old/y","e":"/n/x"#;
    assert_eq!(armsx2_rewrite_json(json, b"/old", b"/n"), moved);

    let ini = b"Cache=/old/x\n[folders]\nBios = bios\nCache = /old/cache\nCards=/old/cards\nResources=/old/resources\n[Other]\nx=/old/y";
    let moved = b"Cache=/old/x\n[folders]\nBios = /b\nCache = /old/cache\nCards=/n/cards\nResources=/old/resources\n[Other]\nx=/old/y";
    assert_eq!(armsx2_rewrite_ini(ini, b"/old", b"/n", b"/b", false), moved);
}

#[test]
fn a_path_of_one_emulator_is_set() {
    assert_eq!(
        vita3k_set_pref_path(b"a: 1\npref-path: /x/\n...", b"/y"),
        b"a: 1\npref-path: /y/\n..."
    );
    assert_eq!(
        vita3k_set_pref_path(b"a: 1\n...\r\n", b"/y"),
        b"a: 1\npref-path: /y/\n...\r\n"
    );
    assert_eq!(vita3k_pref_path(b"a: 1\npref-path: \"/x/\"\r\n"), b"/x");
    let ini = b"[scummvm]\nx=1\n[monkey]\nsavepath=/old/monkey\n[loom]\nsavepath=/other";
    let set = scummvm_set_save_path(ini, b"/old", b"/new");
    let expected =
        b"[scummvm]\nx=1\nsavepath=/new\n[monkey]\nsavepath=/new/monkey\n[loom]\nsavepath=/other";
    assert_eq!(set, expected);
    assert_eq!(scummvm_save_path(&set), b"/new");
    assert_eq!(scummvm_save_path(b"[scummvm]\nsavepath=/saf/x"), b"");
}
