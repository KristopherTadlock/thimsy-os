// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! thimsy-sharefs's shared vocabulary (linux/src/thimsy-sharefs/README.md; docs/linux/DECISIONS.md CU-WEBDAV): the
//! reasons a share cannot be reached, as Nano names them, the exit codes that carry them to thimsy-session, a remote
//! file's attributes, and the error mapping from HTTP and FTP answers.
//!
//! The error names and their order are Nano's (nano/NanoShareConfig.h ShareError, the same on Android): the session
//! writes the name into sys.gammaos.share.<n>.error, and Nano's list and editor turn it into "Sign-in refused",
//! "Certificate not trusted" ... The exit code is 20 + the error's number, the contract thimsy-session's Shares module
//! reads (linux/docs/session.md, "Network shares").

use thimsy_base::sys::{EACCES, EBUSY, EEXIST, EFBIG, EIO, ENOENT, ENOSPC, EPERM};

use crate::core::text::contains;

/// What a call to the server or the file system gives: an error is an errno, for the kernel.
pub type Result<T> = std::result::Result<T, i32>;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Error {
    Unreachable = 1,
    SignIn,
    NotFound,
    Denied,
    Certificate,
    Tls,
    Protocol,
    Failed,
}

impl Error {
    /// As stored.
    pub fn key(self) -> &'static str {
        match self {
            Self::Unreachable => "unreachable",
            Self::SignIn => "signin",
            Self::NotFound => "notfound",
            Self::Denied => "denied",
            Self::Certificate => "certificate",
            Self::Tls => "tls",
            Self::Protocol => "protocol",
            Self::Failed => "failed",
        }
    }

    /// 21 unreachable ... 28 failed; 0 is no error.
    pub fn exit_code(self) -> u8 {
        20 + self as u8
    }
}

/// A remote file or folder.
#[derive(Clone, Default, PartialEq, Eq, Debug)]
pub struct Entry {
    /// one path segment (empty for the share's own folder)
    pub name: Vec<u8>,
    pub dir: bool,
    /// files only
    pub size: u64,
    /// 0: unknown
    pub mtime: i64,
    /// FTP: a link on the server; the rest is what it points to
    pub link: bool,
    /// WebDAV: set for one that is there but that the server refuses to describe, the errno for whoever asks for it
    pub error: Option<i32>,
}

impl Entry {
    /// What a lookup of it comes to: refused is not "no such file", which a program would make anew.
    pub fn described(self) -> Result<Self> {
        self.error.map_or(Ok(self), Err)
    }
}

fn is_success(status: i64) -> bool {
    (200..300).contains(&status)
}

/// What an HTTP status means while reaching the share (the probe). Protocol: something answered, but not as a WebDAV
/// server.
pub fn classify_http_status(status: i64) -> std::result::Result<(), Error> {
    Err(match status {
        _ if is_success(status) => return Ok(()),
        401 => Error::SignIn,
        403 => Error::Denied,
        404 | 409 | 410 => Error::NotFound,
        // 400: a plain HTTP request to a TLS port, among others. 405: a web server without WebDAV refuses PROPFIND.
        400 | 405 | 501 => Error::Protocol,
        // A redirect it did not follow.
        300..400 => Error::Protocol,
        _ => Error::Failed,
    })
}

/// What an HTTP status means for one operation; None for a 2xx.
pub fn errno_for_http_status(status: i64) -> Option<i32> {
    Some(match status {
        _ if is_success(status) => return None,
        401 | 403 => EACCES,
        // 409: a missing parent
        404 | 409 | 410 => ENOENT,
        405 => EPERM,
        412 => EEXIST,
        413 => EFBIG,
        423 => EBUSY,
        507 => ENOSPC,
        _ => EIO,
    })
}

/// Whether a server that refused to store a file under a name of the mount's own (`part_path`) may take the one the
/// program chose, so that storing over the old file is worth its risk. FTP: a refusal for good; a 4xx is for now
/// ("cannot open the data connection", "busy") and is tried again with the old file still whole. Never for a full disk.
pub fn ftp_refuses_name(reply: i64) -> bool {
    (500..600).contains(&reply) && reply != 552
}

