// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use std::cell::{Cell, RefCell};

use nano_sys::errno;

use super::*;
use crate::files::Places;
use crate::testing::Folder;

/// An archive of the test's own. What it gives of a file need not be what it lists.
#[derive(Default)]
struct Fake {
    entries: Vec<Fixed>,
    /// Which files were asked for.
    read: RefCell<Vec<usize>>,
}

#[derive(Clone)]
struct Fixed {
    name: Vec<u8>,
    data: Vec<u8>,
    size: u64,
    crc: u32,
    mode: u32,
    flags: u32,
}

fn file(name: &str, data: &str) -> Fixed {
    Fixed {
        name: name.into(),
        data: data.into(),
        size: data.len() as u64,
        crc: nano_sys::zlib::crc(0, data.as_bytes()),
        mode: 0o100644,
        flags: 0,
    }
}

impl Library for &Fake {
    fn list(&self, each: &mut dyn FnMut(Listed) -> bool) -> Result<Opened, Fault> {
        for e in &self.entries {
            let more = each(Listed::Zip {
                name: &e.name,
                size: e.size,
                made_by: 3 << 8,
                unix_mode: e.mode,
                flags: e.flags,
                method: 8,
                crc: e.crc,
            });
            if !more {
                break;
            }
        }
        Ok(Opened::Streamed)
    }

    fn read(&self, wanted: &Wanted, take: &mut dyn FnMut(&[u8]) -> bool) -> Result<(), Fault> {
        self.read.borrow_mut().push(wanted.number);
        let mut pieces = self.entries[wanted.number].data.chunks(3);
        // As the libraries: a refusal is an error like any other.
        if pieces.all(take) {
            Ok(())
        } else {
            Err(Fault::Corrupt)
        }
    }

    fn total_kb(&self) -> i64 {
        -1
    }
}

/// Stops once so many bytes are done.
#[derive(Default)]
struct Until {
    stop_at: Option<u64>,
    done: Cell<u64>,
    total: Cell<u64>,
}

impl Watch for Until {
    fn stopped(&self) -> bool {
        self.stop_at.is_some_and(|at| self.done.get() >= at)
    }
    fn total(&self, bytes: u64) {
        self.total.set(bytes);
    }
    fn moved(&self, bytes: u64) {
        self.done.set(self.done.get() + bytes);
    }
    fn room(&self, _need: u64, _free: u64) {}
}

fn fake(entries: &[Fixed]) -> Fake {
    Fake {
        entries: entries.to_vec(),
        ..Fake::default()
    }
}

/// All of it into the new folder "out" of `folder`.
fn extract_new(entries: &[Fixed], folder: &Folder, watch: &Until) -> Extracted {
    let archive = fake(entries);
    let (places, dest) = (Places::default(), folder.at("out"));
    extract(&archive, Format::Zip, watch, &places, b"", &dest, true)
}

#[test]
fn a_name_is_cleaned_or_refused() {
    let path = |raw: &str| match clean(raw.as_bytes()) {
        Name::Path(path) => String::from_utf8(path).unwrap(),
        Name::Nothing => "nothing".into(),
        Name::Unsafe => "unsafe".into(),
    };
    assert_eq!(path("a//./b/"), "a/b");
    assert_eq!(path("a\\b"), "a/b");
    assert_eq!(path("..a/...b"), "..a/...b");
    for raw in ["", ".", "./"] {
        assert_eq!(path(raw), "nothing");
    }
    for raw in ["/a", "\\a", "..", "a/..", "a\\..\\b", "a\0b", "/"] {
        assert_eq!(path(raw), "unsafe", "{raw:?}");
    }
}

#[test]
fn a_zip_s_utf8_is_looked_at_by_its_shape_alone() {
    use names::is_utf8;
    assert!(is_utf8("aü日😀".as_bytes()) && is_utf8(b""));
    assert!(is_utf8(b"\xed\xa0\x80") && is_utf8(b"\xc0\x80"));
    for bad in [
        &b"a\0"[..],
        b"\x80",
        b"\xc3",
        b"\xe3\x81a",
        b"\xf8\x80\x80\x80\x80",
    ] {
        assert!(!is_utf8(bad), "{bad:?}");
    }
}

