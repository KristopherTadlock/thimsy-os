// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! The command line and the session's contract.

use thimsy_base::sys::{EACCES, EEXIST, EIO, ENOENT, ENOSPC};

use crate::core::options::{self, Options, Protocol};
use crate::core::text::contains;
use crate::core::types::{
    Error, classify_http_status, errno_for_http_status, ftp_refuses_name, ftp_says_full,
    http_may_refuse_name, http_not_now,
};

/// As thimsy-session's ShareMounts.cpp fuseClient writes them.
const SESSION: [&str; 27] = [
    "--slot",
    "3",
    "--name",
    "Dav",
    "--type",
    "webdav",
    "--host",
    "nas",
    "--port",
    "5006",
    "--path",
    "/dav/Games",
    "--user",
    "kris",
    "--fuse-fd",
    "3",
    "--password-fd",
    "4",
    "--status-fd",
    "5",
    "--go-fd",
    "6",
    "--spool-dir",
    "/storage/.cache/thimsy-sharefs/3",
    "--gid",
    "1003",
    "--tls",
];

fn parse(args: &[&str]) -> Result<Options, String> {
    options::parse(args.iter().map(|a| a.as_bytes().to_vec()))
        .map_err(|e| String::from_utf8(e).unwrap())
}

fn session_args(more: &[&'static str]) -> Vec<&'static str> {
    [&SESSION, more].concat()
}

#[test]
fn the_sessions_command_line() {
    let o = parse(&session_args(&["--insecure", "--read-only"])).unwrap();
    assert_eq!(o.slot, 3);
    assert_eq!(o.name, b"Dav");
    assert_eq!(o.protocol, Protocol::Webdav);
    assert_eq!(o.host, b"nas");
    assert_eq!(o.port, 5006);
    assert_eq!(o.path, b"/dav/Games");
    assert_eq!(o.user, b"kris");
    assert_eq!(o.fuse_fd, Some(3));
    assert_eq!(o.password_fd, Some(4));
    assert_eq!(o.status_fd, Some(5));
    assert_eq!(o.go_fd, Some(6));
    assert_eq!(o.spool_dir, b"/storage/.cache/thimsy-sharefs/3");
    assert_eq!(o.gid, Some(1003)); // group library: games and apps write the share too (ROOT-ORDERS-1)
    assert!(o.tls);
    assert!(o.insecure);
    assert!(o.read_only);
    assert!(!o.probe_only);
    assert!(o.password.is_empty()); // never on the command line
}

#[test]
fn refusals() {
    let refused = |args: &[&str]| parse(args).err().expect("refused");
    refused(&["--host", "nas", "--probe-only"]); // no type
    refused(&["--type", "smb", "--host", "nas", "--probe-only"]);
    refused(&["--type", "ftp", "--probe-only"]); // no host
    let ftp = |more: &[&'static str]| [&["--type", "ftp", "--host", "nas"], more].concat();
    refused(&ftp(&["--port", "70000", "--probe-only"]));
    refused(&ftp(&["--port", "21x", "--probe-only"]));
    refused(&ftp(&["--bogus", "1", "--probe-only"]));
    refused(&ftp(&["--user"]));
    let error = refused(&ftp(&[])); // no descriptors
    assert!(error.contains("--probe-only"));
    let mut no_spool = session_args(&["--insecure"]); // not read-only, and
    no_spool.drain(22..24); // no spool folder
    assert!(refused(&no_spool).contains("--spool-dir"));
    // By hand: probing needs no descriptors; --insecure means nothing without --tls.
    let o = parse(&ftp(&["--insecure", "--probe-only"])).unwrap();
    assert_eq!(o.protocol, Protocol::Ftp);
    assert!(!o.insecure);
    assert_eq!(o.port, 0);
    assert_eq!(o.gid, None); // the process's own
    refused(&ftp(&["--gid", "library", "--probe-only"]));
    refused(&ftp(&["--gid", "-1", "--probe-only"]));
}

#[test]
fn names_and_exit_codes_as_the_session_reads_them() {
    // Nano's names in its order; the session reads 20 + the number (ShareMounts.cpp resultFromExitCode), and 0 for no
    // error.
    let errors = [
        (Error::Unreachable, "unreachable", 21),
        (Error::SignIn, "signin", 22),
        (Error::NotFound, "notfound", 23),
        (Error::Denied, "denied", 24),
        (Error::Certificate, "certificate", 25),
        (Error::Tls, "tls", 26),
        (Error::Protocol, "protocol", 27),
        (Error::Failed, "failed", 28),
    ];
    for (e, key, code) in errors {
        assert_eq!(e.key(), key);
        assert_eq!(e.exit_code(), code);
    }
}

#[test]
fn http_statuses() {
    assert_eq!(classify_http_status(207), Ok(()));
    assert_eq!(classify_http_status(401), Err(Error::SignIn));
    assert_eq!(classify_http_status(403), Err(Error::Denied));
    assert_eq!(classify_http_status(404), Err(Error::NotFound));
    assert_eq!(classify_http_status(405), Err(Error::Protocol)); // a web server without WebDAV
    assert_eq!(classify_http_status(400), Err(Error::Protocol));
    assert_eq!(classify_http_status(301), Err(Error::Protocol));
    assert_eq!(classify_http_status(500), Err(Error::Failed));
    assert_eq!(errno_for_http_status(201), None);
    assert_eq!(errno_for_http_status(403), Some(EACCES));
    assert_eq!(errno_for_http_status(404), Some(ENOENT));
    assert_eq!(errno_for_http_status(409), Some(ENOENT));
    assert_eq!(errno_for_http_status(412), Some(EEXIST));
    assert_eq!(errno_for_http_status(507), Some(ENOSPC));
    assert_eq!(errno_for_http_status(502), Some(EIO));
}

/// Where a wrong yes stores over the old save, and a wrong no never saves at all.
#[test]
fn what_a_refused_name_looks_like() {
    for reply in [500, 501, 550, 553] {
        assert!(ftp_refuses_name(reply), "{reply}");
    }
    // Not now, or no room.
    for reply in [0, 226, 421, 425, 450, 451, 452, 552] {
        assert!(!ftp_refuses_name(reply), "{reply}");
    }
    for status in [403, 404, 405, 409, 500, 501] {
        assert!(http_may_refuse_name(status), "{status}");
    }
    for status in [0, 201, 408, 413, 423, 429, 502, 503, 504, 507] {
        assert!(!http_may_refuse_name(status), "{status}");
    }
}

/// After these a MOVE may still be done: storing over the old name then could empty the new file.
#[test]
fn what_is_only_not_now() {
    for status in [408, 423, 429, 503, 504] {
        assert!(http_not_now(status), "{status}");
    }
    // A proxy's 502 is its answer to every MOVE.
    for status in [0, 201, 403, 404, 405, 409, 500, 501, 502, 507] {
        assert!(!http_not_now(status), "{status}");
    }
}

/// Some servers refuse a name with the same reply (ProFTPD's 550) when the disk is full.
#[test]
fn an_ftp_server_that_says_it_is_full() {
    for full in [
        "550 .state.thimsy-part: No space left on device\r\n",
        "550 x: Disk quota exceeded\r\n",
        "150 go\r\n550 There is not enough space on the disk.\r\n",
    ] {
        assert!(ftp_says_full(full.as_bytes()), "{full}");
    }
    for other in [
        "550 .Space Quota.sav.thimsy-part: Permission denied\r\n",
        "230 Quota exceeded soon, no space left\r\n550 Not allowed\r\n", // a welcome
        "",
        "\r\n",
    ] {
        assert!(!ftp_says_full(other.as_bytes()), "{other}");
    }
}

/// `text::find` is written out for speed.
#[test]
fn what_a_text_contains() {
    for (text, what, there) in [
        ("aab", "ab", true),
        ("aaab", "aab", true),
        ("abab", "abb", false),
        ("a", "ab", false),
        ("", "a", false),
        ("a", "", true),
    ] {
        assert_eq!(
            contains(text.as_bytes(), what.as_bytes()),
            there,
            "{what} in {text}"
        );
    }
}
