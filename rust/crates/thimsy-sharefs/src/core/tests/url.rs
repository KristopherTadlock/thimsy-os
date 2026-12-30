// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use crate::core::options::{Options, Protocol};
use crate::core::url::{
    Endpoint, base_name, child_name, child_path, href_path, keeps_versions, parent_path, part_path,
    percent_decode, percent_encode_segment, split_path,
};

#[test]
fn paths_and_encoding() {
    assert!(split_path(b"//a/./b/").eq([b"a", b"b"]));
    assert_eq!(parent_path(b"/a/b"), b"/a");
    assert_eq!(parent_path(b"/a"), b"/");
    assert_eq!(parent_path(b"/"), b"/");
    assert_eq!(base_name(b"/a/b c"), b"b c");
    assert_eq!(base_name(b"/"), b"");
    assert_eq!(child_path(b"/", b"x"), b"/x");
    assert_eq!(child_path(b"/a", b"x"), b"/a/x");
    assert_eq!(part_path(b"/a/b c.srm"), b"/a/.b c.srm.thimsy-part");
    assert_eq!(part_path(b"/x"), b"/.x.thimsy-part");
    assert_eq!(
        percent_encode_segment(b"a b#?%&+~._-Z9"),
        b"a%20b%23%3F%25%26%2B~._-Z9"
    );
    assert_eq!(percent_encode_segment(b"\xc3\xa9"), b"%C3%A9");
    assert_eq!(percent_decode(b"a%20b%c3%A9%2"), b"a b\xc3\xa9%2");
    assert_eq!(percent_decode(b"100%zz"), b"100%zz");
}

fn text(bytes: Vec<u8>) -> String {
    String::from_utf8(bytes).unwrap()
}

#[test]
fn endpoints() {
    let mut o = Options {
        protocol: Protocol::Webdav,
        host: b"nas".to_vec(),
        port: 5006,
        tls: true,
        path: b"/dav/My Games/".to_vec(),
        ..Options::default()
    };
    let e = Endpoint::new(&o);
    let url = |e: &Endpoint, path: &str, dir| text(e.url(path.as_bytes(), dir));
    let own = "https://nas:5006/dav/My%20Games/";
    assert_eq!(url(&e, "/", true), own);
    assert_eq!(url(&e, "/", false), own); // the share's folder ends in "/"
    assert_eq!(
        url(&e, "/PS1/a#b.cue", false),
        "https://nas:5006/dav/My%20Games/PS1/a%23b.cue"
    );
    assert_eq!(
        url(&e, "/PS1", true),
        "https://nas:5006/dav/My%20Games/PS1/"
    );
    assert_eq!(e.server_path(b"/PS1"), b"/dav/My Games/PS1");
    assert_eq!(e.server_path(b"/"), b"/dav/My Games");
    o.path.clear();
    o.port = 0;
    o.tls = false;
    o.host = b"fd00::5".to_vec();
    let e = Endpoint::new(&o);
    assert_eq!(url(&e, "/", true), "http://[fd00::5]/");
    assert_eq!(e.server_path(b"/"), b"/");
    // FTP: explicit TLS on 21, implicit on 990; commands relative to the sign-in folder.
    o.protocol = Protocol::Ftp;
    o.host = b"[fd00::5]".to_vec();
    o.tls = true;
    o.path = b"games\\psx".to_vec();
    let e = Endpoint::new(&o);
    assert_eq!(e.scheme, "ftp");
    assert_eq!(url(&e, "/a b", false), "ftp://[fd00::5]/games/psx/a%20b");
    assert_eq!(e.ftp_command_path(b"/a b"), b"games/psx/a b");
    o.path.clear();
    o.port = 990;
    let e = Endpoint::new(&o);
    assert_eq!(e.scheme, "ftps");
    assert_eq!(url(&e, "/", true), "ftps://[fd00::5]:990/");
    assert_eq!(e.ftp_command_path(b"/"), b".");
    assert_eq!(e.ftp_command_path(b"/x"), b"x");
}

/// Where a file is stored in place, as the server keeps its older versions; elsewhere that risks the old.
#[test]
fn servers_that_keep_versions() {
    for p in [
        "/remote.php/dav/files/kris/Saves",
        "/cloud/remote.php/webdav",
        "/public.php/webdav",
        "/public.php/dav/files/Tok3n",
        "/dav/files/kris",
        "/dav/files/kris/Saves",
        "/dav/spaces/some-id",
        "/dav/public-files/Tok3n",
    ] {
        assert!(keeps_versions(p.as_bytes(), b"kris"), "{p}");
    }
    for p in [
        "/",
        "/dav",
        "/dav/files",
        "/dav/files/games",
        "/dav/files/kristin",
        "/nas/dav/spaces",
        "/my remote.php",
    ] {
        assert!(!keeps_versions(p.as_bytes(), b"kris"), "{p}");
    }
    assert!(!keeps_versions(b"/dav/files/kris", b""));
}

#[test]
fn hrefs() {
    assert_eq!(
        href_path(b"https://nas:5006/dav/My%20Games/?x#y"),
        b"/dav/My Games"
    );
    assert_eq!(href_path(b"/dav//a/"), b"/dav/a");
    assert_eq!(href_path(b"http://nas"), b"/");
    let child = |href: &str, folder: &str| {
        let path = href_path(href.as_bytes());
        child_name(&path, folder.as_bytes()).map(|n| text(n.to_vec()))
    };
    let games = "/dav/My Games";
    assert_eq!(child("/dav/My%20Games/PS1/", games).unwrap(), "PS1");
    assert_eq!(
        child("https://nas/dav/My%20Games/a%25b.iso", games).unwrap(),
        "a%b.iso"
    );
    assert_eq!(child("/dav/My%20Games/", games), None); // the folder itself
    assert_eq!(child("/dav/My%20Games/a/b", games), None); // deeper
    assert_eq!(child("/dav/My%20Games/a%2Fb.iso", games), None); // no name can hold a "/"
    assert_eq!(child("/other/x", games), None);
    assert_eq!(child("/DAV/my%20games/X", games).unwrap(), "X"); // a case-blind server
    assert_eq!(child("/x", "/").unwrap(), "x");
}
