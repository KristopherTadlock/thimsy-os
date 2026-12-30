// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::*;
use crate::testing::Folder;

fn rules(bare_urls: bool) -> Rules {
    Rules {
        bare_urls,
        no_group: b"Other".to_vec(),
        most_entries: 50,
        flat_most: 4,
        chunk: 3,
    }
}

fn names(list: &List) -> Vec<&str> {
    list.entries
        .iter()
        .map(|e| str::from_utf8(&e.name).unwrap())
        .collect()
}

#[test]
fn strange_lines_make_no_entries() {
    let text = b"\xef\xbb\xbf#EXTM3U\n#EXTINF:-1 group-title=\"A\",One\nhttp://a/1\n#EXTINF:,Two\nftp://a/2\nhttp://a/3\n\
        #EXTINF:-1 x=\"open,Three\nHTTP://a/4 b'\n#EXTINF";
    let list = parse(text, &rules(false), |_| false);
    assert_eq!(names(&list), ["One", "Three"]);
    assert_eq!(list.entries[1].url, b"http://a/4%20b%27");
    assert_eq!(
        list.groups.iter().map(|g| &g.title[..]).collect::<Vec<_>>(),
        [&b"A"[..], b"Other"]
    );
    assert_eq!(
        names(&parse(text, &rules(true), |_| false)),
        ["One", "a", "Three"]
    );
    assert_eq!(
        names(&parse(text, &rules(false), |url| url.ends_with(b"1"))),
        ["Three"]
    );
}

#[test]
fn a_pls_is_read_only_where_there_is_no_m3u() {
    let text = b"[playlist]\nTitle1=One\nFILE1 = http://a/1\nFile2=http://b/2\nFile=http://c\nFile3x=http://d\n";
    assert_eq!(names(&parse(text, &rules(true), |_| false)), ["One", "b"]);
    assert_eq!(names(&parse(text, &rules(false), |_| false)), [""; 0]);
    let many: Vec<u8> = (0..1000)
        .flat_map(|i| format!("Title{i}=x\n").into_bytes())
        .collect();
    assert_eq!(names(&parse(&many, &rules(true), |_| false)), [""; 0]);
}

#[test]
fn a_large_group_is_cut_and_its_parts_are_named_apart() {
    let entry = |name: &str| Entry {
        name: name.into(),
        ..Entry::default()
    };
    let entries: Vec<_> = [
        "Radio A", "Radio B", "Radio C", "Radio D", "same", "same", "same", "same",
    ]
    .map(entry)
    .into();
    let sorted: Vec<i32> = (0..8).collect();
    let labels = |chunk| {
        let parts = cut(&entries, &sorted, chunk);
        parts
            .iter()
            .map(|b| String::from_utf8(b.name.clone()).unwrap())
            .collect::<Vec<_>>()
    };
    assert_eq!(
        labels(2),
        ["Radio A - Radio B", "Radio C - Radio D", "Same", "Same"]
    );
    assert_eq!(labels(8), ["R - S"]);
    assert_eq!(labels(0).len(), 8, "no part is empty");
}

#[test]
fn a_lead_is_whole_characters() {
    assert_eq!(lead(b"", 1), b"#");
    assert_eq!(lead("\u{e9}t\u{e9}".as_bytes(), 1), "\u{e9}".as_bytes());
    assert_eq!(lead(b"a b", 2), b"A");
    assert_eq!(lead(b"\xf0a", 3), b"\xf0a");
}

#[test]
fn a_site_is_its_server() {
    assert!(is_video_page(b"https://u:p@WWW.YouTube.com:443/x"));
    assert!(!is_video_page(b"http://relay/https://www.youtube.com/x"));
    assert!(!is_video_page(b"http://notyoutube.com/"));
    assert!(!is_video_page(b"youtube.com/x"));
}

#[test]
fn an_address_is_kept_in_its_file_when_it_is_long() {
    let folder = Folder::new();
    let file = folder.at("address");
    let long = [b"http://", &[b'a'; 200][..]].concat();
    let mut stored = Vec::new();
    assert!(save_address(&file, b"", &long, |value| {
        stored = value.to_vec();
        true
    }));
    assert_eq!(stored, file);
    assert_eq!(address_of(&file, &stored), long);
    assert_eq!(
        std::fs::metadata(folder.path("address")).unwrap().mode() & 0o777,
        0o600
    );
    folder.write("address", &long); // cut short: no line's end
    assert_eq!(address_of(&file, &stored), b"");
    assert_eq!(address_to_ask(&file, &stored, b"http://std"), stored);
    assert!(!save_address(
        &file,
        b"",
        &[b"http://", &[b'\n'; 200][..]].concat(),
        |_| true
    ));
    assert!(!save_address(&file, b"", &long, |_| false));
    assert!(!folder.path("address").exists(), "it holds a login");
}

#[test]
fn a_row_of_a_menu_finds_its_part() {
    let groups: [(&[u8], Vec<&[u8]>); 2] = [(b"A", vec![b"R", b"R", b"S"]), (b"B", vec![])];
    assert_eq!(place_of(&groups, b"A", b"R", 1), Some((0, 1)));
    assert_eq!(place_of(&groups, b"A", b"R", 2), Some((0, 0)));
    assert_eq!(place_of(&groups, b"A", b"gone", 9), Some((0, 2)));
    assert_eq!(place_of(&groups, b"B", b"R", -5), Some((1, 0)));
    assert_eq!(place_of(&groups, b"C", b"R", 0), None);
}
