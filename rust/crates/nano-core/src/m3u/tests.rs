// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;

fn names() -> StorageNames {
    StorageNames {
        internal: vec![b"/sdcard/".to_vec()],
        volumes: b"/storage/".to_vec(),
        volumes_raw: b"/mnt/media_rw/".to_vec(),
    }
}

fn list(text: &[u8]) -> Playlist {
    Playlist::new(text, b"/storage/AB/Music/mix.m3u", names())
}

fn edit(change: Change, file: &[u8], other: &[u8], direction: i32) -> Edit {
    Edit {
        change,
        file: file.to_vec(),
        other: other.to_vec(),
        direction,
        number: 0,
    }
}

#[test]
fn what_is_not_changed_stays_byte_for_byte() {
    for text in [
        &b"\xef\xbb\xbf#EXTM3U\r\n#EXTINF:1,a\r\na.mp3\r\n\r\nhttp://x/y\r\nlast"[..],
        b"a.mp3\rb.mp3\n\r\n \t\n\xff\xfe\n",
        b"\n",
        b"\r\n\r",
    ] {
        assert_eq!(list(text).text(), text, "{}", text.escape_ascii());
    }
    assert_eq!(list(b"").text(), b"#EXTM3U\n");
    assert_eq!(list(b"\xef\xbb\xbf").text(), b"\xef\xbb\xbf#EXTM3U\n");
}

#[test]
fn a_path_is_cleaned() {
    assert_eq!(clean_path(b"/a//./b/../c/"), b"/a/c");
    assert_eq!(clean_path(b"/../.."), b"/");
    assert_eq!(clean_path(b""), b"/");
}

#[test]
fn a_path_is_on_its_card() {
    let on = |path: &[u8]| storage_of(&names(), path).to_vec();
    assert_eq!(on(b"/sdcard/Music/a"), b"/sdcard/");
    assert_eq!(on(b"/storage/AB/Music/a"), b"/storage/AB");
    assert_eq!(on(b"/mnt/media_rw/AB/a"), b"/mnt/media_rw/AB");
    assert_eq!(on(b"/mnt/shares/Den/a"), b"/mnt/shares/Den");
    assert_eq!(on(b"/data/x/a"), b"/data");
    assert_eq!(on(b"/storage/AB"), b"/storage/AB");
    assert_eq!(on(b""), b"");
}

#[test]
fn an_entry_goes_with_the_lines_about_it() {
    let mut playlist = list(b"#EXTINF:1,a\na.mp3\n# mine\n#EXTINF:2,b\nb.mp3\nc.mp3\n");
    let (a, b) = (b"/storage/AB/Music/a.mp3", b"/storage/AB/Music/b.mp3");
    assert!(playlist.apply(&edit(Change::Move, a, b, 1)));
    assert_eq!(
        playlist.text(),
        b"#EXTINF:2,b\nb.mp3\n# mine\n#EXTINF:1,a\na.mp3\nc.mp3\n"
    );
    assert!(playlist.apply(&edit(Change::Remove, b, b"", 0)));
    assert_eq!(playlist.text(), b"# mine\n#EXTINF:1,a\na.mp3\nc.mp3\n");
}

#[test]
fn a_new_entry_is_written_as_the_others_are() {
    let added = |text: &[u8], file: &[u8]| {
        let mut playlist = list(text);
        let held = playlist.apply(&edit(Change::Add, file, b"", 0));
        held.then(|| playlist.text())
    };
    assert_eq!(
        added(b"x\\a.mp3\n", b"/storage/AB/New/b.mp3").unwrap(),
        b"x\\a.mp3\n..\\New\\b.mp3\n"
    );
    assert_eq!(
        added(b"/storage/AB/a.mp3\n", b"/storage/AB/b.mp3").unwrap(),
        b"/storage/AB/a.mp3\n/storage/AB/b.mp3\n"
    );
    assert_eq!(
        added(b"a.mp3\n", b"/sdcard/b.mp3").unwrap(),
        b"a.mp3\n/sdcard/b.mp3\n"
    );
    assert_eq!(
        added(b"", b"/storage/AB/Music/#1.mp3").unwrap(),
        b"./#1.mp3\n"
    );
    assert_eq!(added(b"", b"/storage/AB/Music/a\nb.mp3"), None);
    assert_eq!(added(b"", b"/storage/AB/Music/a.mp3 "), None);
}