/// Whether the last of an FTP server's reply lines says that the disk or the quota is full: some say so with the reply
/// of a refused name (550). Known by whole phrases, as a reply names the file too.
pub fn ftp_says_full(replies: &[u8]) -> bool {
    let line_end = |c: &u8| matches!(c, b'\r' | b'\n');
    let last = replies
        .split(line_end)
        .rfind(|line| !line.is_empty())
        .unwrap_or_default()
        .to_ascii_lowercase();
    [
        "no space left",
        "not enough space",
        "insufficient disk space",
        "disk full",
        "disk is full",
        "quota exceeded",
        "exceeded quota",
        "over quota",
    ]
    .iter()
    .any(|phrase| contains(&last, phrase.as_bytes()))
}

/// [`ftp_refuses_name`] for HTTP: servers use the same statuses for the name and for content they could not write, so
/// the caller still has to look whether something was stored, and whether the name is refused for an empty file too.
pub fn http_may_refuse_name(status: i64) -> bool {
    !http_not_now(status)
        && ((400..500).contains(&status) && status != 413 || status == 500 || status == 501)
}

/// Whether an HTTP server only said "not now" (408, 423 locked, 429, 503), or a proxy gave up waiting for it (504):
/// what was asked for may still be done, or work later.
pub fn http_not_now(status: i64) -> bool {
    matches!(status, 408 | 423 | 429 | 503 | 504)
}

/// A month's three-letter English name (any case) as 0 to 11.
pub fn month_index(name: &[u8]) -> Option<i32> {
    const MONTHS: [&[u8]; 12] = [
        b"Jan", b"Feb", b"Mar", b"Apr", b"May", b"Jun", b"Jul", b"Aug", b"Sep", b"Oct", b"Nov",
        b"Dec",
    ];
    (0..)
        .zip(MONTHS)
        .find(|(_, m)| m.eq_ignore_ascii_case(name))
        .map(|(i, _)| i)
}

const DAY: i64 = 86400;
/// Days in 400 years, after which the calendar repeats.
const ERA: i64 = 146_097;

/// The days from 1970 to the first of a month (0 to 11).
fn days_to(year: i64, month: i64) -> i64 {
    // Years that begin in March, so that a leap day is a year's last.
    let (year, month) = if month < 2 {
        (year - 1, month + 10)
    } else {
        (year, month - 2)
    };
    let (era, of_era) = (year.div_euclid(400), year.rem_euclid(400));
    era * ERA + of_era * 365 + of_era / 4 - of_era / 100 + (153 * month + 2) / 5 - 719_468
}

/// The year in UTC.
pub fn year_of(time: i64) -> i64 {
    // As days_to has it: from a day in March of the year 0.
    let days = time.div_euclid(DAY) + 719_468;
    let (era, day) = (days.div_euclid(ERA), days.rem_euclid(ERA));
    let of_era = (day - day / 1460 + day / 36524 - day / 146_096) / 365;
    let of_year = day - (365 * of_era + of_era / 4 - of_era / 100);
    let january_or_february = of_year >= 306;
    era * 400 + of_era + i64::from(january_or_february)
}

/// A UTC time from its parts (month 0 to 11); 0, unknown, when a part is out of range or before 1970. A day that the
/// month does not have is one of the next, as C's timegm has it.
pub fn utc_time(
    year: i32,
    month: Option<i32>,
    day: i32,
    hour: i32,
    minute: i32,
    second: i32,
) -> i64 {
    let Some(month @ 0..12) = month else {
        return 0;
    };
    if !(1..=31).contains(&day)
        || !(0..24).contains(&hour)
        || !(0..60).contains(&minute)
        || !(0..=60).contains(&second)
        || year < 1970
    {
        return 0;
    }
    let days = days_to(year.into(), month.into()) + i64::from(day) - 1;
    days * DAY + i64::from(hour) * 3600 + i64::from(minute) * 60 + i64::from(second)
}
