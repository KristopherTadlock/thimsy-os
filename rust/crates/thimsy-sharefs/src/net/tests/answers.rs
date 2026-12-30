// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Answers written down: what Apache and ProFTPD never say.

use std::path::Path;
use std::time::Instant;

use thimsy_base::sys::{EBUSY, EIO, ENOENT, ETIMEDOUT};

use super::scripted::ScriptedDav;
use super::servers::on_each;
use super::share::Share;
use super::{Client, PASSWORD, USER, probed};
use crate::core::backend::Backend;
use crate::core::fs_core::FsCore;
use crate::core::options::Options;
use crate::core::secret::Secret;
use crate::core::types::Result;

const MIB: usize = 1 << 20;

fn folder_at(href: &str) -> String {
    format!(
        "<response><href>{href}</href><propstat><prop><resourcetype><collection/></resourcetype></prop>\
         <status>HTTP/1.1 200 OK</status></propstat></response>"
    )
}

fn locked_at(href: &str) -> String {
    format!("<response><href>{href}</href><status>HTTP/1.1 423 Locked</status></response>")
}

/// With the made-up sign-in.
fn signed_in(o: Options) -> Options {
    Options {
        user: USER.into(),
        password: Secret::from_bytes(PASSWORD.as_bytes()),
        ..o
    }
}

/// The share is /dav of a proxy that takes "/dav" off the path and leaves the answers as they are: the server behind it
/// speaks of "/" and "/new/", and nothing answers there.
fn behind_a_proxy() -> (ScriptedDav, FsCore) {
    let s = ScriptedDav::new();
    s.say_all("PROPFIND /dav/ 0", &[folder_at("/")]);
    s.say_all("PROPFIND /dav/ 1", &[folder_at("/"), folder_at("/new/")]);
    s.say_all("PROPFIND /dav/new/ 0", &[folder_at("/new/")]);
    s.say_all("PROPFIND /dav/new/ 1", &[folder_at("/new/")]);
    s.redirect("PROPFIND /dav/new 0", "/new/");
    s.say("DELETE /dav/new/", "200 OK");
    let mut c = Client::new(s.options());
    assert_eq!(c.probed(), "");
    let fs = c.fs(Path::new(""));
    (s, fs)
}

#[test]
fn an_empty_folder_behind_a_proxy_opens_and_goes() {
    let (s, mut fs) = behind_a_proxy();
    assert_eq!(fs.readdir(b"/new"), Ok(vec![]));
    assert_eq!(fs.rmdir(b"/new"), Ok(()));
    assert_eq!(s.asked("DELETE /dav/new/"), 1);
}

/// One path in the listing, and it is not the folder's own: something may be in it.
#[test]
fn a_folder_that_may_hold_something_stays() {
    let (s, mut fs) = behind_a_proxy();
    s.say_all("PROPFIND /dav/new/ 1", &[folder_at("/new/psx/")]);
    assert_eq!(fs.rmdir(b"/new"), Err(EIO));
    // The server lists the folder, then says that it is not there: not "gone", which a program would answer with a new
    // one.
    s.say_all("PROPFIND /dav/new/ 1", &[folder_at("/new/")]);
    s.say("PROPFIND /dav/new/ 0", "404 Not Found");
    assert_eq!(fs.rmdir(b"/new"), Err(EIO));
    assert_eq!(s.asked("PROPFIND /dav/new/ 0"), 2);
    assert_eq!(s.asked("DELETE /dav/new/"), 0);
}

/// A 207 to a DELETE or a MOVE lists what was not done.
#[test]
fn what_is_done_in_part_has_failed() {
    let s = ScriptedDav::new();
    s.say_all("DELETE /dav/new/", &[locked_at("/new/a.sav")]);
    s.say_all("DELETE /dav/a.sav", &[locked_at("/a.sav")]);
    s.say_all("MOVE /dav/a.tmp", &[locked_at("/a.sav")]);
    let mut c = Client::new(s.options());
    assert_eq!(c.remove_dir(b"/new"), Err(EBUSY));
    assert_eq!(c.remove_file(b"/a.sav"), Err(EBUSY));
    assert_eq!(c.move_to("/a.tmp", "/a.sav", false, true), Err(EBUSY));
}

/// A proxy whose server is off says 404 to everything: no save is missing for that.
#[test]
fn nothing_is_missing_while_the_share_is() {
    let s = ScriptedDav::new();
    let mut c = Client::new(s.options());
    assert_eq!(c.stat(b"/a.sav"), Err(EIO));
    assert_eq!(c.list(b"/new"), Err(EIO));
    assert_eq!(c.list(b"/"), Err(EIO));
    s.say_all("PROPFIND /dav/ 0", &[folder_at("/")]);
    assert_eq!(c.stat(b"/a.sav"), Err(ENOENT));
    assert_eq!(c.list(b"/new"), Err(ENOENT));
}

/// The certificate is refused behind the redirect of a share without HTTPS, where the menu has no row to allow it; with
/// HTTPS on, it has.
fn a_certificate_behind_a_redirect_is_not_to_be_allowed(s: &mut Share) {
    let plain = ScriptedDav::new();
    let port = s.options().port;
    plain.redirect_to(
        "PROPFIND /dav/ 0",
        &format!("https://127.0.0.1:{port}/My%20share/"),
    );
    assert_eq!(probed(plain.options()), "protocol");
    assert_eq!(probed(signed_in(plain.options())), "protocol");
    assert_eq!(probed(s.options()), "certificate");
    let mut o = s.options();
    o.insecure = true;
    assert_eq!(probed(o), "");
}

