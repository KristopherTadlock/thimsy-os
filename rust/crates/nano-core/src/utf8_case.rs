// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! nano/NanoUtf8Case.h: upper and lower case for Latin (with Latin-1, Extended-A, the Pinyin and Vietnamese letters),
//! Greek, Cyrillic, Armenian and wide Latin. Other characters and bytes that are no UTF-8 pass as they are.

use crate::utf8::characters;

/// Where the capital is the even code point and the small letter the odd one after it.
fn is_even_pair(c: u32) -> bool {
    matches!(c, 0x100..=0x12f | 0x132..=0x137 | 0x14a..=0x177 | 0x1de..=0x1ef | 0x1f8..=0x21f | 0x460..=0x481
        | 0x48a..=0x4bf | 0x4d0..=0x52f | 0x1e00..=0x1e95 | 0x1ea0..=0x1eff)
}

/// Where the capital is the odd code point and the small letter the even one after it.
fn is_odd_pair(c: u32) -> bool {
    matches!(c, 0x139..=0x148 | 0x179..=0x17e | 0x1cd..=0x1dc | 0x4c1..=0x4ce)
}

type Tonos = (u32, u32, u32);
/// Greek's letters with a tonos: small, capital, and the capital without it.
const TONOS: [Tonos; 7] = [
    (0x3ac, 0x386, 0x391),
    (0x3ad, 0x388, 0x395),
    (0x3ae, 0x389, 0x397),
    (0x3af, 0x38a, 0x399),
    (0x3cc, 0x38c, 0x39f),
    (0x3cd, 0x38e, 0x3a5),
    (0x3ce, 0x38f, 0x3a9),
];

fn tonos(which: fn(&Tonos) -> u32, c: u32) -> Option<&'static Tonos> {
    if !(0x386..=0x3ce).contains(&c) {
        return None;
    }
    TONOS.iter().find(|t| which(t) == c)
}

/// Any number may be asked for. A Greek capital has no tonos, as text in capitals is written.
pub fn to_upper(c: u32) -> u32 {
    match c {
        0x61..=0x7a | 0xe0..=0xf6 | 0xf8..=0xfe => c - 0x20,
        0..=0xfe => c,
        0xff => 0x178,
        0x131 => 0x49,
        0x17f => 0x53,
        0x1a1 | 0x1b0 => c - 1, // Vietnamese
        _ if is_even_pair(c) => c & !1,
        _ if is_odd_pair(c) => (c - 1) | 1,
        0x3ca | 0x3cb => c - 0x20,
        0x3c2 => 0x3a3, // the sigma that ends a word
        0x3b1..=0x3c9 | 0x430..=0x44f | 0xff41..=0xff5a => c - 0x20,
        0x450..=0x45f => c - 0x50,
        0x561..=0x586 => c - 0x30,
        _ => tonos(|t| t.0, c).map_or(c, |t| t.2),
    }
}

pub fn to_lower(c: u32) -> u32 {
    match c {
        0x41..=0x5a | 0xc0..=0xd6 | 0xd8..=0xde => c + 0x20,
        0..=0xff => c,
        0x178 => 0xff,
        0x130 => 0x69,
        0x1a0 | 0x1af => c + 1,
        _ if is_even_pair(c) => c | 1,
        _ if is_odd_pair(c) => (c + 1) & !1,
        0x3aa | 0x3ab => c + 0x20,
        0x391..=0x3a1 | 0x3a3..=0x3a9 | 0x410..=0x42f | 0xff21..=0xff3a => c + 0x20,
        0x400..=0x40f => c + 0x50,
        0x531..=0x556 => c + 0x30,
        _ => tonos(|t| t.1, c).map_or(c, |t| t.0),
    }
}

fn map(c: char, to: fn(u32) -> u32) -> char {
    char::from_u32(to(c.into())).unwrap_or(c)
}

/// The capital in a text of capitals: those that have a tonos already lose it too.
fn upper(c: u32) -> u32 {
    let c = match c {
        0x390 => 0x3aa,
        0x3b0 => 0x3ab,
        _ => to_upper(c),
    };
    tonos(|t| t.1, c).map_or(c, |t| t.2)
}

/// The capital that starts a word, which keeps its tonos.
fn capital(c: u32) -> u32 {
    tonos(|t| t.0, c).map_or_else(|| to_upper(c), |t| t.1)
}

fn is_letter(c: char) -> bool {
    match c {
        '\0'..='\x7f' => c.is_ascii_alphabetic(),
        '\u{d7}' | '\u{f7}' | '\u{2000}'..='\u{2bff}' | '\u{3000}'..='\u{303f}' => false,
        _ => c >= '\u{c0}',
    }
}

fn starts_with_letter(text: &[u8]) -> bool {
    matches!(characters(text).next(), Some(Ok(c)) if is_letter(c))
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Case {
    /// ß becomes SS.
    Upper,
    Lower,
    /// Lower case, each word's first letter upper.
    Capitalize,
}
crate::wire_enum!(Case { Upper = 0, Lower = 1, Capitalize = 2 });

pub fn convert(text: &[u8], case: Case) -> Vec<u8> {
    let mut out = Vec::with_capacity(text.len());
    let mut word_start = true;
    let mut after_letter = false;
    let mut at = 0;
    for c in characters(text) {
        let c = match c {
            Ok(c) => c,
            Err(byte) => {
                out.push(byte);
                at += 1;
                word_start = false;
                after_letter = false;
                continue;
            }
        };
        at += c.len_utf8();
        let new = match (case, c) {
            (Case::Upper, 'ß') => {
                out.push(b'S');
                'S'
            }
            (Case::Capitalize, 'ß') if word_start => {
                out.push(b'S');
                's'
            }
            (Case::Upper, _) => map(c, upper),
            (Case::Capitalize, _) if word_start => map(c, capital),
            // A sigma that ends a word has a form of its own.
            (_, 'Σ') if after_letter && !starts_with_letter(&text[at..]) => 'ς',
            _ => map(c, to_lower),
        };
        out.extend_from_slice(new.encode_utf8(&mut [0; 4]).as_bytes());
        word_start = matches!(c, ' ' | '\t' | '\n' | '\r' | '\x0b' | '\x0c');
        after_letter = is_letter(c);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn converted(text: &str, case: Case) -> String {
        String::from_utf8(convert(text.as_bytes(), case)).unwrap()
    }

    #[test]
    fn a_letter_goes_there_and_back() {
        for c in 0..0x11000u32 {
            let (up, down) = (to_upper(c), to_lower(c));
            assert!(
                char::from_u32(c).is_none() || char::from_u32(up).is_some(),
                "{c:x}"
            );
            assert_eq!(to_upper(up), up, "{c:x}");
            assert_eq!(to_lower(down), down, "{c:x}");
        }
        assert_eq!(
            (to_upper(u32::MAX), to_lower(u32::MAX)),
            (u32::MAX, u32::MAX)
        );
    }

    #[test]
    fn a_sigma_by_what_follows_it() {
        assert_eq!(converted("ΣΑΣ ΣΑΣΑ Σ", Case::Lower), "σας σασα σ");
        let cut = convert(b"\xce\x91\xce\xa3\xce", Case::Lower);
        assert_eq!(cut, b"\xce\xb1\xcf\x82\xce");
    }

    #[test]
    fn a_byte_that_is_no_text_is_part_of_a_word() {
        assert_eq!(
            convert(b"\xffab \xffcd", Case::Capitalize),
            b"\xffab \xffcd"
        );
        assert_eq!(convert(b"\xffab", Case::Upper), b"\xffAB");
    }
}
