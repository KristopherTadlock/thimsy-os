// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

use thimsy_base::sys::{EACCES, EBUSY, EIO, ENOENT, ENOTDIR};

use super::name;
use crate::core::dav_xml::{
    DavEntry, DavQuota, PROPFIND_BODY, PROPFIND_QUOTA_BODY, dav_children, dav_refusal,
    parse_http_date, parse_multistatus,
};

const LISTING: &str = r#"<?xml version="1.0" encoding="utf-8"?>
<!-- a comment -->
<d:multistatus xmlns:d="DAV:" xmlns:s="http://sabredav.org/ns">
 <d:response><d:href>/dav/My%20Games/</d:href>
  <d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype><d:getlastmodified>Sun, 06 Nov 1994 08:49:37 GMT</d:getlastmodified></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat>
  <d:propstat><d:prop><d:getcontentlength/></d:prop><d:status>HTTP/1.1 404 Not Found</d:status></d:propstat>
 </d:response>
 <d:response><d:href>/dav/My%20Games/Tom%20&amp;%20Jerry.zip</d:href>
  <d:propstat><d:prop><d:resourcetype/><d:getcontentlength>123456789012</d:getcontentlength><d:getlastmodified>Mon, 01 Jan 2024 00:00:00 GMT</d:getlastmodified></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat>
 </d:response>
 <D:response xmlns:D="DAV:"><D:href>https://nas:5006/dav/My%20Games/PS1/</D:href>
  <D:propstat><D:prop><D:resourcetype><D:collection></D:collection></D:resourcetype></D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat>
 </D:response>
 <d:response><d:href>/dav/My%20Games/gone</d:href><d:status>HTTP/1.1 404 Not Found</d:status></d:response>
 <d:response><d:href><![CDATA[/dav/My%20Games/caf%C3%A9.txt]]></d:href>
  <d:propstat><d:prop><d:getcontentlength> 5 </d:getcontentlength></d:prop></d:propstat>
 </d:response>
</d:multistatus>
"#;

fn parse(xml: &str) -> Option<Vec<DavEntry>> {
    parse_multistatus(xml.as_bytes()).map(|m| m.entries)
}

#[test]
fn a_multistatus() {
    let m = parse_multistatus(LISTING.as_bytes()).unwrap();
    let entries = m.entries;
    assert_eq!(entries.len(), 5);
    assert_eq!(entries[0].href, b"/dav/My%20Games/");
    assert!(entries[0].collection);
    assert_eq!(entries[0].length, None); // listed under the 404 propstat only
    assert_eq!(entries[0].mtime, 784_111_777);
    assert_eq!(entries[1].href, b"/dav/My%20Games/Tom%20&%20Jerry.zip");
    assert!(!entries[1].collection);
    assert_eq!(entries[1].length, Some(123_456_789_012));
    assert!(entries[2].collection);
    assert_eq!(entries[3].refused, Some(404));
    assert_eq!(entries[4].length, Some(5));
    assert_eq!(m.quota, None);

    let c = dav_children(&entries, b"/dav/My Games").unwrap();
    assert!(!c.alone);
    let c = c.entries;
    assert_eq!(c.len(), 3);
    assert_eq!(name(&c[0]), "Tom & Jerry.zip");
    assert_eq!(c[0].size, 123_456_789_012);
    assert_eq!(c[0].mtime, 1_704_067_200);
    assert_eq!(name(&c[1]), "PS1");
    assert!(c[1].dir);
    assert_eq!(c[1].size, 0);
    assert_eq!(name(&c[2]), "caf\u{e9}.txt");

    // A proxy that rewrote the prefix: the folder is the one the others are below.
    let proxied = dav_children(&entries, b"/remote.php/webdav/Games").unwrap();
    assert!(!proxied.alone);
    assert_eq!(proxied.entries.len(), 3);

    assert_eq!(parse("<html><body>It works</body></html>"), None);
    assert_eq!(parse(""), None);
    // Cut short: an error, not a folder with fewer files.
    let end = LISTING.rfind("</d:multistatus>").unwrap();
    assert_eq!(parse(&LISTING[..end]), None);
}

const FOLDER: &str = "<propstat><prop><resourcetype><collection/></resourcetype></prop>\
                      <status>HTTP/1.1 200 OK</status></propstat>";
const FILE: &str = "<propstat><prop><resourcetype/><getcontentlength>7</getcontentlength></prop>\
                    <status>HTTP/1.1 200 OK</status></propstat>";

fn response(href: &str, rest: &str) -> String {
    format!("<response><href>{href}</href>{rest}</response>")
}

fn status(line: &str) -> String {
    format!("<status>{line}</status>")
}