/// The sign-in stays behind at the redirect, so the 401 there does not mean that it is wrong. Where none is asked for,
/// the share works.
fn a_sign_in_behind_a_redirect_is_not_called_wrong(s: &mut Share) {
    let plain = ScriptedDav::new();
    let options = || Options {
        insecure: true,
        path: format!("to/{}", plain.options().port).into_bytes(),
        ..s.options()
    };
    plain.say(
        "PROPFIND /dav/ 0",
        "401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"",
    );
    assert_eq!(probed(options()), "protocol");
    plain.say_all("PROPFIND /dav/ 0", &[folder_at("/dav/")]);
    assert_eq!(probed(options()), "");
    assert_eq!(plain.asked("PROPFIND /dav/ 0"), 2);
    assert_eq!(plain.sign_ins(), 0);
}

on_each! {
    dav_tls DavTls {
        a_certificate_behind_a_redirect_is_not_to_be_allowed,
        a_sign_in_behind_a_redirect_is_not_called_wrong,
    }
}

/// On the same scheme, host and port the sign-in goes along: the answer is taken as it is.
#[test]
fn a_redirect_to_the_same_scheme_is_followed() {
    let s = ScriptedDav::new();
    s.redirect("PROPFIND /dav/ 0", "/moved/");
    s.say_all("PROPFIND /moved/ 0", &[folder_at("/moved/")]);
    assert_eq!(probed(signed_in(s.options())), "");
    s.say("PROPFIND /moved/ 0", "401 Unauthorized");
    assert_eq!(probed(signed_in(s.options())), "signin");
}

/// curl leaves the sign-in behind at another port and at another host too. With only the host changed the port and the
/// encryption setting are right, which Nano's text for "protocol" says to check.
#[test]
fn a_sign_in_left_at_another_port_or_host_is_not_called_wrong() {
    const REFUSED: &str = "401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"test\"";
    let s = ScriptedDav::new();
    let other = ScriptedDav::new();
    let options = || signed_in(s.options());
    let port = other.options().port;
    s.redirect_to(
        "PROPFIND /dav/ 0",
        &format!("http://127.0.0.1:{port}/moved/"),
    );
    other.say("PROPFIND /moved/ 0", REFUSED);
    assert_eq!(probed(options()), "protocol");
    other.say_all("PROPFIND /moved/ 0", &[folder_at("/moved/")]);
    assert_eq!(probed(options()), "");
    assert_eq!(other.sign_ins(), 0);
    let port = s.options().port;
    s.redirect_to(
        "PROPFIND /dav/ 0",
        &format!("http://localhost:{port}/moved/"),
    );
    s.say("PROPFIND /moved/ 0", REFUSED);
    assert_eq!(probed(options()), "failed");
    assert_eq!(s.sign_ins(), 0);
}

/// What an upload of that many bytes came to, and in how many seconds. A server is given up after 3 s, and has a second
/// more for each 256 KiB once it has them all.
fn timed_upload(s: &ScriptedDav, path: &str, size: usize) -> (Result<()>, f64) {
    let mut c = Client::new(Options {
        quiet_s: 3,
        quiet_step: 256 << 10,
        ..s.options()
    });
    let start = Instant::now();
    let r = c.store(path, &vec![b'x'; size], false);
    (r, start.elapsed().as_secs_f64())
}

// curl measures the speed over some seconds, so it ends a quiet transfer up to 6 s after its time.

#[test]
fn a_big_uploads_answer_may_take_longer() {
    let s = ScriptedDav::new();
    s.say("PUT /dav/game.iso", "201 Created");
    s.silent("PUT /dav/game.iso", 12, true);
    let (r, seconds) = timed_upload(&s, "/game.iso", 8 * MIB);
    assert_eq!(r, Ok(()));
    assert!(seconds >= 12.0, "{seconds}");
}

#[test]
fn a_small_uploads_answer_may_not() {
    let s = ScriptedDav::new();
    s.say("PUT /dav/x.sav", "201 Created");
    s.silent("PUT /dav/x.sav", 30, true);
    let (r, seconds) = timed_upload(&s, "/x.sav", 1000);
    assert_eq!(r, Err(ETIMEDOUT));
    assert!(seconds < 20.0, "{seconds}");
}

/// The longer time is for the answer: in the middle of the file the server is given up as ever.
#[test]
fn a_server_that_stops_in_a_big_upload_is_gone() {
    let s = ScriptedDav::new();
    s.silent("PUT /dav/game.iso", 60, false);
    let (r, seconds) = timed_upload(&s, "/game.iso", 32 * MIB);
    assert_eq!(r, Err(ETIMEDOUT));
    assert!(seconds < 20.0, "{seconds}");
}

/// Its connection is watched while the answer is awaited, which curl sets up only on a new one. With Digest the file
/// goes out at the second try, and that must not take the connection of an earlier request.
#[test]
fn a_big_upload_has_a_connection_of_its_own() {
    let s = ScriptedDav::digest();
    s.say_all("PROPFIND /dav/ 0", &[folder_at("/dav/")]);
    s.say("PUT /dav/game.iso", "201 Created");
    s.say("PUT /dav/x.sav", "201 Created");
    let mut c = Client::new(Options {
        quiet_step: 1000,
        ..signed_in(s.options())
    });
    assert_eq!(c.probed(), "");
    assert_eq!(s.came_over("PROPFIND /dav/ 0"), Some(1));
    assert_eq!(c.store("/game.iso", &[b'x'; 1000], false), Ok(()));
    assert_eq!(s.came_over("PUT /dav/game.iso"), Some(2));
    assert_eq!(c.store("/x.sav", &[b'x'; 999], false), Ok(()));
    assert_eq!(s.came_over("PUT /dav/x.sav"), Some(1));
}
