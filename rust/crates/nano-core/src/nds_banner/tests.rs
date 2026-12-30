// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use std::cell::RefCell;

use super::*;
use crate::testing::Folder;

#[derive(Default)]
struct Lines(RefCell<Vec<String>>);

impl Log for Lines {
    fn warning(&self, line: &[u8]) {
        self.0
            .borrow_mut()
            .push(format!("W {}", line.escape_ascii()));
    }
    fn debug(&self, line: &[u8]) {
        self.0
            .borrow_mut()
            .push(format!("D {}", line.escape_ascii()));
    }
}

fn utf16(text: &str) -> Vec<u8> {
    text.encode_utf16().flat_map(u16::to_le_bytes).collect()
}

/// A ROM of the header and a banner with this English title.
fn rom(title: &str) -> Vec<u8> {
    let mut rom = vec![0; HEADER + BANNER];
    rom[0x68..0x6C].copy_from_slice(&(HEADER as u32).to_le_bytes());
    rom[0x15C..0x15E].copy_from_slice(&0xCF56u16.to_le_bytes());
    let sum = crc16(&rom[..0x15E]).to_le_bytes();
    rom[0x15E..0x160].copy_from_slice(&sum);
    let banner = &mut rom[HEADER..];
    banner[0] = 1;
    // The first pixel has colour 1, which is red.
    banner[0x20] = 1;
    banner[0x222] = 0x1F;
    let title = utf16(title);
    banner[0x340..][..title.len()].copy_from_slice(&title);
    let sum = crc16(&banner[0x20..]).to_le_bytes();
    banner[2..4].copy_from_slice(&sum);
    rom
}

#[test]
fn a_banner_has_its_icon_and_the_title_without_the_publisher() {
    let folder = Folder::new();
    folder.write("a.nds", &rom("A Game\nPart 2\r\nMaker"));
    let banner = read(&folder.at("a.nds"), &Lines::default()).unwrap();
    assert_eq!(banner.title, b"A Game Part 2");
    assert_eq!(banner.rgba.len(), ICON_BYTES);
    assert_eq!(banner.rgba[..8], [255, 0, 0, 255, 0, 0, 0, 0]);
}

#[test]
fn a_bad_file_says_why() {
    let folder = Folder::new();
    let lines = Lines::default();
    let read = |name: &str| read(&folder.at(name), &lines);
    let mut damaged = rom("x");
    damaged[0x10] ^= 1;
    folder.write("a.nds", &damaged);
    folder.write("a.zip", b"PK");
    folder.write("a.txt", &rom("x"));
    folder.make("folder.nds");
    assert_eq!(read("a.nds"), Err(No::Game));
    assert_eq!(read("a.zip"), Err(No::Game));
    assert_eq!(read("a.txt"), Err(No::Game));
    assert_eq!(read("folder.nds"), Err(No::Game));
    assert_eq!(read("none.nds"), Err(No::Unread));
    let lines = lines.0.borrow();
    let ends = [
        "header checksum mismatch",
        "no usable .nds zip entry",
        "open failed (2)",
    ];
    assert_eq!(lines.len(), ends.len());
    for (line, end) in lines.iter().zip(ends) {
        assert!(
            line.starts_with("W ndsbanner: /") && line.ends_with(end),
            "{line}"
        );
    }
}

#[test]
fn odd_titles_give_text() {
    let half_at_the_end = [utf16(&"a".repeat(127)), vec![0x01, 0xD8]].concat();
    let text = utf8_text(&half_at_the_end);
    assert_eq!(text[126..], *b"a\xed\xa0\x81");
    assert_eq!(utf8_text(b"a\0\x01\xD8b\0\x01\xDC\0\0c\0"), b"ab");
    assert_eq!(title_of(&utf16("\n \r\n\t")), b"");
    // Cut before the character that goes past 120 bytes.
    let long = utf16(&format!("{}ü", "a".repeat(119)));
    assert_eq!(
        title_of(&[long, utf16("bc")].concat()),
        "a".repeat(119).as_bytes()
    );
}

#[test]
fn a_record_is_whole_or_none() {
    let folder = Folder::new();
    let banner = Banner {
        title: b"t".to_vec(),
        rgba: vec![7; ICON_BYTES],
    };
    let path = folder.at("r");
    assert!(write_record(&path, &banner));
    assert_eq!(read_record(&path), Some(banner));
    let whole = folder.read("r");
    for cut in [0, 3, 7, 8, whole.len() - 1] {
        folder.write("r", &whole[..cut]);
        assert_eq!(read_record(&path), None);
    }
    folder.write(
        "r",
        &[b"NDSB", &u32::MAX.to_le_bytes()[..], &[0; 9000]].concat(),
    );
    assert_eq!(read_record(&path), None);
    assert!(write_record(&path, &Banner::default()));
    assert_eq!(read_record(&path), Some(Banner::default()));
}

#[test]
fn a_look_is_logged_once() {
    let folder = Folder::new();
    folder.write("a.nds", &rom("Name"));
    let (lines, dir) = (Lines::default(), folder.at("cache/banners"));
    let job = Job {
        rom: folder.at("a.nds"),
        ..Job::default()
    };
    let first = load(&dir, &job, &lines);
    assert_eq!(
        (first.from, &first.banner.title[..]),
        (From::File, &b"Name"[..])
    );
    assert_eq!(load(&dir, &job, &lines), first);
    let lines = lines.0.borrow();
    assert_eq!(lines.len(), 1);
    assert!(
        lines[0].starts_with("D ") && lines[0].ends_with("a.nds -> ok title=\\'Name\\'"),
        "{}",
        lines[0]
    );
}