fn multistatus(inner: &str) -> String {
    format!("<multistatus xmlns=\"DAV:\">{inner}</multistatus>")
}

/// What a listing of the folder `asked` gives: the names, or the errno. "alone " in front when all rests on one path
/// that is not the folder's.
fn listed_of(asked: &str, responses: &[&str]) -> Result<String, i32> {
    let entries = parse(&multistatus(&responses.concat())).expect("a multistatus");
    let c = dav_children(&entries, asked.as_bytes())?;
    let mut s = String::from(if c.alone { "alone " } else { "" });
    for e in &c.entries {
        s += name(e);
        s += if e.dir { "/" } else { "" };
        s += if e.error.is_some() { "!" } else { "" };
        s += " ";
    }
    Ok(s)
}

fn listed(responses: &[&str]) -> Result<String, i32> {
    listed_of("/dav/roms", responses)
}

fn all(names: &str) -> Result<String, i32> {
    Ok(names.to_owned())
}

#[test]
fn a_broken_listing_is_an_error() {
    let dir = response("/dav/roms/", FOLDER);
    // Cut inside an entry, and ended as if it were whole: b.zip would be missing.
    let cut = format!("{dir}<response><href>/dav/roms/b.zip</href><propstat><prop>");
    assert_eq!(parse(&multistatus(&cut)), None);
    // The same between two entries is not to be told from a whole one, but without its end it is.
    assert_eq!(parse(&format!("<multistatus>{dir}")), None);
    // A page about an error in the place of the rest.
    let page = "<html><body><p>502</body></html>";
    assert_eq!(parse(&format!("<multistatus>{dir}{page}")), None);
    // An entry outside the multistatus is none of the folder's.
    let outside = response("/dav/roms/x", FILE) + &multistatus(&dir) + &response("/y", FILE);
    assert_eq!(parse(&outside).unwrap().len(), 1);
    // A script's warning before the XML, with elements that do not close, does no harm.
    let warned = "<br>\n<b>Warning</b>: old function<br>\n<?xml version=\"1.0\"?>".to_owned()
        + &multistatus(&dir);
    assert_eq!(parse(&warned).unwrap().len(), 1);
}

#[test]
fn a_hostile_answer_is_read_in_a_moment() {
    let nested = "<multistatus>".to_owned() + &"<a>".repeat(200_000) + &"</b>".repeat(200_000);
    assert_eq!(parse(&nested), None);
    let ands = "&".repeat(1_000_000); // took half a minute when each looked for its ";" to the end
    let entries = parse(&multistatus(&response(&format!("/{ands}"), FILE))).unwrap();
    assert_eq!(entries.len(), 1);
    assert_eq!(entries[0].href.len(), ands.len() + 1);
}

#[test]
fn status_lines_with_and_without_the_version() {
    let prop = "<prop><resourcetype><collection/></resourcetype>\
                <getcontentlength>7</getcontentlength></prop>";
    let propstat = |line| format!("<propstat>{prop}{}</propstat>", status(line));
    let entries = parse(&multistatus(
        &[
            response("/a", &propstat("404 Not Found")),
            response("/b", &propstat("200 OK")),
            response("/c", &status("HTTP/1.1 423 Locked")),
            response("/d", &status("507")),
        ]
        .concat(),
    ))
    .unwrap();
    assert_eq!(entries.len(), 4);
    assert!(!entries[0].collection);
    assert_eq!(entries[0].length, None);
    assert!(entries[1].collection);
    assert_eq!(entries[1].refused, None);
    assert_eq!(entries[2].refused, Some(423));
    assert_eq!(entries[3].refused, Some(507));
}

/// rmdir sends a DELETE that takes everything when a folder reads as empty.
#[test]
fn only_a_folder_the_server_named_is_empty() {
    let dir = &response("/dav/roms/", FOLDER);
    let gone = &response("/dav/roms/gone", &status("HTTP/1.1 404 Not Found"));
    assert_eq!(listed(&[dir]), all(""));
    assert_eq!(
        listed(&[&response("https://nas:5006/dav/roms", FOLDER)]),
        all("")
    );
    assert_eq!(listed(&[&response("/dav/%72oms/", FOLDER)]), all(""));
    assert_eq!(listed(&[dir, gone]), all(""));
    assert_eq!(listed(&[]), Err(EIO));
    let unnamed = |rest: &str| format!("<response>{rest}</response>");
    assert_eq!(listed(&[&unnamed(FOLDER)]), Err(EIO));
    assert_eq!(listed(&[dir, &unnamed(FILE)]), Err(EIO));
    // Something is in it, under a name that cannot be shown.
    let slash = &response("/dav/roms/a%2Fb.zip", FILE);
    assert_eq!(listed(&[dir, slash]), Err(EIO));
    // Nothing but what is gone, and not a word of the folder.
    assert_eq!(listed(&[gone]), Err(EIO));
    assert_eq!(listed(&[&response("/dav/roms", FILE)]), Err(ENOTDIR));
}

