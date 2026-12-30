// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! WebDAV's PROPFIND (RFC 4918): the request body and the 207 Multi-Status answer, read with a small parser of its own
//! (no XML library on the image for this). It knows elements by their local name, whatever prefix the server gives the
//! DAV: namespace, decodes the five named entities, numeric character references and CDATA, and skips comments,
//! processing instructions and declarations. A property counts only from a propstat whose status is 2xx (servers list
//! the properties they lack under a 404 propstat).

use thimsy_base::sys::{EACCES, EBUSY, EIO, ENOENT, ENOTDIR};
use thimsy_base::{number, until_nul};

use crate::core::text::{Scan, find, is_space, trim};
use crate::core::types::{Entry, Result, month_index, utc_time};
use crate::core::url::{child_name, href_path};

#[derive(Clone, Default, PartialEq, Eq, Debug)]
pub struct DavEntry {
    pub href: Vec<u8>,
    /// the response's own status, when it is not a 2xx; 0: not readable
    pub refused: Option<i64>,
    pub collection: bool,
    pub length: Option<u64>,
    /// 0: unknown
    pub mtime: i64,
}

impl DavEntry {
    /// As the file system has it, under a name.
    pub fn entry(&self, name: &[u8]) -> Entry {
        Entry {
            name: name.to_vec(),
            dir: self.collection,
            size: self.length.filter(|_| !self.collection).unwrap_or(0),
            mtime: self.mtime,
            ..Entry::default()
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct DavQuota {
    pub available: u64,
    pub used: u64,
}

#[derive(Default, PartialEq, Eq, Debug)]
pub struct Multistatus {
    pub entries: Vec<DavEntry>,
    /// from the first response that has it
    pub quota: Option<DavQuota>,
}

/// The PROPFIND body: resourcetype, getcontentlength and getlastmodified.
pub const PROPFIND_BODY: &str = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n\
    <D:propfind xmlns:D=\"DAV:\"><D:prop>\
    <D:resourcetype/><D:getcontentlength/><D:getlastmodified/>\
    </D:prop></D:propfind>\n";
/// RFC 4331's quota-available-bytes and quota-used-bytes instead.
pub const PROPFIND_QUOTA_BODY: &str = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n\
    <D:propfind xmlns:D=\"DAV:\"><D:prop>\
    <D:quota-available-bytes/><D:quota-used-bytes/>\
    </D:prop></D:propfind>\n";

/// The element's name without its namespace prefix ("D:href" to "href").
fn local_name(name: &[u8]) -> &[u8] {
    name.rsplit(|c| *c == b':').next().unwrap_or(name)
}

/// The character of a numeric reference ("#233", "#xE9"), read as C's strtoul reads the number.
fn numbered(reference: &[u8]) -> Option<char> {
    let (radix, text) = match reference {
        [b'#', b'x' | b'X', rest @ ..] => (16, rest),
        [b'#', rest @ ..] => (10, rest),
        _ => return None,
    };
    if text.is_empty() {
        return None;
    }
    let text = until_nul(text);
    let mut digits = text;
    while let [c, rest @ ..] = digits
        && is_space(*c)
    {
        digits = rest;
    }
    let negative = digits.starts_with(b"-");
    if let [b'+' | b'-', rest @ ..] = digits {
        digits = rest;
    }
    if radix == 16
        && let [b'0', b'x' | b'X', rest @ ..] = digits
    {
        digits = rest;
    }
    // At most 12 characters (decode_text), so no number is too large.
    let value = digits.iter().try_fold(0u64, |n, c| {
        Some(n * u64::from(radix) + u64::from(char::from(*c).to_digit(radix)?))
    })?;
    if digits.is_empty() && !text.is_empty() {
        return None;
    }
    let value = if negative {
        value.wrapping_neg()
    } else {
        value
    };
    // A NUL, a surrogate or a number that is no character
    let c = u32::try_from(value).ok().and_then(char::from_u32);
    Some(
        c.filter(|c| *c != '\0')
            .unwrap_or(char::REPLACEMENT_CHARACTER),
    )
}

/// Appends character data with its references decoded; an unknown or broken reference stays as written.
fn decode_text(raw: &[u8], out: &mut Vec<u8>) {
    /// The longest reference, from its "&" to before its ";"
    const LONGEST: usize = 12;
    let mut rest = raw;
    while let Some(and) = rest.iter().position(|c| *c == b'&') {
        out.extend_from_slice(&rest[..and]);
        rest = &rest[and..];
        let end = rest.iter().take(LONGEST + 1).position(|c| *c == b';');
        let character = end.and_then(|end| match &rest[1..end] {
            b"lt" => Some('<'),
            b"gt" => Some('>'),
            b"amp" => Some('&'),
            b"quot" => Some('"'),
            b"apos" => Some('\''),
            other => numbered(other),
        });
        if let (Some(end), Some(c)) = (end, character) {
            out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes());
            rest = &rest[end + 1..];
        } else {
            out.push(b'&');
            rest = &rest[1..];
        }
    }
    out.extend_from_slice(rest);
}

/// "HTTP/1.1 200 OK", or without the version. 0: not readable.
fn status_code(line: &[u8]) -> i64 {
    let line = trim(line);
    if line.first().is_some_and(u8::is_ascii_digit) {
        return number::leading_long(line);
    }
    match line.iter().position(|c| *c == b' ') {
        Some(space) => number::leading_long(&line[space + 1..]),
        None => 0,
    }
}

fn is_success(status: i64) -> bool {
    (200..300).contains(&status)
}

/// A whole number, blanks around it aside.
fn parse_u64(text: &[u8]) -> Option<u64> {
    let text = trim(text);
    if !text.first()?.is_ascii_digit() {
        return None;
    }
    let (n, rest) = number::unsigned_long(until_nul(text))?;
    rest.is_empty().then_some(n)
}

/// What one propstat says about its response.
#[derive(Default)]
struct Props {
    collection: bool,
    length: Option<u64>,
    mtime: i64,
    available: Option<u64>,
    used: Option<u64>,
}

/// Elements in elements: a multistatus needs seven.
const DEEPEST: usize = 64;

/// Its elements do not close as they opened: an entry without its end, whose content is not known.
struct Broken;

#[derive(Default)]
struct Reader<'a> {
    out: Multistatus,
    stack: Vec<&'a [u8]>,
    text: Vec<u8>,
    /// a multistatus, to its end
    complete: bool,
    current: Option<DavEntry>,
    props: Props,
    /// 0: none given
    propstat_status: i64,
}

impl<'a> Reader<'a> {
    fn run(mut self, xml: &'a [u8]) -> std::result::Result<Multistatus, Broken> {
        let after = |what: &[u8], from| find(xml, what, from).map(|at| at + what.len());
        let mut i = 0;
        while !self.complete {
            let Some(tag) = find(xml, b"<", i) else {
                return Err(Broken); // cut short
            };
            decode_text(&xml[i..tag], &mut self.text);
            i = tag;
            let here = &xml[i..];
            if here.starts_with(b"<!--") {
                i = after(b"-->", i + 4).ok_or(Broken)?;
            } else if here.starts_with(b"<![CDATA[") {
                let end = after(b"]]>", i + 9).ok_or(Broken)?;
                self.text.extend_from_slice(&xml[i + 9..end - 3]);
                i = end;
            } else if here.starts_with(b"<?") {
                i = after(b"?>", i + 2).ok_or(Broken)?;
            } else if here.starts_with(b"<!") {
                i = after(b">", i + 2).ok_or(Broken)?;
            } else {
                i += self.tag(here)?;
            }
        }
        Ok(self.out)
    }