#[test]
fn what_the_file_cannot_hold_is_over_when_it_is_removed() {
    let odd = b"/storage/AB/Music/a\nb.mp3";
    let mut playlist = list(b"c.mp3\n");
    let c = b"/storage/AB/Music/c.mp3";
    let edits = [
        edit(Change::Add, odd, b"", 0),
        edit(Change::Move, odd, c, -1),
        edit(Change::Remove, c, b"", 0),
    ];
    assert_eq!(playlist.apply_all(&edits[..2]), edits[..2]);
    assert_eq!(playlist.apply_all(&edits), edits[..1]);
    let mut files = vec![c.to_vec()];
    lay_over(&mut files, &edits[..2]);
    assert_eq!(files, [odd.to_vec(), c.to_vec()]);
}

#[test]
fn a_scan_takes_nothing_from_the_player() {
    let known = |path: &str, has_changes, last_edit| Known {
        path: path.into(),
        has_changes,
        last_edit,
    };
    let now = [
        known("a", false, 9),
        known("", false, 0),
        known("b", true, 1),
        known("c", true, 1),
        known("d", false, 1),
    ];
    let (merged, differs) = merge_scan(
        &now,
        &[b"b", b"a", b"new", b"gone"],
        5,
        &[(b"gone", 6), (b"new", 5)],
    );
    let expected = [
        Merged::Known(1),
        Merged::Found(0, Some(2)),
        Merged::Known(0),
        Merged::Found(2, None),
        Merged::Known(3),
    ];
    assert_eq!((&merged[..], differs), (&expected[..], true));
    assert_eq!(
        merge_scan(&now[4..], &[b"d"], 5, &[]),
        (vec![Merged::Found(0, Some(0))], false)
    );
}

#[test]
fn a_name_that_every_card_takes() {
    assert_eq!(file_name_for(b"  .a/b\x7f:. ", 120), b"_a_b__");
    assert_eq!(file_name_for(b"...", 120), b"_");
    assert_eq!(file_name_for(b"  ", 120), b"Playlist");
    assert_eq!(
        file_name_for("a\u{e9}\u{e9}".as_bytes(), 4),
        "a\u{e9}".as_bytes()
    );
    assert!(in_card_folder(b"/storage/AB/Thimsy/playlists/a.m3u8"));
    assert!(!in_card_folder(b"/Thimsy/playlists/a.m3u8"));
    assert!(!in_card_folder(b"/storage/AB/xThimsy/playlists/a.m3u8"));
}

#[test]
fn a_moved_list_gets_a_name_of_its_own() {
    let listed = |path: &str, name: &str, files: &[&str]| Listed {
        path: path.into(),
        name: name.into(),
        files: files.iter().map(|f| f.as_bytes().to_vec()).collect(),
    };
    let lists = [
        listed("", "Mix", &["a"]),
        listed("/l/mix.M3U", "Mix", &["b"]),
        listed("", "mix", &["b"]),
        listed("", "Mix", &["a", "c"]),
        listed("", "Mix", &["d"]),
    ];
    let names = names_in_folder(&lists, b"/l/", b"Cube");
    let names: Vec<_> = names
        .iter()
        .map(|n| n.as_deref().map(|n| str::from_utf8(n).unwrap()))
        .collect();
    assert_eq!(
        names,
        [
            Some("Mix (Cube)"),
            None,
            Some("Mix (Cube) 2"),
            Some("Mix (Cube) 3")
        ]
    );
}
