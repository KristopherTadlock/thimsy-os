// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use super::name;
use crate::core::ftp_links::{FtpLinks, pwd_folder};
use crate::core::ftp_list::{has_reply, parse_list, parse_mlsd};
use crate::core::types::Entry;

/// 2026-01-02 03:04:05 UTC
const NOW: i64 = 1_767_323_045;

/// A LIST listing of a server not seen before.
fn list(listing: &str) -> Vec<Entry> {
    parse_list(listing.as_bytes(), NOW, &mut None)
}

fn names(entries: &[Entry]) -> Vec<&str> {
    entries.iter().map(name).collect()
}

#[test]
fn mlsd() {
    let e = parse_mlsd(
        b"type=cdir;modify=20260101120000; .\r\n\
          type=pdir;modify=20260101120000; ..\r\n\
          type=dir;modify=20260102030405;UNIX.mode=0755; PS1\r\n\
          Type=File;Size=1024;Modify=20260102030405.123; Crash Bandicoot (USA).chd\r\n\
          type=OS.unix=slink:/x;size=4;modify=20260102030405; link\r\n\
          type=OS.unix=symlink;size=4; another link\r\n\
          type=OS.unix=chr-1/3; null\r\n\
          type=weird; skipped\r\n\
          no facts here\r\n",
    );
    assert_eq!(
        names(&e),
        ["PS1", "Crash Bandicoot (USA).chd", "link", "another link"]
    );
    assert!(e[0].dir);
    assert_eq!(e[0].mtime, NOW);
    assert_eq!(e[1].size, 1024);
    assert!(!e[1].dir);
    assert!(!e[1].link);
    assert!(e[2].link);
    assert_eq!(e[2].size, 0);
    assert!(e[3].link);
}

#[test]
fn unix_and_dos_list() {
    let e = list(
        "total 12\r\n\
         drwxr-xr-x    2 ftp      ftp          4096 Dec 31 23:00 PS1\r\n\
         -rw-r--r--    1 ftp      ftp      12345678 Jan  1 12:00 Final Fantasy VII (Disc 1).chd\r\n\
         -rw-r--r--    1 ftp      ftp           100 Jan  1  2020 old.txt\r\n\
         lrwxrwxrwx    1 ftp      ftp             3 Jan  1  2020 roms -> /mnt/roms\r\n\
         -rw-r--r--    1 owner          7 Feb  3  2021 onegroup.txt\r\n\
         crw-r--r--    1 root     root       1,   3 Jan  1  2020 null\r\n\
         drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00 .\r\n\
         01-15-26  03:45PM       <DIR>          Saturn\r\n\
         01-15-26  03:45AM                 1234 bios file.bin\r\n\
         2026-01-15  15:45                    7 iso.txt\r\n",
    );
    assert_eq!(
        names(&e),
        [
            "PS1",
            "Final Fantasy VII (Disc 1).chd",
            "old.txt",
            "roms",
            "onegroup.txt",
            "Saturn",
            "bios file.bin",
            "iso.txt"
        ]
    );
    assert!(e[0].dir);
    // "Dec 31 23:00" read in January is last December's.
    assert_eq!(e[0].mtime, 1_767_222_000);
    assert_eq!(e[1].size, 12_345_678);
    assert_eq!(e[1].mtime, 1_767_268_800);
    assert_eq!(e[2].mtime, 1_577_836_800);
    assert!(!e[2].link);
    assert!(!e[3].dir);
    assert!(e[3].link);
    assert_eq!(e[4].size, 7);
    assert!(e[5].dir);
    assert_eq!(e[5].mtime, 1_768_491_900);
    assert_eq!(e[6].size, 1234);
    assert_eq!(e[6].mtime, 1_768_448_700);
    assert_eq!(e[7].mtime, 1_768_491_900);
}

/// One blank parts the date from the name (" Aladdin.zip", a name made to sort first, keeps its own).
#[test]
fn unix_list_keeps_a_names_own_blanks() {
    let e = list(concat!(
        "-rw-r--r--    1 ftp      ftp             7 Jan  1 12:00  Aladdin.zip\r\n",
        "-rw-r--r--    1 ftp      ftp             8 Jan  1 12:00 Aladdin.zip\r\n",
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1  2020   PS1\r\n",
        "lrwxrwxrwx    1 ftp      ftp             3 Jan  1  2020  roms -> /mnt/roms\r\n",
        "-rw-r--r--    1 ftp      ftp             9 Jan  1 12:00 \r\n",
        "01-15-26  03:45PM       <DIR>          Saturn\r\n", // the DOS layout is padded
    ));
    assert_eq!(
        names(&e),
        [" Aladdin.zip", "Aladdin.zip", "  PS1", " roms", "Saturn"]
    );
    assert_eq!(e[0].size, 7);
    assert_eq!(e[1].size, 8);
    assert!(e[2].dir);
    assert!(e[3].link);
}