#[test]
fn a_folder_or_file_the_server_refuses() {
    let dir = &response("/dav/roms/", FOLDER);
    let a = &response("/dav/roms/a.zip", FILE);
    let locked = &response("/dav/roms/b.sav", &status("HTTP/1.1 423 Locked"));
    assert_eq!(listed(&[dir, a, locked]), all("a.zip b.sav! "));
    let private = &response("/dav/roms/private", &status("HTTP/1.1 403 Forbidden"));
    assert_eq!(listed(&[dir, private]), all("private! "));
    // The server stopped before the end, and says so of the folder: also in another spelling of it.
    let full = &status("HTTP/1.1 507 Insufficient Storage");
    assert_eq!(listed(&[dir, a, &response("/dav/roms/", full)]), Err(EIO));
    assert_eq!(
        listed(&[
            &response("/Dav/Roms/", full),
            &response("/Dav/Roms/a.zip", FILE)
        ]),
        Err(EIO)
    );
    let refused = &response("/dav/roms/", &status("HTTP/1.1 403 Forbidden"));
    assert_eq!(listed(&[refused]), Err(EACCES));
    assert_eq!(dav_refusal(410), ENOENT);
    assert_eq!(dav_refusal(423), EBUSY);
    assert_eq!(dav_refusal(507), EIO);
    assert_eq!(dav_refusal(0), EIO);
}

#[test]
fn a_folder_under_another_path() {
    let folder = |href| response(href, FOLDER);
    let file = |href| response(href, FILE);
    // Without an entry of its own, the files are still the folder's.
    assert_eq!(listed(&[&file("/dav/roms/a.zip")]), all("a.zip "));
    assert_eq!(
        listed(&[&file("/dav/roms/a.zip"), &folder("/dav/roms/psx/")]),
        all("a.zip psx/ ")
    );
    // A server that does not tell capitals apart.
    assert_eq!(
        listed(&[&folder("/Dav/Roms/"), &file("/Dav/Roms/a.zip")]),
        all("a.zip ")
    );
    // Behind a proxy that rewrites the path, in whatever order.
    assert_eq!(
        listed(&[&folder("/roms/"), &file("/roms/a.zip")]),
        all("a.zip ")
    );
    assert_eq!(
        listed(&[&file("/roms/a.zip"), &folder("/roms/")]),
        all("a.zip ")
    );
    assert_eq!(
        listed_of("/", &[&folder("/srv/"), &file("/srv/a.zip")]),
        all("a.zip ")
    );
    // Files of a folder that is not named, and is not the one asked for: they looked like an empty one.
    assert_eq!(
        listed(&[&file("/roms/a.zip"), &file("/roms/b.zip")]),
        Err(EIO)
    );
    // One path alone may be the empty folder, or the only folder in it: the backend asks.
    assert_eq!(listed(&[&folder("/roms/")]), all("alone "));
    assert_eq!(listed(&[&folder("/Dav/Roms/")]), all("alone "));
}

#[test]
fn quota_entities_and_bodies() {
    let xml = "<multistatus xmlns=\"DAV:\"><response><href>/</href><propstat><prop>\
               <quota-available-bytes>1000</quota-available-bytes><quota-used-bytes>24</quota-used-bytes>\
               <displayname>a &lt;b&gt; &#233;&#x41; &bogus; &</displayname>\
               </prop><status>HTTP/1.1 200 OK</status></propstat></response></multistatus>";
    let m = parse_multistatus(xml.as_bytes()).unwrap();
    assert_eq!(
        m.quota,
        Some(DavQuota {
            available: 1000,
            used: 24
        })
    );
    assert!(PROPFIND_BODY.contains("getcontentlength"));
    assert!(PROPFIND_QUOTA_BODY.contains("quota-available-bytes"));
}

#[test]
fn dates() {
    let time = |s: &str| parse_http_date(s.as_bytes());
    assert_eq!(time("Sun, 06 Nov 1994 08:49:37 GMT"), 784_111_777);
    assert_eq!(time("Sunday, 06-Nov-94 08:49:37 GMT"), 784_111_777);
    assert_eq!(time("Sun Nov  6 08:49:37 1994"), 784_111_777);
    assert_eq!(time("tomorrow"), 0);
    assert_eq!(time("Sun, 06 Foo 1994 08:49:37 GMT"), 0);
}