    /// The element that `xml` begins with; returns its tag's length.
    fn tag(&mut self, xml: &'a [u8]) -> std::result::Result<usize, Broken> {
        let closing = xml.get(1) == Some(&b'/');
        let start = if closing { 2 } else { 1 };
        let length = xml[start..]
            .iter()
            .position(|c| is_space(*c) || matches!(c, b'>' | b'/'))
            .ok_or(Broken)?;
        let name_end = start + length;
        let name = local_name(&xml[start..name_end]);
        // The tag's end, past any quoted attribute value.
        let mut quote = None;
        let end = xml[name_end..].iter().position(|c| {
            match quote {
                Some(q) if q == *c => quote = None,
                Some(_) => {}
                None if matches!(c, b'"' | b'\'') => quote = Some(*c),
                None => return *c == b'>',
            }
            false
        });
        let end = name_end + end.ok_or(Broken)?;
        let self_closing = !closing && end > name_end && xml[end - 1] == b'/';
        if name.is_empty() {
            return Ok(end + 1);
        }
        if closing {
            self.end(name)?;
        } else {
            self.start(name)?;
            if self_closing {
                self.end(name)?;
            }
        }
        Ok(end + 1)
    }

    /// The element around the innermost one.
    fn parent(&self) -> &'a [u8] {
        self.stack.iter().rev().nth(1).copied().unwrap_or_default()
    }

