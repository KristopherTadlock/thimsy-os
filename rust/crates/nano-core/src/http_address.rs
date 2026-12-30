// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! A stream's address as people and programs write it into a list, made one that can be asked (nano/NanoHttpAddress.h),
//! and what of an address may stand in a log (nano/NanoLogUrl.h).

use crate::bytes::find;
use crate::scan::until;

/// The length of the "http" or "https", in any capitals, that the text begins with before "://"; 0 for anything else.
pub fn scheme_length(text: &[u8]) -> usize {
    let scheme = &text[..find(text, b"://").unwrap_or(0)];
    // "HTTP": a capital with 0x20 is its small letter. The same bit takes nothing else for one of these.
    let is = |name: &[u8]| scheme.eq_ignore_ascii_case(name);
    if is(b"http") || is(b"https") {
        scheme.len()
    } else {
        0
    }
}

/// A blank as %20 and a single quote as %27, which some lists leave in their file names: curl refuses the one, the Http
/// seam the other. Nothing else changes, so an address that is escaped already stays as it is.
pub fn escape(text: &mut Vec<u8>) {
    if !text.iter().any(|c| matches!(c, b' ' | b'\'')) {
        return;
    }
    let escaped = |c: &u8| match c {
        b' ' => b"%20".to_vec(),
        b'\'' => b"%27".to_vec(),
        c => vec![*c],
    };
    *text = text.iter().flat_map(escaped).collect();
}

/// Escapes the text, and writes its "HTTP://" in small letters, as the seam wants it. False when it is no http(s)
/// address. One that could be asked before stays the same, byte for byte.
pub fn repair(text: &mut Vec<u8>) -> bool {
    escape(text);
    let scheme = scheme_length(text);
    text[..scheme].make_ascii_lowercase();
    scheme > 0
}

/// An address for a log. IPTV and radio addresses carry logins and tokens (user:password@,
/// /live/<user>/<password>/, ?token=), so only the scheme and the host are kept. A local file's path, which the same
/// players open, is kept whole.
pub fn for_log(address: &[u8]) -> Vec<u8> {
    const LONGEST_SCHEME: usize = 16;
    const LONGEST_HOST: usize = 128;
    if address.starts_with(b"/") {
        return address.to_vec();
    }
    let Some(scheme) = find(address, b"://").filter(|&at| at <= LONGEST_SCHEME) else {
        return b"(address without a scheme)".to_vec();
    };
    let (scheme, rest) = address.split_at(scheme + 3);
    let host = without_login(until(rest, b"/?#\\"));
    [scheme, &host[..host.len().min(LONGEST_HOST)]].concat()
}

/// The host and port of "user:password@host:port".
pub fn without_login(authority: &[u8]) -> &[u8] {
    let login = authority.iter().rposition(|&c| c == b'@');
    &authority[login.map_or(0, |at| at + 1)..]
}

#[cfg(test)]
mod tests {
    use super::*;

    fn repaired(text: &[u8]) -> Option<Vec<u8>> {
        let mut text = text.to_vec();
        repair(&mut text).then_some(text)
    }

    #[test]
    fn an_address_is_repaired_and_nothing_else_is_one() {
        let same = b"https://a.b/c%20d?e=f'"[..21].to_vec();
        assert_eq!(repaired(&same).as_ref(), Some(&same));
        assert_eq!(
            repaired(b"HTtpS://A/b c'd").unwrap(),
            b"https://A/b%20c%27d"
        );
        assert_eq!(repaired(b"HTTP://").unwrap(), b"http://");
        for none in [
            &b""[..],
            b"http",
            b"http:/",
            b"http:///"[..6].as_ref(),
            b"ftp://a",
            b"httpx://a",
            b" http://a",
            b"xhttp://a",
            b"://",
        ] {
            assert_eq!(repaired(none), None, "{}", none.escape_ascii());
        }
        // 0x14 with 0x20 is '4', no letter of these.
        assert_eq!(scheme_length(b"\x48TTP://"), 4);
        assert_eq!(scheme_length(b"\x08\x14\x14\x10://"), 0);
    }

    #[test]
    fn no_login_and_no_path_is_logged() {
        assert_eq!(
            for_log(b"http://u:p@h:80/live/u/p/1.ts?t=1"),
            b"http://h:80"
        );
        assert_eq!(for_log(b"http://u:p@x@h"), b"http://h");
        assert_eq!(for_log(b"http://h\\@evil"), b"http://h");
        assert_eq!(for_log(b"http://h?u@p"), b"http://h");
        assert_eq!(for_log(b"/sd/u:p@film.mkv"), b"/sd/u:p@film.mkv");
        assert_eq!(for_log(b"user:secret@h/x"), b"(address without a scheme)");
        assert_eq!(
            for_log(b"token_of_seventeen://h"),
            b"(address without a scheme)"
        );
        assert_eq!(
            for_log(&[b"rtsp://", &[b'h'; 500][..]].concat()).len(),
            7 + 128
        );
    }
}
