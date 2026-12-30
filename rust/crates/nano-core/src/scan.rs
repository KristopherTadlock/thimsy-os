// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Looking for things in text that is bytes, and numbers at the beginning of a text as C reads them.

/// Where `what` is first. Every text has "" at 0.
pub fn find(text: &[u8], what: &[u8]) -> Option<usize> {
    let Some((&first, rest)) = what.split_first() else {
        return Some(0);
    };
    let mut from = 0;
    loop {
        let at = from + text.get(from..)?.iter().position(|&c| c == first)?;
        if text[at + 1..].starts_with(rest) {
            return Some(at);
        }
        from = at + 1;
    }
}

/// The same from `from` on, counted from the text's beginning.
pub fn find_from(text: &[u8], what: &[u8], from: usize) -> Option<usize> {
    find(text.get(from..)?, what).map(|at| from + at)
}

/// Where one of `these` is first, from `from` on.
pub fn find_any(text: &[u8], these: &[u8], from: usize) -> Option<usize> {
    let rest = text.get(from..)?;
    rest.iter()
        .position(|c| these.contains(c))
        .map(|at| from + at)
}

/// `text` up to the first of `these`, or all of it.
pub fn until<'a>(text: &'a [u8], these: &[u8]) -> &'a [u8] {
    &text[..find_any(text, these, 0).unwrap_or(text.len())]
}

/// `text` without those of `these` that it begins with.
pub fn trim_start<'a>(text: &'a [u8], these: &[u8]) -> &'a [u8] {
    let from = text.iter().position(|c| !these.contains(c));
    &text[from.unwrap_or(text.len())..]
}

/// `text` without those of `these` that it ends with.
pub fn trim_end<'a>(text: &'a [u8], these: &[u8]) -> &'a [u8] {
    let to = text.iter().rposition(|c| !these.contains(c));
    &text[..to.map_or(0, |last| last + 1)]
}

pub fn trim<'a>(text: &'a [u8], these: &[u8]) -> &'a [u8] {
    trim_end(trim_start(text, these), these)
}

/// `text` in at most `most` bytes, cut at a whole character of UTF-8.
pub fn cut(text: &[u8], most: usize) -> &[u8] {
    if text.len() <= most {
        return text;
    }
    // A byte that goes on with a character is no place to end at.
    let end = (1..=most).rev().find(|&i| text[i] & 0xc0 != 0x80);
    &text[..end.unwrap_or(0)]
}

/// The lines of a text, without the "\n" that ends each. A text that ends with one has no empty line behind it.
pub fn lines(text: &[u8]) -> impl Iterator<Item = &[u8]> {
    let mut rest = text;
    std::iter::from_fn(move || {
        if rest.is_empty() {
            return None;
        }
        let end = rest.iter().position(|&c| c == b'\n');
        let line = &rest[..end.unwrap_or(rest.len())];
        rest = &rest[end.map_or(rest.len(), |end| end + 1)..];
        Some(line)
    })
}

/// C's isspace.
const SPACE: &[u8] = b" \t\n\x0b\x0c\r";

/// The sign in front, if any: whether it is a minus, and what follows.
fn sign(text: &[u8]) -> (bool, &[u8]) {
    match text.split_first() {
        Some((b'-', rest)) => (true, rest),
        Some((b'+', rest)) => (false, rest),
        _ => (false, text),
    }
}

fn digits(text: &[u8]) -> usize {
    text.iter().take_while(|c| c.is_ascii_digit()).count()
}

/// strtoll(text, &end, 10): the number at the beginning, held within its range, 0 for none; and what follows it, which is
/// all of the text where there is none.
pub fn whole_number(text: &[u8]) -> (i64, &[u8]) {
    let (minus, rest) = sign(trim_start(text, SPACE));
    let count = digits(rest);
    if count == 0 {
        return (0, text);
    }
    // Counted below zero, which reaches one further.
    let below = rest[..count].iter().fold(0i64, |n, c| {
        n.saturating_mul(10).saturating_sub(i64::from(c - b'0'))
    });
    let number = if minus {
        below
    } else {
        below.checked_neg().unwrap_or(i64::MAX)
    };
    (number, &rest[count..])
}

/// strtod(text, nullptr): the number at the beginning, 0 for none. Also "inf", "nan" and hexadecimal ones.
pub fn number(text: &[u8]) -> f64 {
    let (minus, rest) = sign(trim_start(text, SPACE));
    let word = |word: &[u8]| {
        rest.get(..word.len())
            .is_some_and(|s| s.eq_ignore_ascii_case(word))
    };
    let number = if word(b"inf") {
        f64::INFINITY
    } else if word(b"nan") {
        f64::NAN
    } else if word(b"0x") {
        hexadecimal(&rest[2..])
    } else if let Some(number) = decimal(rest) {
        number
    } else {
        return 0.0;
    };
    if minus { -number } else { number }
}

