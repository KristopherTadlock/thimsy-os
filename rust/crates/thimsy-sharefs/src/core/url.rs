// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Paths and URLs: a path in the mounted file system ("/", "/Games/a b.iso", as FUSE gives it) to the server's URL, the
//! WebDAV hrefs back to names, and FTP's command paths.
//!
//! The share's folder (--path) is the root of the mount. Its segments and the mounted path's are percent-encoded one by
//! one (only RFC 3986's unreserved characters stay as they are), so a name with a space, '#', '?' or '%' reaches the
//! server as itself. FTP's URL paths are relative to the folder the server signs the user in to, as curl reads them, and
//! so are its command paths.

use crate::bytes;
use crate::core::options::{Options, Protocol};
use crate::core::text::{contains, find};

pub struct Endpoint {
    /// http, https, ftp (ftps for implicit TLS on port 990)
    pub scheme: &'static str,
    /// host\[:port\]; an IPv6 address in brackets
    pub authority: Vec<u8>,
    /// the share's folder, as segments
    base: Vec<Vec<u8>>,
}

/// "/a/b" is "a" and "b"; empty segments and "." are dropped.
pub fn split_path(path: &[u8]) -> impl DoubleEndedIterator<Item = &[u8]> {
    path.split(|c| *c == b'/')
        .filter(|s| !matches!(*s, b"" | b"."))
}

/// Each segment with a "/" before it; "" for none.
fn joined<'a>(segments: impl Iterator<Item = &'a [u8]>) -> Vec<u8> {
    let mut out = vec![];
    for s in segments {
        out.push(b'/');
        out.extend_from_slice(s);
    }
    out
}

fn or_root(path: Vec<u8>) -> Vec<u8> {
    if path.is_empty() { b"/".to_vec() } else { path }
}

/// "/a/b" to "/a"; "/a" and "/" to "/"
pub fn parent_path(path: &[u8]) -> Vec<u8> {
    let mut segments = split_path(path);
    segments.next_back();
    or_root(joined(segments))
}

/// "/a/b" to "b"; "/" to ""
pub fn base_name(path: &[u8]) -> &[u8] {
    split_path(path).next_back().unwrap_or_default()
}

/// "/" and "x" to "/x"
pub fn child_path(dir: &[u8], name: &[u8]) -> Vec<u8> {
    let dir = if dir == b"/" { b"" } else { dir };
    bytes!(dir, "/", name)
}

/// Whether `path` is below the folder `dir`, which is not "/".
pub fn within(path: &[u8], dir: &[u8]) -> bool {
    path.strip_prefix(dir)
        .is_some_and(|rest| rest.starts_with(b"/"))
}

/// Where new content for a file goes until it is whole: "/a/b" to "/a/.b.thimsy-part".
pub fn part_path(path: &[u8]) -> Vec<u8> {
    child_path(
        &parent_path(path),
        &bytes!(".", base_name(path), ".thimsy-part"),
    )
}

pub fn percent_encode_segment(segment: &[u8]) -> Vec<u8> {
    const HEX: &[u8; 16] = b"0123456789ABCDEF";
    let mut out = Vec::with_capacity(segment.len());
    for &c in segment {
        if c.is_ascii_alphanumeric() || matches!(c, b'-' | b'.' | b'_' | b'~') {
            out.push(c);
        } else {
            out.extend([b'%', HEX[usize::from(c >> 4)], HEX[usize::from(c & 15)]]);
        }
    }
    out
}

/// %XX to its byte (either case); a '%' not followed by two hex digits stays as it is.
pub fn percent_decode(s: &[u8]) -> Vec<u8> {
    let hex = |c: u8| char::from(c).to_digit(16).map(|d| d as u8);
    let mut out = Vec::with_capacity(s.len());
    let mut rest = s;
    while let [c, after @ ..] = rest {
        if let [b'%', high, low, after @ ..] = rest
            && let (Some(high), Some(low)) = (hex(*high), hex(*low))
        {
            out.push(high << 4 | low);
            rest = after;
        } else {
            out.push(*c);
            rest = after;
        }
    }
    out
}

