// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoI18n.h: the texts of a language, from a file of English texts and what they are in it.
//!
//! The menu looks a text up for each one that it draws, so the C++ keeps each language's texts once they were read, and
//! this only reads them.

use std::fs::File;
use std::io::Read;

use nano_sys::dir::{self, O_NOFOLLOW, O_NONBLOCK, O_RDONLY};

use crate::json::{self, Value};

/// A file past this is no translation: the largest that Nano comes with is under half of it, and the rescue program holds
/// what it reads in locked memory.
const MOST: u64 = 1 << 20;
/// Where a language's file is: the one that a user or an update may change, then the one of the image.
const FOLDERS: [&str; 2] = ["/data/system/nano_i18n", "/system/etc/gammaos-nano/i18n"];

/// Whether this can be a translation file's name. A locale is a setting, and must not lead to another folder.
pub fn is_code(code: &[u8]) -> bool {
    let plain = |c: &u8| matches!(c, b'a'..=b'z' | b'0'..=b'9' | b'-');
    (1..=16).contains(&code.len()) && code.iter().all(plain)
}

/// A translation file's text; None for anything else under this name.
///
/// Never through a link, and never waiting for a FIFO's other end. The first folder is in a tree that every game can write
/// on Linux, and the rescue program reads this before it is ready: waiting there would keep the CPU Quick Menu from ever
/// being shown.
pub fn read_file(path: &[u8]) -> Option<Vec<u8>> {
    let file = File::from(dir::open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK, 0).ok()?);
    let is_one = |m: std::fs::Metadata| m.is_file() && m.len() <= MOST;
    if !file.metadata().is_ok_and(is_one) {
        return None;
    }
    let mut text = Vec::new();
    // One byte more, for a file that grew since.
    file.take(MOST + 1).read_to_end(&mut text).ok()?;
    (text.len() as u64 <= MOST).then_some(text)
}

/// A language's texts, each with its English one before it.
#[derive(Debug, Default, PartialEq)]
pub struct Language {
    pub texts: Vec<(Vec<u8>, Vec<u8>)>,
    /// It reads from right to left.
    pub rtl: bool,
}
crate::wire_struct!(Language { texts, rtl });

impl Language {
    /// Those of a file's text that can be used. None in anything that is no such file.
    pub fn parse(code: &[u8], text: &[u8]) -> Self {
        let Some(Value::Object(members)) = json::parse(text, usize::MAX) else {
            return Self::default();
        };
        let usable = |(english, value): (Vec<u8>, Value)| match value {
            Value::String(own) if !own.is_empty() && is_safe_format(&english, &own) => {
                Some((english, own))
            }
            _ => None,
        };
        Self {
            texts: members.into_iter().filter_map(usable).collect(),
            rtl: matches!(code, b"ar" | b"he"),
        }
    }

    /// The texts of the first of its files that can be read.
    pub fn read(code: &[u8]) -> Self {
        let file = |folder: &str| read_file(&[folder.as_bytes(), b"/", code, b".json"].concat());
        let text = FOLDERS.into_iter().find_map(file);
        text.map_or_else(Self::default, |text| Self::parse(code, &text))
    }
}

/// The conversions of a printf format in their order. `space_flag`: a space may be one of the flags ("% d").
fn conversions(format: &[u8], space_flag: bool) -> Vec<&[u8]> {
    // The byte 0 is in each set, as in the text that C's strchr looks through.
    let is_flag = |c: &u8| b"-+#0'\0".contains(c) || space_flag && *c == b' ';
    let is_length = |c: &u8| b"hlLqjzt\0".contains(c);
    let skip = |at: usize, is: &dyn Fn(&u8) -> bool| {
        at + format[at..].iter().take_while(|c| is(c)).count()
    };
    let number = |at: usize| match format.get(at) {
        Some(b'*') => at + 1,
        _ => skip(at, &u8::is_ascii_digit),
    };
    let mut found = Vec::new();
    let mut from = 0;
    while let Some(percent) = format[from..].iter().position(|&c| c == b'%') {
        let start = from + percent;
        from = start + 1;
        if format.get(from) == Some(&b'%') {
            from += 1;
            continue;
        }
        let digits = skip(from, &u8::is_ascii_digit);
        let mut at = match format.get(digits) {
            Some(b'$') => digits + 1,
            _ => from,
        };
        at = number(skip(at, &is_flag));
        if format.get(at) == Some(&b'.') {
            at = number(at + 1);
        }
        at = skip(at, &is_length);
        // Anything else is a percent sign in a text.
        if format
            .get(at)
            .is_some_and(|c| b"diouxXeEfFgGaAcspn".contains(c))
        {
            found.push(&format[start..=at]);
            from = at + 1;
        }
    }
    found
}