    /// Nothing counts before the multistatus (a script's warnings, on some web servers) or after it.
    fn start(&mut self, name: &'a [u8]) -> std::result::Result<(), Broken> {
        self.text.clear();
        if self.stack.is_empty() && name != b"multistatus" {
            return Ok(());
        }
        if self.stack.len() >= DEEPEST {
            return Err(Broken);
        }
        self.stack.push(name);
        match (name, self.parent()) {
            (b"response", b"multistatus") => self.current = Some(DavEntry::default()),
            (b"propstat", _) => {
                self.props = Props::default();
                self.propstat_status = 0;
            }
            (b"collection", b"resourcetype") => self.props.collection = true,
            _ => {}
        }
        Ok(())
    }

    fn end(&mut self, name: &[u8]) -> std::result::Result<(), Broken> {
        match self.stack.last() {
            None => return Ok(()),
            Some(open) if *open != name => return Err(Broken),
            Some(_) => {}
        }
        let up = self.parent();
        if let Some(current) = &mut self.current {
            match (name, up) {
                (b"href", b"response") => current.href = trim(&self.text).to_vec(),
                (b"status", b"propstat") => self.propstat_status = status_code(&self.text),
                (b"status", b"response") => {
                    current.refused = Some(status_code(&self.text)).filter(|s| !is_success(*s));
                }
                (b"getcontentlength", _) => self.props.length = parse_u64(&self.text),
                (b"getlastmodified", _) => self.props.mtime = parse_http_date(trim(&self.text)),
                (b"quota-available-bytes", _) => self.props.available = parse_u64(&self.text),
                (b"quota-used-bytes", _) => self.props.used = parse_u64(&self.text),
                (b"propstat", _) => {
                    if self.propstat_status == 0 || is_success(self.propstat_status) {
                        merge(current, &self.props, &mut self.out.quota);
                    }
                }
                (b"response", b"multistatus") => self.out.entries.extend(self.current.take()),
                _ => {}
            }
        }
        self.stack.pop();
        self.text.clear();
        self.complete = self.stack.is_empty();
        Ok(())
    }
}

fn merge(entry: &mut DavEntry, props: &Props, quota: &mut Option<DavQuota>) {
    entry.collection |= props.collection;
    entry.length = props.length.or(entry.length);
    if props.mtime != 0 {
        entry.mtime = props.mtime;
    }
    if quota.is_none()
        && let Some(available) = props.available
    {
        *quota = Some(DavQuota {
            available,
            used: props.used.unwrap_or(0),
        });
    }
}

/// None when `xml` is not a whole multistatus: no `<multistatus>` element, or one without its end or with an element in
/// it that is not closed (a server that failed on the way), whose missing entries would read as files that are gone.
pub fn parse_multistatus(xml: &[u8]) -> Option<Multistatus> {
    Reader::default().run(xml).ok()
}

/// What a response's own status (not a 2xx) means for what it names, as an errno: ENOENT only for 404 and 410, else it
/// is there, or may be.
pub fn dav_refusal(status: i64) -> i32 {
    match status {
        401 | 403 => EACCES,
        404 | 410 => ENOENT,
        423 => EBUSY,
        _ => EIO, // 507 too: here it is a listing the server cut short, not a full disk
    }
}

#[derive(PartialEq, Eq, Debug)]
pub struct Children {
    pub entries: Vec<Entry>,
    /// There is only one response, under another path than the folder's, so that it is the folder rests on RFC 4918
    /// (9.1) alone; a Depth 0 answer has the same href when it is.
    pub alone: bool,
}