#[test]
fn a_7z_s_names_and_methods_are_understood() {
    let entry = |name: &str, attributes, methods: Option<Vec<u64>>| {
        let utf16: Vec<u8> = name.encode_utf16().flat_map(u16::to_le_bytes).collect();
        Listed::SevenZip {
            name: &[&utf16[..], b"\0\0\x41\0"].concat(),
            size: 1,
            is_dir: false,
            attributes,
            block: Some(library::SolidBlock {
                number: 4,
                size: 9,
                methods,
            }),
        }
        .into_entry()
    };
    let plain = entry("ü😀", None, Some(vec![0x21, 0]));
    assert_eq!(plain.name, "ü😀".as_bytes());
    assert_eq!(
        (plain.encrypted, plain.unsupported, plain.is_link),
        (false, false, false)
    );
    assert_eq!(plain.block, Some((4, 9)));
    // The first odd method says it.
    let aes = entry("a", None, Some(vec![0, 0x06F1_0701, 0x99]));
    assert_eq!((aes.encrypted, aes.unsupported), (true, false));
    let other = entry("a", None, Some(vec![0x99, 0x06F1_0701]));
    assert_eq!((other.encrypted, other.unsupported), (false, true));
    assert!(entry("a", None, None).unsupported);
    assert!(entry("a", Some(0x400), None).is_link);
    assert!(entry("a", Some(0x8000 | 0o120777 << 16), None).is_link);
    assert!(!entry("a", Some(0o120777 << 16), None).is_link);

    let half = Listed::SevenZip {
        name: b"\x3d\xd8a\0\x00\xdc",
        size: 0,
        is_dir: true,
        attributes: None,
        block: None,
    };
    assert_eq!(half.into_entry().name, "\u{FFFD}a\u{FFFD}".as_bytes());
}

#[test]
fn a_list_without_end_is_refused() {
    let many = fake(&vec![file("a", ""); MAX_ENTRIES + 1]);
    assert_eq!(Archive::open(&many, Format::Zip).err(), Some(Fault::TooBig));
    let long = fake(&vec![file(&"n".repeat(1 << 20), ""); 33]);
    assert_eq!(Archive::open(&long, Format::Zip).err(), Some(Fault::TooBig));
    let most = fake(&vec![file(&"n".repeat(1 << 20), ""); 32]);
    assert!(Archive::open(&most, Format::Zip).is_ok());
}

#[test]
fn an_entry_is_read_up_to_its_size_and_no_other() {
    let mut bomb = file("bomb", "0123456789");
    bomb.size = 4;
    let mut short = file("short", "012");
    short.size = 4;
    let mut link = file("link", "a");
    link.mode = 0o120777;
    let mut secret = file("secret", "a");
    secret.flags = 1;
    let archive = fake(&[
        file("../a", "up"),
        file("a", "whole"),
        bomb,
        short,
        link,
        secret,
    ]);
    let mut open = Archive::open(&archive, Format::Zip).unwrap();
    let mut read = |name: &str, most| open.read_entry(name.as_bytes(), most, 0).0;
    assert_eq!(read("a", 5), Ok(()));
    assert_eq!(read("a", 4), Err(Fault::TooBig));
    assert_eq!(read("bomb", 99), Err(Fault::Corrupt));
    assert_eq!(read("short", 99), Err(Fault::Corrupt));
    assert_eq!(read("link", 99), Err(Fault::Link));
    assert_eq!(read("secret", 99), Err(Fault::Encrypted));
    assert_eq!(read("../a", 99), Err(Fault::Open));
    // Nothing was decoded for one that is refused.
    assert_eq!(*archive.read.borrow(), [1, 2, 3]);
}

#[test]
fn nothing_gets_out_of_the_destination() {
    let folder = Folder::new();
    let mut link = file("in/link", "/etc");
    link.mode = 0o120777;
    let entries = [
        file("../up", "no"),
        file("/abs", "no"),
        link,
        file("in/link/x", "a"),
        file("in\\b", "b"),
    ];
    let done = extract_new(&entries, &folder, &Until::default());
    assert_eq!(done.ended, Ended(Ok(())));
    assert_eq!((done.unsafe_names, done.links, done.extracted), (2, 1, 2));
    assert_eq!(folder.read("out/in/link/x"), b"a");
    assert_eq!(folder.read("out/in/b"), b"b");
    assert_eq!(folder.names(), ["out"]);
}

#[test]
fn what_is_there_stays_and_a_link_is_not_followed() {
    let folder = Folder::new();
    folder.make("dest");
    folder.make("away");
    folder.write("dest/a", b"mine");
    std::os::unix::fs::symlink(folder.path("away"), folder.path("dest/l")).unwrap();
    let archive = fake(&[
        file("a", "x"),
        file("a/b", "x"),
        file("l/b", "x"),
        file("c", "x"),
    ]);
    let (places, dest) = (Places::default(), folder.at("dest"));
    let done = extract(
        &archive,
        Format::Zip,
        &Until::default(),
        &places,
        b"",
        &dest,
        false,
    );
    assert_eq!(done.ended, Ended(Ok(())));
    assert_eq!(
        (done.existing, done.unsafe_names, done.extracted),
        (2, 1, 1)
    );
    assert_eq!(folder.read("dest/a"), b"mine");
    assert_eq!(std::fs::read_dir(folder.path("away")).unwrap().count(), 0);
    // Only what is written is decoded.
    assert_eq!(*archive.read.borrow(), [3]);
}