/// The length of an exponent at the beginning of `text`: `letter`, a sign or none, digits. 0: there is none.
fn exponent(text: &[u8], letter: u8) -> usize {
    match text.first() {
        Some(c) if c.eq_ignore_ascii_case(&letter) => {
            let signed = usize::from(matches!(text.get(1), Some(b'+' | b'-')));
            match digits(&text[1 + signed..]) {
                0 => 0,
                count => 1 + signed + count,
            }
        }
        _ => 0,
    }
}

fn decimal(text: &[u8]) -> Option<f64> {
    let mut end = digits(text);
    let mut any = end > 0;
    if text.get(end) == Some(&b'.') {
        let behind = digits(&text[end + 1..]);
        any |= behind > 0;
        end += 1 + behind;
    }
    if !any {
        return None;
    }
    end += exponent(&text[end..], b'e');
    std::str::from_utf8(&text[..end]).ok()?.parse().ok()
}

fn hexadecimal(text: &[u8]) -> f64 {
    let (mut value, mut power, mut point) = (0u64, 0i64, false);
    let mut end = 0;
    for &c in text {
        if c == b'.' && !point {
            point = true;
        } else if let Some(digit) = (c as char).to_digit(16) {
            if value >> 59 == 0 {
                value = value << 4 | u64::from(digit);
                power -= if point { 4 } else { 0 };
            } else {
                // More than a double holds: only whether there is anything counts, for the rounding.
                value |= u64::from(digit != 0);
                power += if point { 0 } else { 4 };
            }
        } else {
            break;
        }
        end += 1;
    }
    if exponent(&text[end..], b'p') > 0 {
        power = power.saturating_add(whole_number(&text[end + 1..]).0);
    }
    // In two steps, as the first alone may leave the range that the result is in.
    let power = power.clamp(-2200, 2200) as i32;
    value as f64 * 2f64.powi(power / 2) * 2f64.powi(power - power / 2)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_text_is_found_and_trimmed() {
        assert_eq!(find(b"aabaab", b"aab"), Some(0));
        assert_eq!(find_from(b"aabaab", b"aab", 1), Some(3));
        assert_eq!(find(b"aaab", b"aab"), Some(1));
        assert_eq!(find(b"ab", b"abc"), None);
        assert_eq!(find_from(b"ab", b"", 3), None);
        assert_eq!(find_any(b"a/b?c", b"?#/", 2), Some(3));
        assert_eq!(until(b"a/b?c", b"?#"), b"a/b");
        assert_eq!(trim(b" \ta b ", b" \t"), b"a b");
        assert_eq!(trim(b"  ", b" "), b"");
        assert_eq!(cut("a\u{e9}\u{e9}".as_bytes(), 4), "a\u{e9}".as_bytes());
        assert_eq!(cut(b"\x80\x80\x80", 2), b"");
        assert_eq!(
            lines(b"a\n\nb\n").collect::<Vec<_>>(),
            [&b"a"[..], b"", b"b"]
        );
        assert_eq!(lines(b"a\nb").count(), 2);
        assert_eq!(lines(b"").count(), 0);
    }

    #[test]
    fn whole_numbers_as_c_reads_them() {
        assert_eq!(whole_number(b" \x0b-12x"), (-12, &b"x"[..]));
        assert_eq!(whole_number(b"+7@3"), (7, &b"@3"[..]));
        assert_eq!(whole_number(b"- 7"), (0, &b"- 7"[..]));
        assert_eq!(whole_number(b"99999999999999999999").0, i64::MAX);
        assert_eq!(whole_number(b"9223372036854775807").0, i64::MAX);
        assert_eq!(whole_number(b"-9223372036854775808").0, i64::MIN);
        assert_eq!(whole_number(b"-99999999999999999999").0, i64::MIN);
    }

    #[test]
    fn numbers_as_c_reads_them() {
        // Each from strtod.
        for (text, value) in [
            (&b"9.009,"[..], 9.009),
            (b" \t+.5e1x", 5.0),
            (b"5.", 5.0),
            (b".", 0.0),
            (b".e3", 0.0),
            (b"1e", 1.0),
            (b"1e+", 1.0),
            (b"1e999", f64::INFINITY),
            (b"-Infinity", f64::NEG_INFINITY),
            (b"in", 0.0),
            (b"0x1p3", 8.0),
            (b"-0X.8", -0.5),
            (b"0x", 0.0),
            (b"0xg", 0.0),
            (b"0x1.8p", 1.5),
            (b"0x1p99999999999999999999", f64::INFINITY),
            (b"0x1p-1074", 5e-324),
            (
                b"0x123456789abcdef01234",
                f64::from_bits(0x44b2_3456_789a_bcdf),
            ),
            (b"", 0.0),
            (b"abc", 0.0),
        ] {
            assert_eq!(number(text), value, "{}", text.escape_ascii());
        }
        assert!(number(b"NAN(x)").is_nan());
    }
}