/// The entries directly inside the server folder `collection` (a decoded path, as [`href_path`] gives it), from the
/// answer to a PROPFIND of it with Depth 1. An entry the server names but refuses to describe has its [`Entry::error`].
/// An error when the answer does not tell what is in the folder: it never makes an empty folder of one that may hold
/// something, as a WebDAV DELETE takes everything.
///
/// Behind a proxy that rewrites the prefix no href has `collection`: the folder itself, which RFC 4918 (9.1) has in
/// every listing, is then the one all others are below.
pub fn dav_children(entries: &[DavEntry], collection: &[u8]) -> Result<Children> {
    let mut folder = collection.to_vec();
    while folder.len() > 1 && folder.ends_with(b"/") {
        folder.pop();
    }
    if folder.is_empty() {
        folder.push(b'/');
    }
    if entries.iter().any(|e| e.href.is_empty()) {
        return Err(EIO); // something is there, but not what
    }
    let paths: Vec<_> = entries.iter().map(|e| href_path(&e.href)).collect();
    // The shortest: the folder itself, if the others are all below it. None: not even the folder itself is there.
    let top = paths.iter().min_by_key(|p| p.len()).ok_or(EIO)?;
    let mut alone = false;
    if !paths.contains(&folder) {
        let is_in = |path: &[u8]| child_name(path, &folder).is_some();
        let others = || paths.iter().filter(|p| *p != top);
        let top_is_in = is_in(top);
        let others_are_in = others().any(|p| is_in(p));
        let more = others().next().is_some();
        let below_top = |p: &Vec<u8>| {
            let rest = p.strip_prefix(top.as_slice()).unwrap_or_default();
            top == b"/" || rest.len() > 1 && rest[0] == b'/'
        };
        if !others_are_in && (more || !top_is_in) && others().all(below_top) {
            alone = !more;
            folder = top.clone();
        } else if !others_are_in && !top_is_in {
            return Err(EIO); // another folder's, or none's
        }
    }

    let mut named = false;
    let mut unread = false;
    let mut out = vec![];
    for (e, path) in entries.iter().zip(&paths) {
        let refused = e.refused.map(dav_refusal);
        if *path == folder {
            if let Some(refused) = refused {
                return Err(refused);
            }
            if !e.collection {
                return Err(ENOTDIR);
            }
            named = true;
            continue;
        }
        if refused == Some(ENOENT) {
            continue; // gone since the server read the folder
        }
        match child_name(path, &folder).unwrap_or_default() {
            b"." | b".." => {}
            b"" if refused == Some(EIO) => return Err(EIO), // the folder's own, perhaps, in another spelling
            b"" => unread = true,
            name => out.push(Entry {
                error: refused,
                ..e.entry(name)
            }),
        }
    }
    // Empty is what a folder is deleted on: only when the server named the folder and nothing else.
    if out.is_empty() && (unread || !named) {
        return Err(EIO);
    }
    Ok(Children {
        entries: out,
        alone,
    })
}

/// An HTTP date: RFC 1123 ("Sun, 06 Nov 1994 08:49:37 GMT"), RFC 850 ("Sunday, 06-Nov-94 08:49:37 GMT") or asctime
/// ("Sun Nov  6 08:49:37 1994"), always UTC. 0 when it is none of them.
pub fn parse_http_date(s: &[u8]) -> i64 {
    let date = match s.iter().position(|c| *c == b',') {
        Some(comma) => {
            let rest = &s[comma + 1..];
            rfc_1123(Scan::new(rest)).or_else(|| rfc_850(Scan::new(rest)))
        }
        None => asctime(Scan::new(s)),
    };
    date.unwrap_or(0)
}

/// "08:49:37"
fn clock(s: &mut Scan) -> Option<[i32; 3]> {
    let hour = s.number()?;
    s.literal(b':')?;
    let minute = s.number()?;
    s.literal(b':')?;
    Some([hour, minute, s.number()?])
}

fn rfc_1123(mut s: Scan) -> Option<i64> {
    let day = s.number()?;
    let month = s.word(3)?;
    let year = s.number()?;
    let [h, m, sec] = clock(&mut s)?;
    Some(utc_time(year, month_index(month), day, h, m, sec))
}

/// With two-digit years.
fn rfc_850(mut s: Scan) -> Option<i64> {
    let day = s.number()?;
    s.literal(b'-')?;
    let month = s.word(3)?;
    s.literal(b'-')?;
    let year = s.number()?;
    let [h, m, sec] = clock(&mut s)?;
    Some(utc_time(
        whole_year(year),
        month_index(month),
        day,
        h,
        m,
        sec,
    ))
}

fn asctime(mut s: Scan) -> Option<i64> {
    s.word(3)?;
    let month = s.word(3)?;
    let day = s.number()?;
    let [h, m, sec] = clock(&mut s)?;
    let year = s.number()?;
    Some(utc_time(year, month_index(month), day, h, m, sec))
}

/// Of a year written with two digits, or whole.
pub fn whole_year(year: i32) -> i32 {
    match year {
        ..70 => year + 2000,
        70..100 => year + 1900,
        _ => year,
    }
}