#[test]
fn a_failure_takes_all_of_it_back() {
    let folder = Folder::new();
    let mut damaged = file("deep/er/z", "damaged");
    damaged.crc ^= 1;
    let good = file("deep/a", "good");
    let done = extract_new(&[good.clone(), damaged], &folder, &Until::default());
    assert_eq!(done.ended, Ended(Err(Fault::Corrupt)));
    assert!(done.rolled_back);
    assert_eq!(done.extracted, 0);
    assert!(folder.names().is_empty());

    let watch = Until {
        stop_at: Some(6),
        ..Until::default()
    };
    let done = extract_new(&[good, file("b/c", "more")], &folder, &watch);
    assert_eq!(done.ended, Ended(Err(Fault::Cancelled)));
    assert!(done.rolled_back && folder.names().is_empty());
    assert_eq!(watch.total.get(), 8);
}

#[test]
fn a_size_past_the_drive_s_is_refused_first() {
    let folder = Folder::new();
    let mut huge = file("huge", "");
    huge.size = u64::MAX;
    let done = extract_new(&[file("a", "a"), huge], &folder, &Until::default());
    assert_eq!(done.ended, Ended(Err(Fault::NoSpaceCheck)));
    assert_eq!(done.need_bytes, u64::MAX);
    assert!(folder.names().is_empty());
}

#[test]
fn a_new_folder_takes_the_first_free_name() {
    let folder = Folder::new();
    folder.make("out");
    folder.write("out (2)", b"a file");
    let done = extract_new(&[file("a", "a")], &folder, &Until::default());
    assert_eq!(done.dest, folder.at("out (3)"));
    assert_eq!(folder.names(), ["out", "out (2)", "out (3)"]);
}

/// Writes down what the zip gets.
#[derive(Default)]
struct Pack {
    heard: RefCell<Vec<String>>,
    /// Fails at the first bytes with this error.
    fails: Option<i32>,
}

impl Packer for Pack {
    fn open(&self, _file: std::os::fd::OwnedFd) -> Option<i32> {
        None
    }
    fn begin(&self, name: &[u8], folder: bool, _modified: i64) -> Option<i32> {
        assert_eq!(folder, name.ends_with(b"/"));
        self.heard
            .borrow_mut()
            .push(name.escape_ascii().to_string());
        None
    }
    fn bytes(&self, bytes: &[u8]) -> Option<i32> {
        self.heard.borrow_mut().push(format!("{}", bytes.len()));
        self.fails
    }
    fn end(&self) -> Option<i32> {
        None
    }
    fn finish(&self) -> Option<i32> {
        self.heard.borrow_mut().push("finish".into());
        None
    }
    fn close(&self, keep: bool) -> Option<i32> {
        self.heard.borrow_mut().push(format!("close {keep}"));
        None
    }
}

#[test]
fn a_folder_goes_in_by_name_and_a_failure_leaves_no_zip() {
    let folder = Folder::new();
    if nano_sys::space::kind(&folder.at("")).unwrap() == 0x0102_1994 {
        return; // On a tmpfs none is made.
    }
    folder.make("src/b/empty");
    folder.write("src/b/z", b"zz");
    folder.write("src/a", b"a");
    std::os::unix::fs::symlink("a", folder.path("src/link")).unwrap();
    let pack = Pack::default();
    let done = compress(&pack, &Until::default(), &folder.at("src"));
    assert_eq!(done.ended, Ended(Ok(())));
    assert_eq!((done.path, done.links), (folder.at("src.zip"), 1));
    let order = [
        "src/",
        "src/a",
        "1",
        "src/b/",
        "src/b/empty/",
        "src/b/z",
        "2",
        "finish",
        "close true",
    ];
    assert_eq!(*pack.heard.borrow(), order);

    let full = Pack {
        fails: Some(errno::ENOSPC),
        ..Pack::default()
    };
    let done = compress(&full, &Until::default(), &folder.at("src"));
    assert_eq!(done.ended, Ended(Err(Fault::NoSpace)));
    assert_eq!(done.detail, b"No space left on device");
    assert_eq!(full.heard.borrow().last().unwrap(), "close false");
    assert_eq!(folder.names(), ["src", "src.zip"]);
}

#[test]
fn an_ending_crosses_as_its_number() {
    let there_and_back = |ended: Ended| {
        let mut out = Out::new();
        out.put(ended);
        In::new(&out.into_bytes()).get::<Ended>()
    };
    assert_eq!(there_and_back(Ended(Ok(()))), Ended(Ok(())));
    for (at, fault) in Fault::ALL.into_iter().enumerate() {
        assert_eq!(fault as usize, at);
        assert_eq!(there_and_back(Ended(Err(fault))), Ended(Err(fault)));
    }
}
