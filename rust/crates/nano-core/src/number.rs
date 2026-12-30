// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

//! Numbers as text the way C writes and reads them, for files that the C++ wrote and other programs read.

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

/// C's strtoul in base 10, on 64-bit: 0 where there is no number, the largest past its range, and a number with a minus
/// counted down from 2^64.
pub fn unsigned_long(text: &[u8]) -> u64 {
    match whole(text) {
        None => 0,
        Some((_, None, _)) => u64::MAX,
        Some((true, Some(value), _)) => value.wrapping_neg(),
        Some((false, Some(value), _)) => value,
    }
}

#[cfg(test)]
mod tests {
    use super::{general, long, unsigned_long};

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
            assert_eq!(unsigned_long(text.as_bytes()), number, "{text}");
        }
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
