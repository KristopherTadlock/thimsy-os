// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! FTP folder listings: MLSD (RFC 3659: "type=file;size=12;modify=20260101120000; name"), which every current server
//! speaks, and LIST for the ones that do not, in the two layouts servers write: Unix ("-rw-r--r-- 1 user group 12 Jan  1
//! 12:00 name") and DOS/IIS ("01-01-26  12:00PM  12 name", "<DIR>" for a folder). "." and ".." and the "total N" line
//! are left out.

use thimsy_base::{number, until_nul};

use crate::core::dav_xml::whole_year;
use crate::core::text::{Scan, find, to_int};
use crate::core::types::{Entry, month_index, utc_time, year_of};

/// The fewest blanks before a name in this server's Unix listings so far; None: none seen. Kept from one listing to the
/// next, so that one ordinary name shows for every folder that the server pads nothing.
pub type Padding = Option<usize>;

/// One of a line's words, by its place in it.
#[derive(Clone, Copy)]
struct Token<'a> {
    text: &'a [u8],
    end: usize,
}

fn is_blank(c: u8) -> bool {
    matches!(c, b' ' | b'\t')
}

/// How many blanks `s` starts with.
fn blanks(s: &[u8]) -> usize {
    s.iter().take_while(|c| is_blank(**c)).count()
}

/// The first `most` words.
fn tokens(line: &[u8], most: usize) -> Vec<Token<'_>> {
    let mut out = vec![];
    let mut i = 0;
    while out.len() < most {
        i += blanks(&line[i..]);
        let text = line[i..].split(|c| is_blank(*c)).next().unwrap_or_default();
        if text.is_empty() {
            break;
        }
        i += text.len();
        out.push(Token { text, end: i });
    }
    out
}

/// What follows a word: the name, which may hold spaces (one separator is dropped; a name that starts with a space
/// keeps the rest).
fn rest<'a>(line: &'a [u8], token: Token) -> &'a [u8] {
    line.get(token.end + 1..).unwrap_or_default()
}

fn all_digits(s: &[u8]) -> bool {
    !s.is_empty() && s.iter().all(u8::is_ascii_digit)
}

fn to_u64(s: &[u8]) -> Option<u64> {
    number::unsigned_long(s)
        .filter(|_| all_digits(s))
        .map(|(n, _)| n)
}

fn strip_line_end(mut line: &[u8]) -> &[u8] {
    while let [before @ .., b'\r' | b'\n'] = line {
        line = before;
    }
    line
}

fn good_name(name: &[u8]) -> bool {
    !matches!(name, b"" | b"." | b"..") && !name.contains(&b'/')
}

/// MLSD's modify fact: YYYYMMDDHHMMSS, perhaps with fractions.
fn mlsd_time(value: &[u8]) -> Option<i64> {
    if value.len() < 14 {
        return None;
    }
    let mut s = Scan::new(value);
    let year = s.int(4)?;
    let month = s.int(2)?;
    let day = s.int(2)?;
    let hour = s.int(2)?;
    let minute = s.int(2)?;
    let second = s.int(2)?;
    Some(utc_time(year, Some(month - 1), day, hour, minute, second))
}

/// "01-15-26  03:45PM       <DIR>          Folder", or "2026-01-15  15:45             1234 file.txt" (some servers)
fn parse_dos(line: &[u8]) -> Option<Entry> {
    let words = tokens(line, 3);
    let &[date, time, kind] = words.as_slice() else {
        return None;
    };
    let mut date = Scan::new(date.text);
    let a = date.number()?;
    date.literal(b'-')?;
    let b = date.number()?;
    date.literal(b'-')?;
    let c = date.number()?;
    let mut time = Scan::new(time.text);
    let mut hour = time.number()?;
    time.literal(b':')?;
    let minute = time.number()?;
    if let Some(half) = time.word(2) {
        let pm = half.eq_ignore_ascii_case(b"PM");
        if !pm && !half.eq_ignore_ascii_case(b"AM") {
            return None;
        }
        if hour == 12 {
            hour = 0;
        }
        if pm {
            hour = hour.saturating_add(12);
        }
    }
    let iso_order = a > 31;
    let (year, month, day) = if iso_order { (a, b, c) } else { (c, a, b) };
    let dir = until_nul(kind.text).eq_ignore_ascii_case(b"<DIR>");
    let size = if dir { 0 } else { to_u64(kind.text)? };
    let name = rest(line, kind);
    let name = &name[blanks(name)..]; // the DOS layout pads "<DIR>" and the size
    good_name(name).then(|| Entry {
        name: name.to_vec(),
        dir,
        size,
        mtime: utc_time(whole_year(year), month.checked_sub(1), day, hour, minute, 0),
        ..Entry::default()
    })
}

/// The hour and minute of "12:00".
fn hour_and_minute(when: &[u8]) -> Option<(i32, i32)> {
    let mut s = Scan::new(when);
    let hour = s.number()?;
    s.literal(b':')?;
    Some((hour, s.number()?))
}

