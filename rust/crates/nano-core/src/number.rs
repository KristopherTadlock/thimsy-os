// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Numbers as text the way C's printf writes them and its strtof, strtol and strtoul read them, for files that the C++
//! wrote and other programs read or write.

/// `%.{digits}g`: at most so many significant digits, without the zeros at the end; with an exponent where that is
/// shorter. For a finite number.
pub fn general(number: f64, digits: usize) -> String {
    let digits = digits.max(1);
    // The exponent after rounding: 9.9999999 is 10.
    let scientific = format!("{number:.*e}", digits - 1);
    let (mantissa, exponent) = scientific
        .split_once('e')
        .expect("Rust writes an exponent here");
    let exponent: i32 = exponent.parse().expect("and a number behind it");
    let short = |text: &str| -> String {
        if text.contains('.') {
            text.trim_end_matches('0').trim_end_matches('.').into()
        } else {
            text.into()
        }
    };
    if exponent < -4 || exponent >= digits as i32 {
        let sign = if exponent < 0 { '-' } else { '+' };
        format!("{}e{sign}{:02}", short(mantissa), exponent.abs())
    } else {
        let decimals = (digits as i32 - 1 - exponent) as usize;
        short(&format!("{number:.decimals$}"))
    }
}

/// A whole number at the start of a text: its sign, its digits' value (None past 64 bits) and where they end.
fn whole(text: &[u8]) -> Option<(bool, Option<u64>, usize)> {
    let space = |c: &&u8| matches!(c, b' ' | b'\t'..=b'\r');
    let mut at = text.iter().take_while(space).count();
    let minus = text.get(at) == Some(&b'-');
    if minus || text.get(at) == Some(&b'+') {
        at += 1;
    }
    let digits = &text[at..];
    let digits = &digits[..digits.iter().take_while(|c| c.is_ascii_digit()).count()];
    let value = digits.iter().try_fold(0u64, |value, digit| {
        value.checked_mul(10)?.checked_add(u64::from(digit - b'0'))
    });
    (!digits.is_empty()).then_some((minus, value, at + digits.len()))
}

/// C's strtol in base 10, on 64-bit: the number at the start of `text`, held to a long's range, and where it ends. None
/// where there is none.
pub fn long(text: &[u8]) -> Option<(i64, usize)> {
    let (minus, value, end) = whole(text)?;
    let value = value.map_or(i128::MAX, i128::from);
    let value = if minus { -value } else { value };
    Some((value.clamp(i64::MIN.into(), i64::MAX.into()) as i64, end))
}

/// The number that `text` begins with, as strtof reads it, and how much of the text that is: also "1.", ".5", "1e3",
/// "0x1.8p1", "inf" and "nan". No white space in front. None when it begins with no number.
pub fn leading_float(text: &[u8]) -> Option<(f32, usize)> {
    let sign = usize::from(matches!(text.first(), Some(b'+' | b'-')));
    let negative = text.first() == Some(&b'-');
    let rest = &text[sign..];
    let named = |name: &[u8]| {
        rest.get(..name.len())
            .is_some_and(|start| start.eq_ignore_ascii_case(name))
    };
    let (number, size) = if named(b"infinity") {
        (f32::INFINITY, 8)
    } else if named(b"inf") {
        (f32::INFINITY, 3)
    } else if named(b"nan") {
        // "nan(...)", with what tells one NaN from another.
        let word = |c: &&u8| c.is_ascii_alphanumeric() || **c == b'_';
        let inside = rest[3..].strip_prefix(b"(").and_then(|rest| {
            let size = rest.iter().take_while(word).count();
            (rest.get(size) == Some(&b')')).then_some(size + 2)
        });
        (f32::NAN, 3 + inside.unwrap_or(0))
    } else if let Some(number) = leading_hexadecimal(rest) {
        number
    } else {
        let (_, size) = mantissa(rest, 10)?;
        let size = size + exponent(&rest[size..], b'e').map_or(0, |(_, size)| size);
        // Rust's own reading rounds as strtof does, and takes every form that is left here.
        (std::str::from_utf8(&rest[..size]).ok()?.parse().ok()?, size)
    };
    Some((if negative { -number } else { number }, sign + size))
}