/// Whether both have the same conversions in the same order, or in any order where each is numbered ("%2$s").
fn same_conversions(a: &[u8], b: &[u8], space_flag: bool) -> bool {
    let is_numbered = |conversion: &&[u8]| {
        let digits = conversion[1..].iter().take_while(|c| c.is_ascii_digit());
        let digits = digits.count();
        digits > 0 && conversion.get(1 + digits) == Some(&b'$') && !conversion.contains(&b' ')
    };
    let list = |format| {
        let mut list = conversions(format, space_flag);
        if list.iter().all(is_numbered) {
            list.sort_unstable();
        }
        list
    };
    list(a) == list(b)
}

/// Whether a translation may stand for an English text that is used as a format: with exactly its conversions, "% d" among
/// them. An English text without any is no format, and "50 % de" is text there.
pub fn is_safe_format(english: &[u8], own: &[u8]) -> bool {
    same_conversions(english, own, false)
        && (conversions(english, false).is_empty() || same_conversions(english, own, true))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::testing::Folder;

    #[test]
    fn the_conversions_of_a_format() {
        let found = |format: &'static str, space| conversions(format.as_bytes(), space);
        assert_eq!(found("%d of %-5.2lf%%", false), [&b"%d"[..], b"%-5.2lf"]);
        assert_eq!(found("%1$s %*.*f 100%", false), [&b"%1$s"[..], b"%*.*f"]);
        assert!(found("50 % de", false).is_empty());
        assert_eq!(found("50 % de", true), [b"% d"]);
        assert!(found("%5", false).is_empty());
        assert_eq!(found("%y%d", false), [b"%d"]);
    }

    #[test]
    fn numbered_conversions_may_change_places() {
        assert!(is_safe_format(b"%1$s of %2$d", b"%2$d: %1$s"));
        assert!(!is_safe_format(b"%1$s of %2$d", b"%2$s: %1$d"));
        assert!(!is_safe_format(b"%s of %d", b"%d: %s"));
        assert!(!is_safe_format(b"%d", b"% d"));
        assert!(is_safe_format(b"100", b"50 % de"));
    }

    #[test]
    fn a_file_that_can_be_used_in_part() {
        let text = br#"{"a":"b","a":"c","%d":"%s","e":"","n":1,"o":{"p":"q"}}"#;
        let texts = Language::parse(b"he", text);
        assert!(texts.rtl);
        let two = [
            (b"a".to_vec(), b"b".to_vec()),
            (b"a".to_vec(), b"c".to_vec()),
        ];
        assert_eq!(texts.texts, two);
        assert_eq!(Language::parse(b"he", b"[]"), Language::default());
        assert_eq!(Language::parse(b"he", b"{\"a\":\"b\""), Language::default());
    }

    #[test]
    fn a_name_that_is_no_code() {
        for code in ["", "../he", "DE", "a.b", "abcdefghijklmnopq", "a\0"] {
            assert!(!is_code(code.as_bytes()), "{code}");
        }
        assert!(is_code(b"zh-tw") && is_code(b"abcdefghijklmnop"));
        assert_eq!(Language::read(b"xx-none"), Language::default());
    }

    #[test]
    fn a_file_as_large_as_one_may_be() {
        let folder = Folder::new();
        for (size, read) in [(0, true), (MOST, true), (MOST + 1, false)] {
            folder.write("t", &vec![b' '; size as usize]);
            assert_eq!(read_file(&folder.at("t")).is_some(), read, "{size}");
        }
        assert_eq!(read_file(&folder.at("")), None);
        assert_eq!(read_file(&folder.at("none")), None);
    }
}