/// `padding` is lowered to the blanks the name starts with, when the line has a date and a name.
fn parse_unix(line: &[u8], now: i64, padding: &mut Padding) -> Option<Entry> {
    let words = tokens(line, 9);
    let permissions = words.first()?.text;
    // Devices, sockets and pipes are left out.
    let kind = *permissions
        .first()
        .filter(|c| matches!(c, b'-' | b'd' | b'l'))?;
    if words.len() < 6 || permissions.len() < 10 {
        return None;
    }
    // The date is three words: a month, a day, and a time (this year) or a year. Owner and group come before the size
    // in most layouts, only one of them in some.
    for around in words[2..].windows(4) {
        let &[size, month, day, when] = around else {
            break;
        };
        let Some(month) = month_index(until_nul(month.text)).filter(|_| all_digits(day.text))
        else {
            continue;
        };
        let day = to_int(day.text);
        let time = hour_and_minute(when.text);
        if time.is_none() && !(all_digits(when.text) && when.text.len() == 4) {
            continue;
        }
        let Some(size) = to_u64(size.text) else {
            continue;
        };
        let mut name = rest(line, when);
        let before = blanks(name);
        if before < name.len() {
            *padding = Some(padding.map_or(before, |p| p.min(before)));
        }
        let link = kind == b'l';
        if link && let Some(arrow) = find(name, b" -> ", 0) {
            name = &name[..arrow];
        }
        if !good_name(name) {
            return None;
        }
        let mtime = match time {
            Some((hour, minute)) => {
                let year = year_of(now) as i32;
                let on = |year| utc_time(year, Some(month), day, hour, minute, 0);
                Some(on(year))
                    .filter(|t| *t <= now + 86400)
                    .unwrap_or_else(|| on(year - 1))
            }
            None => utc_time(to_int(when.text), Some(month), day, 0, 0, 0),
        };
        return Some(Entry {
            name: name.to_vec(),
            dir: kind == b'd',
            size: if kind == b'-' { size } else { 0 },
            mtime,
            link,
            ..Entry::default()
        });
    }
    None
}

/// One MLSD line; None for the folder itself and its parent (cdir, pdir), a device, an unknown type, or a line that is
/// not one. A link has `link` set and nothing else but its name and its own date: MLSD and LIST do not say what it
/// points to (the FTP backend asks).
fn parse_mlsd_line(line: &[u8]) -> Option<Entry> {
    let line = strip_line_end(line);
    let space = line.iter().position(|c| *c == b' ')?;
    let (facts, name) = (&line[..space], &line[space + 1..]);
    if !good_name(name) {
        return None;
    }
    let mut e = Entry {
        name: name.to_vec(),
        ..Entry::default()
    };
    let mut kind = vec![];
    for fact in facts.split(|c| *c == b';') {
        let Some(equals) = fact.iter().position(|c| *c == b'=') else {
            continue;
        };
        let value = &fact[equals + 1..];
        match fact[..equals].to_ascii_lowercase().as_slice() {
            b"type" => kind = value.to_ascii_lowercase(),
            b"size" | b"sizd" => e.size = to_u64(value).unwrap_or(e.size),
            b"modify" => e.mtime = mlsd_time(value).unwrap_or(0),
            _ => {}
        }
    }
    if kind == b"dir" {
        e.dir = true;
        e.size = 0;
    } else if kind.starts_with(b"os.unix=slink") || kind.starts_with(b"os.unix=symlink") {
        e.link = true; // "OS.unix=slink:/target" or "OS.unix=symlink"
        e.size = 0; // the length of its target's name, not of a file
    } else if kind != b"file" {
        return None; // cdir, pdir, a device, or a type this client does not know
    }
    Some(e)
}

/// One LIST line. A Unix date without a year is this year's, or last year's when that would put it more than a day
/// after now. A link is as MLSD's.
fn parse_list_line(line: &[u8], now: i64, padding: &mut Padding) -> Option<Entry> {
    let line = strip_line_end(line);
    match line.first()? {
        b'0'..=b'9' => parse_dos(line),
        _ if line.starts_with(b"total ") => None,
        _ => parse_unix(line, now, padding),
    }
}

fn lines(listing: &[u8]) -> impl Iterator<Item = &[u8]> {
    listing.split(|c| *c == b'\n')
}

/// A whole MLSD listing (CR LF or LF lines).
pub fn parse_mlsd(listing: &[u8]) -> Vec<Entry> {
    lines(listing).filter_map(parse_mlsd_line).collect()
}

/// A whole LIST listing. In a Unix one, one blank parts the date from the name, which may start with more; blanks before
/// every name of the listing are the server's padding and are dropped.
pub fn parse_list(listing: &[u8], now: i64, padding: &mut Padding) -> Vec<Entry> {
    let mut out: Vec<_> = lines(listing)
        .filter_map(|line| parse_list_line(line, now, padding))
        .collect();
    // Left in, no file of a share that is padded would open. A name with more blanks than the rest keeps what it has
    // over them.
    if let Some(padding) = padding.filter(|p| *p > 0) {
        for e in &mut out {
            e.name.drain(..blanks(&e.name).min(padding));
        }
        out.retain(|e| good_name(&e.name));
    }
    out
}

/// Whether one of the server's reply lines has this code ("350 File exists, ready for destination").
pub fn has_reply(replies: &[u8], code: &str) -> bool {
    lines(replies).any(|line| {
        line.strip_prefix(code.as_bytes())
            .is_some_and(|rest| rest.starts_with(b" "))
    })
}