/// A server that pads the name column: the blanks every line has are no part of the names.
#[test]
fn unix_list_with_a_padded_name_column() {
    let e = list(concat!(
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00   .\r\n",
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00   ..\r\n",
        "-rw-r--r--    1 ftp      ftp             7 Jan  1 12:00   Sonic.zip\r\n",
        "lrwxrwxrwx    1 ftp      ftp             3 Jan  1  2020   roms -> /mnt/roms\r\n",
        "-rw-r--r--    1 ftp      ftp             8 Jan  1  2020    Aladdin.zip\r\n",
    ));
    assert_eq!(names(&e), ["Sonic.zip", "roms", " Aladdin.zip"]);
    // "." names no file but shows that nothing is padded: the one file's blank is its own.
    let e = list(concat!(
        "drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00 .\r\n",
        "-rw-r--r--    1 ftp      ftp             7 Jan  1 12:00  Aladdin.zip\r\n",
    ));
    assert_eq!(names(&e), [" Aladdin.zip"]);
}

/// A folder whose every name starts with a blank, and no "." line: the server's other listings show that the blank is
/// the name's own.
#[test]
fn unix_list_padding_is_the_servers_not_the_folders() {
    let blank_only = b"-rw-r--r--    1 ftp      ftp             7 Jan  1 12:00  Aladdin.zip\r\n";
    let snes = b"drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00 snes\r\n";
    let mut padding = None;
    assert_eq!(names(&parse_list(snes, NOW, &mut padding)), ["snes"]);
    assert!(parse_list(b"", NOW, &mut padding).is_empty());
    let e = parse_list(blank_only, NOW, &mut padding);
    assert_eq!(names(&e), [" Aladdin.zip"]);
    // A server that pads every line of every listing.
    let snes = b"drwxr-xr-x    2 ftp      ftp          4096 Jan  1 12:00  snes\r\n";
    let mut padding = None;
    assert_eq!(names(&parse_list(snes, NOW, &mut padding)), ["snes"]);
    let e = parse_list(blank_only, NOW, &mut padding);
    assert_eq!(names(&e), ["Aladdin.zip"]);
}

#[test]
fn replies() {
    // What a rename the server refused looks like: the old name taken, the new one not.
    let refused = b"250 CWD ok\r\n350 File exists, ready for destination\r\n550 x 350 : denied\r\n";
    assert!(has_reply(refused, "350"));
    assert!(has_reply(refused, "250"));
    assert!(has_reply(refused, "550"));
    assert!(!has_reply(
        b"250 CWD ok\r\n550 x 350 : no such file\r\n",
        "350"
    ));
    assert!(!has_reply(b"", "350"));
}

#[test]
fn where_a_folder_is() {
    let folder =
        |replies: &str| pwd_folder(replies.as_bytes()).map(|f| String::from_utf8(f).unwrap());
    // The sign-in's own PWD, then the one asked for.
    assert_eq!(
        folder("230 ok\r\n257 \"/home\" is here\r\n250 ok\r\n257 \"/disk/my roms\" is here\r\n")
            .unwrap(),
        "/disk/my roms"
    );
    assert_eq!(folder("257 \"/a \"\"b\"\" c\"\r\n").unwrap(), "/a \"b\" c");
    assert_eq!(folder("257 \"/\"\r\n").unwrap(), "/");
    assert_eq!(folder("250 257 \"/x\"\r\n"), None);
    assert_eq!(folder("257 /x\r\n"), None);
}

#[test]
fn linked_folders_never_lead_round_in_a_circle() {
    fn follow(l: &mut FtpLinks, dir: &str, name: &str, place: &str) -> bool {
        l.follow(dir.as_bytes(), name.as_bytes(), Some(place.as_bytes()))
    }
    let mut l = FtpLinks::default();
    assert!(!follow(&mut l, "/", "roms", "/disk/roms")); // nothing to judge it by yet
    l.base = Some(b"/srv/share".to_vec());
    assert!(follow(&mut l, "/", "roms", "/disk/roms"));
    assert_eq!(l.place_of(b"/roms/PS1"), b"/disk/roms/PS1");
    assert_eq!(l.place_of(b"/saves"), b"/srv/share/saves");
    assert!(follow(&mut l, "/", "roms2", "/disk/roms")); // the same folder twice is no circle
    assert!(!follow(&mut l, "/", "self", "/srv/share")); // the folder it is in
    assert!(!follow(&mut l, "/", "up", "/srv")); // one above it
    assert!(!follow(&mut l, "/", "all", "/"));
    assert!(!follow(&mut l, "/roms/PS1", "back", "/disk/roms"));
    assert!(!follow(&mut l, "/roms", "home", "/srv/share")); // round through the share's own folder
    assert!(follow(&mut l, "/", "near", "/srv/share2")); // a longer name, not a folder inside
    assert!(!l.follow(b"/", b"nowhere", None)); // a server that does not say
    // Two folders with a link to each other.
    assert!(follow(&mut l, "/a", "to b", "/srv/share/b"));
    assert!(!follow(&mut l, "/a/to b", "to a", "/srv/share/a"));
    // Listed again with the link gone.
    l.forget_in(b"/");
    assert_eq!(l.place_of(b"/roms/PS1"), b"/srv/share/roms/PS1");
    assert_eq!(l.place_of(b"/a/to b"), b"/srv/share/b");
    // A server that only repeats the way it was asked for: one link deep.
    assert!(follow(&mut l, "/", "x", "/srv/share/x"));
    assert!(!follow(&mut l, "/x", "x", "/srv/share/x/x"));
}