/// Digits with at most one point among them: how many there are before the point, and the size of it all.
fn mantissa(text: &[u8], radix: u32) -> Option<(usize, usize)> {
    let digits = |text: &[u8]| {
        text.iter()
            .take_while(|c| char::from(**c).is_digit(radix))
            .count()
    };
    let whole = digits(text);
    let fraction = match text.get(whole) {
        Some(b'.') => Some(digits(&text[whole + 1..])),
        _ => None,
    };
    if whole == 0 && fraction.unwrap_or(0) == 0 {
        return None;
    }
    Some((whole, whole + fraction.map_or(0, |size| size + 1)))
}

/// `e+12`, or with another `letter`: the exponent and its size.
fn exponent(text: &[u8], letter: u8) -> Option<(i32, usize)> {
    if !text.first()?.eq_ignore_ascii_case(&letter) {
        return None;
    }
    let sign = usize::from(matches!(text.get(1), Some(b'+' | b'-')));
    let digits = &text[1 + sign..];
    let size = digits.iter().take_while(|c| c.is_ascii_digit()).count();
    if size == 0 {
        return None;
    }
    let number = digits[..size].iter().fold(0i32, |number, c| {
        number.saturating_mul(10).saturating_add((c - b'0').into())
    });
    let number = if text[1] == b'-' { -number } else { number };
    Some((number, 1 + sign + size))
}

/// `0x1.8p1`. Rust reads no such number itself.
fn leading_hexadecimal(text: &[u8]) -> Option<(f32, usize)> {
    let digits = text.strip_prefix(b"0x").or(text.strip_prefix(b"0X"))?;
    let (whole, size) = mantissa(digits, 16)?;
    // The first 48 bits that count, and in the last one whether anything follows them: that is exact as an f64, and
    // more than an f32 needs to round.
    let mut bits = 0u64;
    let mut scale = 0i64;
    for (i, &c) in digits[..size].iter().enumerate() {
        let Some(digit) = char::from(c).to_digit(16) else {
            continue; // the point
        };
        if bits >> 48 == 0 {
            bits = bits << 4 | u64::from(digit);
            scale -= if i > whole { 4 } else { 0 };
        } else {
            bits |= u64::from(digit != 0);
            scale += if i < whole { 4 } else { 0 };
        }
    }
    let power = exponent(&digits[size..], b'p');
    scale += power.map_or(0, |(number, _)| number.into());
    // Far past what an f32 holds, and in what an f64 does.
    let number = bits as f64 * 2f64.powi(scale.clamp(-400, 400) as i32);
    Some((number as f32, 2 + size + power.map_or(0, |(_, size)| size)))
}