impl Endpoint {
    pub fn new(o: &Options) -> Self {
        let scheme = match (o.protocol, o.tls) {
            (Protocol::Webdav, true) => "https",
            (Protocol::Webdav, false) => "http",
            // FTP over TLS: AUTH TLS on the control port (explicit), except on 990, FTPS's own port, where the
            // connection is TLS from the start (implicit).
            (Protocol::Ftp, true) if o.port == 990 => "ftps",
            (Protocol::Ftp, _) => "ftp",
        };
        let mut authority = o.host.clone();
        if authority.contains(&b':') && authority[0] != b'[' {
            authority = bytes!("[", authority, "]");
        }
        if o.port > 0 {
            authority.extend_from_slice(format!(":{}", o.port).as_bytes());
        }
        let path: Vec<u8> = o
            .path
            .iter()
            .map(|c| if *c == b'\\' { b'/' } else { *c })
            .collect();
        Self {
            scheme,
            authority,
            base: split_path(&path).map(<[u8]>::to_vec).collect(),
        }
    }

    fn segments<'a>(&'a self, path: &'a [u8]) -> impl Iterator<Item = &'a [u8]> {
        self.base.iter().map(Vec::as_slice).chain(split_path(path))
    }

    /// The server's own root, without a "/" at the end.
    pub fn server(&self) -> Vec<u8> {
        bytes!(self.scheme, "://", self.authority)
    }

    /// The URL of a mounted path; `dir` ends it with "/" (the share's own folder always does).
    pub fn url(&self, path: &[u8], dir: bool) -> Vec<u8> {
        let mut url = self.server();
        for s in self.segments(path) {
            url.push(b'/');
            url.extend(percent_encode_segment(s));
        }
        if dir || split_path(path).next().is_none() {
            url.push(b'/');
        }
        url
    }

    /// The decoded server path of a mounted path, "/" first, no "/" at the end (but "/" alone): what a WebDAV href is
    /// compared with.
    pub fn server_path(&self, path: &[u8]) -> Vec<u8> {
        or_root(joined(self.segments(path)))
    }

    /// FTP: a command's argument (MKD, DELE, RMD, RNFR, RNTO) for a mounted path, decoded, relative to the sign-in
    /// folder; "." for that folder itself.
    pub fn ftp_command_path(&self, path: &[u8]) -> Vec<u8> {
        match joined(self.segments(path)).split_first() {
            Some((_, relative)) => relative.to_vec(),
            None => b".".to_vec(),
        }
    }
}

/// Whether a server path is Nextcloud's, ownCloud's or OpenCloud's, which put a whole file in place themselves and keep
/// its older versions. Below /remote.php/ or, for a folder shared by a link, /public.php/; the newer ones also
/// /dav/spaces/, /dav/public-files/ and /dav/files/<user>/ (that one only with the share's own user: a folder named so on
/// another server is nothing special).
pub fn keeps_versions(server_path: &[u8], user: &[u8]) -> bool {
    let p = bytes!(server_path, "/");
    contains(&p, b"/remote.php/")
        || contains(&p, b"/public.php/")
        || p.starts_with(b"/dav/spaces/")
        || p.starts_with(b"/dav/public-files/")
        || !user.is_empty() && p.starts_with(&bytes!("/dav/files/", user, "/"))
}

/// An href (an absolute URL or an absolute path) as a decoded server path: no query or fragment, no doubled "/", no "/"
/// at the end (but "/" alone).
pub fn href_path(href: &[u8]) -> Vec<u8> {
    let mut p = href;
    if let Some(scheme) = find(p, b"://", 0)
        && find(p, b"/", 0) > Some(scheme)
    {
        p = find(p, b"/", scheme + 3).map_or(b"/", |slash| &p[slash..]);
    }
    let end = p.iter().position(|c| matches!(c, b'?' | b'#'));
    let decoded: Vec<_> = split_path(&p[..end.unwrap_or(p.len())])
        .map(percent_decode)
        .collect();
    or_root(joined(decoded.iter().map(Vec::as_slice)))
}

/// The name of an entry (its [`href_path`]) when it is directly inside the server folder `collection` (a decoded path as
/// `href_path` gives it), else None (the folder itself, or anything else).
pub fn child_name<'a>(path: &'a [u8], collection: &[u8]) -> Option<&'a [u8]> {
    let mut prefix = collection.to_vec();
    if prefix.ends_with(b"/") && prefix != b"/" {
        prefix.pop();
    }
    if prefix != b"/" {
        prefix.push(b'/');
    }
    if path.len() <= prefix.len() {
        return None;
    }
    let (start, name) = path.split_at(prefix.len());
    // A server that is case-blind (IIS) may answer with another case than asked.
    (start.eq_ignore_ascii_case(&prefix) && !name.contains(&b'/')).then_some(name)
}