/// The number that `text` begins with, as strtoul reads it: white space and a sign may come first, and `0x` where the
/// radix is 16. 0 for none, the largest there is for one that does not fit, and a negative one counted down from there.
pub fn leading_unsigned(text: &[u8], radix: u32) -> u64 {
    let start = text
        .iter()
        .take_while(|c| crate::xml::is_space(**c))
        .count();
    let text = &text[start..];
    let negative = text.first() == Some(&b'-');
    let text = &text[usize::from(matches!(text.first(), Some(b'+' | b'-')))..];
    let digits = match text {
        [b'0', b'x' | b'X', rest @ ..] if radix == 16 => rest,
        _ => text,
    };
    let digits = digits.iter().map_while(|&c| char::from(c).to_digit(radix));
    let mut number = 0u64;
    for digit in digits {
        let more = number
            .checked_mul(radix.into())
            .and_then(|number| number.checked_add(digit.into()));
        match more {
            Some(more) => number = more,
            None => return u64::MAX,
        }
    }
    if negative {
        number.wrapping_neg()
    } else {
        number
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn as_c_reads_them() {
        for (text, number) in [
            ("12\"", Some((12, 2))),
            (" \x0b\n-7x", Some((-7, 5))),
            ("+0012", Some((12, 5))),
            ("9223372036854775808", Some((i64::MAX, 19))),
            ("-9223372036854775809", Some((i64::MIN, 20))),
            ("-99999999999999999999999", Some((i64::MIN, 24))),
            ("", None),
            ("-", None),
            ("- 1", None),
        ] {
            assert_eq!(long(text.as_bytes()), number, "{text}");
        }
        for (text, number) in [
            ("10057 0 /data", 10057),
            ("-1", u64::MAX),
            ("x", 0),
            ("99999999999999999999999", u64::MAX),
            ("-99999999999999999999999", u64::MAX),
        ] {
            assert_eq!(leading_unsigned(text.as_bytes(), 10), number, "{text}");
        }
    }

    #[test]
    fn floats_as_strtof_reads_them() {
        // Each from strtof and its end.
        for (text, number, size) in [
            ("1.5", 1.5, 3),
            ("-2.", -2.0, 3),
            ("+.25x", 0.25, 4),
            ("1e3", 1000.0, 3),
            ("1e", 1.0, 1),
            ("1e+", 1.0, 1),
            ("1.E-2 3", 0.01, 5),
            ("0x10", 16.0, 4),
            ("0x1.8p1", 3.0, 7),
            ("0x.8P-1", 0.25, 7),
            ("0x", 0.0, 1),
            ("0xp1", 0.0, 1),
            ("0x1.000001p0", 1.0, 12),
            ("0x1.0000010000000000000000001p0", 1.0000001, 31),
            ("0x1000000000000000000000000", 7.9228163e28, 27),
            ("16777217", 16777216.0, 8),
            ("1e999999999999", f32::INFINITY, 14),
            ("-infinite", f32::NEG_INFINITY, 4),
            ("INFINITY", f32::INFINITY, 8),
        ] {
            assert_eq!(
                leading_float(text.as_bytes()),
                Some((number, size)),
                "{text}"
            );
        }
        for (text, size) in [("nan", 3), ("NaN(1_a)", 8), ("nan(1", 3)] {
            let (number, found) = leading_float(text.as_bytes()).unwrap();
            assert!(number.is_nan() && found == size, "{text}");
        }
        for text in ["", "-", ".", "e1", "+-1", " 1", ",1"] {
            assert_eq!(leading_float(text.as_bytes()), None, "{text}");
        }
    }

    #[test]
    fn whole_numbers_as_strtoul_reads_them() {
        assert_eq!(leading_unsigned(b" \x0b+12a", 10), 12);
        assert_eq!(leading_unsigned(b"-1", 10), u64::MAX);
        assert_eq!(leading_unsigned(b"18446744073709551615", 10), u64::MAX);
        assert_eq!(leading_unsigned(b"-18446744073709551616", 10), u64::MAX);
        assert_eq!(leading_unsigned(b"0xfFg", 16), 255);
        assert_eq!(leading_unsigned(b"0x", 16), 0);
        assert_eq!(leading_unsigned(b"0x10", 10), 0);
        assert_eq!(leading_unsigned(b"", 10), 0);
    }

    #[test]
    fn as_c_writes_them() {
        // Each from printf("%.6g").
        for (number, text) in [
            (0.0, "0"),
            (-0.0, "-0"),
            (0.1, "0.1"),
            (1.5, "1.5"),
            (-2.25, "-2.25"),
            (0.0001, "0.0001"),
            (0.00001234567, "1.23457e-05"),
            (123456.7, "123457"),
            (1234567.8, "1.23457e+06"),
            (999999.5, "1e+06"),
            (99999.95, "99999.9"),
            (1e15, "1e+15"),
            (1e300, "1e+300"),
            (5e-324, "4.94066e-324"),
            (2.5, "2.5"),
            (0.5, "0.5"),
            (100000.0, "100000"),
        ] {
            assert_eq!(general(number, 6), text, "{number:e}");
        }
        assert_eq!(general(0.1, 17), "0.10000000000000001");
        assert_eq!(general(1234.5, 3), "1.23e+03");
        assert_eq!(general(2.5, 1), "2");
    }
}
